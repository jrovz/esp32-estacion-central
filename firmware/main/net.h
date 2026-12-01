#pragma once

#include "esp_err.h"

/*
 * Conecta el WiFi (a través del ESP32-C6 con esp_hosted) y arranca la tarea de
 * descubrimiento mDNS de interruptores (_plcswitch._tcp). Ver docs/protocolo.md.
 * Si no hay SSID configurado, deja el estado en NET_STATUS_NOT_CONFIGURED.
 */
esp_err_t net_start(void);
