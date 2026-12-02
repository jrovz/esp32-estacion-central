#include "devices.h"

#include <string.h>

/* strnlen no es C11 estándar: versión propia para compilar igual en el PC y en ESP-IDF. */
static size_t bounded_len(const char *s, size_t max)
{
    size_t n = 0;
    while (n < max && s[n] != '\0') {
        n++;
    }
    return n;
}

static void copy_str(char *dst, size_t dst_len, const char *src)
{
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t n = bounded_len(src, dst_len - 1);
    memcpy(dst, src, n);
    dst[n] = '\0';
}

/* Copia y avisa si cambió. */
static bool update_str(char *dst, size_t dst_len, const char *src)
{
    char tmp[64];
    copy_str(tmp, dst_len < sizeof(tmp) ? dst_len : sizeof(tmp), src);
    if (strcmp(dst, tmp) == 0) {
        return false;
    }
    copy_str(dst, dst_len, tmp);
    return true;
}

static bool id_valid(const char *id)
{
    if (!id || bounded_len(id, DEVICE_ID_LEN) != DEVICE_ID_LEN - 1) {
        return false;
    }
    for (size_t i = 0; i < DEVICE_ID_LEN - 1; i++) {
        char c = id[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            return false;
        }
    }
    return true;
}

static bool expired(uint32_t now_ms, uint32_t deadline_ms)
{
    return (int32_t)(now_ms - deadline_ms) >= 0;
}

static device_t *create(devices_t *reg, const char *id)
{
    if (!id_valid(id) || reg->count >= DEVICES_MAX) {
        return NULL;
    }
    device_t *d = &reg->items[reg->count++];
    memset(d, 0, sizeof(*d));
    copy_str(d->id, sizeof(d->id), id);
    copy_str(d->name, sizeof(d->name), id);
    reg->revision++;
    return d;
}

/* Marca vivo un dispositivo con alta (solo esos tienen estado en vivo). */
static void seen(devices_t *reg, device_t *d, uint32_t now_ms)
{
    d->last_seen_ms = now_ms;
    if (!d->online) {
        d->online = true;
        reg->revision++;
    }
}

void devices_init(devices_t *reg, uint32_t offline_after_ms, uint32_t pending_ttl_ms)
{
    memset(reg, 0, sizeof(*reg));
    reg->offline_after_ms = offline_after_ms;
    reg->pending_ttl_ms = pending_ttl_ms;
}

device_t *devices_find(devices_t *reg, const char *id)
{
    return (device_t *)devices_find_const(reg, id);
}

const device_t *devices_find_const(const devices_t *reg, const char *id)
{
    if (!id) {
        return NULL;
    }
    for (size_t i = 0; i < reg->count; i++) {
        if (strncmp(reg->items[i].id, id, DEVICE_ID_LEN) == 0) {
            return &reg->items[i];
        }
    }
    return NULL;
}

device_t *devices_load_adopted(devices_t *reg, const char *id, const char *name, const char *room,
                               const uint8_t hash[DEVICE_HASH_LEN])
{
    device_t *d = devices_find(reg, id);
    if (!d) {
        d = create(reg, id);
    }
    if (!d) {
        return NULL;
    }
    copy_str(d->name, sizeof(d->name), (name && name[0]) ? name : id);
    copy_str(d->room, sizeof(d->room), room);
    memcpy(d->token_hash, hash, DEVICE_HASH_LEN);
    d->adopted = true;
    reg->revision++;
    return d;
}

/* ------------------------------------------------------------------ datos de los dispositivos */

device_t *devices_on_announce(devices_t *reg, const char *id, const char *suggested_name, uint32_t now_ms)
{
    device_t *d = devices_find(reg, id);
    if (!d) {
        d = create(reg, id);
        if (!d) {
            return NULL;
        }
        if (suggested_name && suggested_name[0]) {
            copy_str(d->name, sizeof(d->name), suggested_name);
        }
    }
    if (!d->pending) {
        d->pending = true;
        reg->revision++;
    }
    d->last_seen_ms = now_ms; /* para la caducidad del pendiente */
    return d;
}

