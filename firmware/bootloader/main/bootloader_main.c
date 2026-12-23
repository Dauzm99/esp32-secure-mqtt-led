#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "psa/crypto.h"

#include "boot_meta.h"
#include "boot_protocol.h"

#define BL_UART_NUM         UART_NUM_0
#define BL_LED_PIN          GPIO_NUM_2
#define BL_VGND_PIN         GPIO_NUM_18
#define BL_BOOT_BTN_PIN     GPIO_NUM_0

#define AUTO_BOOT_WAIT_MS   5000ULL
#define FRAME_TIMEOUT_MS    1500ULL
#define FLASH_VERIFY_BUF    4096U

static const esp_partition_t *s_boot_part     = NULL;         // uart_boot (factory @ 0x010000)
static const esp_partition_t *s_slot_parts[2] = {NULL, NULL}; // app_0 @ 0x070000, app_1 @ 0x220000

static boot_ab_metadata_t   s_meta               = {0};
static bool                 s_slot_verified[2]   = {false, false};
static uint8_t              s_boot_candidate     = BOOT_SLOT_NONE;
static uint8_t              s_target_slot        = 0U;

static bool                 s_stay_in_bootloader = false;
static bool                 s_host_connected     = false;
static bool                 s_transfer_active    = false;
static esp_ota_handle_t     s_ota_handle         = 0;
static boot_begin_payload_t s_active_begin       = {0};
static uint32_t             s_bytes_written      = 0;
static uint16_t             s_expected_seq       = 0;
static bool                 s_has_written_packet = false;
static uint16_t             s_last_written_seq   = 0;
static uint64_t             s_boot_start_ms      = 0;
static uint64_t             s_last_led_toggle_ms = 0;
static bool                 s_led_state          = false;

typedef enum {
    RX_WAIT_SYNC0 = 0,
    RX_WAIT_SYNC1,
    RX_READ_HEADER,
    RX_READ_PAYLOAD,
    RX_READ_CRC,
} rx_state_t;

static rx_state_t          s_rx_state = RX_WAIT_SYNC0;
static boot_frame_header_t s_rx_header = {0};
static uint8_t             s_rx_header_buf[sizeof(boot_frame_header_t)] = {0};
static uint8_t             s_rx_payload[BOOT_PROTO_MAX_PAYLOAD_SIZE] = {0};
static uint8_t             s_rx_crc_buf[4] = {0};
static size_t              s_rx_pos = 0;
static uint64_t            s_rx_last_byte_ms = 0;

static uint8_t s_verify_buf[FLASH_VERIFY_BUF];

static uint64_t millis_now(void)
{
    return (uint64_t)(esp_timer_get_time() / 1000ULL);
}

static void set_led(bool on)
{
    s_led_state = on;
    gpio_set_level(BL_VGND_PIN, 0);
    gpio_set_level(BL_LED_PIN, on ? 1 : 0);
}

static void uart_puts_if_idle(const char *msg)
{
    if (!s_host_connected && msg != NULL) {
        uart_write_bytes(BL_UART_NUM, msg, strlen(msg));
        uart_wait_tx_done(BL_UART_NUM, pdMS_TO_TICKS(100));
    }
}

static void send_frame(uint8_t type, uint16_t seq, const void *payload, uint16_t len)
{
    boot_frame_header_t hdr = {
        .type = type,
        .seq  = seq,
        .len  = len,
    };

    uint32_t crc = boot_crc32_update(0UL, (const uint8_t *)&hdr, sizeof(hdr));
    if (len > 0 && payload != NULL) {
        crc = boot_crc32_update(crc, (const uint8_t *)payload, len);
    }

    const uint8_t sync[2] = { BOOT_PROTO_SYNC0, BOOT_PROTO_SYNC1 };
    uart_write_bytes(BL_UART_NUM, sync, sizeof(sync));
    uart_write_bytes(BL_UART_NUM, &hdr, sizeof(hdr));
    if (len > 0 && payload != NULL) {
        uart_write_bytes(BL_UART_NUM, payload, len);
    }
    uart_write_bytes(BL_UART_NUM, &crc, sizeof(crc));
    uart_wait_tx_done(BL_UART_NUM, pdMS_TO_TICKS(200));
}

static void send_ack(uint16_t seq, const void *payload, uint16_t len)
{
    send_frame(RESP_ACK, seq, payload, len);
}

