#pragma once

#include "nvs_creds.h"

#ifdef __cplusplus
extern "C" {
#endif

void serial_console_init(void);
void serial_console_enter_bootloader(void);
void serial_console_poll(void);
void serial_console_provision_nvs(nvs_credentials_t *creds);

#ifdef __cplusplus
}
#endif
