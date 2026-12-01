/*
 * Registro de dispositivos de la casa (interruptores y futuros nodos).
 * C puro, sin ESP-IDF: se prueba en el PC (test/host).
 *
 * No es thread-safe: el llamador protege el acceso (ver app_main.c).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DEVICES_MAX       32
#define DEVICE_ID_LEN     17 /* MAC en hex (12) o id corto, con '\0' */
#define DEVICE_NAME_LEN   32
#define DEVICE_HOST_LEN   64

typedef enum {
    DEVICE_STATE_UNKNOWN = 0, /* descubierto, aún sin estado leído */
    DEVICE_STATE_OFF,
    DEVICE_STATE_ON,
} device_state_t;

typedef struct {
    char id[DEVICE_ID_LEN];
    char name[DEVICE_NAME_LEN];
    char host[DEVICE_HOST_LEN]; /* hostname mDNS o IP */
    uint16_t port;
    uint32_t ipv4;              /* orden de red; 0 si no se conoce */
    device_state_t state;
    uint32_t last_seen_ms;
    bool online;
} device_t;

typedef struct {
    device_t items[DEVICES_MAX];
    size_t count;
    uint32_t offline_after_ms;
    uint32_t revision;          /* sube con cada cambio visible: la UI redibuja si cambia */
} devices_t;

void devices_init(devices_t *reg, uint32_t offline_after_ms);

/*
 * Alta o actualización desde el descubrimiento (mDNS).
 * Devuelve el dispositivo, o NULL si el registro está lleno o el id no es válido.
 * name puede ser NULL o vacío: se usa el id.
 */
device_t *devices_upsert(devices_t *reg, const char *id, const char *name,
                         const char *host, uint16_t port, uint32_t ipv4, uint32_t now_ms);

device_t *devices_find(devices_t *reg, const char *id);

/* Estado recibido del dispositivo (HTTP o WebSocket). false si el id no existe. */
bool devices_set_state(devices_t *reg, const char *id, device_state_t state, uint32_t now_ms);

/* Marca fuera de línea los que no se han visto en offline_after_ms. Seguro ante desborde del contador. */
void devices_expire(devices_t *reg, uint32_t now_ms);
