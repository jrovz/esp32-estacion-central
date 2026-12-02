# Protocolo central ↔ dispositivos (v1, borrador)

Contrato entre la estación central y los dispositivos, empezando por el interruptor
[`esp32-smart-switch`](https://github.com/jrovz/esp32-smart-switch). El porqué de cada decisión está en
[arquitectura.md](arquitectura.md).

**Cambios en este contrato:** se actualiza este documento **antes** de tocar el firmware de cualquiera de los dos lados.

## 0. Resumen

- **Transporte:** MQTT 3.1.1 sobre TCP, puerto 1883. TLS en el 8883 llegará en una fase posterior.
- **Broker:** la estación central. Los dispositivos son clientes y siempre inician la conexión.
- **Mensajes:** JSON UTF-8. Las marcas de tiempo `ts` son segundos Unix; valen 0 si el dispositivo aún no tiene hora.
- **Prefijo de temas:** `plc/v1/`. Un cambio incompatible pasaría a `plc/v2/`.
- **Identificador `<id>`:** la MAC del dispositivo en hex, 12 caracteres en minúsculas, por ejemplo `a1b2c3d4e5f6`.

## 1. Encontrar la central

1. Si el dispositivo tiene un `broker` configurado (host:puerto), usa ese.
2. Si no, lo busca por mDNS: el servicio `_mqtt._tcp` con el TXT `role=plc-central`.
3. Si no lo encuentra, reintenta con espera creciente, de 1 a 60 s. **Nunca reinicia el dispositivo.**

## 2. Conexión al broker

| Campo MQTT | Dispositivo dado de alta | Dispositivo nuevo |
|---|---|---|
| Client ID | `<id>` | `<id>` |
| Usuario | `<id>` | `adopt` |
| Contraseña | token de 128 bits en hex (32 caracteres) | `adopt` |
| Keepalive | 30 s | 30 s |
| Clean session | `false` | `true` |
| Última voluntad | `plc/v1/dev/<id>/status` → `{"online":false}` (QoS 1, retenido) | — |

Nada más conectar, el dispositivo dado de alta:
1. publica `status` → `{"online":true}` (retenido);
2. publica `info` y `state` (retenidos) y `config/reported`;
3. se suscribe a `plc/v1/dev/<id>/cmd`, `plc/v1/dev/<id>/config` y `plc/v1/group/<g>/cmd` por cada grupo de su configuración.

## 3. Temas

| Tema | Sentido | QoS | Retenido | Contenido |
|---|---|---|---|---|
| `plc/v1/dev/<id>/status` | disp → | 1 | ✅ | `{"online":true}` / última voluntad `{"online":false}` |
| `plc/v1/dev/<id>/info` | disp → | 1 | ✅ | §4.1 |
| `plc/v1/dev/<id>/state` | disp → | 1 | ✅ | §4.2 |
| `plc/v1/dev/<id>/health` | disp → | 0 | — | §4.3, cada 60 s |
| `plc/v1/dev/<id>/ack` | disp → | 1 | — | §4.5 |
| `plc/v1/dev/<id>/config/reported` | disp → | 1 | ✅ | Configuración aplicada (§5) |
| `plc/v1/dev/<id>/cmd` | → disp | 1 | — | §4.4 |
| `plc/v1/dev/<id>/config` | → disp | 1 | ✅ | Configuración deseada (§5) |
| `plc/v1/group/<g>/cmd` | → disp | 1 | — | Igual que `cmd`; lo reciben todos los miembros del grupo `<g>` |
| `plc/v1/adopt/<id>` | disp nuevo → | 1 | — | §6 |
| `plc/v1/adopt/<id>/reply` | → disp nuevo | 1 | — | §6 |

`cmd` y `config` **solo los publica la central** (ver arquitectura.md §6).

## 4. Mensajes

### 4.1 `info`
```json
{"id": "a1b2c3d4e5f6", "name": "Sala", "room": "sala", "model": "plc-esp32-v2",
 "fw": "0.2.0", "api": 1, "ip": "192.168.1.40", "page": "http://plc-d4e5f6.local/"}
```
`page` es la URL de la página local. Puede no ser accesible desde la LAN si el dispositivo está en mesh.

### 4.2 `state`
```json
{"relay": true, "source": "s1", "ts": 1764600000}
```
`source` indica qué causó el último cambio:
- `boot`: arranque;
- `s1`: entrada S1;
- `button`: botón de la tapa;
- `remote`: orden MQTT;
- `local_page`: página local;
- `schedule`: horario.

### 4.3 `health`
```json
{"uptime_s": 86400, "rssi": -61, "heap_free": 180000, "reboots": 3,
 "reset_reason": "power_on", "parent": null, "ts": 1764600000}
```
`parent` es el id del nodo padre en mesh (fase 2), o `null` si el dispositivo está conectado directamente al router.

### 4.4 `cmd` (órdenes)

Todas llevan un `cid` (id de correlación, texto de hasta 16 caracteres) que vuelve en el `ack`.

| `op` | Campos | Efecto |
|---|---|---|
| `set` | `on: bool` | Enciende o apaga el relé |
| `toggle` | — | Invierte el estado del relé |
| `identify` | `seconds: int` (1–60) | Hace parpadear el LED de la tapa para localizar el equipo |
| `reboot` | — | Reinicio controlado: guarda el estado antes |
| `ota` | `url`, `version`, `sha256` | Descarga e instala el firmware (§7) |
| `unadopt` | — | Borra las credenciales y vuelve al modo de alta |

Ejemplo:
```json
{"cid": "k3f9", "op": "set", "on": true}
```

### 4.5 `ack`
```json
{"cid": "k3f9", "ok": true}
{"cid": "k3f9", "ok": false, "error": "invalid_op"}
```
Códigos de `error`:
- `invalid_json`
- `invalid_op`
- `invalid_args`
- `busy`
- `ota_failed`
- `config_rejected`

## 5. Configuración

La central publica la **configuración deseada** completa, retenida, en `config`. El dispositivo la valida
**entera**:
- si es válida, la guarda en NVS, la aplica y publica `config/reported` con el mismo `rev`;
- si es inválida, la rechaza sin cambiar nada y publica un `ack` con `config_rejected`.

```json
{
  "rev": 7,
  "name": "Sala",
  "room": "sala",
  "s1_mode": "toggle",
  "s1_debounce_ms": 50,
  "restore": "last",
  "btn_debounce_ms": 20,
  "btn_long_ms": 600,
  "screen_timeout_s": 30,
  "groups": ["planta-baja", "luces-sociales"],
  "schedules": [
    {"id": "noche", "days": "1111100", "at": "19:00", "op": "set", "on": true},
    {"id": "apagar", "days": "1111111", "at": "23:30", "op": "set", "on": false}
  ]
}
```

| Campo | Valores |
|---|---|
| `rev` | Entero creciente. Una configuración con un `rev` menor o igual al aplicado se ignora. |
| `s1_mode` | `toggle` (palanca) o `push` (pulsador) |
| `restore` | `last`, `off` u `on` |
| `s1_debounce_ms` | 10–500 |
| `btn_debounce_ms` | 5–200 |
| `btn_long_ms` | 300–3000 |
| `screen_timeout_s` | 0 (siempre encendida) – 3600 |
| `groups` | Hasta 8. Nombres de 1 a 24 caracteres en `[a-z0-9-]` |
| `schedules` | Hasta 16 |
| `schedules[].days` | Siete caracteres `0`/`1`, de lunes a domingo |
| `schedules[].at` | `HH:MM`, hora local |
| `schedules[].op` | `set` o `toggle` |

Los valores por defecto, antes de la primera configuración, salen de Kconfig, igual que ahora.

## 6. Alta (adopción)

```
 Dispositivo nuevo                       Central                      Instalador
       │ conecta con usuario "adopt"        │                              │
       │── adopt/<id> {model, fw} ─────────▶│ aparece como "pendiente" ───▶│
       │                                    │◀──── aprueba: nombre, hab. ──│
       │◀─ adopt/<id>/reply {"op":"confirm"}│                              │
       │  LED parpadea, espera la pulsación │                              │
       │◀──────────── pulsación corta en la tapa (≤ 60 s) ─────────────────│
       │── adopt/<id> {"confirmed":true} ──▶│                              │
       │◀─ reply {"op":"credentials", token, config} ─                     │
       │ guarda el token y reconecta con el usuario <id>                   │
```

- Mientras espera la confirmación, la pulsación corta **no** conmuta el relé.
- Si pasan 60 s sin pulsación, el alta se cancela y el dispositivo vuelve a anunciarse.
- La central también puede rechazar el alta: `reply {"op":"reject"}`.

## 7. OTA

1. La central guarda el `.bin` en su partición `storage` y lo sirve en `http://<central>/fw/<archivo>.bin`.
2. Envía `cmd {"op":"ota", "url", "version", "sha256"}` a **un dispositivo cada vez**.
3. El dispositivo:
   1. responde con `ack ok` al aceptar;
   2. descarga el firmware y comprueba el `sha256`;
   3. guarda el estado del relé y reinicia.
4. Al arrancar, la imagen nueva queda *pendiente de verificar*. Se marca válida cuando conecta al broker y lleva 60 s estable.
   Si no lo consigue, el bootloader vuelve a la imagen anterior.
5. La central da la actualización por buena cuando el dispositivo publica `info` con el `fw` nuevo. Solo entonces pasa al siguiente.
   Si falla, detiene toda la tanda.

## 8. Página local del interruptor (HTTP)

Es independiente de MQTT y funciona sin central.

| Ruta | Autenticación | Uso |
|---|---|---|
| `GET /` | — | Página web, con inicio de sesión |
| `GET /api/v1/info`, `GET /api/v1/state` | sesión | Igual que §4.1 y §4.2 |
| `POST /api/v1/relay` | sesión | `{"on": bool}` o `{"toggle": true}` |
| `GET` / `PUT /api/v1/config` | sesión | Mismo esquema que §5. Un `PUT` local sube el `rev`, y la central lo adopta al ver `config/reported` |
| `POST /api/v1/login` | contraseña de administración | Abre una sesión mediante cookie |

En la red de configuración (`PLC-xxxxxx`, activada con 5 s de pulsación en la tapa) se puede además configurar
la WiFi y restablecer la contraseña de administración.