static void send_nak(uint16_t seq, boot_error_code_t err, uint16_t expected_seq)
{
    boot_nak_payload_t nak = {
        .err_code     = (uint8_t)err,
        .reserved     = 0,
        .expected_seq = expected_seq,
    };
    send_frame(RESP_NAK, seq, &nak, sizeof(nak));
}

static void abort_active_transfer(void)
{
    if (s_transfer_active) {
        esp_ota_abort(s_ota_handle);
        s_ota_handle = 0;
        s_transfer_active = false;
    }
    s_bytes_written = 0;
    s_expected_seq = 0;
    s_has_written_packet = false;
    s_last_written_seq = 0;
}

// Reads back every written byte from the specified app slot and verifies
// ESP32 image magic (0xE9), IEEE CRC-32, and TF-PSA-Crypto SHA-256.
static boot_error_code_t verify_slot_flash(uint8_t slot,
                                           uint32_t expected_size,
                                           uint32_t expected_crc32,
                                           const uint8_t expected_sha256[32],
                                           uint32_t *out_computed_crc)
{
    if (slot > 1U || s_slot_parts[slot] == NULL ||
        expected_size <= 24U || expected_size > s_slot_parts[slot]->size) {
        return BOOT_ERR_SIZE_MISMATCH;
    }

    psa_hash_operation_t sha_op = PSA_HASH_OPERATION_INIT;
    if (psa_hash_setup(&sha_op, PSA_ALG_SHA_256) != PSA_SUCCESS) {
        return BOOT_ERR_IMAGE_INVALID;
    }

    uint32_t running_crc = 0;
    uint32_t offset = 0;
    bool header_checked = false;

    while (offset < expected_size) {
        size_t to_read = expected_size - offset;
        if (to_read > sizeof(s_verify_buf)) {
            to_read = sizeof(s_verify_buf);
        }

        if (esp_partition_read(s_slot_parts[slot], offset, s_verify_buf, to_read) != ESP_OK) {
            psa_hash_abort(&sha_op);
            return BOOT_ERR_IMAGE_INVALID;
        }

        if (!header_checked) {
            uint8_t magic = s_verify_buf[0];
            uint8_t seg_count = s_verify_buf[1];
            if (magic != 0xE9U || seg_count == 0U || seg_count > 16U) {
                psa_hash_abort(&sha_op);
                return BOOT_ERR_IMAGE_INVALID;
            }
            header_checked = true;
        }

        running_crc = boot_crc32_update(running_crc, s_verify_buf, to_read);
        if (psa_hash_update(&sha_op, s_verify_buf, to_read) != PSA_SUCCESS) {
            psa_hash_abort(&sha_op);
            return BOOT_ERR_IMAGE_INVALID;
        }

        offset += (uint32_t)to_read;
        if ((offset & 0x3FFFU) == 0U) {
            vTaskDelay(1);
        }
    }

    uint8_t computed_sha256[32] = {0};
    size_t hash_len = 0;
    if (psa_hash_finish(&sha_op, computed_sha256, sizeof(computed_sha256), &hash_len) != PSA_SUCCESS ||
        hash_len != 32U) {
        return BOOT_ERR_SHA256_MISMATCH;
    }

    if (out_computed_crc != NULL) {
        *out_computed_crc = running_crc;
    }

    if (running_crc != expected_crc32) {
        return BOOT_ERR_CRC_MISMATCH;
    }
    if (memcmp(computed_sha256, expected_sha256, 32) != 0) {
        return BOOT_ERR_SHA256_MISMATCH;
    }
    return BOOT_ERR_OK;
}

static bool validate_slot(uint8_t slot)
{
    if (slot > 1U || !s_meta.slots[slot].valid) {
        return false;
    }
    return verify_slot_flash(slot,
                             s_meta.slots[slot].app_size,
                             s_meta.slots[slot].app_crc32,
                             s_meta.slots[slot].app_sha256,
                             NULL) == BOOT_ERR_OK;
}

// Round-robin slot picker: always flashes the INACTIVE slot so the working backup stays untouched
static uint8_t select_round_robin_target(void)
{
    if (s_meta.last_good_slot <= 1U && s_slot_verified[s_meta.last_good_slot]) {
        return (uint8_t)(s_meta.last_good_slot ^ 1U);
    }
    if (s_meta.active_slot <= 1U && s_slot_verified[s_meta.active_slot]) {
        return (uint8_t)(s_meta.active_slot ^ 1U);
    }
    return 0U;
}

