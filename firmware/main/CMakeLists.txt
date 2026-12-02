idf_component_register(
    SRCS "app_main.c" "devices.c" "dev_store.c" "central_proto.c" "central.c" "broker.c" "net.c" "ui.c"
    INCLUDE_DIRS "."
    REQUIRES app_update esp_event esp_netif esp_timer esp_wifi mbedtls nvs_flash
)

# Fuente TrueType con tildes y eñes para TinyTTF. Se toma del propio paquete de LVGL
# (Montserrat, licencia SIL OFL 1.1), así que no se duplica en el repositorio.
idf_component_get_property(lvgl_dir lvgl__lvgl COMPONENT_DIR)
target_add_binary_data(${COMPONENT_LIB} "${lvgl_dir}/examples/xml_project/fonts/Montserrat-Medium.ttf" BINARY)
