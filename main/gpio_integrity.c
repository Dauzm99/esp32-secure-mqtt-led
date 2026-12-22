#include "gpio_integrity.h"

#include <stdio.h>

#include "driver/gpio.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_rom_sys.h"
#include "sdkconfig.h"

#define ADC_SAMPLES         4
#define ADC_SETTLE_US       300
#define ADC_SAMPLE_DELAY_US 50
#define CONFIRM_COUNT       3
#define R2_OHMS             220.0f

static adc_oneshot_unit_handle_t s_adc_handle  = NULL;
static adc_cali_handle_t         s_cali_handle = NULL;
static adc_channel_t             s_adc_channel = ADC_CHANNEL_7;

static bool       s_led_on          = false;
static hw_state_t s_confirmed_state = HW_UNKNOWN;
static hw_state_t s_pending_state   = HW_UNKNOWN;
static int        s_pending_count   = 0;

void gpio_integrity_apply_led(void)
{
    gpio_set_level((gpio_num_t)CONFIG_APP_VGND_GPIO, 0);
    gpio_set_level((gpio_num_t)CONFIG_APP_LED_GPIO, s_led_on ? 1 : 0);
}

void gpio_integrity_set_led(bool on)
{
    s_led_on = on;
    gpio_integrity_apply_led();
}

bool gpio_integrity_get_led(void)
{
    return s_led_on;
}

hw_state_t gpio_integrity_confirmed_state(void)
{
    return s_confirmed_state;
}

const char *gpio_integrity_state_message(hw_state_t state)
{
    switch (state) {
    case HW_OK:
        return "OK: GPIO connections healthy";
    case HW_OPEN_CIRCUIT:
        return "FAULT: open circuit or LED removed (suspected: GPIO 2, GPIO 35, R1, LED, or Node S short to GND)";
    case HW_VGND_OPEN:
        return "FAULT: virtual GND open (suspected: GPIO 18 or R2 disconnected)";
    case HW_SUSPECTED_SHORT:
        return "FAULT: suspected short circuit (suspected: LED, R1, or R2 shorted, or incorrect GPIO mapping)";
    case HW_VGND_STUCK_LOW:
        return "FAULT: virtual GND stuck low (suspected: GPIO 18 or Node S shorted to GND, or incorrect GPIO mapping)";
    case HW_UNEXPECTED_VOLTAGE:
        return "FAULT: unexpected voltage when LOW (suspected: incorrect GPIO mapping or short to 3.3V on GPIO 2/35)";
    case HW_SUSPECTED_GND:
        return "FAULT: suspected GND or pull-down fault (suspected: GND or R3 disconnected, or floating Node S)";
    case HW_UNEXPECTED_RESPONSE:
        return "FAULT: unexpected electrical response (suspected: resistor/LED mismatch or incorrect GPIO mapping)";
    default:
        return "UNKNOWN: hardware check pending";
    }
}

void gpio_integrity_init(void)
{
    gpio_config_t led_cfg = {
        .pin_bit_mask = (1ULL << CONFIG_APP_LED_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&led_cfg);

    gpio_config_t vgnd_cfg = {
        .pin_bit_mask = (1ULL << CONFIG_APP_VGND_GPIO),
        .mode = GPIO_MODE_OUTPUT_OD,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&vgnd_cfg);

    adc_unit_t unit = ADC_UNIT_1;
    if (adc_oneshot_io_to_channel(CONFIG_APP_SENSE_GPIO, &unit, &s_adc_channel) != ESP_OK) {
        s_adc_channel = ADC_CHANNEL_7;
        unit = ADC_UNIT_1;
    }

    adc_oneshot_unit_init_cfg_t unit_cfg = {
        .unit_id = unit,
        .ulp_mode = ADC_ULP_MODE_DISABLE,
    };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&unit_cfg, &s_adc_handle));

    adc_oneshot_chan_cfg_t chan_cfg = {
        .bitwidth = ADC_BITWIDTH_12,
        .atten    = ADC_ATTEN_DB_12,
    };
    ESP_ERROR_CHECK(adc_oneshot_config_channel(s_adc_handle, s_adc_channel, &chan_cfg));

#if ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED
    adc_cali_line_fitting_config_t cali_cfg = {
        .unit_id  = unit,
        .atten    = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_12,
    };
    if (adc_cali_create_scheme_line_fitting(&cali_cfg, &s_cali_handle) != ESP_OK) {
        s_cali_handle = NULL;
    }
#endif

    // Prime ADC channel once
    int dummy = 0;
    (void)adc_oneshot_read(s_adc_handle, s_adc_channel, &dummy);

    gpio_integrity_apply_led();
}

