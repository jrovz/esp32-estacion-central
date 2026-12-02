# Arquitectura del sistema

Decisión tomada el 2026-12-01. Este documento explica **cómo se conecta todo y por qué**.
El detalle de los mensajes está en [protocolo.md](protocolo.md).

## 1. Objetivo

- Controlar **toda la casa desde un solo eje central**: el panel táctil y su panel web.
- Poder seguir controlando **cada interruptor por separado**, con su propia página.
- Escalar a **instalaciones grandes**: muchos interruptores, varias plantas y zonas sin buena cobertura WiFi.
- Funcionar sin nube.

## 2. Principio clave: los interruptores se conectan a la central

Cada interruptor **abre y mantiene su propia conexión** con la central. La central nunca sale a buscarlos.

Hay tres motivos:
- **Funciona igual con el WiFi del router y con mesh.** En una red mesh los nodos quedan detrás de otros nodos,
  con NAT, y no se puede abrir una conexión hacia ellos desde fuera; ellos hacia fuera sí pueden.
- **Una caída se detecta al instante,** sin estar preguntando continuamente: el broker publica el
  aviso de desconexión del cliente ("última voluntad", *Last Will*).
- **La central no tiene que saber las IP de los interruptores** ni seguirles el rastro cuando cambian.

## 3. Capas

```
 ┌────────────────────────────────────────────────────────────────────────────┐
 │ 3. Funciones  Panel táctil · Panel web · Página local de cada interruptor  │
 │               Alta · Habitaciones · Grupos · Escenas · Horarios            │
 │               Configuración en lote · OTA masiva · Salud · Copias          │
 ├────────────────────────────────────────────────────────────────────────────┤
 │ 2. Mensajes   MQTT 3.1.1 · broker en la central · JSON · temas plc/v1/...  │
 ├────────────────────────────────────────────────────────────────────────────┤
 │ 1. Red        Fase 1: WiFi del router    Fase 2: ESP-Mesh-Lite             │
 └────────────────────────────────────────────────────────────────────────────┘
```

Cada capa se puede cambiar sin tocar las demás. Pasar del router a mesh solo cambia la capa 1.

### 3.1 Red

