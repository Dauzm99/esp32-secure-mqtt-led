#include "ota_manager.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "esp_app_desc.h"
#include "esp_err.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_image_format.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "psa/crypto.h"
#include "sdkconfig.h"

#include "boot_meta.h"
#include "boot_protocol.h"

#if CONFIG_APP_PRODUCTION_MODE
#define OTA_DEV_PRINTF(...) do {} while (0)
#else
#define OTA_DEV_PRINTF(...) do { printf(__VA_ARGS__); fflush(stdout); } while (0)
#endif

#define OTA_MAX_URL_LEN      256
#define OTA_MAX_VERSION_LEN  32
#define OTA_VERIFY_BUF_SIZE  4096
#define OTA_TASK_STACK_SIZE  10240
#define OTA_TASK_PRIORITY    5

typedef struct {
    char    url[OTA_MAX_URL_LEN];
    char    version[OTA_MAX_VERSION_LEN];
    bool    has_sha256;
    uint8_t expected_sha256[32];
} ota_request_t;

static ota_status_publish_fn_t s_publish_fn      = NULL;
static const char             *s_ca_cert_pem     = NULL;
static const char             *s_client_cert_pem = NULL;
static const char             *s_client_key_pem  = NULL;
static SemaphoreHandle_t       s_state_mutex     = NULL;
static volatile bool           s_ota_in_progress = false;
static ota_request_t           s_active_req      = {0};

// Static scratch buffers for the single-instance ota_worker_task (keeps stack frame tiny)
static ota_request_t           s_worker_req      = {0};
static esp_app_desc_t          s_worker_app_desc = {0};
static char                    s_worker_msg[448] = {0};
static char                    s_worker_esc_url[OTA_MAX_URL_LEN + 16] = {0};
static char                    s_worker_esc_ver[OTA_MAX_VERSION_LEN + 8] = {0};

static const char *slot_name(uint8_t slot)
{
    if (slot == 0U) {
        return "app_0";
    }
    if (slot == 1U) {
        return "app_1";
    }
    return "none";
}

static const char *ota_state_name(esp_ota_img_states_t state)
{
    switch (state) {
    case ESP_OTA_IMG_NEW:            return "NEW";
    case ESP_OTA_IMG_PENDING_VERIFY: return "PENDING_VERIFY";
    case ESP_OTA_IMG_VALID:          return "VALID";
    case ESP_OTA_IMG_INVALID:        return "INVALID";
    case ESP_OTA_IMG_ABORTED:        return "ABORTED";
    case ESP_OTA_IMG_UNDEFINED:      return "UNDEFINED";
    default:                         return "UNKNOWN";
    }
}

static void publish_json(const char *json)
{
    if (json == NULL) {
        return;
    }
    OTA_DEV_PRINTF("[OTA] %s\r\n", json);
    if (s_publish_fn != NULL) {
        s_publish_fn(json);
    }
}

static void json_escape(const char *src, char *dst, size_t dst_size)
{
    if (dst == NULL || dst_size == 0) {
        return;
    }
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }
    size_t out = 0;
    for (size_t i = 0; src[i] != '\0' && out + 1 < dst_size; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '"' || c == '\\') {
            if (out + 2 >= dst_size) {
                break;
            }
            dst[out++] = '\\';
            dst[out++] = (char)c;
        } else if (c >= 0x20 && c <= 0x7E) {
            dst[out++] = (char)c;
        }
    }
    dst[out] = '\0';
}

