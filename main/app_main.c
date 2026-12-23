#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "mqtt_client.h"
#include "nvs_flash.h"
#include "psa/crypto.h"
#include "sdkconfig.h"

#include "boot_meta.h"
#include "gpio_integrity.h"
#include "nvs_creds.h"
#include "serial_console.h"

#if CONFIG_APP_PRODUCTION_MODE
#define DEV_PRINTF(...) do {} while (0)
#else
#define DEV_PRINTF(...) do { printf(__VA_ARGS__); fflush(stdout); } while (0)
#endif

// Embedded mTLS PEM files (EMBED_TXTFILES in main/CMakeLists.txt automatically NUL-terminates)
extern const uint8_t ca_cert_pem_start[]     asm("_binary_ca_cert_pem_start");
extern const uint8_t client_cert_pem_start[] asm("_binary_client_cert_pem_start");
extern const uint8_t client_key_pem_start[]  asm("_binary_client_key_pem_start");

#define WIFI_CONNECTED_BIT           BIT0
#define INTEGRITY_CHECK_INTERVAL_MS  5000ULL
#define PUBLISH_RETRY_INTERVAL_MS    5000ULL

static EventGroupHandle_t      s_wifi_events = NULL;
static esp_mqtt_client_handle_t s_mqtt_client = NULL;
static volatile bool           s_mqtt_connected = false;
static volatile bool           s_integrity_publish_pending = false;
static uint64_t                s_last_publish_try_ms = 0;

static uint64_t millis_now(void)
{
    return (uint64_t)(esp_timer_get_time() / 1000ULL);
}

static void log_status(const char *msg)
{
    DEV_PRINTF("%s\r\n", msg);
    if (s_mqtt_connected && s_mqtt_client != NULL) {
        esp_mqtt_client_publish(s_mqtt_client, CONFIG_APP_MQTT_STATUS_TOPIC, msg, 0, 0, 0);
    }
}

static void try_publish_integrity(void)
{
    hw_state_t state = gpio_integrity_confirmed_state();
    if (!s_integrity_publish_pending || state == HW_UNKNOWN || !s_mqtt_connected || s_mqtt_client == NULL) {
        return;
    }

    uint64_t now = millis_now();
    if (s_last_publish_try_ms != 0 && (now - s_last_publish_try_ms < PUBLISH_RETRY_INTERVAL_MS)) {
        return;
    }
    s_last_publish_try_ms = now;

    const char *msg = gpio_integrity_state_message(state);
    int msg_id = esp_mqtt_client_publish(s_mqtt_client, CONFIG_APP_MQTT_INTEGRITY_TOPIC, msg, 0, 0, 1);
    if (msg_id >= 0) {
        s_integrity_publish_pending = false;
        s_last_publish_try_ms = 0;
        DEV_PRINTF("Published [%s]: %s\r\n", CONFIG_APP_MQTT_INTEGRITY_TOPIC, msg);
    } else {
        DEV_PRINTF("Failed to publish integrity state; will retry.\r\n");
    }
}

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t event_id, void *event_data)
{
    if (base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(s_wifi_events, WIFI_CONNECTED_BIT);
        esp_wifi_connect();
    } else if (base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        (void)event;
        DEV_PRINTF("\r\nWiFi connected! ESP32 IP: " IPSTR "\r\n", IP2STR(&event->ip_info.ip));
        xEventGroupSetBits(s_wifi_events, WIFI_CONNECTED_BIT);
    }
}

static void wifi_init_and_connect(const nvs_credentials_t *creds)
{
    s_wifi_events = xEventGroupCreate();
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));

    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL));

    wifi_config_t wifi_cfg;
    memset(&wifi_cfg, 0, sizeof(wifi_cfg));
    strncpy((char *)wifi_cfg.sta.ssid, creds->wifi_ssid, sizeof(wifi_cfg.sta.ssid) - 1);
    strncpy((char *)wifi_cfg.sta.password, creds->wifi_pass, sizeof(wifi_cfg.sta.password) - 1);
    wifi_cfg.sta.threshold.authmode = (creds->wifi_pass[0] == '\0') ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_cfg));
    ESP_ERROR_CHECK(esp_wifi_start());

    DEV_PRINTF("Connecting to WiFi...");
    int ticks = 0;
#if CONFIG_APP_PRODUCTION_MODE
    bool notified_offline = false;
