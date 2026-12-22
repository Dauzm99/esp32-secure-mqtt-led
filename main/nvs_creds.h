#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NVS_CRED_MAX_LEN 128

typedef struct {
    char wifi_ssid[NVS_CRED_MAX_LEN];
    char wifi_pass[NVS_CRED_MAX_LEN];
    char mqtt_host[NVS_CRED_MAX_LEN];
} nvs_credentials_t;

bool nvs_creds_is_printable_ascii(const char *value);
bool nvs_creds_load(nvs_credentials_t *out_creds);
bool nvs_creds_save(const nvs_credentials_t *creds);
void nvs_creds_clear(void);

#ifdef __cplusplus
}
#endif
