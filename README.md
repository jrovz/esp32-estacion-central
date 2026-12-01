# Estación central ESP32-P4

Panel táctil de 7" para controlar **toda la casa desde un solo lugar**. Descubre por sí solo los
interruptores [`esp32-smart-switch`](https://github.com/jrovz/esp32-smart-switch) de la red local y
muestra su estado en tiempo real. Funciona sin nube ni servidor intermedio.

| | |
|---|---|
| **Placa** | ESP32-P4-Function-EV-Board: P4 a 400 MHz con 32 MB de PSRAM, más un C6 para el WiFi 6 |
| **Pantalla** | 7" a 1024x600, MIPI-DSI, táctil capacitiva |
| **Firmware** | ESP-IDF v6.1 + LVGL 9.6, propio |
| **Protocolo** | mDNS `_plcswitch._tcp` + HTTP/WebSocket JSON ([docs/protocolo.md](docs/protocolo.md)) |

## Estado

🚧 **Esqueleto inicial.** Compila para el `esp32p4` y aún no se ha probado en hardware.

- [x] Pantalla y panel LVGL con una tarjeta por dispositivo
- [x] WiFi a través del ESP32-C6 (`esp_hosted`)
- [x] Descubrimiento mDNS de interruptores, con caducidad de los que dejan de responder
- [x] Tabla de particiones OTA con rollback
- [ ] Cliente HTTP/WebSocket: estado real y control desde las tarjetas
- [ ] Configuración del WiFi desde la pantalla
- [ ] Emparejamiento con token
- [ ] Escenas, horarios y habitaciones

## Compilar

```bash
source ~/.espressif/tools/activate_idf_v6.1.1.sh
cd firmware
idf.py set-target esp32p4
idf.py menuconfig          # Estación central > SSID y contraseña del WiFi
idf.py build flash monitor
```

> Si tu placa tiene un ESP32-P4 anterior a la revisión 3, lee la nota de
> [docs/especificacion_tecnica.md](docs/especificacion_tecnica.md#3-hardware-fase-1-placa-de-desarrollo).

Tests de la lógica en el PC, sin placa:

```bash
make -C firmware/test/host
```

## Documentación

- [Especificación técnica](docs/especificacion_tecnica.md): arquitectura, hardware y módulos.
- [Protocolo central ↔ dispositivos](docs/protocolo.md).