#endif
    while ((xEventGroupGetBits(s_wifi_events) & WIFI_CONNECTED_BIT) == 0) {
        for (int i = 0; i < 5; i++) {
            serial_console_poll();
            vTaskDelay(pdMS_TO_TICKS(100));
        }
        DEV_PRINTF(".");
        ticks++;
#if CONFIG_APP_PRODUCTION_MODE
        if (!notified_offline && ticks >= 60) {
            printf("Offline. Type RESET to reconfigure.\r\n");
            fflush(stdout);
            notified_offline = true;
        }
#endif
    }
}

static void sync_time_ntp(void)
{
    DEV_PRINTF("Syncing time via NTP...");
    esp_sntp_config_t sntp_cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    esp_netif_sntp_init(&sntp_cfg);

    for (int i = 0; i < 20; i++) {
        time_t now = 0;
        time(&now);
        if (now > 1700000000) {
            DEV_PRINTF(" done!\r\n");
            return;
        }
        serial_console_poll();
        vTaskDelay(pdMS_TO_TICKS(250));
        DEV_PRINTF(".");
    }
    DEV_PRINTF(" skipped (offline LAN).\r\n");
}

static void handle_mqtt_command(const char *data, int data_len)
{
    char msg[64];
    int copy_len = (data_len < (int)sizeof(msg) - 1) ? data_len : (int)sizeof(msg) - 1;
    memcpy(msg, data, copy_len);
    msg[copy_len] = '\0';

    // Trim whitespace
    while (copy_len > 0 && isspace((unsigned char)msg[copy_len - 1])) {
        msg[--copy_len] = '\0';
    }
    char *p = msg;
    while (*p != '\0' && isspace((unsigned char)*p)) {
        p++;
    }

    DEV_PRINTF("Message arrived [%s]: %s\r\n", CONFIG_APP_MQTT_CONTROL_TOPIC, p);

    if (strcasecmp(p, "ON") == 0 || strcmp(p, "1") == 0 || strcasecmp(p, "TRUE") == 0) {
        gpio_integrity_set_led(true);
        log_status("LED turned ON");
    } else if (strcasecmp(p, "OFF") == 0 || strcmp(p, "0") == 0 || strcasecmp(p, "FALSE") == 0) {
        gpio_integrity_set_led(false);
        log_status("LED turned OFF");
    } else {
        log_status("Unknown command. Send ON/OFF or 1/0.");
    }
}

static void mqtt_event_handler(void *handler_args, esp_event_base_t base, int32_t event_id, void *event_data)
{
    esp_mqtt_event_handle_t event = (esp_mqtt_event_handle_t)event_data;
    switch ((esp_mqtt_event_id_t)event_id) {
    case MQTT_EVENT_CONNECTED:
        s_mqtt_connected = true;
        DEV_PRINTF("Mosquitto mTLS connected!\r\n");

        // Self-test passed (NVS + GPIO + Wi-Fi + mTLS MQTT): confirm running A/B slot
        if (boot_meta_confirm_running_app()) {
            DEV_PRINTF("A/B slot confirmed valid (rollback cancelled).\r\n");
        }

        esp_mqtt_client_subscribe(event->client, CONFIG_APP_MQTT_CONTROL_TOPIC, 0);
        DEV_PRINTF("Subscribed to topic: %s\r\n", CONFIG_APP_MQTT_CONTROL_TOPIC);
        log_status("ESP32 connected");

#if CONFIG_APP_PRODUCTION_MODE
        printf("Online.\r\n");
        fflush(stdout);
#endif
        if (gpio_integrity_confirmed_state() != HW_UNKNOWN) {
            s_integrity_publish_pending = true;
            s_last_publish_try_ms = 0;
        }
        break;

    case MQTT_EVENT_DISCONNECTED:
        s_mqtt_connected = false;
        DEV_PRINTF("Mosquitto mTLS disconnected; reconnecting...\r\n");
        break;

    case MQTT_EVENT_DATA:
        if (event->topic != NULL && event->data != NULL &&
            event->topic_len == (int)strlen(CONFIG_APP_MQTT_CONTROL_TOPIC) &&
            strncmp(event->topic, CONFIG_APP_MQTT_CONTROL_TOPIC, event->topic_len) == 0) {
            handle_mqtt_command(event->data, event->data_len);
        }
        break;

    case MQTT_EVENT_ERROR:
        DEV_PRINTF("MQTT error (type=%d, tls_err=0x%x, stack_err=0x%x)\r\n",
                   event->error_handle ? (int)event->error_handle->error_type : -1,
                   event->error_handle ? (unsigned)event->error_handle->esp_tls_last_esp_err : 0U,
                   event->error_handle ? (unsigned)event->error_handle->esp_tls_stack_err : 0U);
        break;

    default:
        break;
    }
}