void devices_on_status(devices_t *reg, const char *id, bool online, uint32_t now_ms)
{
    device_t *d = devices_find(reg, id);
    if (!d || !d->adopted || d->adopt_session) {
        return;
    }
    if (online) {
        if (d->pending) {
            d->pending = false; /* volvió con su token: ya no espera un alta nueva */
            reg->revision++;
        }
        seen(reg, d, now_ms);
    } else if (d->online) {
        d->online = false;
        d->state = DEVICE_STATE_UNKNOWN;
        reg->revision++;
    }
}

void devices_on_info(devices_t *reg, const char *id, const char *name, const char *room,
                     const char *fw, const char *ip, uint32_t now_ms)
{
    device_t *d = devices_find(reg, id);
    if (!d || !d->adopted || d->adopt_session) {
        return;
    }
    bool changed = false;
    /* El nombre y la habitación los decide la central en el alta; se aceptan los del dispositivo
     * solo como información si la central aún no tiene uno propio (nombre = id). */
    if (strcmp(d->name, d->id) == 0 && name && name[0]) {
        changed |= update_str(d->name, sizeof(d->name), name);
    }
    if (!d->room[0] && room && room[0]) {
        changed |= update_str(d->room, sizeof(d->room), room);
    }
    changed |= update_str(d->fw, sizeof(d->fw), fw);
    changed |= update_str(d->ip, sizeof(d->ip), ip);
    if (changed) {
        reg->revision++;
    }
    seen(reg, d, now_ms);
}

void devices_on_state(devices_t *reg, const char *id, bool on, const char *source, uint32_t now_ms)
{
    device_t *d = devices_find(reg, id);
    if (!d || !d->adopted || d->adopt_session) {
        return;
    }
    device_state_t st = on ? DEVICE_STATE_ON : DEVICE_STATE_OFF;
    bool changed = d->state != st;
    d->state = st;
    changed |= update_str(d->source, sizeof(d->source), source);
    if (changed) {
        reg->revision++;
    }
    seen(reg, d, now_ms);
}

void devices_on_health(devices_t *reg, const char *id, int rssi, uint32_t uptime_s, uint32_t reboots,
                       uint32_t now_ms)
{
    device_t *d = devices_find(reg, id);
    if (!d || !d->adopted || d->adopt_session) {
        return;
    }
    int8_t r = (int8_t)(rssi < -127 ? -127 : (rssi > 0 ? 0 : rssi));
    if (d->rssi != r || d->reboots != reboots) {
        reg->revision++;
    }
    d->rssi = r;
    d->uptime_s = uptime_s;
    d->reboots = reboots;
    seen(reg, d, now_ms);
}

/* ------------------------------------------------------------------ autenticación */

bool devices_check_token(const devices_t *reg, const char *id, const uint8_t hash[DEVICE_HASH_LEN])
{
    const device_t *d = devices_find_const(reg, id);
    if (!d || !d->adopted) {
        return false;
    }
    uint8_t diff = 0;
    for (size_t i = 0; i < DEVICE_HASH_LEN; i++) {
        diff |= d->token_hash[i] ^ hash[i];
    }
    return diff == 0;
}

bool devices_adopt_login_allowed(const devices_t *reg, const char *id)
{
    if (!id_valid(id)) {
        return false;
    }
    const device_t *d = devices_find_const(reg, id);
    return !(d && d->adopted && d->online);
}

/* ------------------------------------------------------------------ alta */

void devices_mark_session(devices_t *reg, const char *id, bool via_adopt)
{
    device_t *d = devices_find(reg, id);
    if (d) {
        d->adopt_session = via_adopt;
    }
}

bool devices_accepts_live_data(const devices_t *reg, const char *id)
{
    const device_t *d = devices_find_const(reg, id);
    return d && d->adopted && !d->adopt_session;
}

bool devices_adopt_begin(devices_t *reg, const char *id, const char *name, const char *room,
                         uint32_t now_ms, uint32_t window_ms)
{
    device_t *d = devices_find(reg, id);
    if (!d || !d->pending) {
        return false;
    }
    copy_str(d->adopt_name, sizeof(d->adopt_name), (name && name[0]) ? name : d->name);
    copy_str(d->adopt_room, sizeof(d->adopt_room), room);
    d->adopt_phase = ADOPT_WAIT_BUTTON;
    d->adopt_deadline_ms = now_ms + window_ms;
    reg->revision++;
    return true;
}

