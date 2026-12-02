#include "net.h"

#include <string.h>

#include "app_state.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "mdns.h"
#include "sdkconfig.h"

static const char *TAG = "net";

#define BROKER_PORT 1883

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
        app_set_net_status(NET_STATUS_CONNECTING);
        /* Reintento a los 2 s sin bloquear el bucle de eventos; el backoff exponencial queda como mejora. */
        esp_timer_stop(s_retry_timer);
        esp_timer_start_once(s_retry_timer, 2000 * 1000);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *ev = data;
        ESP_LOGI(TAG, "IP " IPSTR, IP2STR(&ev->ip_info.ip));
        app_set_net_status(NET_STATUS_UP);
    }
}

static void announce_mdns(void)
{
    esp_err_t err = mdns_init();
    if (err == ESP_OK) {
        err = mdns_hostname_set("estacion-central");
    }
    if (err == ESP_OK) {
        mdns_txt_item_t txt[] = {{"role", "plc-central"}, {"api", "1"}};
        err = mdns_service_add("Estacion central", "_mqtt", "_tcp", BROKER_PORT, txt, 2);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "mDNS: %s (los interruptores necesitarán un broker fijo)", esp_err_to_name(err));
    }
}

esp_err_t net_start(void)
{
    esp_err_t err = esp_netif_init();
    if (err != ESP_OK) {
        return err;
    }
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }

    if (strlen(CONFIG_APP_WIFI_SSID) == 0) {
        ESP_LOGW(TAG, "sin SSID configurado (menuconfig > Estación central): solo red local interna");
        app_set_net_status(NET_STATUS_NOT_CONFIGURED);
        return ESP_OK;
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

    announce_mdns();
    return ESP_OK;
}
