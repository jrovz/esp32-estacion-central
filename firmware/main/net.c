#include "net.h"

#include <string.h>

#include "app_state.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "mdns.h"
#include "sdkconfig.h"

static const char *TAG = "net";

#define SWITCH_SERVICE "_plcswitch"
#define SWITCH_PROTO   "_tcp"
#define MAX_RESULTS    DEVICES_MAX

#define BIT_GOT_IP BIT0

static EventGroupHandle_t s_events;
static esp_timer_handle_t s_retry_timer;

static void retry_connect(void *arg)
{
    esp_wifi_connect();
}

static void on_wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        app_set_net_status(NET_STATUS_CONNECTING);
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(s_events, BIT_GOT_IP);
        app_set_net_status(NET_STATUS_CONNECTING);
        /* Reintento a los 2 s sin bloquear el bucle de eventos; el backoff exponencial queda como mejora. */
        esp_timer_stop(s_retry_timer);
        esp_timer_start_once(s_retry_timer, 2000 * 1000);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *ev = data;
        ESP_LOGI(TAG, "IP " IPSTR, IP2STR(&ev->ip_info.ip));
        app_set_net_status(NET_STATUS_UP);
        xEventGroupSetBits(s_events, BIT_GOT_IP);
    }
}

/* El id del dispositivo viaja en el TXT "id"; si falta, se usa el nombre de instancia. */
static const char *txt_value(const mdns_result_t *r, const char *key)
{
    for (size_t i = 0; i < r->txt_count; i++) {
        if (r->txt[i].key && strcmp(r->txt[i].key, key) == 0) {
            return r->txt[i].value;
        }
    }
    return NULL;
}

static void discover_once(void)
{
    mdns_result_t *results = NULL;
    esp_err_t err = mdns_query_ptr(SWITCH_SERVICE, SWITCH_PROTO, 3000, MAX_RESULTS, &results);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "consulta mDNS: %s", esp_err_to_name(err));
        return;
    }

    uint32_t now = app_now_ms();
    devices_t *reg = app_devices_lock();
    for (const mdns_result_t *r = results; r; r = r->next) {
        const char *id = txt_value(r, "id");
        if (!id) {
            id = r->instance_name;
        }
        uint32_t ipv4 = 0;
        for (const mdns_ip_addr_t *a = r->addr; a; a = a->next) {
            if (a->addr.type == ESP_IPADDR_TYPE_V4) {
                ipv4 = a->addr.u_addr.ip4.addr;
                break;
            }
        }
        if (!devices_upsert(reg, id, txt_value(r, "name"), r->hostname, r->port, ipv4, now)) {
            ESP_LOGW(TAG, "dispositivo descartado (id inválido o registro lleno)");
        }
    }
    devices_expire(reg, now);
    app_devices_unlock();
    mdns_query_results_free(results);
}

static void discovery_task(void *arg)
{
    for (;;) {
        xEventGroupWaitBits(s_events, BIT_GOT_IP, pdFALSE, pdTRUE, portMAX_DELAY);
        discover_once();
        vTaskDelay(pdMS_TO_TICKS(CONFIG_APP_DISCOVERY_PERIOD_S * 1000));
    }
}

esp_err_t net_start(void)
{
    if (strlen(CONFIG_APP_WIFI_SSID) == 0) {
        ESP_LOGW(TAG, "sin SSID configurado (menuconfig > Estación central)");
        app_set_net_status(NET_STATUS_NOT_CONFIGURED);
        return ESP_OK;
    }

    s_events = xEventGroupCreate();
    if (!s_events) {
        return ESP_ERR_NO_MEM;
    }

    esp_err_t err = esp_netif_init();
    if (err != ESP_OK) {
        return err;
    }
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }
    esp_netif_create_default_wifi_sta();

    const esp_timer_create_args_t retry_args = {.callback = retry_connect, .name = "wifi_retry"};
    ESP_ERROR_CHECK(esp_timer_create(&retry_args, &s_retry_timer));

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi_event, NULL));

    wifi_config_t wc = {0};
    strlcpy((char *)wc.sta.ssid, CONFIG_APP_WIFI_SSID, sizeof(wc.sta.ssid));
    strlcpy((char *)wc.sta.password, CONFIG_APP_WIFI_PASSWORD, sizeof(wc.sta.password));
    wc.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
    ESP_ERROR_CHECK(esp_wifi_start());

    ESP_ERROR_CHECK(mdns_init());
    ESP_ERROR_CHECK(mdns_hostname_set("estacion-central"));

    if (xTaskCreate(discovery_task, "discovery", 6144, NULL, 4, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
