#include "serial_console.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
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

#define CONSOLE_UART_NUM UART_NUM_0
#define BOOT_BTN_HOLD_MS 2000ULL

static uint64_t millis_now(void)
{
    return (uint64_t)(esp_timer_get_time() / 1000ULL);
}

static void trim_inplace(char *s)
{
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) {
        s[--len] = '\0';
    }
    size_t start = 0;
    while (s[start] != '\0' && isspace((unsigned char)s[start])) {
        start++;
    }
    if (start > 0) {
        memmove(s, s + start, len - start + 1);
    }
}

static void drain_uart_rx(void)
{
    vTaskDelay(pdMS_TO_TICKS(50));
    uint8_t dump[64];
    while (uart_read_bytes(CONSOLE_UART_NUM, dump, sizeof(dump), pdMS_TO_TICKS(5)) > 0) {
        // discard
    }
}

void serial_console_enter_bootloader(void)
{
    const esp_partition_t *factory = esp_partition_find_first(
        ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
    if (factory == NULL) {
        printf("Bootloader partition not found.\r\n");
        fflush(stdout);
        return;
    }
    printf("\r\nEntering UART bootloader (factory @ 0x10000)...\r\n");
    fflush(stdout);
    esp_ota_set_boot_partition(factory);
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

void serial_console_init(void)
{
    gpio_config_t btn_cfg = {
        .pin_bit_mask = (1ULL << CONFIG_APP_BOOT_BTN_GPIO),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&btn_cfg);

    const uart_config_t uart_cfg = {
        .baud_rate  = 115200,
        .data_bits  = UART_DATA_8_BITS,
        .parity     = UART_PARITY_DISABLE,
        .stop_bits  = UART_STOP_BITS_1,
        .flow_ctrl  = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    uart_driver_install(CONSOLE_UART_NUM, 1024, 0, 0, NULL, 0);
    uart_param_config(CONSOLE_UART_NUM, &uart_cfg);

    vTaskDelay(pdMS_TO_TICKS(200));
    if (gpio_get_level((gpio_num_t)CONFIG_APP_BOOT_BTN_GPIO) == 0) {
        serial_console_enter_bootloader();
    }
}

static void handle_runtime_cmd(char *cmd)
{
    trim_inplace(cmd);
    if (strcasecmp(cmd, "RESET") == 0) {
        printf("\r\nClearing NVS credentials and restarting...\r\n");
        fflush(stdout);
        nvs_creds_clear();
        vTaskDelay(pdMS_TO_TICKS(400));
        esp_restart();
    } else if (strcasecmp(cmd, "BOOTLOAD") == 0 || strcasecmp(cmd, "UPDATE") == 0) {
        serial_console_enter_bootloader();
    } else if (strcasecmp(cmd, "ROLLBACK") == 0) {
        if (boot_meta_request_manual_rollback()) {
            printf("\r\nRolling back to backup A/B slot...\r\n");
            fflush(stdout);
            vTaskDelay(pdMS_TO_TICKS(150));
            esp_restart();
        } else {
            printf("\r\nNo valid backup A/B slot available for rollback.\r\n");
            fflush(stdout);
        }
    }
}

void serial_console_poll(void)
{
    static char cmd_buf[32];
    static size_t cmd_len = 0;
    static uint64_t last_rx_ms = 0;
    static uint64_t btn_press_ms = 0;

    uint64_t now = millis_now();
    if (gpio_get_level((gpio_num_t)CONFIG_APP_BOOT_BTN_GPIO) == 0) {
        if (btn_press_ms == 0) {
            btn_press_ms = now;
        } else if (now - btn_press_ms >= BOOT_BTN_HOLD_MS) {
            serial_console_enter_bootloader();
        }
    } else {
        btn_press_ms = 0;
    }

    uint8_t rx[32];
    int n = uart_read_bytes(CONSOLE_UART_NUM, rx, sizeof(rx), 0);
    for (int i = 0; i < n; i++) {
        char c = (char)rx[i];
        if (c == '\r' || c == '\n') {
            if (cmd_len > 0) {
                cmd_buf[cmd_len] = '\0';
                cmd_len = 0;
                handle_runtime_cmd(cmd_buf);
            }
        } else if (c >= 0x20 && c <= 0x7E) {
            if (cmd_len < sizeof(cmd_buf) - 1) {
                cmd_buf[cmd_len++] = c;
            }
            last_rx_ms = millis_now();
        }
    }

    if (cmd_len > 0 && (millis_now() - last_rx_ms >= 400ULL)) {
        cmd_buf[cmd_len] = '\0';
        cmd_len = 0;
        handle_runtime_cmd(cmd_buf);
    }
}

static void read_line_blocking(char *out, size_t out_size)
{
    size_t len = 0;
    uint64_t last_char_ms = 0;
    bool hinted = false;

    while (true) {
        if (gpio_get_level((gpio_num_t)CONFIG_APP_BOOT_BTN_GPIO) == 0) {
            serial_console_enter_bootloader();
        }

        uint8_t b = 0;
        int n = uart_read_bytes(CONSOLE_UART_NUM, &b, 1, pdMS_TO_TICKS(20));
        if (n <= 0) {
            if (len > 0 && !hinted && (millis_now() - last_char_ms >= 3000ULL)) {
                printf("(Waiting for Enter — set Serial Monitor line ending to 'Newline' or 'Both NL & CR')\r\n");
                fflush(stdout);
                hinted = true;
            }
            continue;
        }

        char c = (char)b;
        if (c == '\r' || c == '\n') {
            uint8_t next = 0;
            if (uart_read_bytes(CONSOLE_UART_NUM, &next, 1, pdMS_TO_TICKS(25)) > 0) {
                // Swallow CRLF/LFCR partner if present
                if (!((c == '\r' && next == '\n') || (c == '\n' && next == '\r'))) {
                    // ignore stray control byte
                }
            }
            out[len] = '\0';
            trim_inplace(out);
            return;
        }

        if (c >= 0x20 && c <= 0x7E && len < out_size - 1) {
            out[len++] = c;
            last_char_ms = millis_now();
            hinted = false;
        }
    }
}

static bool read_serial_field(const char *prompt, char *out, size_t out_size,
                              bool allow_empty, bool reject_spaces)
{
    while (true) {
        printf("%s\r\n", prompt);
        fflush(stdout);

        char line[NVS_CRED_MAX_LEN];
        read_line_blocking(line, sizeof(line));

        if (strcasecmp(line, "BOOTLOAD") == 0 || strcasecmp(line, "UPDATE") == 0) {
            serial_console_enter_bootloader();
        }
        if (strcasecmp(line, "RESTART") == 0) {
            printf("-> Restarting setup from step [1/3]...\r\n\r\n");
            fflush(stdout);
            return false;
        }
        if (!allow_empty && line[0] == '\0') {
            printf("-> Value cannot be empty. Please try again.\r\n");
            fflush(stdout);
            continue;
        }
        if (reject_spaces && strchr(line, ' ') != NULL) {
            printf("-> Value cannot contain spaces. Please try again.\r\n");
            fflush(stdout);
            continue;
        }

        strncpy(out, line, out_size - 1);
        out[out_size - 1] = '\0';
        printf("%s\r\n", out[0] != '\0' ? "-> [received]" : "-> [empty]");
        fflush(stdout);
        return true;
    }
}

void serial_console_provision_nvs(nvs_credentials_t *creds)
{
    drain_uart_rx();

    printf("\r\n=== First-Time Credential Setup (Encrypted NVS - ESP-IDF) ===\r\n");
    printf("Set Serial Monitor to 115200 baud and 'Newline' (or 'Both NL & CR').\r\n");
    printf("Press Enter (or send START) when ready to enter credentials...\r\n");
    fflush(stdout);

    uint64_t last_remind_ms = millis_now();
    uint64_t last_print_ms  = 0;
    bool saw_printable = false;
    char ready_line[32] = {0};
    size_t ready_len = 0;

    while (true) {
        if (gpio_get_level((gpio_num_t)CONFIG_APP_BOOT_BTN_GPIO) == 0) {
            serial_console_enter_bootloader();
        }

        uint8_t b = 0;
        if (uart_read_bytes(CONSOLE_UART_NUM, &b, 1, pdMS_TO_TICKS(20)) > 0) {
            char c = (char)b;
            if (c == '\r' || c == '\n') {
                ready_line[ready_len] = '\0';
                trim_inplace(ready_line);
                if (strcasecmp(ready_line, "BOOTLOAD") == 0 || strcasecmp(ready_line, "UPDATE") == 0) {
                    serial_console_enter_bootloader();
                }
                drain_uart_rx();
                break;
            }
            if (c >= 0x20 && c <= 0x7E) {
                if (ready_len < sizeof(ready_line) - 1) {
                    ready_line[ready_len++] = c;
                }
                saw_printable = true;
                last_print_ms = millis_now();
            }
        } else {
            uint64_t now = millis_now();
            if (saw_printable && (now - last_print_ms >= 1500ULL)) {
                ready_line[ready_len] = '\0';
                trim_inplace(ready_line);
                if (strcasecmp(ready_line, "BOOTLOAD") == 0 || strcasecmp(ready_line, "UPDATE") == 0) {
                    serial_console_enter_bootloader();
                }
                printf("(Note: set Serial Monitor line ending to 'Newline' or 'Both NL & CR'.)\r\n");
                fflush(stdout);
                drain_uart_rx();
                break;
            }
            if (now - last_remind_ms >= 4000ULL) {
                printf("Waiting... Press Enter (or send START) to begin setup.\r\n");
                fflush(stdout);
                last_remind_ms = now;
            }
        }
    }

    while (true) {
        printf("\r\nType RESTART at any prompt to start over from [1/3].\r\n");
        fflush(stdout);

        if (!read_serial_field("[1/3] Enter WiFi SSID:", creds->wifi_ssid, sizeof(creds->wifi_ssid), false, false)) {
            continue;
        }
        if (!read_serial_field("[2/3] Enter WiFi Password (press Enter for open WiFi):", creds->wifi_pass, sizeof(creds->wifi_pass), true, false)) {
            continue;
        }
        if (!read_serial_field("[3/3] Enter Mosquitto Broker IP (e.g. 192.168.1.103):", creds->mqtt_host, sizeof(creds->mqtt_host), false, true)) {
            continue;
        }

        if (nvs_creds_save(creds)) {
            printf("Credentials encrypted and saved to NVS!\r\n\r\n");
            fflush(stdout);
            return;
        }
        printf("Failed to save credentials to NVS. Retrying setup...\r\n\r\n");
        fflush(stdout);
    }
}
