#include "central_proto.h"

#include <stdio.h>
#include <string.h>

#include "cJSON.h"

#define PARSE_MAX 1024

static size_t bounded_len(const char *s, size_t max)
{
    size_t n = 0;
    while (n < max && s[n] != '\0') {
        n++;
    }
    return n;
}

static void copy_str(char *dst, size_t size, const char *src)
{
    size_t n = bounded_len(src, size - 1);
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static int fit(int n, size_t size)
{
    return (n < 0 || (size_t)n >= size) ? -1 : n;
}

static cJSON *parse_obj(const char *data, size_t len)
{
    if (!data || len == 0 || len > PARSE_MAX) {
        return NULL;
    }
    cJSON *root = cJSON_ParseWithLength(data, len);
    if (!cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return NULL;
    }
    return root;
}

static const char *get_str(const cJSON *o, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsString(v) ? v->valuestring : NULL;
}

static bool get_u32(const cJSON *o, const char *key, uint32_t *out)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    if (!cJSON_IsNumber(v) || v->valuedouble < 0 || v->valuedouble > 4294967295.0) {
        return false;
    }
    *out = (uint32_t)v->valuedouble;
    return true;
}

static int print_obj(cJSON *root, char *buf, size_t size)
{
    if (!root || size == 0 || size > INT32_MAX) {
        cJSON_Delete(root);
        return -1;
    }
    bool ok = cJSON_PrintPreallocated(root, buf, (int)size, false);
    cJSON_Delete(root);
    if (!ok) {
        return -1;
    }
    size_t n = bounded_len(buf, size);
    return n < size ? (int)n : -1;
}

/* ------------------------------------------------------------------ temas */

bool cp_id_valid(const char *s)
{
    if (!s || bounded_len(s, CP_ID_LEN + 1) != CP_ID_LEN) {
        return false;
    }
    for (size_t i = 0; i < CP_ID_LEN; i++) {
        char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            return false;
        }
    }
    return true;
}

/* Copia el segmento [start, '/' o fin) si mide exactamente CP_ID_LEN y es un id válido. */
static const char *take_id(const char *p, char out[CP_ID_LEN + 1])
{
    const char *slash = strchr(p, '/');
    size_t n = slash ? (size_t)(slash - p) : strlen(p);
    if (n != CP_ID_LEN) {
        return NULL;
    }
    memcpy(out, p, CP_ID_LEN);
    out[CP_ID_LEN] = '\0';
    if (!cp_id_valid(out)) {
        out[0] = '\0';
        return NULL;
    }
    return p + n; /* apunta a '/' o al final */
}

void cp_parse_topic(const char *topic, cp_topic_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!topic) {
        return;
    }
    static const char DEV[] = "plc/v1/dev/";
    static const char ADOPT[] = "plc/v1/adopt/";
    static const char GROUP[] = "plc/v1/group/";

    if (strncmp(topic, DEV, sizeof(DEV) - 1) == 0) {
        const char *rest = take_id(topic + sizeof(DEV) - 1, out->id);
        if (!rest || *rest != '/') {
            out->id[0] = '\0';
            return;
        }
        rest++;
        static const struct { const char *s; cp_topic_kind_t k; } kinds[] = {
            {"status", CP_T_STATUS}, {"info", CP_T_INFO}, {"state", CP_T_STATE},
            {"health", CP_T_HEALTH}, {"ack", CP_T_ACK}, {"cmd", CP_T_CMD},
            {"config", CP_T_CONFIG}, {"config/reported", CP_T_CONFIG_REPORTED},
        };
        for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++) {
            if (strcmp(rest, kinds[i].s) == 0) {
                out->kind = kinds[i].k;
                return;
            }
        }
        out->id[0] = '\0';
    } else if (strncmp(topic, ADOPT, sizeof(ADOPT) - 1) == 0) {
        const char *rest = take_id(topic + sizeof(ADOPT) - 1, out->id);
        if (rest && *rest == '\0') {
            out->kind = CP_T_ADOPT;
        } else if (rest && strcmp(rest, "/reply") == 0) {
            out->kind = CP_T_ADOPT_REPLY;
        } else {
            out->id[0] = '\0';
        }
    } else if (strncmp(topic, GROUP, sizeof(GROUP) - 1) == 0) {
        const char *g = topic + sizeof(GROUP) - 1;
        const char *slash = strchr(g, '/');
        if (slash && slash != g && strcmp(slash, "/cmd") == 0) {
            out->kind = CP_T_GROUP_CMD;
        }
    }
}

