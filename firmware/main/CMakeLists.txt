idf_component_register(
    SRCS "app_main.c" "devices.c" "net.c" "ui.c"
    INCLUDE_DIRS "."
    REQUIRES app_update esp_event esp_netif esp_timer esp_wifi nvs_flash
)
