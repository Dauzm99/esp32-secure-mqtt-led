if(NOT EXISTS "${CMAKE_CURRENT_LIST_DIR}/certs/client_cert.pem" OR NOT EXISTS "${CMAKE_CURRENT_LIST_DIR}/certs/client_key.pem")
    message(FATAL_ERROR
        "Missing main/certs/client_cert.pem or main/certs/client_key.pem.\n"
        "Run: cd mosquitto && ./generate_certs.sh <BROKER_LAN_IP>")
endif()

idf_component_register(
    SRCS
        "app_main.c"
        "nvs_creds.c"
        "gpio_integrity.c"
        "serial_console.c"
        "ota_manager.c"
    INCLUDE_DIRS "."
    EMBED_TXTFILES
        "certs/ca_cert.pem"
        "certs/client_cert.pem"
        "certs/client_key.pem"
    REQUIRES
        nvs_flash
        esp_wifi
        esp_netif
        esp_event
        esp_adc
        esp_driver_gpio
        esp_driver_uart
        app_update
        bootloader_support
        esp_app_format
        esp_http_client
        esp_https_ota
        esp_partition
        esp_timer
        mbedtls
        mqtt
        boot_protocol
)