bool cp_sender_allowed(const char *sender, const cp_topic_t *t)
{
    if (!sender) {
        return false;
    }
    if (strcmp(sender, CP_CENTRAL_USER) == 0) {
        return true;
    }
    if (!cp_id_valid(sender) || strcmp(sender, t->id) != 0) {
        return false; /* temas ajenos, grupos y temas desconocidos */
    }
    switch (t->kind) {
    case CP_T_STATUS:
    case CP_T_INFO:
    case CP_T_STATE:
    case CP_T_HEALTH:
    case CP_T_ACK:
    case CP_T_CONFIG_REPORTED:
    case CP_T_ADOPT:
        return true;
    default:
        return false; /* cmd, config y adopt/reply son solo de la central */
    }
}

/* ------------------------------------------------------------------ mensajes entrantes */

bool cp_parse_state(const char *data, size_t len, cp_state_t *out)
{
    memset(out, 0, sizeof(*out));
    cJSON *o = parse_obj(data, len);
    if (!o) {
        return false;
    }
    const cJSON *relay = cJSON_GetObjectItemCaseSensitive(o, "relay");
    const char *src = get_str(o, "source");
    bool ok = cJSON_IsBool(relay);
    if (ok) {
        out->relay = cJSON_IsTrue(relay);
        copy_str(out->source, sizeof(out->source), src ? src : "");
    }
    cJSON_Delete(o);
    return ok;
}

bool cp_parse_info(const char *data, size_t len, cp_info_t *out)
{
    memset(out, 0, sizeof(*out));
    cJSON *o = parse_obj(data, len);
    if (!o) {
        return false;
    }
    const char *name = get_str(o, "name");
    const char *room = get_str(o, "room");
    const char *fw = get_str(o, "fw");
    const char *ip = get_str(o, "ip");
    bool ok = name && cp_name_valid(name);
    if (ok) {
        copy_str(out->name, sizeof(out->name), name);
        copy_str(out->room, sizeof(out->room), (room && cp_room_valid(room)) ? room : "");
        copy_str(out->fw, sizeof(out->fw), fw ? fw : "");
        copy_str(out->ip, sizeof(out->ip), ip ? ip : "");
    }
    cJSON_Delete(o);
    return ok;
}

bool cp_parse_health(const char *data, size_t len, cp_health_t *out)
{
    memset(out, 0, sizeof(*out));
    cJSON *o = parse_obj(data, len);
    if (!o) {
        return false;
    }
    const cJSON *rssi = cJSON_GetObjectItemCaseSensitive(o, "rssi");
    bool ok = get_u32(o, "uptime_s", &out->uptime_s) && cJSON_IsNumber(rssi);
    if (ok) {
        out->rssi = (int)rssi->valuedouble;
        get_u32(o, "reboots", &out->reboots); /* opcional */
    }
    cJSON_Delete(o);
    return ok;
}

bool cp_parse_status(const char *data, size_t len, bool *online)
{
    cJSON *o = parse_obj(data, len);
    if (!o) {
        return false;
    }
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, "online");
    bool ok = cJSON_IsBool(v);
    if (ok) {
        *online = cJSON_IsTrue(v);
    }
    cJSON_Delete(o);
    return ok;
}

bool cp_parse_ack(const char *data, size_t len, cp_ack_t *out)
{
    memset(out, 0, sizeof(*out));
    cJSON *o = parse_obj(data, len);
    if (!o) {
        return false;
    }
    const char *cid = get_str(o, "cid");
    const cJSON *okv = cJSON_GetObjectItemCaseSensitive(o, "ok");
    const char *err = get_str(o, "error");
    bool ok = cid && cJSON_IsBool(okv);
    if (ok) {
        copy_str(out->cid, sizeof(out->cid), cid);
        out->ok = cJSON_IsTrue(okv);
        copy_str(out->error, sizeof(out->error), err ? err : "");
    }
    cJSON_Delete(o);
    return ok;
}

