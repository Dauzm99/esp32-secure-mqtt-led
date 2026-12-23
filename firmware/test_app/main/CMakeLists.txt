idf_component_register(
    SRCS "test_app_main.c"
    INCLUDE_DIRS "."
    REQUIRES esp_driver_uart esp_driver_gpio app_update esp_partition esp_timer boot_protocol
)