bool devices_adopt_confirmed(devices_t *reg, const char *id, uint32_t now_ms)
{
    device_t *d = devices_find(reg, id);
    if (!d || d->adopt_phase != ADOPT_WAIT_BUTTON || expired(now_ms, d->adopt_deadline_ms)) {
        return false;
    }
    return true;
}

bool devices_adopt_complete(devices_t *reg, const char *id, const uint8_t hash[DEVICE_HASH_LEN])
{
    device_t *d = devices_find(reg, id);
    if (!d || d->adopt_phase != ADOPT_WAIT_BUTTON) {
        return false;
    }
    copy_str(d->name, sizeof(d->name), d->adopt_name);
    copy_str(d->room, sizeof(d->room), d->adopt_room);
    memcpy(d->token_hash, hash, DEVICE_HASH_LEN);
    d->adopted = true;
    d->pending = false;
    d->revoked = false;
    d->online = false; /* volverá en línea al reconectar con su token */
    d->adopt_phase = ADOPT_DONE;
    reg->revision++;
    return true;
}

void devices_remove(devices_t *reg, const char *id)
{
    device_t *d = devices_find(reg, id);
    if (!d) {
        return;
    }
    size_t idx = (size_t)(d - reg->items);
    memmove(&reg->items[idx], &reg->items[idx + 1], (reg->count - idx - 1) * sizeof(device_t));
    reg->count--;
    memset(&reg->items[reg->count], 0, sizeof(device_t));
    reg->revision++;
}

void devices_revoke(devices_t *reg, const char *id)
{
    device_t *d = devices_find(reg, id);
    if (!d) {
        return;
    }
    d->adopted = false;
    d->revoked = true;
    d->online = false;
    d->state = DEVICE_STATE_UNKNOWN;
    memset(d->token_hash, 0, sizeof(d->token_hash));
    reg->revision++;
}

/* ------------------------------------------------------------------ órdenes */

void devices_cmd_sent(devices_t *reg, const char *id, const char *cid, uint32_t now_ms, uint32_t timeout_ms)
{
    device_t *d = devices_find(reg, id);
    if (!d) {
        return;
    }
    d->cmd_status = CMD_SENT;
    copy_str(d->cmd_cid, sizeof(d->cmd_cid), cid);
    d->cmd_error[0] = '\0';
    d->cmd_deadline_ms = now_ms + timeout_ms;
    reg->revision++;
}

bool devices_cmd_ack(devices_t *reg, const char *id, const char *cid, bool ok, const char *error)
{
    device_t *d = devices_find(reg, id);
    if (!d || d->cmd_status != CMD_SENT || !cid || strcmp(d->cmd_cid, cid) != 0) {
        return false;
    }
    d->cmd_status = ok ? CMD_OK : CMD_FAILED;
    copy_str(d->cmd_error, sizeof(d->cmd_error), ok ? "" : error);
    reg->revision++;
    return true;
}

/* ------------------------------------------------------------------ mantenimiento */

void devices_tick(devices_t *reg, uint32_t now_ms)
{
    for (size_t i = 0; i < reg->count;) {
        device_t *d = &reg->items[i];

        /* Pendiente sin alta que dejó de anunciarse: desaparece. */
        if (d->pending && !d->adopted && !d->revoked && d->adopt_phase != ADOPT_WAIT_BUTTON &&
            (uint32_t)(now_ms - d->last_seen_ms) >= reg->pending_ttl_ms) {
            devices_remove(reg, d->id);
            continue; /* el siguiente ocupa ahora la posición i */
        }
        if (d->adopted && d->online && (uint32_t)(now_ms - d->last_seen_ms) >= reg->offline_after_ms) {
            d->online = false;
            d->state = DEVICE_STATE_UNKNOWN;
            reg->revision++;
        }
        if (d->adopt_phase == ADOPT_WAIT_BUTTON && expired(now_ms, d->adopt_deadline_ms)) {
            d->adopt_phase = ADOPT_TIMEOUT;
            reg->revision++;
        }
        if (d->cmd_status == CMD_SENT && expired(now_ms, d->cmd_deadline_ms)) {
            d->cmd_status = CMD_NO_RESPONSE;
            reg->revision++;
        }
        i++;
    }
}