bool cp_parse_announce(const char *data, size_t len, cp_announce_t *out)
{
    memset(out, 0, sizeof(*out));
    cJSON *o = parse_obj(data, len);
    if (!o) {
        return false;
    }
    const cJSON *conf = cJSON_GetObjectItemCaseSensitive(o, "confirmed");
    out->confirmed = cJSON_IsTrue(conf);
    const char *name = get_str(o, "name");
    const char *fw = get_str(o, "fw");
    copy_str(out->name, sizeof(out->name), (name && cp_name_valid(name)) ? name : "");
    copy_str(out->fw, sizeof(out->fw), fw ? fw : "");
    /* Un anuncio debe traer el modelo; una confirmación, confirmed:true. */
    bool ok = out->confirmed || get_str(o, "model") != NULL;
    cJSON_Delete(o);
    return ok;
}

/* ------------------------------------------------------------------ mensajes salientes */

int cp_build_cmd(char *buf, size_t size, const char *cid, cp_op_t op, int arg)
{
    switch (op) {
    case CP_OP_SET:
        return fit(snprintf(buf, size, "{\"cid\":\"%s\",\"op\":\"set\",\"on\":%s}", cid, arg ? "true" : "false"), size);
    case CP_OP_TOGGLE:
        return fit(snprintf(buf, size, "{\"cid\":\"%s\",\"op\":\"toggle\"}", cid), size);
    case CP_OP_IDENTIFY:
        if (arg < 1 || arg > 60) {
            return -1;
        }
        return fit(snprintf(buf, size, "{\"cid\":\"%s\",\"op\":\"identify\",\"seconds\":%d}", cid, arg), size);
    case CP_OP_REBOOT:
        return fit(snprintf(buf, size, "{\"cid\":\"%s\",\"op\":\"reboot\"}", cid), size);
    case CP_OP_UNADOPT:
        return fit(snprintf(buf, size, "{\"cid\":\"%s\",\"op\":\"unadopt\"}", cid), size);
    }
    return -1;
}

int cp_build_adopt_confirm(char *buf, size_t size)
{
    return fit(snprintf(buf, size, "{\"op\":\"confirm\"}"), size);
}

int cp_build_adopt_reject(char *buf, size_t size)
{
    return fit(snprintf(buf, size, "{\"op\":\"reject\"}"), size);
}

int cp_build_adopt_credentials(char *buf, size_t size, const char *token, const char *name, const char *room)
{
    cJSON *o = cJSON_CreateObject();
    if (!o) {
        return -1;
    }
    cJSON_AddStringToObject(o, "op", "credentials");
    cJSON_AddStringToObject(o, "token", token);
    if (name && name[0]) {
        cJSON_AddStringToObject(o, "name", name);
    }
    if (room && room[0]) {
        cJSON_AddStringToObject(o, "room", room);
    }
    return print_obj(o, buf, size);
}

int cp_topic_dev(char *buf, size_t size, const char *id, const char *suffix)
{
    return fit(snprintf(buf, size, "plc/v1/dev/%s/%s", id, suffix), size);
}

int cp_topic_adopt_reply(char *buf, size_t size, const char *id)
{
    return fit(snprintf(buf, size, "plc/v1/adopt/%s/reply", id), size);
}

/* ------------------------------------------------------------------ utilidades */

void cp_hex(const uint8_t *bytes, size_t n, char *out)
{
    static const char H[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        out[2 * i] = H[bytes[i] >> 4];
        out[2 * i + 1] = H[bytes[i] & 0x0f];
    }
    out[2 * n] = '\0';
}

void cp_make_cid(uint32_t counter, char out[CP_CID_MAX + 1])
{
    snprintf(out, CP_CID_MAX + 1, "c%08x", (unsigned)counter);
}

bool cp_equal_ct(const uint8_t *a, const uint8_t *b, size_t n)
{
    uint8_t diff = 0;
    for (size_t i = 0; i < n; i++) {
        diff |= a[i] ^ b[i];
    }
    return diff == 0;
}

bool cp_name_valid(const char *s)
{
    if (!s) {
        return false;
    }
    size_t n = bounded_len(s, CP_NAME_MAX + 1);
    if (n == 0 || n > CP_NAME_MAX) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20 || c == 0x7f) {
            return false;
        }
    }
    return true;
}

bool cp_room_valid(const char *s)
{
    if (!s) {
        return false;
    }
    size_t n = bounded_len(s, CP_ROOM_MAX + 1);
    if (n > CP_ROOM_MAX) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) {
            return false;
        }
    }
    return true;
}