| Fase | Red | Cuándo usarla |
|---|---|---|
| **1** | Cada interruptor se conecta al **router de la casa**. | Viviendas con buena cobertura WiFi. Es la más simple. |
| **2** | [**ESP-Mesh-Lite**](https://components.espressif.com/components/espressif/mesh_lite): los interruptores se repiten la señal entre sí y la red se reorganiza sola si un nodo cae. El nodo raíz se conecta al router. | Instalaciones grandes, varias plantas o zonas sin cobertura. |

Opciones descartadas por ahora:
- **Thread / Matter.** Necesita un *border router*, las actualizaciones por OTA son lentas y la página local es difícil de alcanzar desde el móvil.
  Queda como **integración futura** para Google Home y Apple Home: el ESP32-C6 de ambos equipos lo soporta.
- **ESP-NOW / Zigbee.** No usan IP, así que no habría página web por interruptor ni OTA por HTTP.

### 3.2 Mensajes: MQTT con la central como broker

- **Broker:** el [port de Mosquitto para ESP-IDF](https://components.espressif.com/components/espressif/mosquitto), en la central.
- **Interruptores:** usan el cliente `esp-mqtt` incluido en ESP-IDF.
- **Ventajas de MQTT aquí:**
  - Avisos de desconexión ("última voluntad") para saber al instante qué está fuera de línea.
  - **Estado retenido:** la pantalla lo muestra todo nada más arrancar.
  - Temas jerárquicos, que facilitan los grupos.
  - Es un estándar: Node-RED o un Mosquitto externo se pueden conectar sin cambiar el firmware.
- **Descubrimiento:** la central anuncia `_mqtt._tcp` por mDNS con el TXT `role=plc-central`.
  El interruptor también puede tener el host del broker configurado de forma fija.

#### Límites conocidos del broker embebido

Verificados en el código del port **`espressif/mosquitto` 2.0.20~9** (julio de 2026).

> **Ojo con la versión.** En el registro, la "2.0.28" es la versión **más antigua** (2024) y no tiene
> autenticación; las nuevas se numeran `2.0.20~N`. Un rango como `^2.0` elegiría la 2.0.28, así que
> la dependencia se fija exacta: `espressif/mosquitto: "2.0.20~9"`.

| Límite | Consecuencia | Plan |
|---|---|---|
| Autentica cada conexión (`handle_connect_cb` recibe usuario y contraseña), pero **no tiene ACL por tema** | Un interruptor autenticado podría publicar órdenes para otro | Riesgo aceptado en v1, porque solo se aceptan dispositivos dados de alta. Ver §6 |
| El callback de mensajes (`handle_message_cb`) **solo observa**: no puede descartar un mensaje | La central no puede impedir una publicación indebida, solo detectarla | Detección y revocación del token (§6) |
| **No avisa cuando un cliente se desconecta** | La central no se entera de una caída por el broker | El cliente interno de la central se suscribe a `dev/+/status` para recibir la última voluntad; respaldo: 3 periodos de `health` sin señales |
| Espressif lo ha probado a largo plazo **con 5 clientes** | No hay garantía publicada para decenas de clientes | Issue de **prueba de carga** con clientes simulados desde el PC antes de instalaciones grandes |
| Usa unos ~4 KB de heap por cliente | Con 32 MB de PSRAM, la memoria no es el límite | — |

**Escape para instalaciones muy grandes:** como el protocolo es MQTT estándar, el broker puede pasar a un
Mosquitto completo en un mini-PC o una Raspberry Pi, con ACL y más capacidad. La central pasaría a ser un cliente más,
con privilegios de administración, y el firmware de los interruptores no cambiaría.

## 4. Funciones (capa 3)

### Tres formas de controlar

| Interfaz | Dónde vive | Alcance | Sin central |
|---|---|---|---|
| **Panel táctil** | Pantalla de la central | Toda la casa | — |
| **Panel web** | Servidor HTTP de la central, desde el móvil o el PC | Toda la casa | — |
| **Página local** | Servidor HTTP de cada interruptor | Ese interruptor: estado, encendido, configuración y diagnóstico | ✅ funciona |

Cómo llegar a la página local:
- **Fase 1 (router):** por la IP del interruptor o por `plc-xxxxxx.local`. El panel enlaza a ella.
- **Fase 2 (mesh), o durante la instalación:** el nodo puede estar detrás de NAT. Se entra a la
  red de configuración del propio interruptor: se mantiene pulsado el botón de la tapa 5 s y aparece la red `PLC-xxxxxx`.

### Gestión de la instalación

- **Alta (adopción).** Un interruptor nuevo aparece en la central como *pendiente* y el instalador lo aprueba.
  Hace falta presencia física para confirmar (§6). En el alta, la central le asigna nombre, habitación y credenciales.
  - *Por validar:* que la central le pase también la WiFi por BLE (el C6 de la central lo soporta con `esp_hosted`).
    Así no habría que configurar ningún interruptor a mano.
- **Configuración remota y en lote.** El modo de S1, el estado tras un corte de luz, los tiempos de debounce y de pulsación larga, y
  la pantalla pasan de Kconfig a una configuración en NVS editable en caliente. Se edita uno a uno o en grupo.
- **Habitaciones y grupos.** Un grupo es un tema MQTT al que se suscriben sus miembros, así que todos
  conmutan a la vez con un solo mensaje.
- **Escenas.** Las ejecuta la central: una escena son varias órdenes a dispositivos o grupos.
- **Horarios.** La central los define y **se copian a cada interruptor afectado**, que los ejecuta con su propia hora.
  Así siguen funcionando aunque la central esté apagada. La hora llega por SNTP: la central sirve la hora a los
  interruptores y la toma de internet.
- **OTA masiva.** La central guarda el firmware en su partición `storage` y lo sirve por HTTP. Ordena actualizar
  **un interruptor cada vez** y solo pasa al siguiente cuando el anterior vuelve en línea con la versión nueva.
  Si un interruptor falla, se detiene, y ese interruptor vuelve solo a su versión anterior con el rollback.
- **Salud.** Para cada interruptor: en línea, señal WiFi, tiempo encendido, versión, reinicios con su motivo y, en mesh, el nodo padre.
- **Copias de seguridad.** Exportar e importar toda la configuración: dispositivos, habitaciones, grupos, escenas y horarios.

## 5. Reglas que no cambian

1. **Cada interruptor es autónomo.** S1 y el botón de la tapa actúan en local siempre, con o sin red y con o sin central.
2. **La falta de red nunca reinicia el interruptor,** porque un reinicio suelta el relé. Reconecta con espera creciente.
3. **Solo la tarea de control mueve el relé.** La red, la página local y los horarios publican órdenes en su cola.
4. **Una configuración inválida se rechaza entera** y se mantiene la anterior.
5. **Una actualización OTA reinicia el interruptor,** y la luz se apaga ~1 s. El estado se guarda antes y se restaura al volver.
   La central puede programar las actualizaciones para horas sin uso.

## 6. Seguridad (v1)

| Elemento | Medida |
|---|---|
| Acceso al broker | Usuario = id del interruptor; contraseña = token de 128 bits emitido en el alta. La central guarda **solo el SHA-256 del token** y rechaza en `handle_connect_cb` cualquier id desconocido o con token incorrecto (comparación en tiempo constante). |
| Suplantación de client id | MQTT expulsa la sesión anterior cuando llega otra con el mismo client id. La central rechaza el usuario `adopt` con el id de un dispositivo dado de alta que esté **en línea**, para que nadie pueda expulsarlo. |
| Datos de los dispositivos | La central solo acepta un mensaje sobre `dev/X/...` si lo publicó el cliente X: lee el remitente real que da `handle_message_cb`. |
| Interruptores sin alta | Se conectan con un usuario de **adopción** que solo sirve para anunciarse. La central ignora cualquier otra cosa que publique ese usuario. |
| Confirmación del alta | Tras aprobar en el panel, el instalador pulsa el botón de la tapa del interruptor en menos de 60 s. Eso impide que un equipo ajeno de la red se dé de alta solo. |
| Página local | Contraseña de administración propia, guardada en NVS como hash. Se puede restablecer desde la red de configuración (presencia física). |
| Panel web de la central | Usuario y contraseña. |
| Transporte | En v1 el tráfico va en claro dentro de la LAN (**riesgo aceptado**). La fase siguiente es TLS: el port lo soporta con esp-tls y la central haría de autoridad de certificación. |
| Sin ACL por tema | **Detección, no prevención.** `handle_message_cb` recibe el id real del cliente que publica. Si un interruptor publica fuera de `plc/v1/dev/<su id>/` (salvo `cmd` y `config`, que son solo de la central), la central registra el incidente y revoca su token. La prevención real llega con un broker externo con ACL, o con un *hook* de autorización por tema si el port lo incorpora. |
