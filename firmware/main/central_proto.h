/*
 * Lógica pura del protocolo plc/v1 del lado de la central (docs/protocolo.md).
 * Sin ESP-IDF (solo cJSON): se prueba en el PC, ver test/host/.
 * Los constructores devuelven la longitud escrita (sin '\0') o -1 si no cabe.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CP_ID_LEN       12
#define CP_CID_MAX      16
#define CP_TOKEN_LEN    32
#define CP_NAME_MAX     31
#define CP_ROOM_MAX     24
#define CP_CENTRAL_USER "central"

/* ------------------------------------------------------------------ temas */

typedef enum {
    CP_T_OTHER = 0,
    CP_T_STATUS,
    CP_T_INFO,
    CP_T_STATE,
    CP_T_HEALTH,
    CP_T_ACK,
    CP_T_CMD,
    CP_T_CONFIG,
    CP_T_CONFIG_REPORTED,
    CP_T_ADOPT,
    CP_T_ADOPT_REPLY,
    CP_T_GROUP_CMD,
} cp_topic_kind_t;

typedef struct {
    cp_topic_kind_t kind;
    char id[CP_ID_LEN + 1]; /* id del dispositivo (vacío en grupos u otros) */
} cp_topic_t;

/* Desmonta "plc/v1/dev/<id>/<tipo>", "plc/v1/adopt/<id>[/reply]" o "plc/v1/group/<g>/cmd". */
void cp_parse_topic(const char *topic, cp_topic_t *out);

/* ¿Puede `sender` (client id real que da el broker) publicar en este tema?
 * La central puede todo; un dispositivo solo sus propios temas de salida y su anuncio de alta. */
bool cp_sender_allowed(const char *sender, const cp_topic_t *t);

bool cp_id_valid(const char *s); /* 12 hex en minúsculas */

/* ------------------------------------------------------------------ mensajes entrantes */

typedef enum { CP_ST_UNKNOWN = 0, CP_ST_OFF, CP_ST_ON } cp_relay_t;

typedef struct {
    bool relay;
    char source[12];
} cp_state_t;

typedef struct {
    char name[CP_NAME_MAX + 1];
    char room[CP_ROOM_MAX + 1];
    char fw[16];
    char ip[16];
} cp_info_t;

typedef struct {
    uint32_t uptime_s;
    int rssi;
    uint32_t reboots;
} cp_health_t;

typedef struct {
    char cid[CP_CID_MAX + 1];
    bool ok;
    char error[24];
} cp_ack_t;

typedef struct {
    bool confirmed;               /* {"confirmed":true}: el instalador tocó la tapa */
    char name[CP_NAME_MAX + 1];   /* nombre sugerido en el anuncio */
    char fw[16];
} cp_announce_t;

/* Todas devuelven false si el JSON no es válido o falta un campo obligatorio.
 * `data` no necesita terminar en '\0'. */
bool cp_parse_state(const char *data, size_t len, cp_state_t *out);
bool cp_parse_info(const char *data, size_t len, cp_info_t *out);
bool cp_parse_health(const char *data, size_t len, cp_health_t *out);
bool cp_parse_status(const char *data, size_t len, bool *online);
bool cp_parse_ack(const char *data, size_t len, cp_ack_t *out);
bool cp_parse_announce(const char *data, size_t len, cp_announce_t *out);

/* ------------------------------------------------------------------ mensajes salientes */

typedef enum {
    CP_OP_SET,
    CP_OP_TOGGLE,
    CP_OP_IDENTIFY,
    CP_OP_REBOOT,
    CP_OP_UNADOPT,
} cp_op_t;

/* `arg`: on (0/1) para SET, segundos para IDENTIFY; se ignora en el resto. */
int cp_build_cmd(char *buf, size_t size, const char *cid, cp_op_t op, int arg);
int cp_build_adopt_confirm(char *buf, size_t size);
int cp_build_adopt_reject(char *buf, size_t size);
int cp_build_adopt_credentials(char *buf, size_t size, const char *token, const char *name, const char *room);

int cp_topic_dev(char *buf, size_t size, const char *id, const char *suffix);
int cp_topic_adopt_reply(char *buf, size_t size, const char *id);

/* ------------------------------------------------------------------ utilidades */

/* 16 bytes aleatorios -> 32 caracteres hex + '\0'. */
void cp_hex(const uint8_t *bytes, size_t n, char *out);
/* cid corto a partir de un contador: "c" + 8 hex. */
void cp_make_cid(uint32_t counter, char out[CP_CID_MAX + 1]);
/* Comparación en tiempo constante. */
bool cp_equal_ct(const uint8_t *a, const uint8_t *b, size_t n);

bool cp_name_valid(const char *s);
bool cp_room_valid(const char *s);