static void mqtt_start_mtls(const nvs_credentials_t *creds)
{
    static char broker_uri[192];
    snprintf(broker_uri, sizeof(broker_uri), "mqtts://%s:%d", creds->mqtt_host, CONFIG_APP_MQTT_PORT);
    DEV_PRINTF("Starting Mosquitto mTLS client (%s)...\r\n", broker_uri);

    const esp_mqtt_client_config_t mqtt_cfg = {
        .broker = {
            .address.uri = broker_uri,
            .verification.certificate = (const char *)ca_cert_pem_start,
        },
        .credentials = {
            .client_id = CONFIG_APP_MQTT_CLIENT_ID,
            .authentication = {
                .certificate = (const char *)client_cert_pem_start,
                .key         = (const char *)client_key_pem_start,
            },
        },
        .network = {
            .timeout_ms = 15000,
            .reconnect_timeout_ms = 3000,
        },
        .buffer = {
            .size = 1024,
        },
    };

    s_mqtt_client = esp_mqtt_client_init(&mqtt_cfg);
    ESP_ERROR_CHECK(esp_mqtt_client_register_event(s_mqtt_client, ESP_EVENT_ANY_ID, mqtt_event_handler, NULL));
    ESP_ERROR_CHECK(esp_mqtt_client_start(s_mqtt_client));
}

void app_main(void)
{
#if CONFIG_APP_PRODUCTION_MODE
    esp_log_level_set("*", ESP_LOG_NONE);
#endif

    psa_crypto_init();

    esp_err_t nvs_err = nvs_flash_init();
    if (nvs_err == ESP_ERR_NVS_NO_FREE_PAGES || nvs_err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        nvs_err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(nvs_err);

    serial_console_init();

    DEV_PRINTF("\r\n=== ESP32 LED Control v4.1 (Native ESP-IDF + mTLS + A/B UART Bootloader - Dev Mode) ===\r\n");
#if !CONFIG_APP_PRODUCTION_MODE
    const esp_partition_t *running = esp_ota_get_running_partition();
    if (running != NULL) {
        DEV_PRINTF("Running partition: %s @ 0x%06lX (%lu KB)\r\n",
                   running->label, (unsigned long)running->address, (unsigned long)(running->size / 1024U));
    }
#endif

    gpio_integrity_init();

    // If this slot was already confirmed previously (e.g., after an A/B rollback), cancel
    // Stage-2's probation timer immediately so offline reboots never trigger a false rollback.
    // Brand-new unconfirmed firmware must still pass full Wi-Fi + mTLS before confirming.
    {
        boot_ab_metadata_t meta;
        uint8_t cur_slot = boot_meta_running_slot();
        if (cur_slot <= 1U && boot_meta_load(&meta) &&
            meta.slots[cur_slot].valid && meta.slots[cur_slot].confirmed) {
            (void)esp_ota_mark_app_valid_cancel_rollback();
        }
    }

    nvs_credentials_t creds;
    if (!nvs_creds_load(&creds)) {
        serial_console_provision_nvs(&creds);
    } else {
        DEV_PRINTF("Loaded encrypted credentials from NVS.\r\n");
        DEV_PRINTF("Type RESET to wipe creds, BOOTLOAD for UART bootloader, or ROLLBACK for backup slot.\r\n");
    }

    // Initial boot hardware integrity check (3 readings)
    for (int i = 0; i < 3; i++) {
        if (gpio_integrity_update()) {
            s_integrity_publish_pending = true;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }

    wifi_init_and_connect(&creds);
    sync_time_ntp();
    mqtt_start_mtls(&creds);

    uint64_t last_check_ms = millis_now();
    while (true) {
        serial_console_poll();

        uint64_t now = millis_now();
        if (now - last_check_ms >= INTEGRITY_CHECK_INTERVAL_MS) {
            last_check_ms = now;
            if (gpio_integrity_update()) {
                s_integrity_publish_pending = true;
                s_last_publish_try_ms = 0;
            }
        }

        try_publish_integrity();
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}
