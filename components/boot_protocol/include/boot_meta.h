#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "boot_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

// Reads and CRC-verifies A/B metadata from the boot_meta partition.
// Returns false and zeroes out_meta (with slots = BOOT_SLOT_NONE) if blank or invalid.
bool boot_meta_load(boot_ab_metadata_t *out_meta);

// Computes CRC-32 and writes A/B metadata atomically (erase 4 KB sector + write) to boot_meta.
bool boot_meta_save(boot_ab_metadata_t *meta);

// Initializes an empty A/B metadata struct.
void boot_meta_init_empty(boot_ab_metadata_t *meta);

// Returns 0 if running from app_0 (ota_0), 1 if running from app_1 (ota_1), or BOOT_SLOT_NONE.
uint8_t boot_meta_running_slot(void);

// Called by a newly booted application after passing self-tests:
// 1. Calls esp_ota_mark_app_valid_cancel_rollback()
// 2. Marks running slot as confirmed & last_good_slot in boot_meta (clears pending_slot)
bool boot_meta_confirm_running_app(void);

// Triggers an immediate manual rollback to the other valid A/B slot (if available) via uart_boot,
// or returns false if no confirmed backup slot exists.
bool boot_meta_request_manual_rollback(void);

#ifdef __cplusplus
}
#endif