static uint8_t select_boot_candidate(void)
{
    if (s_meta.active_slot <= 1U && s_slot_verified[s_meta.active_slot]) {
        return s_meta.active_slot;
    }
    if (s_meta.last_good_slot <= 1U && s_slot_verified[s_meta.last_good_slot]) {
        return s_meta.last_good_slot;
    }
    if (s_slot_verified[0]) {
        return 0U;
    }
    if (s_slot_verified[1]) {
        return 1U;
    }
    return BOOT_SLOT_NONE;
}

// Avoid writing a duplicate otadata sector if the slot is already selected in NEW or VALID state
// (a duplicate ESP_OTA_IMG_NEW entry would require two crashes before Stage-2 rolls back).
static bool ensure_boot_partition(uint8_t slot)
{
    if (slot > 1U || s_slot_parts[slot] == NULL) {
        return false;
    }
    const esp_partition_t *cur_boot = esp_ota_get_boot_partition();
    esp_ota_img_states_t cur_state = ESP_OTA_IMG_UNDEFINED;
    bool already_bootable = (cur_boot == s_slot_parts[slot]) &&
                            (esp_ota_get_state_partition(s_slot_parts[slot], &cur_state) == ESP_OK) &&
                            (cur_state == ESP_OTA_IMG_NEW || cur_state == ESP_OTA_IMG_VALID);
    if (already_bootable) {
        return true;
    }
    return esp_ota_set_boot_partition(s_slot_parts[slot]) == ESP_OK;
}

static void boot_slot_now(uint8_t slot, const char *reason)
{
    if (slot > 1U || s_slot_parts[slot] == NULL) {
        return;
    }
    if (!ensure_boot_partition(slot)) {
        uart_puts_if_idle("[BOOT] ERROR: Failed to set active boot partition.\r\n");
        s_stay_in_bootloader = true;
        return;
    }
    char msg[160];
    snprintf(msg, sizeof(msg),
             "[BOOT] %s -> Jumping to %s (0x%06lX)...\r\n",
             reason, s_slot_parts[slot]->label, (unsigned long)s_slot_parts[slot]->address);
    uart_puts_if_idle(msg);
    set_led(false);
    vTaskDelay(pdMS_TO_TICKS(120));
    esp_restart();
}

static void handle_ping(uint16_t seq)
{
    s_host_connected = true;
    s_stay_in_bootloader = true;
    esp_log_level_set("*", ESP_LOG_NONE);

    boot_pong_payload_t pong;
    memset(&pong, 0, sizeof(pong));
    pong.proto_version     = BOOT_PROTO_VERSION;
    pong.active_slot       = s_meta.active_slot;
    pong.last_good_slot    = s_meta.last_good_slot;
    pong.target_slot       = select_round_robin_target();
    pong.slot_valid[0]     = s_slot_verified[0] ? 1U : 0U;
    pong.slot_valid[1]     = s_slot_verified[1] ? 1U : 0U;
    pong.slot_confirmed[0] = (s_slot_verified[0] && s_meta.slots[0].confirmed) ? 1U : 0U;
    pong.slot_confirmed[1] = (s_slot_verified[1] && s_meta.slots[1].confirmed) ? 1U : 0U;
    pong.max_chunk_size    = BOOT_PROTO_MAX_PAYLOAD_SIZE;
    pong.rollback_count    = s_meta.rollback_count;
    pong.boot_addr         = s_boot_part ? s_boot_part->address : 0U;
    pong.boot_size         = s_boot_part ? s_boot_part->size : 0U;
    pong.slot0_addr        = s_slot_parts[0] ? s_slot_parts[0]->address : 0U;
    pong.slot1_addr        = s_slot_parts[1] ? s_slot_parts[1]->address : 0U;
    pong.slot_size         = s_slot_parts[0] ? s_slot_parts[0]->size : 0U;
    pong.uart_baud         = BOOT_PROTO_UART_BAUD;
    strncpy(pong.boot_version, BOOT_PROTO_BOOTLOADER_VER, sizeof(pong.boot_version) - 1);

    send_frame(RESP_PONG, seq, &pong, sizeof(pong));
}

static void handle_get_info(uint16_t seq)
{
    s_host_connected = true;
    s_stay_in_bootloader = true;
    esp_log_level_set("*", ESP_LOG_NONE);

    // Re-verify both slots cleanly
    s_slot_verified[0] = validate_slot(0);
    s_slot_verified[1] = validate_slot(1);

    boot_info_payload_t info;
    memset(&info, 0, sizeof(info));
    info.active_slot    = s_meta.active_slot;
    info.last_good_slot = s_meta.last_good_slot;
    info.pending_slot   = s_meta.pending_slot;
    info.rollback_count = s_meta.rollback_count;
    for (int i = 0; i < 2; i++) {
        if (s_slot_verified[i]) {
            info.slots[i] = s_meta.slots[i];
        }
    }

    send_frame(RESP_INFO, seq, &info, sizeof(info));
}

