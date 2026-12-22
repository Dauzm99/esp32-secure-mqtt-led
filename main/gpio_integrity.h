#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    HW_UNKNOWN = 0,
    HW_OK,
    HW_OPEN_CIRCUIT,
    HW_VGND_OPEN,
    HW_SUSPECTED_SHORT,
    HW_VGND_STUCK_LOW,
    HW_UNEXPECTED_VOLTAGE,
    HW_SUSPECTED_GND,
    HW_UNEXPECTED_RESPONSE,
} hw_state_t;

void gpio_integrity_init(void);
void gpio_integrity_set_led(bool on);
bool gpio_integrity_get_led(void);
void gpio_integrity_apply_led(void);
const char *gpio_integrity_state_message(hw_state_t state);

// Runs one 4-step probe and returns true if confirmed state changed
bool gpio_integrity_update(void);
hw_state_t gpio_integrity_confirmed_state(void);

#ifdef __cplusplus
}
#endif
