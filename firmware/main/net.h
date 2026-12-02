#pragma once

#include "esp_err.h"

/*
 * Inicia la pila de red (siempre: el broker y el cliente interno la necesitan aunque no haya
 * WiFi), conecta el WiFi a través del ESP32-C6 (esp_hosted) si hay SSID configurado, y anuncia
 * la central por mDNS como _mqtt._tcp con role=plc-central (docs/protocolo.md §1).
 * Sin SSID, deja el estado en NET_STATUS_NOT_CONFIGURED.
 */
esp_err_t net_start(void);
