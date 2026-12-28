#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "boot_meta.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*ota_status_publish_fn_t)(const char *json_payload);

void ota_manager_init(ota_status_publish_fn_t publish_fn,
                      const char *ca_cert_pem,
                      const char *client_cert_pem,
                      const char *client_key_pem);

// Handles incoming payloads on the MQTT OTA command topic (plain text INFO/STATUS/ROLLBACK or JSON).
void ota_manager_handle_command(const char *data, int data_len);

// Publishes full A/B slot + firmware status JSON on the MQTT OTA status topic.
void ota_manager_publish_info(void);

// Publishes an automatic Stage-2 rollback alert JSON on the MQTT OTA status topic.
void ota_manager_publish_rollback_event(const boot_rollback_info_t *info);

// Publishes a slot confirmation event JSON on the MQTT OTA status topic.
void ota_manager_publish_confirmed_event(void);

// Returns true while an HTTPS OTA download/verification is active.
bool ota_manager_is_in_progress(void);

#ifdef __cplusplus
}
#endif
