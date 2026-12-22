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

#include "boot_protocol.h"

#define BL_UART_NUM         UART_NUM_0
#define BL_LED_PIN          GPIO_NUM_2
#define BL_VGND_PIN         GPIO_NUM_18
#define BL_BOOT_BTN_PIN     GPIO_NUM_0

#define AUTO_BOOT_WAIT_MS   5000ULL
#define FRAME_TIMEOUT_MS    1500ULL
#define FLASH_VERIFY_BUF    4096U

static const esp_partition_t *s_boot_part = NULL;  // uart_boot (factory @ 0x10000)
static const esp_partition_t *s_app_part  = NULL;  // app       (ota_0   @ 0x90000)
static const esp_partition_t *s_meta_part = NULL;  // boot_meta (0x40    @ 0x290000)

static bool                 s_stay_in_bootloader = false;
static bool                 s_host_connected     = false;
static bool                 s_transfer_active    = false;
static bool                 s_app_validated      = false;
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

static bool read_boot_metadata(boot_metadata_t *meta)
{
    memset(meta, 0, sizeof(*meta));
    if (s_meta_part == NULL) {
        return false;
    }
    if (esp_partition_read(s_meta_part, 0, meta, sizeof(*meta)) != ESP_OK) {
        return false;
    }
    if (meta->magic != BOOT_META_MAGIC ||
        meta->struct_version != BOOT_META_VERSION ||
        meta->valid != 1U) {
        return false;
    }
    return meta->meta_crc32 == boot_meta_compute_crc(meta);
}

static bool invalidate_boot_metadata(void)
{
    if (s_meta_part == NULL) {
        return false;
    }
    return esp_partition_erase_range(s_meta_part, 0, 4096) == ESP_OK;
}

static bool save_boot_metadata(const boot_metadata_t *meta)
{
    if (s_meta_part == NULL) {
        return false;
    }
    if (esp_partition_erase_range(s_meta_part, 0, 4096) != ESP_OK) {
        return false;
    }
    return esp_partition_write(s_meta_part, 0, meta, sizeof(*meta)) == ESP_OK;
}

