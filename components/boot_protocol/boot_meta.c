#include "boot_meta.h"

#include <string.h>

#include "esp_app_desc.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"

static const esp_partition_t *find_meta_partition(void)
{
    return esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                    (esp_partition_subtype_t)BOOT_META_SUBTYPE,
                                    "boot_meta");
}

static const esp_partition_t *find_slot_partition(uint8_t slot)
{
    if (slot > 1U) {
        return NULL;
    }
    return esp_partition_find_first(
        ESP_PARTITION_TYPE_APP,
        slot == 0U ? ESP_PARTITION_SUBTYPE_APP_OTA_0 : ESP_PARTITION_SUBTYPE_APP_OTA_1,
        NULL);
}

void boot_meta_init_empty(boot_ab_metadata_t *meta)
{
    memset(meta, 0, sizeof(*meta));
    meta->magic          = BOOT_META_MAGIC;
    meta->struct_version = BOOT_META_VERSION;
    meta->active_slot    = BOOT_SLOT_NONE;
    meta->last_good_slot = BOOT_SLOT_NONE;
    meta->pending_slot   = BOOT_SLOT_NONE;
    meta->rollback_count = 0;
}

bool boot_meta_load(boot_ab_metadata_t *out_meta)
{
    if (out_meta == NULL) {
        return false;
    }
    boot_meta_init_empty(out_meta);

    const esp_partition_t *meta_part = find_meta_partition();
    if (meta_part == NULL) {
        return false;
    }

    boot_ab_metadata_t tmp;
    if (esp_partition_read(meta_part, 0, &tmp, sizeof(tmp)) != ESP_OK) {
        return false;
    }
    if (tmp.magic != BOOT_META_MAGIC || tmp.struct_version != BOOT_META_VERSION) {
        return false;
    }
    if (tmp.meta_crc32 != boot_ab_meta_compute_crc(&tmp)) {
        return false;
    }

    *out_meta = tmp;
    return true;
}

bool boot_meta_save(boot_ab_metadata_t *meta)
{
    if (meta == NULL) {
        return false;
    }
    const esp_partition_t *meta_part = find_meta_partition();
    if (meta_part == NULL) {
        return false;
    }

    meta->magic          = BOOT_META_MAGIC;
    meta->struct_version = BOOT_META_VERSION;
    meta->meta_crc32     = boot_ab_meta_compute_crc(meta);

    if (esp_partition_erase_range(meta_part, 0, 4096) != ESP_OK) {
        return false;
    }
    return esp_partition_write(meta_part, 0, meta, sizeof(*meta)) == ESP_OK;
}

uint8_t boot_meta_running_slot(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    if (running == NULL) {
        return BOOT_SLOT_NONE;
    }
    if (running->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_0) {
        return 0U;
    }
    if (running->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_1) {
        return 1U;
    }
    return BOOT_SLOT_NONE;
}

bool boot_meta_is_running_pending_verify(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    if (running == NULL) {
        return false;
    }
    esp_ota_img_states_t ota_state = ESP_OTA_IMG_UNDEFINED;
    if (esp_ota_get_state_partition(running, &ota_state) != ESP_OK) {
        return false;
    }
    return ota_state == ESP_OTA_IMG_PENDING_VERIFY;
}

bool boot_meta_reconcile_on_boot(boot_rollback_info_t *out_info)
{
    if (out_info != NULL) {
        memset(out_info, 0, sizeof(*out_info));
        out_info->running_slot = BOOT_SLOT_NONE;
        out_info->failed_slot  = BOOT_SLOT_NONE;
    }

    uint8_t cur_slot = boot_meta_running_slot();
    if (cur_slot > 1U) {
        return false;
    }
    if (out_info != NULL) {
        out_info->running_slot = cur_slot;
    }

    boot_ab_metadata_t meta;
    if (!boot_meta_load(&meta)) {
        return false;
    }

    bool rolled_back = false;

    // Detect Stage-2 automatic rollback directly from a failed pending OTA slot back to
    // this confirmed backup slot (bypassing uart_boot when both otadata entries exist).
    if (meta.pending_slot <= 1U && meta.pending_slot != cur_slot) {
        uint8_t failed_slot = meta.pending_slot;
        const esp_partition_t *failed_part = find_slot_partition(failed_slot);
        esp_ota_img_states_t ota_state = ESP_OTA_IMG_UNDEFINED;
        if (failed_part != NULL &&
            esp_ota_get_state_partition(failed_part, &ota_state) == ESP_OK &&
            (ota_state == ESP_OTA_IMG_ABORTED ||
             ota_state == ESP_OTA_IMG_INVALID ||
             ota_state == ESP_OTA_IMG_PENDING_VERIFY)) {
            if (out_info != NULL) {
                out_info->rollback_detected = true;
                out_info->failed_slot = failed_slot;
                memcpy(out_info->failed_version, meta.slots[failed_slot].fw_version,
                       sizeof(out_info->failed_version) - 1);
                out_info->failed_version[sizeof(out_info->failed_version) - 1] = '\0';
            }

            meta.slots[failed_slot].valid     = 0U;
            meta.slots[failed_slot].confirmed = 0U;
            meta.pending_slot   = BOOT_SLOT_NONE;
            meta.active_slot    = cur_slot;
            meta.last_good_slot = cur_slot;
            if (meta.rollback_count < 255U) {
                meta.rollback_count++;
            }
            if (out_info != NULL) {
                out_info->rollback_count = meta.rollback_count;
            }
            (void)boot_meta_save(&meta);
            rolled_back = true;
        }
    }

    // If this slot was already confirmed previously (e.g., normal reboot or rollback),
    // cancel Stage-2's probation timer immediately so offline reboots never roll back.
    if (meta.slots[cur_slot].valid && meta.slots[cur_slot].confirmed) {
        (void)esp_ota_mark_app_valid_cancel_rollback();
    }

    return rolled_back;
}

