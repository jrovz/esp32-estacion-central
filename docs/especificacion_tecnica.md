# Estación central — especificación técnica

## 1. Objetivo

Un panel táctil de pared que muestre y controle **todos los dispositivos de la casa** desde un
solo lugar, empezando por los interruptores PLC_ESP32 V2
([`esp32-smart-switch`](https://github.com/jrovz/esp32-smart-switch)). Funciona en la red local, sin nube.

## 2. Arquitectura

```
          ┌──────────────── Estación central ────────────────┐
          │  ESP32-P4  ── SDIO ──  ESP32-C6                  │
          │  (interfaz LVGL,        (WiFi 6, BLE,            │
          │   lógica, OTA)           Thread/Zigbee futuro)   │
          │      │ MIPI-DSI                                   │
          │  Pantalla 7" 1024x600 táctil (GT911)             │
          └──────────────────────┬───────────────────────────┘
                                 │ WiFi (LAN)
            mDNS _plcswitch._tcp │ HTTP + WebSocket (docs/protocolo.md)
        ┌────────────┬───────────┴┬────────────┐
   Interruptor   Interruptor  Interruptor   (otros nodos)
     Sala          Cocina       Patio
```

- El **P4** no tiene radio. La conectividad la pone el **C6** de la propia placa mediante
  [`esp_hosted`](https://components.espressif.com/components/espressif/esp_hosted) y
  [`esp_wifi_remote`](https://components.espressif.com/components/espressif/esp_wifi_remote).
  El firmware usa las APIs `esp_wifi_*` normales y las llamadas se reenvían al C6 por SDIO.
- Cada interruptor es **autónomo**: si la central cae, la casa sigue funcionando con los mandos físicos.

## 3. Hardware (fase 1: placa de desarrollo)

| Elemento | Elección | Motivo |
|---|---|---|
| Placa | **ESP32-P4-Function-EV-Board** | BSP oficial de Espressif (`esp32_p4_function_ev_board`), P4 y C6 ya integrados |
| SoC principal | ESP32-P4: RISC-V de doble núcleo a 400 MHz, 32 MB de PSRAM, 16 MB de flash | Interfaz fluida a 1024x600, con aceleración de dibujo 2D (PPA y DMA2D) |
| Radio | ESP32-C6, el mismo chip que los interruptores | WiFi 6 y BLE ahora; Thread o Matter a futuro |
| Pantalla | LCD de 7" a 1024x600 por MIPI-DSI (EK79007), táctil capacitiva GT911 | Incluida en el kit |

> **Revisión del chip.** ESP-IDF 6.1 compila por defecto para el **ESP32-P4 rev ≥ 3.1**
> (`CONFIG_ESP32P4_REV_MIN_301`). Las placas fabricadas antes de 2025 traen el chip v1.x. En ese caso,
> activa `ESP32P4_SELECTS_REV_LESS_V3` en `menuconfig` antes de flashear. Puedes ver la revisión con
> `esptool.py chip_id`.

**Alternativa más barata:** una placa ESP32-S3 con LCD RGB de 7". Tiene menos potencia y no tiene Thread.
El protocolo es el mismo, así que cambiar de placa solo afecta a `ui.c` y al BSP.

**Fase 2:** una PCB propia para empotrar en la pared (P4 + C6 + fuente de 120 VAC aislada,
como la del interruptor), cuando la fase 1 esté validada.

## 4. Firmware

ESP-IDF v6.1 (activar con `source ~/.espressif/tools/activate_idf_v6.1.1.sh`).

| Módulo | Función |
|---|---|
| `main/app_main.c` | Arranque: NVS, registro de dispositivos con mutex, interfaz, confirmación de OTA, red |
| `main/devices.c/.h` | Registro de dispositivos en **C puro**, con tests en el PC (`test/host`) |
| `main/net.c/.h` | WiFi a través del C6 y descubrimiento mDNS periódico de `_plcswitch._tcp` |
| `main/ui.c/.h` | Panel LVGL 9: barra superior con el estado de la red y tarjetas por dispositivo |
| `partitions.csv` | 16 MB: NVS, dos ranuras OTA de 6 MB con rollback y 3 MB de `storage` |

Concurrencia: el registro solo se toca con `app_devices_lock()`. La interfaz copia una instantánea
dentro de su temporizador LVGL y dibuja sin retener el mutex; solo redibuja si cambia `revision`.

### Pendiente

- Cliente HTTP/WebSocket por dispositivo: leer el estado y habilitar el mando de cada tarjeta.
- Configuración del WiFi desde la pantalla, con las credenciales en NVS en lugar de Kconfig.
- Emparejamiento y token (`docs/protocolo.md` §4).
- OTA de la central, y OTA de los interruptores orquestada desde la central.
- Escenas, horarios y agrupación por habitaciones.