static void bytes_to_hex(const uint8_t *src, size_t len, char *dst)
{
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < len; i++) {
        dst[i * 2]     = hex[(src[i] >> 4) & 0x0F];
        dst[i * 2 + 1] = hex[src[i] & 0x0F];
    }
    dst[len * 2] = '\0';
}

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static bool parse_hex_sha256(const char *hex_str, uint8_t out_sha256[32])
{
    if (hex_str == NULL || strlen(hex_str) != 64U) {
        return false;
    }
    for (size_t i = 0; i < 32U; i++) {
        int hi = hex_nibble(hex_str[i * 2]);
        int lo = hex_nibble(hex_str[i * 2 + 1]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        out_sha256[i] = (uint8_t)((hi << 4) | lo);
    }
    return true;
}

// Lightweight, bounds-checked extractor for flat JSON string properties: {"key":"value", ...}
static bool json_extract_string(const char *json, const char *key, char *out, size_t out_size)
{
    if (json == NULL || key == NULL || out == NULL || out_size == 0) {
        return false;
    }
    size_t key_len = strlen(key);
    const char *p = json;

    while (*p != '\0') {
        if (*p != '"') {
            p++;
            continue;
        }
        p++; // skip opening quote

        // Read quoted token (could be a key or a value)
        const char *tok_start = p;
        while (*p != '\0' && *p != '"') {
            if (*p == '\\' && p[1] != '\0') {
                p += 2;
            } else {
                p++;
            }
        }
        if (*p != '"') {
            return false;
        }
        size_t tok_len = (size_t)(p - tok_start);
        p++; // skip closing quote

        // Check if followed by ':' (meaning this token is a JSON object key)
        const char *after = p;
        while (*after != '\0' && isspace((unsigned char)*after)) {
            after++;
        }
        if (*after != ':') {
            continue;
        }
        after++;
        while (*after != '\0' && isspace((unsigned char)*after)) {
            after++;
        }

        if (tok_len == key_len && strncmp(tok_start, key, key_len) == 0) {
            if (*after != '"') {
                return false;
            }
            after++; // skip value opening quote
            size_t out_idx = 0;
            while (*after != '\0' && *after != '"') {
                char c = *after++;
                if (c == '\\' && *after != '\0') {
                    char esc = *after++;
                    switch (esc) {
                    case '"':  c = '"';  break;
                    case '\\': c = '\\'; break;
                    case '/':  c = '/';  break;
                    case 'n':  c = '\n'; break;
                    case 'r':  c = '\r'; break;
                    case 't':  c = '\t'; break;
                    default:   c = esc;  break;
                    }
                }
                if (out_idx + 1 >= out_size) {
                    return false;
                }
                out[out_idx++] = c;
            }
            if (*after != '"') {
                return false;
            }
            out[out_idx] = '\0';
            return true;
        }
    }
    return false;
}

static void publish_ota_error(const char *stage, const char *reason, esp_err_t err)
{
    char esc_stage[32];
    char esc_reason[96];
    json_escape(stage, esc_stage, sizeof(esc_stage));
    json_escape(reason, esc_reason, sizeof(esc_reason));

    char buf[256];
    if (err != ESP_OK) {
        snprintf(buf, sizeof(buf),
                 "{\"event\":\"ota_error\",\"stage\":\"%s\",\"reason\":\"%s\",\"esp_err\":\"0x%x\"}",
                 esc_stage, esc_reason, (unsigned)err);
    } else {
        snprintf(buf, sizeof(buf),
                 "{\"event\":\"ota_error\",\"stage\":\"%s\",\"reason\":\"%s\"}",
                 esc_stage, esc_reason);
    }
    publish_json(buf);
}

// Reads back written firmware bytes directly from flash, validates ESP32 image header,
// and computes IEEE CRC-32 + TF-PSA-Crypto SHA-256.
static bool verify_partition_flash(const esp_partition_t *part,
                                   uint32_t image_size,
                                   uint32_t *out_crc32,
                                   uint8_t out_sha256[32])
{
    if (part == NULL || image_size <= 24U || image_size > part->size ||
        out_crc32 == NULL || out_sha256 == NULL) {
        return false;
    }

    uint8_t *buf = (uint8_t *)malloc(OTA_VERIFY_BUF_SIZE);
    if (buf == NULL) {
        return false;
    }

    psa_hash_operation_t sha_op = PSA_HASH_OPERATION_INIT;
    if (psa_hash_setup(&sha_op, PSA_ALG_SHA_256) != PSA_SUCCESS) {
        free(buf);
        return false;
    }

    uint32_t running_crc = 0;
    uint32_t offset = 0;
    bool header_ok = false;

    while (offset < image_size) {
        size_t chunk = image_size - offset;
        if (chunk > OTA_VERIFY_BUF_SIZE) {
            chunk = OTA_VERIFY_BUF_SIZE;
        }

        if (esp_partition_read(part, offset, buf, chunk) != ESP_OK) {
            psa_hash_abort(&sha_op);
            free(buf);
            return false;
        }

        if (!header_ok) {
            uint8_t magic = buf[0];
            uint8_t seg_count = buf[1];
            if (magic != 0xE9U || seg_count == 0U || seg_count > 16U) {
                psa_hash_abort(&sha_op);
                free(buf);
                return false;
            }
            header_ok = true;
        }

        running_crc = boot_crc32_update(running_crc, buf, chunk);
        if (psa_hash_update(&sha_op, buf, chunk) != PSA_SUCCESS) {
            psa_hash_abort(&sha_op);
            free(buf);
            return false;
        }

        offset += (uint32_t)chunk;
        if ((offset & 0x7FFFU) == 0U) {
            vTaskDelay(1);
        }
    }

    size_t hash_len = 0;
    psa_status_t st = psa_hash_finish(&sha_op, out_sha256, 32, &hash_len);
    free(buf);
    if (st != PSA_SUCCESS || hash_len != 32U) {
        return false;
    }

    *out_crc32 = running_crc;
    return true;
}

// If the running slot was flashed directly (e.g., via idf.py flash without uart_flasher.py),
// populate its exact size, CRC-32, and SHA-256 into boot_meta before recording a new OTA slot
// so both ESP-IDF Stage-2 and uart_boot can validate it as a backup slot.
static void ensure_running_slot_meta_populated(void)
{
    uint8_t cur_slot = boot_meta_running_slot();
    const esp_partition_t *running = esp_ota_get_running_partition();
    if (cur_slot > 1U || running == NULL) {
        return;
    }

    boot_ab_metadata_t meta;
    bool loaded = boot_meta_load(&meta);
    if (loaded && meta.slots[cur_slot].valid && meta.slots[cur_slot].app_size > 24U) {
        return; // Already populated with full hashes
    }

    esp_partition_pos_t pos = {
        .offset = running->address,
        .size   = running->size,
    };
    esp_image_metadata_t img_meta;
    if (esp_image_get_metadata(&pos, &img_meta) != ESP_OK || img_meta.image_len <= 24U) {
        return;
    }

    uint32_t crc32 = 0;
    uint8_t sha256[32] = {0};
    if (!verify_partition_flash(running, img_meta.image_len, &crc32, sha256)) {
        return;
    }

    if (!loaded) {
        boot_meta_init_empty(&meta);
    }

    boot_slot_meta_t *cur = &meta.slots[cur_slot];
    memset(cur, 0, sizeof(*cur));
    cur->valid     = 1U;
    cur->confirmed = 1U;
    cur->app_size  = img_meta.image_len;
    cur->app_crc32 = crc32;
    memcpy(cur->app_sha256, sha256, 32);

    const esp_app_desc_t *desc = esp_app_get_description();
    if (desc != NULL && desc->version[0] != '\0') {
        strncpy(cur->fw_version, desc->version, sizeof(cur->fw_version) - 1);
    } else {
        strncpy(cur->fw_version, "v5.0-local", sizeof(cur->fw_version) - 1);
    }
    meta.active_slot    = cur_slot;
    meta.last_good_slot = cur_slot;
    meta.pending_slot   = BOOT_SLOT_NONE;
    (void)boot_meta_save(&meta);
}

static void delayed_reboot_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(500));
    esp_restart();
    vTaskDelete(NULL);
}