// Reads back every written byte from the app flash partition and verifies
// ESP32 image magic (0xE9), IEEE CRC-32, and PSA SHA-256.
static boot_error_code_t verify_app_flash(uint32_t expected_size,
                                          uint32_t expected_crc32,
                                          const uint8_t expected_sha256[32],
                                          uint32_t *out_computed_crc)
{
    if (s_app_part == NULL || expected_size <= 24U || expected_size > s_app_part->size) {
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

        if (esp_partition_read(s_app_part, offset, s_verify_buf, to_read) != ESP_OK) {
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

static bool validate_stored_app(boot_metadata_t *out_meta)
{
    boot_metadata_t meta;
    if (!read_boot_metadata(&meta)) {
        return false;
    }
    if (verify_app_flash(meta.app_size, meta.app_crc32, meta.app_sha256, NULL) != BOOT_ERR_OK) {
        return false;
    }
    if (out_meta != NULL) {
        *out_meta = meta;
    }
    return true;
}

static void boot_application_now(void)
{
    if (s_app_part == NULL) {
        return;
    }
    if (esp_ota_set_boot_partition(s_app_part) != ESP_OK) {
        uart_puts_if_idle("[BOOT] ERROR: Failed to set active boot partition.\r\n");
        s_stay_in_bootloader = true;
        return;
    }
    uart_puts_if_idle("[BOOT] Application validated. Jumping to app partition (0x90000)...\r\n");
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
    pong.proto_version  = BOOT_PROTO_VERSION;
    pong.app_valid      = s_app_validated ? 1U : 0U;
    pong.max_chunk_size = BOOT_PROTO_MAX_PAYLOAD_SIZE;
    pong.boot_addr      = s_boot_part ? s_boot_part->address : 0U;
    pong.boot_size      = s_boot_part ? s_boot_part->size : 0U;
    pong.app_addr       = s_app_part ? s_app_part->address : 0U;
    pong.app_size       = s_app_part ? s_app_part->size : 0U;
    pong.uart_baud      = BOOT_PROTO_UART_BAUD;
    strncpy(pong.boot_version, BOOT_PROTO_BOOTLOADER_VER, sizeof(pong.boot_version) - 1);

    send_frame(RESP_PONG, seq, &pong, sizeof(pong));
}

static void handle_get_info(uint16_t seq)
{
    s_host_connected = true;
    s_stay_in_bootloader = true;
    esp_log_level_set("*", ESP_LOG_NONE);

    boot_info_payload_t info;
    memset(&info, 0, sizeof(info));

    boot_metadata_t meta;
    if (validate_stored_app(&meta)) {
        s_app_validated = true;
        info.app_valid = 1U;
        info.app_size  = meta.app_size;
        info.app_crc32 = meta.app_crc32;
        memcpy(info.app_sha256, meta.app_sha256, 32);
        memcpy(info.fw_version, meta.fw_version, sizeof(info.fw_version));
    } else {
        s_app_validated = false;
        info.app_valid = 0U;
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
    if (s_app_part == NULL) {
        send_nak(seq, BOOT_ERR_BAD_STATE, 0);
        return;
    }

    abort_active_transfer();

    boot_begin_payload_t req;
    memcpy(&req, payload, sizeof(req));
    req.fw_version[sizeof(req.fw_version) - 1] = '\0';

    if (req.image_size <= 24U || req.image_size > s_app_part->size) {
        send_nak(seq, BOOT_ERR_TOO_LARGE, 0);
        return;
    }

    // Invalidate old BootMetadata first so power loss mid-flash cannot boot a partial app
    invalidate_boot_metadata();
    s_app_validated = false;

    esp_err_t err = esp_ota_begin(s_app_part, OTA_WITH_SEQUENTIAL_WRITES, &s_ota_handle);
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

    // Idempotent duplicate handling if host missed previous ACK and retransmitted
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
    boot_error_code_t v_err = verify_app_flash(s_active_begin.image_size,
                                               s_active_begin.image_crc32,
                                               s_active_begin.image_sha256,
                                               &computed_crc);
    if (v_err != BOOT_ERR_OK) {
        send_nak(seq, v_err, s_expected_seq);
        return;
    }
    flags |= (BOOT_VALID_FLAG_CRC32 | BOOT_VALID_FLAG_SHA256);

    boot_metadata_t meta;
    memset(&meta, 0, sizeof(meta));
    meta.magic          = BOOT_META_MAGIC;
    meta.struct_version = BOOT_META_VERSION;
    meta.app_size       = s_active_begin.image_size;
    meta.app_crc32      = s_active_begin.image_crc32;
    memcpy(meta.app_sha256, s_active_begin.image_sha256, 32);
    memcpy(meta.fw_version, s_active_begin.fw_version, sizeof(meta.fw_version));
    meta.fw_version[sizeof(meta.fw_version) - 1] = '\0';
    meta.valid          = 1U;
    meta.meta_crc32     = boot_meta_compute_crc(&meta);

    if (!save_boot_metadata(&meta)) {
        send_nak(seq, BOOT_ERR_META_WRITE, s_expected_seq);
        return;
    }
    flags |= BOOT_VALID_FLAG_METADATA;

    if (esp_ota_set_boot_partition(s_app_part) != ESP_OK) {
        send_nak(seq, BOOT_ERR_SET_BOOT, s_expected_seq);
        return;
    }
    flags |= BOOT_VALID_FLAG_BOOT_SET;
    s_app_validated = true;

    boot_verify_result_t result = {
        .bytes_verified   = s_active_begin.image_size,
        .computed_crc32   = computed_crc,
        .validation_flags = flags,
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
    if (!s_app_validated && !validate_stored_app(NULL)) {
        send_nak(seq, BOOT_ERR_NO_VALID_APP, 0);
        return;
    }
    if (esp_ota_set_boot_partition(s_app_part) != ESP_OK) {
        send_nak(seq, BOOT_ERR_SET_BOOT, 0);
        return;
    }

    send_ack(seq, NULL, 0);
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
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&led_cfg);

    gpio_config_t vgnd_cfg = {
        .pin_bit_mask = (1ULL << BL_VGND_PIN),
        .mode = GPIO_MODE_OUTPUT_OD,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&vgnd_cfg);

    gpio_config_t btn_cfg = {
        .pin_bit_mask = (1ULL << BL_BOOT_BTN_PIN),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&btn_cfg);

    set_led(true);

    const uart_config_t uart_cfg = {
        .baud_rate = BOOT_PROTO_UART_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity    = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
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

    s_boot_part = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
    s_app_part  = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, NULL);
    s_meta_part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                           (esp_partition_subtype_t)BOOT_META_SUBTYPE,
                                           "boot_meta");

    char banner[256];
    snprintf(banner, sizeof(banner),
             "\r\n[BOOT] ESP32 Minimal UART Bootloader (%s - Native ESP-IDF)\r\n",
             BOOT_PROTO_BOOTLOADER_VER);
    uart_puts_if_idle(banner);

    if (s_boot_part && s_app_part) {
        snprintf(banner, sizeof(banner),
                 "[BOOT] Bootloader region : %-10s @ 0x%06lX (%lu KB)\r\n"
                 "[BOOT] Application region: %-10s @ 0x%06lX (%lu KB)\r\n",
                 s_boot_part->label, (unsigned long)s_boot_part->address, (unsigned long)(s_boot_part->size / 1024U),
                 s_app_part->label,  (unsigned long)s_app_part->address,  (unsigned long)(s_app_part->size / 1024U));
        uart_puts_if_idle(banner);
    } else {
        uart_puts_if_idle("[BOOT] ERROR: Custom partition table missing uart_boot/app regions!\r\n");
    }

    boot_metadata_t meta;
    s_app_validated = validate_stored_app(&meta);
    bool boot_btn_held = (gpio_get_level(BL_BOOT_BTN_PIN) == 0);

    if (boot_btn_held) {
        s_stay_in_bootloader = true;
        uart_puts_if_idle("[BOOT] BOOT button held -> staying in UART update mode.\r\n");
    } else if (s_app_validated) {
        snprintf(banner, sizeof(banner),
                 "[BOOT] Valid app detected: '%s' (%lu bytes, CRC32=0x%08lX)\r\n"
                 "[BOOT] Waiting %llu ms for Python UART host (or auto-booting app)...\r\n",
                 meta.fw_version, (unsigned long)meta.app_size, (unsigned long)meta.app_crc32,
                 (unsigned long long)AUTO_BOOT_WAIT_MS);
        uart_puts_if_idle(banner);
    } else {
        s_stay_in_bootloader = true;
        uart_puts_if_idle("[BOOT] No valid application found -> waiting for UART firmware packets...\r\n");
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

        if (!s_stay_in_bootloader && s_app_validated && (now - s_boot_start_ms >= AUTO_BOOT_WAIT_MS)) {
            boot_application_now();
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
