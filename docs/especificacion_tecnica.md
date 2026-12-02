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
                                 │ broker MQTT (docs/protocolo.md)
                                 │ WiFi del router (fase 1) · ESP-Mesh-Lite (fase 2)
        ┌────────────┬───────────┴┬────────────┐
   Interruptor   Interruptor  Interruptor   (otros nodos)
     Sala          Cocina       Patio
   (cada uno abre su conexión con la central y tiene su propia página local)
```

La arquitectura completa, con las capas, las funciones, la seguridad y los límites del broker, está en [arquitectura.md](arquitectura.md).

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
| `main/app_main.c` | Arranque: NVS, registro de dispositivos con mutex, interfaz, confirmación de OTA, red y núcleo central |
| `main/devices.c/.h` | Registro de dispositivos en **C puro** (alta, pendientes, estado en vivo, órdenes, caducidades), con tests en el PC |
| `main/central_proto.c/.h` | Protocolo `plc/v1` del lado de la central en **C puro**: temas, quién puede publicar dónde, lectura y construcción de mensajes. Con tests en el PC |
| `main/dev_store.c/.h` | Dispositivos dados de alta en NVS: id, nombre, habitación y **SHA-256 del token** (nunca el token) |
| `main/broker.c/.h` | Mosquitto embebido (`espressif/mosquitto` **2.0.20~9**, fijado exacto) en su tarea, con la política de conexión |
| `main/central.c/.h` | Tarea central: bandeja de entrada con remitente verificado, cliente MQTT interno, órdenes con `ack`, alta y revocación |
| `main/net.c/.h` | Pila de red, WiFi a través del C6 y anuncio mDNS `_mqtt._tcp` con `role=plc-central` |
| `main/ui.c/.h` | Panel LVGL 9: tarjetas actualizadas en su sitio, menú por pulsación larga y diálogo de alta con teclado (á é í ó ú ñ) |
| `partitions.csv` | 16 MB: NVS, dos ranuras OTA de 6 MB con rollback y 3 MB de `storage` |

Concurrencia:
- El registro solo se toca con `app_devices_lock()`.
- **Nunca se publica ni se escribe en NVS con el registro bloqueado.** El callback de conexión del broker también lo bloquea, y retenerlo mientras se espera al cliente MQTT podría dejar al broker, al cliente y a la tarea central esperándose en círculo.
- Los callbacks del broker solo copian el mensaje a la bandeja (cola en PSRAM) y deciden la autenticación.
- La UI copia una instantánea en su temporizador LVGL y solo redibuja si cambia `revision`. Pide las acciones con `central_*()` y nunca publica.

Configuración necesaria para el broker (`sdkconfig.defaults`):
- `CONFIG_LIBC_NEWLIB=y`, porque ESP-IDF 6 usa picolibc por defecto y el port de Mosquitto requiere newlib.
- `CONFIG_LWIP_MAX_SOCKETS=44`: un socket por interruptor, más la escucha, el cliente interno y mDNS.

Simulador: `tools/sim_switch.py` (ver README).

### Pendiente

Ver las issues del repo y el Project "Casa inteligente". En resumen:
- panel web;
- OTA masiva;
- habitaciones, grupos, escenas y horarios;
- salud;
- copias de seguridad;
- configuración del WiFi desde la pantalla;
- prueba de carga del broker.
