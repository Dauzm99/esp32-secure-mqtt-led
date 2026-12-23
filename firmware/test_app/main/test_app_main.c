#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include "boot_meta.h"

#define TEST_LED_PIN          GPIO_NUM_2
#define TEST_VGND_PIN         GPIO_NUM_18
#define TEST_BOOT_BTN_PIN     GPIO_NUM_0
#define TEST_UART_NUM         UART_NUM_0
#define BLINK_INTERVAL_MS     500ULL
#define HEARTBEAT_INTERVAL_MS 2000ULL
#define CONFIRM_DELAY_MS      2000ULL
#define BOOT_BTN_HOLD_MS      2000ULL

static uint64_t millis_now(void)
{
    return (uint64_t)(esp_timer_get_time() / 1000ULL);
}

static void enter_bootloader(void)
{
    const esp_partition_t *factory = esp_partition_find_first(
        ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
    if (factory == NULL) {
        printf("[TEST_APP] ERROR: Bootloader (factory) partition not found.\r\n");
        fflush(stdout);
        return;
    }
    printf("[TEST_APP] Switching boot target to UART bootloader (factory @ 0x10000)...\r\n");
    fflush(stdout);
    esp_ota_set_boot_partition(factory);
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

void app_main(void)
{
    gpio_config_t led_cfg = {
        .pin_bit_mask = (1ULL << TEST_LED_PIN),
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config(&led_cfg);

    gpio_config_t vgnd_cfg = {
        .pin_bit_mask = (1ULL << TEST_VGND_PIN),
        .mode = GPIO_MODE_OUTPUT_OD,
    };
    gpio_config(&vgnd_cfg);

    gpio_config_t btn_cfg = {
        .pin_bit_mask = (1ULL << TEST_BOOT_BTN_PIN),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&btn_cfg);

    gpio_set_level(TEST_VGND_PIN, 0);
    gpio_set_level(TEST_LED_PIN, 0);

    const uart_config_t uart_cfg = {
        .baud_rate  = 115200,
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    uart_driver_install(TEST_UART_NUM, 512, 0, 0, NULL, 0);
    uart_param_config(TEST_UART_NUM, &uart_cfg);

    const esp_partition_t *running = esp_ota_get_running_partition();
    printf("\r\n=== ESP32 v4.1 A/B Sample Test Application (test_app) ===\r\n");
    if (running != NULL) {
        printf("[TEST_APP] Running from slot '%s' @ 0x%06lX (%lu KB)\r\n",
               running->label, (unsigned long)running->address, (unsigned long)(running->size / 1024U));
    }

#if CONFIG_TEST_APP_SIMULATE_CRASH
    printf("[TEST_APP] SIMULATING FATAL CRASH IN 2s (without confirming) to verify automatic A/B rollback!\r\n");
    fflush(stdout);
    vTaskDelay(pdMS_TO_TICKS(2000));
    abort();
#endif

    printf("[TEST_APP] Send BOOTLOAD (or hold BOOT 2s) for bootloader, or ROLLBACK for backup slot.\r\n");
    fflush(stdout);

    char cmd_buf[32];
    size_t cmd_len = 0;
    uint64_t start_ms = millis_now();
    uint64_t last_blink_ms = start_ms;
    uint64_t last_hb_ms = start_ms;
    uint64_t btn_press_ms = 0;
    bool led_state = false;
    bool confirmed = false;

    {
        boot_ab_metadata_t meta;
        uint8_t cur_slot = boot_meta_running_slot();
        if (cur_slot <= 1U && boot_meta_load(&meta) &&
            meta.slots[cur_slot].valid && meta.slots[cur_slot].confirmed) {
            (void)esp_ota_mark_app_valid_cancel_rollback();
            confirmed = true;
        }
    }

    while (true) {
        uint8_t rx[32];
        int n = uart_read_bytes(TEST_UART_NUM, rx, sizeof(rx), pdMS_TO_TICKS(20));
        for (int i = 0; i < n; i++) {
            char c = (char)rx[i];
            if (c == '\r' || c == '\n') {
                if (cmd_len > 0) {
                    cmd_buf[cmd_len] = '\0';
                    cmd_len = 0;
                    if (strcasecmp(cmd_buf, "BOOTLOAD") == 0 || strcasecmp(cmd_buf, "UPDATE") == 0) {
                        enter_bootloader();
                    } else if (strcasecmp(cmd_buf, "ROLLBACK") == 0) {
                        if (boot_meta_request_manual_rollback()) {
                            printf("[TEST_APP] Rolling back to backup A/B slot...\r\n");
                            fflush(stdout);
                            vTaskDelay(pdMS_TO_TICKS(100));
                            esp_restart();
                        } else {
                            printf("[TEST_APP] No valid backup slot available for rollback.\r\n");
                            fflush(stdout);
                        }
                    }
                }
            } else if (c >= 0x20 && c <= 0x7E && cmd_len < sizeof(cmd_buf) - 1) {
                cmd_buf[cmd_len++] = c;
            }
        }

        uint64_t now = millis_now();

        if (!confirmed && (now - start_ms >= CONFIRM_DELAY_MS)) {
            confirmed = true;
            if (boot_meta_confirm_running_app()) {
                printf("[TEST_APP] Self-test PASSED -> slot '%s' confirmed (rollback cancelled).\r\n",
                       running ? running->label : "?");
                fflush(stdout);
            }
        }

        if (gpio_get_level(TEST_BOOT_BTN_PIN) == 0) {
            if (btn_press_ms == 0) {
                btn_press_ms = now;
            } else if (now - btn_press_ms >= BOOT_BTN_HOLD_MS) {
                enter_bootloader();
            }
        } else {
            btn_press_ms = 0;
        }

        if (now - last_blink_ms >= BLINK_INTERVAL_MS) {
            last_blink_ms = now;
            led_state = !led_state;
            gpio_set_level(TEST_VGND_PIN, 0);
            gpio_set_level(TEST_LED_PIN, led_state ? 1 : 0);
        }

        if (now - last_hb_ms >= HEARTBEAT_INTERVAL_MS) {
            last_hb_ms = now;
            printf("[TEST_APP] Alive | slot=%s @ 0x%06lX | confirmed=%s | LED=%s | uptime=%llu s\r\n",
                   running ? running->label : "?",
                   running ? (unsigned long)running->address : 0UL,
                   confirmed ? "YES" : "PENDING",
                   led_state ? "ON" : "OFF",
                   (unsigned long long)(now / 1000ULL));
            fflush(stdout);
        }
    }
}