static void ota_worker_task(void *arg)
{
    (void)arg;
    s_worker_req = s_active_req;

    const esp_partition_t *running_part = esp_ota_get_running_partition();
    const esp_partition_t *target_part  = esp_ota_get_next_update_partition(NULL);

    if (running_part == NULL || target_part == NULL ||
        (target_part->subtype != ESP_PARTITION_SUBTYPE_APP_OTA_0 &&
         target_part->subtype != ESP_PARTITION_SUBTYPE_APP_OTA_1)) {
        publish_ota_error("init", "no_inactive_ota_slot", ESP_ERR_NOT_FOUND);
        goto cleanup;
    }

    uint8_t target_slot = (target_part->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_0) ? 0U : 1U;

    json_escape(s_worker_req.url, s_worker_esc_url, sizeof(s_worker_esc_url));
    json_escape(s_worker_req.version[0] ? s_worker_req.version : "auto",
                s_worker_esc_ver, sizeof(s_worker_esc_ver));

    snprintf(s_worker_msg, sizeof(s_worker_msg),
             "{\"event\":\"ota_start\",\"target_slot\":\"%s\",\"url\":\"%s\",\"version\":\"%s\",\"free_heap\":%lu}",
             slot_name(target_slot), s_worker_esc_url, s_worker_esc_ver,
             (unsigned long)esp_get_free_heap_size());
    publish_json(s_worker_msg);

    esp_http_client_config_t http_cfg = {
        .url               = s_worker_req.url,
        .cert_pem          = s_ca_cert_pem,
        .client_cert_pem   = s_client_cert_pem,
        .client_key_pem    = s_client_key_pem,
        .transport_type    = HTTP_TRANSPORT_OVER_SSL,
        .timeout_ms        = CONFIG_APP_OTA_HTTP_TIMEOUT_MS,
        .keep_alive_enable = false,
        .buffer_size       = 2048,
        .buffer_size_tx    = 1024,
    };

    // NOTE: In ESP-IDF v6.1.1 esp_https_ota_begin(), partition.final MUST be NULL when
    // writing directly to partition.staging; setting both to the same non-NULL pointer
    // leaves handle->partition.final == NULL and crashes in esp_https_ota_get_img_desc().
    esp_https_ota_config_t ota_cfg = {
        .http_config = &http_cfg,
        .partition = {
            .staging = target_part,
            .final   = NULL,
        },
    };

    esp_https_ota_handle_t ota_handle = NULL;
    esp_err_t err = esp_https_ota_begin(&ota_cfg, &ota_handle);
    if (err != ESP_OK) {
        publish_ota_error("connect", "https_ota_begin_failed", err);
        goto cleanup;
    }

    int http_status = esp_https_ota_get_status_code(ota_handle);
    if (http_status != 200 && http_status != -1) {
        char reason[48];
        snprintf(reason, sizeof(reason), "http_status_%d", http_status);
        esp_https_ota_abort(ota_handle);
        publish_ota_error("http", reason, ESP_FAIL);
        goto cleanup;
    }

    memset(&s_worker_app_desc, 0, sizeof(s_worker_app_desc));
    err = esp_https_ota_get_img_desc(ota_handle, &s_worker_app_desc);
    if (err != ESP_OK) {
        esp_https_ota_abort(ota_handle);
        publish_ota_error("header", "invalid_esp_app_desc", err);
        goto cleanup;
    }

    if (s_worker_req.version[0] == '\0') {
        if (s_worker_app_desc.version[0] != '\0') {
            strncpy(s_worker_req.version, s_worker_app_desc.version, sizeof(s_worker_req.version) - 1);
            s_worker_req.version[sizeof(s_worker_req.version) - 1] = '\0';
        } else {
            strncpy(s_worker_req.version, "ota-v5", sizeof(s_worker_req.version) - 1);
        }
    }

    int total_bytes = esp_https_ota_get_image_size(ota_handle);
    if (total_bytes > 0 && (uint32_t)total_bytes > target_part->size) {
        esp_https_ota_abort(ota_handle);
        publish_ota_error("header", "image_exceeds_slot_size", ESP_ERR_INVALID_SIZE);
        goto cleanup;
    }

    int last_bucket = -1;
    int last_chunk_report = 0;

    while (true) {
        err = esp_https_ota_perform(ota_handle);
        if (err != ESP_ERR_HTTPS_OTA_IN_PROGRESS) {
            break;
        }

        int read_bytes = esp_https_ota_get_image_len_read(ota_handle);
        if (total_bytes > 0 && read_bytes >= 0) {
            int pct = (int)(((int64_t)read_bytes * 100) / total_bytes);
            int bucket = pct / 25; // Report at 0%, 25%, 50%, 75%
            if (bucket > last_bucket && bucket < 4) {
                last_bucket = bucket;
                snprintf(s_worker_msg, sizeof(s_worker_msg),
                         "{\"event\":\"ota_progress\",\"target_slot\":\"%s\",\"bytes\":%d,\"total\":%d,\"percent\":%d}",
                         slot_name(target_slot), read_bytes, total_bytes, pct);
                publish_json(s_worker_msg);
            }
        } else if (read_bytes - last_chunk_report >= 131072) {
            last_chunk_report = read_bytes;
            snprintf(s_worker_msg, sizeof(s_worker_msg),
                     "{\"event\":\"ota_progress\",\"target_slot\":\"%s\",\"bytes\":%d,\"total\":-1}",
                     slot_name(target_slot), read_bytes);
            publish_json(s_worker_msg);
        }

        vTaskDelay(1);
    }

    if (err != ESP_OK) {
        esp_https_ota_abort(ota_handle);
        publish_ota_error("download", "https_ota_perform_failed", err);
        goto cleanup;
    }

    if (!esp_https_ota_is_complete_data_received(ota_handle)) {
        esp_https_ota_abort(ota_handle);
        publish_ota_error("download", "incomplete_image_received", ESP_ERR_INVALID_SIZE);
        goto cleanup;
    }

    int written_len = esp_https_ota_get_image_len_read(ota_handle);
    if (written_len <= 24 || (uint32_t)written_len > target_part->size) {
        esp_https_ota_abort(ota_handle);
        publish_ota_error("verify", "invalid_written_size", ESP_ERR_INVALID_SIZE);
        goto cleanup;
    }

    snprintf(s_worker_msg, sizeof(s_worker_msg),
             "{\"event\":\"ota_verifying\",\"target_slot\":\"%s\",\"bytes\":%d}",
             slot_name(target_slot), written_len);
    publish_json(s_worker_msg);

    // Full flash read-back verification BEFORE esp_https_ota_finish() so otadata stays
    // completely untouched if header, CRC-32, or SHA-256 verification fails.
    uint32_t computed_crc32 = 0;
    uint8_t computed_sha256[32] = {0};
    if (!verify_partition_flash(target_part, (uint32_t)written_len, &computed_crc32, computed_sha256)) {
        esp_https_ota_abort(ota_handle);
        publish_ota_error("verify", "flash_readback_failed", ESP_ERR_OTA_VALIDATE_FAILED);
        goto cleanup;
    }

    char computed_sha_hex[65];
    bytes_to_hex(computed_sha256, 32, computed_sha_hex);

    if (s_worker_req.has_sha256 && memcmp(computed_sha256, s_worker_req.expected_sha256, 32) != 0) {
        esp_https_ota_abort(ota_handle);
        snprintf(s_worker_msg, sizeof(s_worker_msg),
                 "{\"event\":\"ota_error\",\"stage\":\"verify\",\"reason\":\"sha256_mismatch\",\"computed_sha256\":\"%s\"}",
                 computed_sha_hex);
        publish_json(s_worker_msg);
        goto cleanup;
    }

    // Ensure running confirmed backup slot has full boot_meta hashes before switching slots
    ensure_running_slot_meta_populated();

    // Validate ESP32 image integrity (esp_ota_end) and switch otadata to target_part (NEW -> PENDING_VERIFY)
    err = esp_https_ota_finish(ota_handle);
    ota_handle = NULL;
    if (err != ESP_OK) {
        publish_ota_error("finish", "esp_https_ota_finish_failed", err);
        goto cleanup;
    }

    if (!boot_meta_record_ota_update(target_slot, (uint32_t)written_len,
                                     computed_crc32, computed_sha256, s_worker_req.version)) {
        // Keep otadata consistent with boot_meta if metadata write failed
        (void)esp_ota_set_boot_partition(running_part);
        publish_ota_error("metadata", "boot_meta_save_failed", ESP_FAIL);
        goto cleanup;
    }

    json_escape(s_worker_req.version, s_worker_esc_ver, sizeof(s_worker_esc_ver));
    snprintf(s_worker_msg, sizeof(s_worker_msg),
             "{\"event\":\"ota_rebooting\",\"target_slot\":\"%s\",\"version\":\"%s\","
             "\"bytes\":%d,\"crc32\":\"0x%08lX\",\"sha256\":\"%s\"}",
             slot_name(target_slot), s_worker_esc_ver, written_len,
             (unsigned long)computed_crc32, computed_sha_hex);
    publish_json(s_worker_msg);

    vTaskDelay(pdMS_TO_TICKS(600));
    esp_restart();

cleanup:
    if (s_state_mutex != NULL && xSemaphoreTake(s_state_mutex, pdMS_TO_TICKS(200)) == pdTRUE) {
        s_ota_in_progress = false;
        xSemaphoreGive(s_state_mutex);
    } else {
        s_ota_in_progress = false;
    }
    vTaskDelete(NULL);
}