static void handle_begin(uint16_t seq, const uint8_t *payload, uint16_t len)
{
    s_host_connected = true;
    s_stay_in_bootloader = true;
    esp_log_level_set("*", ESP_LOG_NONE);

    if (len != sizeof(boot_begin_payload_t)) {
        send_nak(seq, BOOT_ERR_BAD_PAYLOAD, 0);
        return;
    }

    s_target_slot = select_round_robin_target();
    const esp_partition_t *target_part = s_slot_parts[s_target_slot];
    if (target_part == NULL) {
        send_nak(seq, BOOT_ERR_BAD_STATE, 0);
        return;
    }

    abort_active_transfer();

    boot_begin_payload_t req;
    memcpy(&req, payload, sizeof(req));
    req.fw_version[sizeof(req.fw_version) - 1] = '\0';

    if (req.image_size <= 24U || req.image_size > target_part->size) {
        send_nak(seq, BOOT_ERR_TOO_LARGE, 0);
        return;
    }

    // Invalidate ONLY the target slot's metadata; the backup slot stays 100% untouched!
    memset(&s_meta.slots[s_target_slot], 0, sizeof(boot_slot_meta_t));
    s_slot_verified[s_target_slot] = false;
    if (s_meta.pending_slot == s_target_slot) {
        s_meta.pending_slot = BOOT_SLOT_NONE;
    }
    if (s_meta.last_good_slot == s_target_slot) {
        s_meta.last_good_slot = BOOT_SLOT_NONE;
    }
    if (s_meta.active_slot == s_target_slot) {
        s_meta.active_slot = (s_meta.last_good_slot <= 1U &&
                              s_meta.last_good_slot != s_target_slot &&
                              s_slot_verified[s_meta.last_good_slot])
                                 ? s_meta.last_good_slot
                                 : BOOT_SLOT_NONE;
    }
    s_boot_candidate = select_boot_candidate();
    (void)boot_meta_save(&s_meta);

    // Never leave otadata pointing at a slot we are about to erase
    if (s_boot_part != NULL && esp_ota_get_boot_partition() == target_part) {
        (void)esp_ota_set_boot_partition(s_boot_part);
    }

    esp_err_t err = esp_ota_begin(target_part, OTA_WITH_SEQUENTIAL_WRITES, &s_ota_handle);
    if (err != ESP_OK) {
        send_nak(seq, BOOT_ERR_FLASH_ERASE, 0);
        return;
    }

    s_active_begin       = req;
    s_transfer_active    = true;
    s_bytes_written      = 0;
    s_expected_seq       = 0;
    s_has_written_packet = false;
    s_last_written_seq   = 0;

    send_ack(seq, NULL, 0);
}

static void handle_data(uint16_t seq, const uint8_t *payload, uint16_t len)
{
    if (!s_transfer_active) {
        send_nak(seq, BOOT_ERR_BAD_STATE, s_expected_seq);
        return;
    }
    if (len == 0U || len > BOOT_PROTO_MAX_PAYLOAD_SIZE) {
        send_nak(seq, BOOT_ERR_BAD_PAYLOAD, s_expected_seq);
        return;
    }

    if (s_has_written_packet && seq == s_last_written_seq) {
        send_ack(seq, NULL, 0);
        return;
    }

    if (seq != s_expected_seq) {
        send_nak(seq, BOOT_ERR_BAD_SEQ, s_expected_seq);
        return;
    }

    if (s_bytes_written + len > s_active_begin.image_size) {
        send_nak(seq, BOOT_ERR_TOO_LARGE, s_expected_seq);
        return;
    }

    if (esp_ota_write(s_ota_handle, payload, len) != ESP_OK) {
        abort_active_transfer();
        send_nak(seq, BOOT_ERR_FLASH_WRITE, s_expected_seq);
        return;
    }

    s_bytes_written     += len;
    s_last_written_seq   = seq;
    s_has_written_packet = true;
    s_expected_seq       = (uint16_t)(s_expected_seq + 1U);

    if ((seq & 0x07U) == 0U) {
        set_led(!s_led_state);
    }

    send_ack(seq, NULL, 0);
}

