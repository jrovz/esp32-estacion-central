/*
 * Registro de dispositivos de la casa: dados de alta, pendientes de alta y su estado en vivo.
 * C puro, sin ESP-IDF: se prueba en el PC (test/host).
 *
 * No es thread-safe: el llamador protege el acceso con app_devices_lock().
 * Las funciones on_* reciben datos YA verificados (el remitente es el propio dispositivo).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DEVICES_MAX     32
#define DEVICE_ID_LEN   13 /* 12 hex + '\0' */
#define DEVICE_NAME_LEN 32
#define DEVICE_ROOM_LEN 25
#define DEVICE_HASH_LEN 32 /* SHA-256 del token */

typedef enum {
    DEVICE_STATE_UNKNOWN = 0,
    DEVICE_STATE_OFF,
    DEVICE_STATE_ON,
} device_state_t;

typedef enum {
    ADOPT_NONE = 0,     /* sin alta en curso */
    ADOPT_WAIT_BUTTON,  /* la central aprobó: esperando la pulsación en la tapa */
    ADOPT_DONE,         /* credenciales enviadas */
    ADOPT_TIMEOUT,      /* no se tocó la tapa a tiempo (la UI lo muestra) */
} adopt_phase_t;

typedef enum {
    CMD_IDLE = 0,
    CMD_SENT,           /* esperando el ack */
    CMD_OK,
    CMD_FAILED,         /* ack con error */
    CMD_NO_RESPONSE,    /* sin ack a tiempo */
} cmd_status_t;

typedef struct {
    char id[DEVICE_ID_LEN];
    char name[DEVICE_NAME_LEN];
    char room[DEVICE_ROOM_LEN];
    char fw[16];
    char ip[16];
    char source[12];         /* origen del último cambio: s1, button, remote... */

    bool adopted;            /* tiene token (su hash) */
    bool pending;            /* se anunció sin alta */
    bool revoked;            /* token revocado por publicar fuera de sus temas */
    bool online;
    device_state_t state;

    int8_t rssi;
    uint32_t uptime_s;
    uint32_t reboots;
    uint32_t last_seen_ms;

    uint8_t token_hash[DEVICE_HASH_LEN];

    bool adopt_session;      /* conectado con el usuario "adopt": solo puede anunciarse */

    adopt_phase_t adopt_phase;
    uint32_t adopt_deadline_ms;
    char adopt_name[DEVICE_NAME_LEN]; /* lo que pidió el instalador al aprobar */
    char adopt_room[DEVICE_ROOM_LEN];

    cmd_status_t cmd_status;
    char cmd_cid[17];
    char cmd_error[24];
    uint32_t cmd_deadline_ms;
} device_t;

typedef struct {
    device_t items[DEVICES_MAX];
    size_t count;
    uint32_t offline_after_ms;   /* sin señales: fuera de línea (3 periodos de health) */
    uint32_t pending_ttl_ms;     /* un pendiente que deja de anunciarse desaparece */
    uint32_t revision;           /* sube con cada cambio visible: la UI redibuja si cambia */
} devices_t;

void devices_init(devices_t *reg, uint32_t offline_after_ms, uint32_t pending_ttl_ms);

device_t *devices_find(devices_t *reg, const char *id);
const device_t *devices_find_const(const devices_t *reg, const char *id);

/* Carga desde NVS al arrancar. NULL si está lleno o el id no es válido. */
device_t *devices_load_adopted(devices_t *reg, const char *id, const char *name, const char *room,
                               const uint8_t hash[DEVICE_HASH_LEN]);

/* ---- datos verificados de los dispositivos ---- */

/* Anuncio de alta: crea o refresca un pendiente. Un dispositivo con alta que se anuncia perdió
 * su token: también pasa a pendiente (sin borrar su alta hasta que se complete una nueva). */
device_t *devices_on_announce(devices_t *reg, const char *id, const char *suggested_name, uint32_t now_ms);
void devices_on_status(devices_t *reg, const char *id, bool online, uint32_t now_ms);
void devices_on_info(devices_t *reg, const char *id, const char *name, const char *room,
                     const char *fw, const char *ip, uint32_t now_ms);
void devices_on_state(devices_t *reg, const char *id, bool on, const char *source, uint32_t now_ms);
void devices_on_health(devices_t *reg, const char *id, int rssi, uint32_t uptime_s, uint32_t reboots,
                       uint32_t now_ms);

/* ---- autenticación ---- */

/* ¿Coincide el hash del token? Comparación en tiempo constante. */
bool devices_check_token(const devices_t *reg, const char *id, const uint8_t hash[DEVICE_HASH_LEN]);
/* ¿Se puede aceptar el usuario "adopt" con este client id? No, si el id tiene alta y está en
 * línea: MQTT expulsaría su sesión (suplantación de client id). */
bool devices_adopt_login_allowed(const devices_t *reg, const char *id);

/* El broker aceptó la conexión de `id`: con token (via_adopt = false) o como "adopt". */
void devices_mark_session(devices_t *reg, const char *id, bool via_adopt);
/* ¿Se aceptan datos en vivo (state, info...) de este id? No si su sesión es de adopción. */
bool devices_accepts_live_data(const devices_t *reg, const char *id);

/* ---- alta ---- */

bool devices_adopt_begin(devices_t *reg, const char *id, const char *name, const char *room,
                         uint32_t now_ms, uint32_t window_ms);
/* La tapa se tocó: true si había un alta esperando y aún estaba en plazo. */
bool devices_adopt_confirmed(devices_t *reg, const char *id, uint32_t now_ms);
/* Completa el alta con el nombre y la habitación pedidos en devices_adopt_begin. */
bool devices_adopt_complete(devices_t *reg, const char *id, const uint8_t hash[DEVICE_HASH_LEN]);
void devices_remove(devices_t *reg, const char *id);
void devices_revoke(devices_t *reg, const char *id);

/* ---- órdenes ---- */

void devices_cmd_sent(devices_t *reg, const char *id, const char *cid, uint32_t now_ms, uint32_t timeout_ms);
/* Busca la orden por cid. false si no corresponde a ninguna en curso. */
bool devices_cmd_ack(devices_t *reg, const char *id, const char *cid, bool ok, const char *error);

/* ---- mantenimiento periódico ---- */

/* Caducidades: fuera de línea, pendientes que desaparecen, altas y órdenes sin respuesta. */
void devices_tick(devices_t *reg, uint32_t now_ms);
