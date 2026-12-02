/*
 * Estación central de la casa: panel táctil y broker MQTT al que se conectan los
 * interruptores PLC_ESP32 V2. Ver docs/arquitectura.md y docs/protocolo.md.
 */
#include "app_state.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "central.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "net.h"
#include "nvs_flash.h"
#include "sdkconfig.h"
#include "ui.h"

static const char *TAG = "app";

static devices_t s_devices;
static SemaphoreHandle_t s_devices_mutex;
static volatile net_status_t s_net_status = NET_STATUS_DOWN;

devices_t *app_devices_lock(void)
{
    xSemaphoreTake(s_devices_mutex, portMAX_DELAY);
    return &s_devices;
}

void app_devices_unlock(void)
{
    xSemaphoreGive(s_devices_mutex);
}

net_status_t app_net_status(void)
{
    return s_net_status;
}

void app_set_net_status(net_status_t status)
{
    s_net_status = status;
}

uint32_t app_now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void init_nvs(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
}

/* Si arrancamos una imagen OTA nueva y llegamos hasta aquí con la pantalla viva, la damos por buena. */
static void confirm_ota_image(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(running, &state) == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY) {
        ESP_LOGI(TAG, "imagen OTA verificada");
        esp_ota_mark_app_valid_cancel_rollback();
    }
}

void app_main(void)
{
    init_nvs();

    s_devices_mutex = xSemaphoreCreateMutex();
    configASSERT(s_devices_mutex);
    devices_init(&s_devices, CONFIG_APP_DEVICE_OFFLINE_S * 1000, CONFIG_APP_PENDING_TTL_S * 1000);

    ESP_ERROR_CHECK(ui_start());
    confirm_ota_image();

    esp_err_t err = net_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "red: %s", esp_err_to_name(err));
        app_set_net_status(NET_STATUS_DOWN);
        return; /* sin pila de red no hay broker */
    }
    central_start();
}