static void handle_end(uint16_t seq)
{
    if (!s_transfer_active) {
        send_nak(seq, BOOT_ERR_BAD_STATE, s_expected_seq);
        return;
    }

    uint32_t flags = 0;

    if (s_bytes_written != s_active_begin.image_size) {
        abort_active_transfer();
        send_nak(seq, BOOT_ERR_SIZE_MISMATCH, s_expected_seq);
        return;
    }
    flags |= BOOT_VALID_FLAG_SIZE;

    esp_err_t end_err = esp_ota_end(s_ota_handle);
    s_ota_handle = 0;
    s_transfer_active = false;
    if (end_err != ESP_OK) {
        send_nak(seq, BOOT_ERR_IMAGE_INVALID, s_expected_seq);
        return;
    }
    flags |= BOOT_VALID_FLAG_ESP_IMAGE;

    uint32_t computed_crc = 0;
    boot_error_code_t v_err = verify_slot_flash(s_target_slot,
                                                s_active_begin.image_size,
                                                s_active_begin.image_crc32,
                                                s_active_begin.image_sha256,
                                                &computed_crc);
    if (v_err != BOOT_ERR_OK) {
        send_nak(seq, v_err, s_expected_seq);
        return;
    }
    flags |= (BOOT_VALID_FLAG_CRC32 | BOOT_VALID_FLAG_SHA256);

    // Save validated target slot metadata while preserving last_good_slot as backup!
    boot_slot_meta_t *slot_meta = &s_meta.slots[s_target_slot];
    memset(slot_meta, 0, sizeof(*slot_meta));
    slot_meta->valid     = 1U;
    slot_meta->confirmed = 0U;  // Enters probation until the new app confirms itself
    slot_meta->app_size  = s_active_begin.image_size;
    slot_meta->app_crc32 = s_active_begin.image_crc32;
    memcpy(slot_meta->app_sha256, s_active_begin.image_sha256, 32);
    memcpy(slot_meta->fw_version, s_active_begin.fw_version, sizeof(slot_meta->fw_version));
    slot_meta->fw_version[sizeof(slot_meta->fw_version) - 1] = '\0';

    s_meta.active_slot  = s_target_slot;
    s_meta.pending_slot = s_target_slot;
    s_slot_verified[s_target_slot] = true;
    s_boot_candidate = s_target_slot;

    if (!boot_meta_save(&s_meta)) {
        send_nak(seq, BOOT_ERR_META_WRITE, s_expected_seq);
        return;
    }
    flags |= BOOT_VALID_FLAG_METADATA;

    if (esp_ota_set_boot_partition(s_slot_parts[s_target_slot]) != ESP_OK) {
        send_nak(seq, BOOT_ERR_SET_BOOT, s_expected_seq);
        return;
    }
    flags |= BOOT_VALID_FLAG_BOOT_SET;

    uint8_t backup = (s_meta.last_good_slot <= 1U && s_meta.last_good_slot != s_target_slot &&
                      s_slot_verified[s_meta.last_good_slot])
                         ? s_meta.last_good_slot
                         : BOOT_SLOT_NONE;

    boot_verify_result_t result = {
        .bytes_verified   = s_active_begin.image_size,
        .computed_crc32   = computed_crc,
        .validation_flags = flags,
        .target_slot      = s_target_slot,
        .backup_slot      = backup,
        .reserved         = {0, 0},
    };
    send_ack(seq, &result, sizeof(result));
}

static void handle_boot(uint16_t seq)
{
    s_host_connected = true;
    if (s_transfer_active) {
        send_nak(seq, BOOT_ERR_BAD_STATE, s_expected_seq);
        return;
    }

    uint8_t slot = select_boot_candidate();
    if (slot > 1U || !validate_slot(slot)) {
        send_nak(seq, BOOT_ERR_NO_VALID_APP, 0);
        return;
    }

    if (!ensure_boot_partition(slot)) {
        send_nak(seq, BOOT_ERR_SET_BOOT, 0);
        return;
    }

    send_ack(seq, NULL, 0);
    set_led(false);
    vTaskDelay(pdMS_TO_TICKS(150));
    esp_restart();
}

