/*
 * Tests en el PC de main/devices.c (sin hardware ni ESP-IDF).
 *   make -C firmware/test/host
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "devices.h"

static int s_fail;

#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            printf("  FALLO %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
            s_fail++;                                                   \
        }                                                               \
    } while (0)

static devices_t reg;

static void test_upsert_new_and_update(void)
{
    devices_init(&reg, 30000);
    device_t *d = devices_upsert(&reg, "a1b2c3d4e5f6", "Sala", "plc-sala.local", 80, 0x0A00A8C0, 100);
    CHECK(d != NULL);
    CHECK(reg.count == 1);
    CHECK(d->online && d->state == DEVICE_STATE_UNKNOWN);
    CHECK(strcmp(d->name, "Sala") == 0);

    uint32_t rev = reg.revision;
    device_t *again = devices_upsert(&reg, "a1b2c3d4e5f6", "Sala", "plc-sala.local", 80, 0, 200);
    CHECK(again == d);
    CHECK(reg.count == 1);
    CHECK(reg.revision == rev);        /* nada visible cambió */
    CHECK(d->ipv4 == 0x0A00A8C0);      /* ipv4 = 0 no borra la conocida */
    CHECK(d->last_seen_ms == 200);
}

static void test_name_falls_back_to_id(void)
{
    devices_init(&reg, 30000);
    device_t *d = devices_upsert(&reg, "abc", NULL, NULL, 80, 0, 0);
    CHECK(d && strcmp(d->name, "abc") == 0);
    d = devices_upsert(&reg, "abc", "", NULL, 80, 0, 0);
    CHECK(d && strcmp(d->name, "abc") == 0);
}

static void test_rejects_invalid_id(void)
{
    devices_init(&reg, 30000);
    CHECK(devices_upsert(&reg, NULL, "x", NULL, 80, 0, 0) == NULL);
    CHECK(devices_upsert(&reg, "", "x", NULL, 80, 0, 0) == NULL);
    CHECK(devices_upsert(&reg, "0123456789abcdefXX", "x", NULL, 80, 0, 0) == NULL); /* demasiado largo */
    CHECK(reg.count == 0);
}

static void test_long_name_truncated(void)
{
    devices_init(&reg, 30000);
    char longname[100];
    memset(longname, 'n', sizeof(longname) - 1);
    longname[sizeof(longname) - 1] = '\0';
    device_t *d = devices_upsert(&reg, "id", longname, longname, 80, 0, 0);
    CHECK(d && strlen(d->name) == DEVICE_NAME_LEN - 1);
    CHECK(strlen(d->host) == DEVICE_HOST_LEN - 1);
}

static void test_full_registry(void)
{
    devices_init(&reg, 30000);
    char id[16];
    for (int i = 0; i < DEVICES_MAX; i++) {
        snprintf(id, sizeof(id), "d%d", i);
        CHECK(devices_upsert(&reg, id, NULL, NULL, 80, 0, 0) != NULL);
    }
    CHECK(devices_upsert(&reg, "extra", NULL, NULL, 80, 0, 0) == NULL);
    CHECK(devices_upsert(&reg, "d0", "Cocina", NULL, 80, 0, 0) != NULL); /* existentes sí se actualizan */
    CHECK(reg.count == DEVICES_MAX);
}

static void test_state_changes_revision(void)
{
    devices_init(&reg, 30000);
    devices_upsert(&reg, "x", NULL, NULL, 80, 0, 0);
    uint32_t rev = reg.revision;
    CHECK(devices_set_state(&reg, "x", DEVICE_STATE_ON, 10));
    CHECK(reg.revision == rev + 1);
    CHECK(devices_set_state(&reg, "x", DEVICE_STATE_ON, 20));
    CHECK(reg.revision == rev + 1);
    CHECK(!devices_set_state(&reg, "nope", DEVICE_STATE_ON, 20));
}

static void test_expire(void)
{
    devices_init(&reg, 1000);
    devices_upsert(&reg, "x", NULL, NULL, 80, 0, 0);
    devices_set_state(&reg, "x", DEVICE_STATE_ON, 0);
    devices_expire(&reg, 999);
    CHECK(devices_find(&reg, "x")->online);
    devices_expire(&reg, 1000);
    CHECK(!devices_find(&reg, "x")->online);
    CHECK(devices_find(&reg, "x")->state == DEVICE_STATE_UNKNOWN);
    devices_upsert(&reg, "x", NULL, NULL, 80, 0, 1500); /* reaparece */
    CHECK(devices_find(&reg, "x")->online);
}

static void test_expire_wraparound(void)
{
    devices_init(&reg, 1000);
    devices_upsert(&reg, "x", NULL, NULL, 80, 0, UINT32_MAX - 100);
    devices_expire(&reg, 500); /* 601 ms reales tras dar la vuelta */
    CHECK(devices_find(&reg, "x")->online);
    devices_expire(&reg, 900); /* 1001 ms */
    CHECK(!devices_find(&reg, "x")->online);
}

int main(void)
{
    test_upsert_new_and_update();
    test_name_falls_back_to_id();
    test_rejects_invalid_id();
    test_long_name_truncated();
    test_full_registry();
    test_state_changes_revision();
    test_expire();
    test_expire_wraparound();
    if (s_fail) {
        printf("%d comprobaciones fallaron\n", s_fail);
        return EXIT_FAILURE;
    }
    printf("OK: todas las pruebas de devices pasan\n");
    return EXIT_SUCCESS;
}
