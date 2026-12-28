#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "boot_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool    rollback_detected;
    uint8_t running_slot;
    uint8_t failed_slot;
    uint8_t rollback_count;
    char    failed_version[32];
} boot_rollback_info_t;

// Reads and CRC-verifies A/B metadata from the boot_meta partition.
// Returns false and zeroes out_meta (with slots = BOOT_SLOT_NONE) if blank or invalid.
bool boot_meta_load(boot_ab_metadata_t *out_meta);

// Computes CRC-32 and writes A/B metadata atomically (erase 4 KB sector + write) to boot_meta.
bool boot_meta_save(boot_ab_metadata_t *meta);

// Initializes an empty A/B metadata struct.
void boot_meta_init_empty(boot_ab_metadata_t *meta);

// Returns 0 if running from app_0 (ota_0), 1 if running from app_1 (ota_1), or BOOT_SLOT_NONE.
uint8_t boot_meta_running_slot(void);

// Returns true if the currently running OTA slot is in ESP_OTA_IMG_PENDING_VERIFY probation.
bool boot_meta_is_running_pending_verify(void);

// Reconciles boot_meta on application startup:
// 1. If ESP-IDF Stage-2 automatically rolled back from a failed pending_slot directly to
//    this confirmed backup slot (bypassing uart_boot), invalidates the failed slot,
//    increments rollback_count, updates active/last_good_slot, and fills out_info.
// 2. If the running slot was already confirmed previously, cancels Stage-2 rollback timer
//    so offline reboots never trigger a false rollback.
// Returns true if an automatic Stage-2 rollback was detected and reconciled.
bool boot_meta_reconcile_on_boot(boot_rollback_info_t *out_info);

// Called by a newly booted application after passing self-tests:
// 1. Calls esp_ota_mark_app_valid_cancel_rollback()
// 2. Marks running slot as confirmed & last_good_slot in boot_meta (clears pending_slot)
bool boot_meta_confirm_running_app(void);

// Same as boot_meta_confirm_running_app(), plus reports whether this call transitioned
// the running slot from unconfirmed probation into confirmed state.
bool boot_meta_confirm_running_app_ex(bool *out_newly_confirmed);

// Records a newly verified HTTPS OTA image written to target_slot (0 or 1) in probation state
// (valid=1, confirmed=0, active_slot=target_slot, pending_slot=target_slot) while preserving
// the currently running confirmed slot as last_good_slot.
bool boot_meta_record_ota_update(uint8_t target_slot,
                                 uint32_t app_size,
                                 uint32_t app_crc32,
                                 const uint8_t app_sha256[32],
                                 const char *fw_version);

// Triggers an immediate manual rollback to the other valid A/B slot (if available) via Stage-2,
// or returns false if no confirmed backup slot exists.
bool boot_meta_request_manual_rollback(void);

#ifdef __cplusplus
}
#endif
