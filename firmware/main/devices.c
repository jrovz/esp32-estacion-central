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

static void touch(devices_t *reg, device_t *d, uint32_t now_ms)
{
    d->last_seen_ms = now_ms;
    if (!d->online) {
        d->online = true;
        reg->revision++;
    }
}

void devices_init(devices_t *reg, uint32_t offline_after_ms)
{
    memset(reg, 0, sizeof(*reg));
    reg->offline_after_ms = offline_after_ms;
}

device_t *devices_find(devices_t *reg, const char *id)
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

device_t *devices_upsert(devices_t *reg, const char *id, const char *name,
                         const char *host, uint16_t port, uint32_t ipv4, uint32_t now_ms)
{
    if (!id || id[0] == '\0' || bounded_len(id, DEVICE_ID_LEN) >= DEVICE_ID_LEN) {
        return NULL;
    }
    device_t *d = devices_find(reg, id);
    if (!d) {
        if (reg->count >= DEVICES_MAX) {
            return NULL;
        }
        d = &reg->items[reg->count++];
        memset(d, 0, sizeof(*d));
        copy_str(d->id, sizeof(d->id), id);
        d->state = DEVICE_STATE_UNKNOWN;
        reg->revision++;
    }

    const char *label = (name && name[0]) ? name : id;
    if (strncmp(d->name, label, sizeof(d->name)) != 0) {
        copy_str(d->name, sizeof(d->name), label);
        reg->revision++;
    }
    if (host) {
        copy_str(d->host, sizeof(d->host), host);
    }
    d->port = port;
    if (ipv4) {
        d->ipv4 = ipv4;
    }
    touch(reg, d, now_ms);
    return d;
}

bool devices_set_state(devices_t *reg, const char *id, device_state_t state, uint32_t now_ms)
{
    device_t *d = devices_find(reg, id);
    if (!d) {
        return false;
    }
    if (d->state != state) {
        d->state = state;
        reg->revision++;
    }
    touch(reg, d, now_ms);
    return true;
}

void devices_expire(devices_t *reg, uint32_t now_ms)
{
    for (size_t i = 0; i < reg->count; i++) {
        device_t *d = &reg->items[i];
        /* Resta sin signo: correcta aunque el contador de ms haya dado la vuelta. */
        if (d->online && (uint32_t)(now_ms - d->last_seen_ms) >= reg->offline_after_ms) {
            d->online = false;
            d->state = DEVICE_STATE_UNKNOWN;
            reg->revision++;
        }
    }
}