bool boot_meta_confirm_running_app_ex(bool *out_newly_confirmed)
{
    if (out_newly_confirmed != NULL) {
        *out_newly_confirmed = false;
    }

    uint8_t slot = boot_meta_running_slot();
    if (slot > 1U) {
        return false;
    }

    bool was_pending_verify = boot_meta_is_running_pending_verify();

    // Cancel ESP-IDF Stage-2 rollback timer (marks current otadata entry ESP_OTA_IMG_VALID)
    (void)esp_ota_mark_app_valid_cancel_rollback();

    boot_ab_metadata_t meta;
    if (!boot_meta_load(&meta)) {
        if (was_pending_verify && out_newly_confirmed != NULL) {
            *out_newly_confirmed = true;
        }
        return false;
    }

    bool changed = false;
    bool newly_confirmed = was_pending_verify;

    if (meta.slots[slot].valid && !meta.slots[slot].confirmed) {
        meta.slots[slot].confirmed = 1U;
        changed = true;
        newly_confirmed = true;
    }
    if (meta.active_slot != slot) {
        meta.active_slot = slot;
        changed = true;
    }
    if (meta.last_good_slot != slot) {
        meta.last_good_slot = slot;
        changed = true;
    }
    if (meta.pending_slot == slot) {
        meta.pending_slot = BOOT_SLOT_NONE;
        changed = true;
        newly_confirmed = true;
    }

    if (out_newly_confirmed != NULL) {
        *out_newly_confirmed = newly_confirmed;
    }

    if (changed) {
        return boot_meta_save(&meta);
    }
    return true;
}

bool boot_meta_confirm_running_app(void)
{
    return boot_meta_confirm_running_app_ex(NULL);
}

bool boot_meta_record_ota_update(uint8_t target_slot,
                                 uint32_t app_size,
                                 uint32_t app_crc32,
                                 const uint8_t app_sha256[32],
                                 const char *fw_version)
{
    if (target_slot > 1U || app_size <= 24U || app_sha256 == NULL) {
        return false;
    }

    boot_ab_metadata_t meta;
    if (!boot_meta_load(&meta)) {
        boot_meta_init_empty(&meta);
    }

    // Preserve the currently running confirmed slot as the fallback backup slot
    uint8_t cur_slot = boot_meta_running_slot();
    if (cur_slot <= 1U && cur_slot != target_slot) {
        meta.last_good_slot = cur_slot;
        if (!meta.slots[cur_slot].valid) {
            // Bootstrapped without uart_flasher.py: record running slot as confirmed backup
            const esp_app_desc_t *desc = esp_app_get_description();
            meta.slots[cur_slot].valid     = 1U;
            meta.slots[cur_slot].confirmed = 1U;
            if (desc != NULL && desc->version[0] != '\0') {
                strncpy(meta.slots[cur_slot].fw_version, desc->version,
                        sizeof(meta.slots[cur_slot].fw_version) - 1);
                meta.slots[cur_slot].fw_version[sizeof(meta.slots[cur_slot].fw_version) - 1] = '\0';
            }
        } else {
            meta.slots[cur_slot].confirmed = 1U;
        }
    }

    boot_slot_meta_t *dst = &meta.slots[target_slot];
    memset(dst, 0, sizeof(*dst));
    dst->valid     = 1U;
    dst->confirmed = 0U;  // Enters probation until new firmware passes Wi-Fi + mTLS MQTT self-test
    dst->app_size  = app_size;
    dst->app_crc32 = app_crc32;
    memcpy(dst->app_sha256, app_sha256, 32);
    if (fw_version != NULL && fw_version[0] != '\0') {
        strncpy(dst->fw_version, fw_version, sizeof(dst->fw_version) - 1);
        dst->fw_version[sizeof(dst->fw_version) - 1] = '\0';
    } else {
        strncpy(dst->fw_version, "ota-v5", sizeof(dst->fw_version) - 1);
    }

    meta.active_slot  = target_slot;
    meta.pending_slot = target_slot;
    return boot_meta_save(&meta);
}

bool boot_meta_request_manual_rollback(void)
{
    uint8_t cur = boot_meta_running_slot();
    if (cur > 1U) {
        return false;
    }
    uint8_t backup = cur ^ 1U;

    boot_ab_metadata_t meta;
    if (!boot_meta_load(&meta) || !meta.slots[backup].valid || !meta.slots[backup].confirmed) {
        return false;
    }

    const esp_partition_t *backup_part = find_slot_partition(backup);
    if (backup_part == NULL) {
        return false;
    }

    if (esp_ota_set_boot_partition(backup_part) != ESP_OK) {
        return false;
    }

    meta.active_slot    = backup;
    meta.last_good_slot = backup;
    meta.pending_slot   = BOOT_SLOT_NONE;
    return boot_meta_save(&meta);
}