static void handle_rollback(uint16_t seq)
{
    s_host_connected = true;
    if (s_transfer_active) {
        send_nak(seq, BOOT_ERR_BAD_STATE, s_expected_seq);
        return;
    }

    uint8_t cur = s_meta.active_slot;
    uint8_t backup = BOOT_SLOT_NONE;
    if (cur <= 1U) {
        backup = (uint8_t)(cur ^ 1U);
    } else if (s_meta.last_good_slot <= 1U) {
        backup = s_meta.last_good_slot;
    }

    if (backup > 1U || !s_meta.slots[backup].confirmed || !validate_slot(backup)) {
        send_nak(seq, BOOT_ERR_NO_BACKUP_SLOT, 0);
        return;
    }

    if (esp_ota_set_boot_partition(s_slot_parts[backup]) != ESP_OK) {
        send_nak(seq, BOOT_ERR_SET_BOOT, 0);
        return;
    }

    s_meta.active_slot    = backup;
    s_meta.last_good_slot = backup;
    s_meta.pending_slot   = BOOT_SLOT_NONE;
    s_slot_verified[backup] = true;
    s_boot_candidate      = backup;
    if (!boot_meta_save(&s_meta)) {
        send_nak(seq, BOOT_ERR_META_WRITE, 0);
        return;
    }

    uint8_t payload[2] = { backup, cur };
    send_ack(seq, payload, sizeof(payload));
    set_led(false);
    vTaskDelay(pdMS_TO_TICKS(150));
    esp_restart();
}

static void handle_abort(uint16_t seq)
{
    s_host_connected = true;
    s_stay_in_bootloader = true;
    abort_active_transfer();
    send_ack(seq, NULL, 0);
}

static void dispatch_frame(const boot_frame_header_t *hdr, const uint8_t *payload)
{
    switch (hdr->type) {
    case CMD_PING:
        handle_ping(hdr->seq);
        break;
    case CMD_BEGIN:
        handle_begin(hdr->seq, payload, hdr->len);
        break;
    case CMD_DATA:
        handle_data(hdr->seq, payload, hdr->len);
        break;
    case CMD_END:
        handle_end(hdr->seq);
        break;
    case CMD_BOOT:
        handle_boot(hdr->seq);
        break;
    case CMD_ABORT:
        handle_abort(hdr->seq);
        break;
    case CMD_GET_INFO:
        handle_get_info(hdr->seq);
        break;
    case CMD_ROLLBACK:
        handle_rollback(hdr->seq);
        break;
    default:
        send_nak(hdr->seq, BOOT_ERR_UNKNOWN_CMD, s_expected_seq);
        break;
    }
}

static void process_rx_bytes(const uint8_t *buf, int count)
{
    for (int i = 0; i < count; i++) {
        uint8_t b = buf[i];
        s_rx_last_byte_ms = millis_now();

        switch (s_rx_state) {
        case RX_WAIT_SYNC0:
            if (b == BOOT_PROTO_SYNC0) {
                s_rx_state = RX_WAIT_SYNC1;
            }
            break;

        case RX_WAIT_SYNC1:
            if (b == BOOT_PROTO_SYNC1) {
                s_rx_state = RX_READ_HEADER;
                s_rx_pos = 0;
            } else if (b != BOOT_PROTO_SYNC0) {
                s_rx_state = RX_WAIT_SYNC0;
            }
            break;

        case RX_READ_HEADER:
            s_rx_header_buf[s_rx_pos++] = b;
            if (s_rx_pos == sizeof(boot_frame_header_t)) {
                memcpy(&s_rx_header, s_rx_header_buf, sizeof(boot_frame_header_t));
                if (s_rx_header.len > BOOT_PROTO_MAX_PAYLOAD_SIZE) {
                    send_nak(s_rx_header.seq, BOOT_ERR_TOO_LARGE, s_expected_seq);
                    s_rx_state = RX_WAIT_SYNC0;
                    s_rx_pos = 0;
                } else if (s_rx_header.len == 0U) {
                    s_rx_state = RX_READ_CRC;
                    s_rx_pos = 0;
                } else {
                    s_rx_state = RX_READ_PAYLOAD;
                    s_rx_pos = 0;
                }
            }
            break;

        case RX_READ_PAYLOAD:
            s_rx_payload[s_rx_pos++] = b;
            if (s_rx_pos == s_rx_header.len) {
                s_rx_state = RX_READ_CRC;
                s_rx_pos = 0;
            }
            break;

        case RX_READ_CRC:
            s_rx_crc_buf[s_rx_pos++] = b;
            if (s_rx_pos == 4U) {
                uint32_t rx_crc = 0;
                memcpy(&rx_crc, s_rx_crc_buf, sizeof(rx_crc));

                uint32_t calc_crc = boot_crc32_update(0UL, s_rx_header_buf, sizeof(boot_frame_header_t));
                if (s_rx_header.len > 0U) {
                    calc_crc = boot_crc32_update(calc_crc, s_rx_payload, s_rx_header.len);
                }

                s_rx_state = RX_WAIT_SYNC0;
                s_rx_pos = 0;

                if (rx_crc != calc_crc) {
                    send_nak(s_rx_header.seq, BOOT_ERR_BAD_CRC, s_expected_seq);
                } else {
                    dispatch_frame(&s_rx_header, s_rx_payload);
                }
            }
            break;
        }
    }
}

