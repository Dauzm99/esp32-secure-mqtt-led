#include "boot_meta.h"

#include <string.h>

#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"

static const esp_partition_t *find_meta_partition(void)
{
    return esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                    (esp_partition_subtype_t)BOOT_META_SUBTYPE,
                                    "boot_meta");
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

bool boot_meta_confirm_running_app(void)
{
    uint8_t slot = boot_meta_running_slot();
    if (slot > 1U) {
        return false;
    }

    // Cancel ESP-IDF Stage-2 rollback timer (marks current otadata entry ESP_OTA_IMG_VALID)
    (void)esp_ota_mark_app_valid_cancel_rollback();

    boot_ab_metadata_t meta;
    if (!boot_meta_load(&meta)) {
        return false;
    }

    bool changed = false;
    if (meta.slots[slot].valid && !meta.slots[slot].confirmed) {
        meta.slots[slot].confirmed = 1U;
        changed = true;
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
    }

    if (changed) {
        return boot_meta_save(&meta);
    }
    return true;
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

    const esp_partition_t *backup_part = esp_partition_find_first(
        ESP_PARTITION_TYPE_APP,
        backup == 0U ? ESP_PARTITION_SUBTYPE_APP_OTA_0 : ESP_PARTITION_SUBTYPE_APP_OTA_1,
        NULL);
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
