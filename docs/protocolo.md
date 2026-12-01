# Protocolo central ↔ dispositivos (v1, borrador)

Contrato entre la estación central y los dispositivos de la casa, empezando por el interruptor
[`esp32-smart-switch`](https://github.com/jrovz/esp32-smart-switch). Todo ocurre en la red local:
no hay nube ni broker intermedio.

## Principios

- **Cada dispositivo es autónomo.** El interruptor sigue funcionando con S1 y su botón aunque la central esté apagada.
  La central es un mando más, no un punto único de fallo.
- **Descubrimiento automático** por mDNS: no hay que dar de alta direcciones IP a mano.
- **JSON sobre HTTP y WebSocket**, porque ESP-IDF trae `esp_http_server`, con soporte de WebSocket, y es fácil de depurar con `curl`.
- **Versionado** con el prefijo `/api/v1`. Los cambios incompatibles suben a `v2`.

## 1. Descubrimiento (mDNS / DNS-SD)

Cada dispositivo anuncia:

| Campo | Valor |
|---|---|
| Servicio | `_plcswitch._tcp` |
| Puerto | `80` |
| Hostname | `plc-<últimos 6 hex de la MAC>.local` |
| TXT `id` | MAC en hex, 12 caracteres en minúsculas. Es el identificador estable. |
| TXT `name` | Nombre legible: "Sala", "Cocina"... Lo edita el usuario. |
| TXT `model` | `plc-esp32-v2` |
| TXT `fw` | Versión del firmware, por ejemplo `0.2.0` |
| TXT `api` | `1` |

La central consulta el servicio periódicamente (15 s por defecto) y marca **fuera de línea**
los dispositivos que no responden en 45 s.

## 2. API HTTP

Las respuestas son `application/json`. Los errores usan códigos HTTP con el cuerpo `{"error": "<mensaje>"}`.

### `GET /api/v1/info`
```json
{"id": "a1b2c3d4e5f6", "name": "Sala", "model": "plc-esp32-v2", "fw": "0.2.0", "api": 1}
```

### `GET /api/v1/state`
```json
{"relay": true, "source": "s1", "uptime_s": 3600}
```
`source` indica qué causó el último cambio: `boot`, `s1`, `button` o `remote`.

### `POST /api/v1/relay` (requiere token)
Cuerpo, una de estas formas:
```json
{"on": true}
{"toggle": true}
```
Responde con el mismo objeto que `GET /api/v1/state`.

## 3. WebSocket `GET /api/v1/ws`

Canal de eventos en tiempo real para que el panel no tenga que preguntar continuamente.

- **Dispositivo → central:** en cada cambio, y una vez al conectar:
  ```json
  {"type": "state", "relay": true, "source": "button"}
  ```
- **Central → dispositivo:** requiere haberse autenticado.
  ```json
  {"type": "auth", "token": "<token>"}
  {"type": "set", "on": false}
  {"type": "toggle"}
  ```

## 4. Seguridad (v1)

- Las operaciones que **escriben** (`POST /api/v1/relay`, y `set` o `toggle` por WebSocket) exigen
  la cabecera `Authorization: Bearer <token>`, o un mensaje `auth` previo en el WebSocket.
- El token es aleatorio, de 128 bits, y se genera en el **emparejamiento**: la central lo
  propone y el dispositivo lo guarda en NVS. El flujo concreto de emparejamiento está por definir.
- Las lecturas (`info`, `state`, eventos) son abiertas en la LAN.
- **Pendiente:** TLS. En la v1 el tráfico va en claro dentro de la red local; queda registrado
  como riesgo aceptado hasta tener gestión de certificados.

## 5. Evolución prevista

- **MQTT** opcional, con la central como broker, si el número de dispositivos lo justifica.
- **Matter sobre WiFi o Thread:** el ESP32-C6 de ambos equipos lo soporta. Integrarlo permitiría
  usar Google Home o Apple Home sin perder el panel propio.