void ota_manager_init(ota_status_publish_fn_t publish_fn,
                      const char *ca_cert_pem,
                      const char *client_cert_pem,
                      const char *client_key_pem)
{
    s_publish_fn      = publish_fn;
    s_ca_cert_pem     = ca_cert_pem;
    s_client_cert_pem = client_cert_pem;
    s_client_key_pem  = client_key_pem;
    if (s_state_mutex == NULL) {
        s_state_mutex = xSemaphoreCreateMutex();
    }
}

bool ota_manager_is_in_progress(void)
{
    return s_ota_in_progress;
}

void ota_manager_publish_info(void)
{
    boot_ab_metadata_t meta;
    (void)boot_meta_load(&meta);

    uint8_t running_slot = boot_meta_running_slot();
    const esp_partition_t *running_part = esp_ota_get_running_partition();
    esp_ota_img_states_t ota_state = ESP_OTA_IMG_UNDEFINED;
    if (running_part != NULL) {
        (void)esp_ota_get_state_partition(running_part, &ota_state);
    }

    const esp_app_desc_t *desc = esp_app_get_description();
    char esc_fw[48];
    char esc_s0[48];
    char esc_s1[48];
    json_escape(desc ? desc->version : "unknown", esc_fw, sizeof(esc_fw));
    json_escape(meta.slots[0].fw_version, esc_s0, sizeof(esc_s0));
    json_escape(meta.slots[1].fw_version, esc_s1, sizeof(esc_s1));

    char buf[640];
    snprintf(buf, sizeof(buf),
             "{\"event\":\"info\",\"fw_version\":\"%s\",\"running_slot\":\"%s\",\"ota_state\":\"%s\","
             "\"active_slot\":\"%s\",\"last_good_slot\":\"%s\",\"pending_slot\":\"%s\","
             "\"rollback_count\":%u,\"ota_in_progress\":%s,\"free_heap\":%lu,"
             "\"slot0\":{\"valid\":%s,\"confirmed\":%s,\"version\":\"%s\",\"size\":%lu,\"crc32\":\"0x%08lX\"},"
             "\"slot1\":{\"valid\":%s,\"confirmed\":%s,\"version\":\"%s\",\"size\":%lu,\"crc32\":\"0x%08lX\"}}",
             esc_fw,
             slot_name(running_slot),
             ota_state_name(ota_state),
             slot_name(meta.active_slot),
             slot_name(meta.last_good_slot),
             slot_name(meta.pending_slot),
             (unsigned)meta.rollback_count,
             s_ota_in_progress ? "true" : "false",
             (unsigned long)esp_get_free_heap_size(),
             meta.slots[0].valid ? "true" : "false",
             meta.slots[0].confirmed ? "true" : "false",
             esc_s0,
             (unsigned long)meta.slots[0].app_size,
             (unsigned long)meta.slots[0].app_crc32,
             meta.slots[1].valid ? "true" : "false",
             meta.slots[1].confirmed ? "true" : "false",
             esc_s1,
             (unsigned long)meta.slots[1].app_size,
             (unsigned long)meta.slots[1].app_crc32);
    publish_json(buf);
}

