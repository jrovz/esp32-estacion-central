/*
 * Persistencia de los dispositivos dados de alta en NVS (espacio "devs", una entrada por id).
 * Se guarda id, nombre, habitación y el SHA-256 del token; nunca el token.
 */
#pragma once

#include "devices.h"
#include "esp_err.h"

/* Carga todos los dispositivos guardados en el registro. Llamar con el registro bloqueado. */
void dev_store_load_all(devices_t *reg);
esp_err_t dev_store_save(const device_t *d);
esp_err_t dev_store_erase(const char *id);
