/*
 * Estado compartido entre la red (net.c) y la interfaz (ui.c).
 * El registro se protege con un mutex: nunca se toca sin app_devices_lock().
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "devices.h"

typedef enum {
    NET_STATUS_DOWN = 0,
    NET_STATUS_CONNECTING,
    NET_STATUS_UP,
    NET_STATUS_NOT_CONFIGURED,
} net_status_t;

devices_t *app_devices_lock(void);
void app_devices_unlock(void);

net_status_t app_net_status(void);
void app_set_net_status(net_status_t status);

uint32_t app_now_ms(void);
