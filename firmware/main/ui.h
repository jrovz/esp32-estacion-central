#pragma once

#include "esp_err.h"

/*
 * Arranca la pantalla (BSP + esp_lvgl_port) y crea el panel principal.
 * El panel se refresca solo leyendo el registro de dispositivos (app_state.h).
 */
esp_err_t ui_start(void);
