# Estación central ESP32-P4

Panel táctil de 7" para controlar **toda la casa desde un solo lugar**. Recibe la conexión de los
interruptores [`esp32-smart-switch`](https://github.com/jrovz/esp32-smart-switch) de la red local y
muestra su estado en tiempo real. Cada interruptor tiene además su propia página web y sigue funcionando aunque la
central esté apagada. Funciona sin nube ni servidor intermedio.

| | |
|---|---|
| **Placa** | ESP32-P4-Function-EV-Board: P4 a 400 MHz con 32 MB de PSRAM, más un C6 para el WiFi 6 |
| **Pantalla** | 7" a 1024x600, MIPI-DSI, táctil capacitiva |
| **Firmware** | ESP-IDF v6.1 + LVGL 9.6, propio |
| **Protocolo** | MQTT con la central como broker; los interruptores se conectan a ella ([docs/protocolo.md](docs/protocolo.md)) |
| **Red** | WiFi del router (fase 1), ESP-Mesh-Lite para instalaciones grandes (fase 2) |

## Estado

🚧 **Esqueleto inicial.** Compila para el `esp32p4` y aún no se ha probado en hardware.

- [x] Pantalla y panel LVGL con una tarjeta por dispositivo
- [x] WiFi a través del ESP32-C6 (`esp_hosted`)
- [x] Descubrimiento mDNS de interruptores (provisional: lo sustituye el broker MQTT)
- [x] Tabla de particiones OTA con rollback
- [ ] Broker MQTT y registro persistente de dispositivos
- [ ] Alta de interruptores con confirmación física
- [ ] Panel web (móvil y PC)
- [ ] Habitaciones, grupos, escenas y horarios
- [ ] OTA masiva, salud y copias de seguridad
- [ ] Configuración del WiFi desde la pantalla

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
- [Arquitectura del sistema](docs/arquitectura.md): cómo se conecta todo y por qué.
- [Protocolo central ↔ dispositivos](docs/protocolo.md): temas y mensajes MQTT, alta, OTA y página local.