void ota_manager_publish_rollback_event(const boot_rollback_info_t *info)
{
    if (info == NULL || !info->rollback_detected) {
        return;
    }
    char esc_ver[48];
    json_escape(info->failed_version, esc_ver, sizeof(esc_ver));

    char buf[256];
    snprintf(buf, sizeof(buf),
             "{\"event\":\"auto_rollback\",\"running_slot\":\"%s\",\"failed_slot\":\"%s\","
             "\"failed_version\":\"%s\",\"rollback_count\":%u}",
             slot_name(info->running_slot),
             slot_name(info->failed_slot),
             esc_ver,
             (unsigned)info->rollback_count);
    publish_json(buf);
}

void ota_manager_publish_confirmed_event(void)
{
    uint8_t slot = boot_meta_running_slot();
    boot_ab_metadata_t meta;
    const char *ver = "unknown";
    if (slot <= 1U && boot_meta_load(&meta) && meta.slots[slot].fw_version[0] != '\0') {
        ver = meta.slots[slot].fw_version;
    } else {
        const esp_app_desc_t *desc = esp_app_get_description();
        if (desc != NULL && desc->version[0] != '\0') {
            ver = desc->version;
        }
    }

    char esc_ver[48];
    json_escape(ver, esc_ver, sizeof(esc_ver));
    char buf[192];
    snprintf(buf, sizeof(buf),
             "{\"event\":\"slot_confirmed\",\"running_slot\":\"%s\",\"version\":\"%s\"}",
             slot_name(slot), esc_ver);
    publish_json(buf);
}