static void init_hardware(void)
{
    gpio_config_t led_cfg = {
        .pin_bit_mask = (1ULL << BL_LED_PIN),
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config(&led_cfg);

    gpio_config_t vgnd_cfg = {
        .pin_bit_mask = (1ULL << BL_VGND_PIN),
        .mode = GPIO_MODE_OUTPUT_OD,
    };
    gpio_config(&vgnd_cfg);

    gpio_config_t btn_cfg = {
        .pin_bit_mask = (1ULL << BL_BOOT_BTN_PIN),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&btn_cfg);

    set_led(true);

    const uart_config_t uart_cfg = {
        .baud_rate  = BOOT_PROTO_UART_BAUD,
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    uart_driver_install(BL_UART_NUM, 4096, 1024, 0, NULL, 0);
    uart_param_config(BL_UART_NUM, &uart_cfg);
    uart_set_pin(BL_UART_NUM, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE,
                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
}

void app_main(void)
{
    psa_crypto_init();
    init_hardware();
    vTaskDelay(pdMS_TO_TICKS(150));

    s_boot_part     = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
    s_slot_parts[0] = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, NULL);
    s_slot_parts[1] = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_1, NULL);

    if (!boot_meta_load(&s_meta)) {
        boot_meta_init_empty(&s_meta);
    }

    s_slot_verified[0] = validate_slot(0);
    s_slot_verified[1] = validate_slot(1);

    char banner[256];
    snprintf(banner, sizeof(banner),
             "\r\n[BOOT] ESP32 Minimal A/B UART Bootloader (%s - Native ESP-IDF)\r\n",
             BOOT_PROTO_BOOTLOADER_VER);
    uart_puts_if_idle(banner);

    if (s_boot_part && s_slot_parts[0] && s_slot_parts[1]) {
        snprintf(banner, sizeof(banner),
                 "[BOOT] Bootloader : %-10s @ 0x%06lX (%lu KB)\r\n"
                 "[BOOT] App Slot 0 : %-10s @ 0x%06lX (%lu KB) [%s]\r\n"
                 "[BOOT] App Slot 1 : %-10s @ 0x%06lX (%lu KB) [%s]\r\n",
                 s_boot_part->label, (unsigned long)s_boot_part->address, (unsigned long)(s_boot_part->size / 1024U),
                 s_slot_parts[0]->label, (unsigned long)s_slot_parts[0]->address, (unsigned long)(s_slot_parts[0]->size / 1024U),
                 s_slot_verified[0] ? (s_meta.slots[0].confirmed ? "VALID+CONFIRMED" : "VALID/PENDING") : "EMPTY",
                 s_slot_parts[1]->label, (unsigned long)s_slot_parts[1]->address, (unsigned long)(s_slot_parts[1]->size / 1024U),
                 s_slot_verified[1] ? (s_meta.slots[1].confirmed ? "VALID+CONFIRMED" : "VALID/PENDING") : "EMPTY");
        uart_puts_if_idle(banner);
    } else {
        uart_puts_if_idle("[BOOT] ERROR: Custom A/B partition table missing uart_boot/app_0/app_1!\r\n");
    }

    bool boot_btn_held = (gpio_get_level(BL_BOOT_BTN_PIN) == 0);

    // Automatic crash rollback detection:
    // If we returned to uart_boot while a newly flashed slot was still pending confirmation,
    // check whether ESP-IDF Stage-2 aborted/invalidated it (or it crashed before confirming).
    if (s_meta.pending_slot <= 1U && s_slot_parts[s_meta.pending_slot] != NULL &&
        !s_meta.slots[s_meta.pending_slot].confirmed) {
        uint8_t failed_slot = s_meta.pending_slot;
        esp_ota_img_states_t ota_state = ESP_OTA_IMG_UNDEFINED;
        (void)esp_ota_get_state_partition(s_slot_parts[failed_slot], &ota_state);

        if (ota_state == ESP_OTA_IMG_ABORTED || ota_state == ESP_OTA_IMG_INVALID ||
            ota_state == ESP_OTA_IMG_PENDING_VERIFY) {
            uint8_t backup = s_meta.last_good_slot;
            s_meta.slots[failed_slot].valid = 0U;
            s_meta.slots[failed_slot].confirmed = 0U;
            s_slot_verified[failed_slot] = false;
            s_meta.pending_slot = BOOT_SLOT_NONE;
            if (s_meta.rollback_count < 255U) {
                s_meta.rollback_count++;
            }

            if (backup <= 1U && backup != failed_slot && s_slot_verified[backup]) {
                s_meta.active_slot = backup;
                (void)boot_meta_save(&s_meta);
                snprintf(banner, sizeof(banner),
                         "[BOOT] AUTO-ROLLBACK #%u: %s failed self-test (ota_state=%d)! "
                         "Reverting to backup %s ('%s')...\r\n",
                         (unsigned)s_meta.rollback_count,
                         s_slot_parts[failed_slot]->label,
                         (int)ota_state,
                         s_slot_parts[backup]->label,
                         s_meta.slots[backup].fw_version);
                uart_puts_if_idle(banner);

                if (!boot_btn_held) {
                    boot_slot_now(backup, "AUTO-ROLLBACK verified backup slot");
                }
            } else {
                s_meta.active_slot = BOOT_SLOT_NONE;
                (void)boot_meta_save(&s_meta);
                uart_puts_if_idle("[BOOT] Pending app failed self-test and no backup slot exists -> waiting in UART mode.\r\n");
            }
        }
    }

    s_boot_candidate = select_boot_candidate();

    if (boot_btn_held) {
        s_stay_in_bootloader = true;
        uart_puts_if_idle("[BOOT] BOOT button held -> staying in UART update mode.\r\n");
    } else if (s_boot_candidate <= 1U) {
        snprintf(banner, sizeof(banner),
                 "[BOOT] Active slot: %s ('%s', %lu B, CRC32=0x%08lX) | Next flash target: app_%u\r\n"
                 "[BOOT] Waiting %llu ms for Python UART host (or auto-booting %s)...\r\n",
                 s_slot_parts[s_boot_candidate]->label,
                 s_meta.slots[s_boot_candidate].fw_version,
                 (unsigned long)s_meta.slots[s_boot_candidate].app_size,
                 (unsigned long)s_meta.slots[s_boot_candidate].app_crc32,
                 (unsigned)select_round_robin_target(),
                 (unsigned long long)AUTO_BOOT_WAIT_MS,
                 s_slot_parts[s_boot_candidate]->label);
        uart_puts_if_idle(banner);
    } else {
        s_stay_in_bootloader = true;
        uart_puts_if_idle("[BOOT] No valid application in app_0/app_1 -> waiting for UART firmware packets...\r\n");
    }

    s_boot_start_ms = millis_now();
    s_last_led_toggle_ms = s_boot_start_ms;

    uint8_t rx_chunk[256];
    while (true) {
        int n = uart_read_bytes(BL_UART_NUM, rx_chunk, sizeof(rx_chunk), pdMS_TO_TICKS(10));
        if (n > 0) {
            process_rx_bytes(rx_chunk, n);
        }

        uint64_t now = millis_now();
        if (s_rx_state != RX_WAIT_SYNC0 && (now - s_rx_last_byte_ms >= FRAME_TIMEOUT_MS)) {
            s_rx_state = RX_WAIT_SYNC0;
            s_rx_pos = 0;
        }

        if (!s_stay_in_bootloader && gpio_get_level(BL_BOOT_BTN_PIN) == 0) {
            s_stay_in_bootloader = true;
            uart_puts_if_idle("[BOOT] BOOT button pressed -> latched in UART update mode.\r\n");
        }

        if (!s_stay_in_bootloader && s_boot_candidate <= 1U &&
            (now - s_boot_start_ms >= AUTO_BOOT_WAIT_MS)) {
            boot_slot_now(s_boot_candidate, "Application validated");
        }

        if (!s_transfer_active) {
            uint64_t interval = s_stay_in_bootloader ? 500ULL : 150ULL;
            if (now - s_last_led_toggle_ms >= interval) {
                s_last_led_toggle_ms = now;
                set_led(!s_led_state);
            }
        }
    }
}