static int read_sense_mv(void)
{
    long sum_mv = 0;
    for (int i = 0; i < ADC_SAMPLES; i++) {
        int raw = 0;
        int mv  = 0;
        if (adc_oneshot_read(s_adc_handle, s_adc_channel, &raw) == ESP_OK) {
            if (s_cali_handle != NULL) {
                (void)adc_cali_raw_to_voltage(s_cali_handle, raw, &mv);
            } else {
                mv = (raw * 3300) / 4095;
            }
        }
        sum_mv += mv;
        esp_rom_delay_us(ADC_SAMPLE_DELAY_US);
    }
    return (int)(sum_mv / ADC_SAMPLES);
}

static int probe_state_mv(int led_level, int vgnd_level)
{
    gpio_set_level((gpio_num_t)CONFIG_APP_LED_GPIO, led_level);
    gpio_set_level((gpio_num_t)CONFIG_APP_VGND_GPIO, vgnd_level);
    esp_rom_delay_us(ADC_SETTLE_US);
    return read_sense_mv();
}

static hw_state_t measure_hardware_state(void)
{
    int v_off_sink  = probe_state_mv(0, 0);
    int v_on_sink   = probe_state_mv(1, 0);
    int v_on_float  = probe_state_mv(1, 1);
    int v_off_float = probe_state_mv(0, 1);

    gpio_integrity_apply_led();

    int delta_mv = v_on_float - v_on_sink;

#if !CONFIG_APP_PRODUCTION_MODE
    printf("HW probe (mV) offSink=%d onSink=%d onFloat=%d offFloat=%d delta=%d I~=%.2fmA\r\n",
           v_off_sink, v_on_sink, v_on_float, v_off_float, delta_mv,
           (float)v_on_sink / R2_OHMS);
    fflush(stdout);
#endif

    if (v_off_sink >= CONFIG_APP_THRESH_OFF_MAX_MV) {
        return HW_UNEXPECTED_VOLTAGE;
    }
    if (v_off_float >= CONFIG_APP_THRESH_OFF_MAX_MV) {
        return HW_SUSPECTED_GND;
    }
    if (v_on_float >= CONFIG_APP_THRESH_SHORT_FLOAT_MV) {
        return HW_SUSPECTED_SHORT;
    }
    if (v_on_sink < CONFIG_APP_THRESH_SINK_MIN_MV && v_on_float < CONFIG_APP_THRESH_SINK_MIN_MV) {
        return HW_OPEN_CIRCUIT;
    }
    if (v_on_sink < CONFIG_APP_THRESH_SINK_MIN_MV && v_on_float >= CONFIG_APP_THRESH_FLOAT_MIN_MV) {
        return HW_SUSPECTED_SHORT;
    }
    if (v_on_sink > CONFIG_APP_THRESH_SINK_MAX_MV && delta_mv < CONFIG_APP_THRESH_DELTA_MIN_MV) {
        return HW_VGND_OPEN;
    }
    if (v_on_sink > CONFIG_APP_THRESH_SINK_MAX_MV && delta_mv >= CONFIG_APP_THRESH_DELTA_MIN_MV) {
        return HW_SUSPECTED_SHORT;
    }
    if (v_on_sink >= CONFIG_APP_THRESH_SINK_MIN_MV && v_on_sink <= CONFIG_APP_THRESH_SINK_MAX_MV &&
        (v_on_float < CONFIG_APP_THRESH_FLOAT_MIN_MV || delta_mv < CONFIG_APP_THRESH_DELTA_MIN_MV)) {
        return HW_VGND_STUCK_LOW;
    }
    if (v_on_sink >= CONFIG_APP_THRESH_SINK_MIN_MV && v_on_sink <= CONFIG_APP_THRESH_SINK_MAX_MV &&
        v_on_float >= CONFIG_APP_THRESH_FLOAT_MIN_MV && delta_mv >= CONFIG_APP_THRESH_DELTA_MIN_MV) {
        return HW_OK;
    }
    return HW_UNEXPECTED_RESPONSE;
}

bool gpio_integrity_update(void)
{
    hw_state_t measured = measure_hardware_state();

    if (measured == s_pending_state) {
        if (s_pending_count < CONFIRM_COUNT) {
            s_pending_count++;
        }
    } else {
        s_pending_state = measured;
        s_pending_count = 1;
    }

    if (s_pending_count >= CONFIRM_COUNT && s_confirmed_state != s_pending_state) {
        s_confirmed_state = s_pending_state;
#if !CONFIG_APP_PRODUCTION_MODE
        printf("HW state confirmed: %s\r\n", gpio_integrity_state_message(s_confirmed_state));
        fflush(stdout);
#endif
        return true;
    }
    return false;
}