static void handle_remote_rollback(void)
{
    if (s_ota_in_progress) {
        publish_ota_error("rollback", "ota_in_progress", ESP_ERR_INVALID_STATE);
        return;
    }

    uint8_t cur = boot_meta_running_slot();
    uint8_t backup = (cur <= 1U) ? (uint8_t)(cur ^ 1U) : BOOT_SLOT_NONE;
    boot_ab_metadata_t meta;
    char to_ver[48] = {0};
    if (backup <= 1U && boot_meta_load(&meta)) {
        json_escape(meta.slots[backup].fw_version, to_ver, sizeof(to_ver));
    }

    if (!boot_meta_request_manual_rollback()) {
        publish_json("{\"event\":\"rollback_error\",\"reason\":\"no_confirmed_backup_slot\"}");
        return;
    }

    char buf[224];
    snprintf(buf, sizeof(buf),
             "{\"event\":\"rollback_rebooting\",\"from_slot\":\"%s\",\"to_slot\":\"%s\",\"to_version\":\"%s\"}",
             slot_name(cur), slot_name(backup), to_ver);
    publish_json(buf);

    xTaskCreate(delayed_reboot_task, "ota_reboot", 2048, NULL, 5, NULL);
}

void ota_manager_handle_command(const char *data, int data_len)
{
    if (data == NULL || data_len <= 0) {
        return;
    }

    char payload[512];
    int copy_len = (data_len < (int)sizeof(payload) - 1) ? data_len : (int)sizeof(payload) - 1;
    memcpy(payload, data, (size_t)copy_len);
    payload[copy_len] = '\0';

    // Trim surrounding whitespace
    while (copy_len > 0 && isspace((unsigned char)payload[copy_len - 1])) {
        payload[--copy_len] = '\0';
    }
    char *p = payload;
    while (*p != '\0' && isspace((unsigned char)*p)) {
        p++;
    }

    if (*p == '\0') {
        return;
    }

    // Plain-text command shortcuts
    if (strcasecmp(p, "INFO") == 0 || strcasecmp(p, "STATUS") == 0) {
        ota_manager_publish_info();
        return;
    }
    if (strcasecmp(p, "ROLLBACK") == 0) {
        handle_remote_rollback();
        return;
    }

    // JSON command handling
    if (*p != '{') {
        publish_ota_error("parse", "expected_json_or_INFO_or_ROLLBACK", ESP_ERR_INVALID_ARG);
        return;
    }

    char cmd[24] = {0};
    bool has_cmd = json_extract_string(p, "cmd", cmd, sizeof(cmd));

    if (has_cmd && (strcasecmp(cmd, "info") == 0 || strcasecmp(cmd, "status") == 0)) {
        ota_manager_publish_info();
        return;
    }
    if (has_cmd && strcasecmp(cmd, "rollback") == 0) {
        handle_remote_rollback();
        return;
    }

    // Treat as OTA update if cmd=="update" or if "url" is present with no cmd
    if (has_cmd && strcasecmp(cmd, "update") != 0) {
        publish_ota_error("parse", "unknown_cmd", ESP_ERR_INVALID_ARG);
        return;
    }

    ota_request_t req;
    memset(&req, 0, sizeof(req));

    if (!json_extract_string(p, "url", req.url, sizeof(req.url)) || req.url[0] == '\0') {
        publish_ota_error("parse", "missing_url", ESP_ERR_INVALID_ARG);
        return;
    }

    // Strictly enforce HTTPS (mTLS) URLs
    if (strncasecmp(req.url, "https://", 8) != 0) {
        publish_ota_error("parse", "url_must_use_https", ESP_ERR_INVALID_ARG);
        return;
    }

    char sha_hex[72] = {0};
    if (json_extract_string(p, "sha256", sha_hex, sizeof(sha_hex)) && sha_hex[0] != '\0') {
        if (!parse_hex_sha256(sha_hex, req.expected_sha256)) {
            publish_ota_error("parse", "invalid_sha256_hex", ESP_ERR_INVALID_ARG);
            return;
        }
        req.has_sha256 = true;
    } else {
#if CONFIG_APP_OTA_REQUIRE_SHA256
        publish_ota_error("parse", "sha256_required", ESP_ERR_INVALID_ARG);
        return;
#endif
    }

    (void)json_extract_string(p, "version", req.version, sizeof(req.version));

    if (s_state_mutex == NULL || xSemaphoreTake(s_state_mutex, pdMS_TO_TICKS(100)) != pdTRUE) {
        publish_ota_error("init", "busy", ESP_ERR_TIMEOUT);
        return;
    }
    if (s_ota_in_progress) {
        xSemaphoreGive(s_state_mutex);
        publish_ota_error("init", "ota_in_progress", ESP_ERR_INVALID_STATE);
        return;
    }

    s_ota_in_progress = true;
    s_active_req = req;
    xSemaphoreGive(s_state_mutex);

    BaseType_t ok = xTaskCreate(ota_worker_task, "https_ota", OTA_TASK_STACK_SIZE,
                                NULL, OTA_TASK_PRIORITY, NULL);
    if (ok != pdPASS) {
        if (xSemaphoreTake(s_state_mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
            s_ota_in_progress = false;
            xSemaphoreGive(s_state_mutex);
        } else {
            s_ota_in_progress = false;
        }
        publish_ota_error("init", "task_create_failed", ESP_ERR_NO_MEM);
    }
}
