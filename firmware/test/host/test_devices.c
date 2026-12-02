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

#define ID  "a1b2c3d4e5f6"
#define ID2 "0123456789ab"

static devices_t reg;
static const uint8_t H1[DEVICE_HASH_LEN] = {1, 2, 3};
static const uint8_t H2[DEVICE_HASH_LEN] = {9, 9, 9};

static void fresh(void)
{
    devices_init(&reg, 180000, 120000);
}

static void test_load_and_token(void)
{
    fresh();
    CHECK(devices_load_adopted(&reg, ID, "Sala", "sala", H1) != NULL);
    CHECK(devices_load_adopted(&reg, "corto", "x", "", H1) == NULL);
    CHECK(devices_load_adopted(&reg, "A1B2C3D4E5F6", "x", "", H1) == NULL); /* mayúsculas */
    CHECK(reg.count == 1);
    CHECK(devices_check_token(&reg, ID, H1));
    CHECK(!devices_check_token(&reg, ID, H2));
    CHECK(!devices_check_token(&reg, ID2, H1));
    const device_t *d = devices_find_const(&reg, ID);
    CHECK(d->adopted && !d->online && strcmp(d->name, "Sala") == 0);
}

static void test_live_data_only_for_adopted(void)
{
    fresh();
    devices_on_announce(&reg, ID, "Nuevo", 0);
    devices_on_state(&reg, ID, true, "s1", 10);       /* sin alta: se ignora */
    CHECK(devices_find(&reg, ID)->state == DEVICE_STATE_UNKNOWN);
    CHECK(!devices_find(&reg, ID)->online);

    devices_load_adopted(&reg, ID2, "Cocina", "", H1);
    devices_on_status(&reg, ID2, true, 100);
    devices_on_state(&reg, ID2, true, "button", 100);
    devices_on_info(&reg, ID2, "Otro nombre", "cocina", "0.2.0", "192.168.1.9", 100);
    devices_on_health(&reg, ID2, -61, 500, 3, 100);
    device_t *d = devices_find(&reg, ID2);
    CHECK(d->online && d->state == DEVICE_STATE_ON && strcmp(d->source, "button") == 0);
    CHECK(strcmp(d->name, "Cocina") == 0);           /* el nombre de la central manda */
    CHECK(strcmp(d->room, "cocina") == 0);           /* la habitación vacía se rellena */
    CHECK(strcmp(d->ip, "192.168.1.9") == 0 && d->rssi == -61 && d->reboots == 3);

    devices_on_status(&reg, ID2, false, 200);        /* última voluntad */
    CHECK(!d->online && d->state == DEVICE_STATE_UNKNOWN);
}

static void test_revision(void)
{
    fresh();
    devices_load_adopted(&reg, ID, "Sala", "", H1);
    devices_on_status(&reg, ID, true, 0);
    devices_on_state(&reg, ID, true, "s1", 0);
    uint32_t rev = reg.revision;
    devices_on_state(&reg, ID, true, "s1", 10);      /* nada nuevo */
    devices_on_health(&reg, ID, -50, 10, 0, 10);
    devices_on_health(&reg, ID, -50, 70, 0, 70);     /* solo el uptime: no redibuja */
    CHECK(reg.revision == rev + 1);
    devices_on_state(&reg, ID, false, "remote", 80);
    CHECK(reg.revision == rev + 2);
}

static void test_offline_by_silence(void)
{
    fresh();
    devices_load_adopted(&reg, ID, "Sala", "", H1);
    devices_on_status(&reg, ID, true, 0);
    devices_tick(&reg, 179999);
    CHECK(devices_find(&reg, ID)->online);
    devices_tick(&reg, 180000);
    CHECK(!devices_find(&reg, ID)->online);
}

static void test_adopt_flow(void)
{
    fresh();
    CHECK(!devices_adopt_begin(&reg, ID, "Sala de estar", "sala", 0, 65000));    /* no está pendiente */
    devices_on_announce(&reg, ID, "Sala", 0);
    CHECK(devices_find(&reg, ID)->pending);
    CHECK(strcmp(devices_find(&reg, ID)->name, "Sala") == 0);
    CHECK(devices_adopt_begin(&reg, ID, "Sala de estar", "sala", 1000, 65000));
    CHECK(!devices_adopt_confirmed(&reg, ID2, 2000));
    CHECK(devices_adopt_confirmed(&reg, ID, 65999));
    CHECK(devices_adopt_complete(&reg, ID, H1));
    device_t *d = devices_find(&reg, ID);
    CHECK(d->adopted && !d->pending && d->adopt_phase == ADOPT_DONE);
    CHECK(strcmp(d->name, "Sala de estar") == 0 && strcmp(d->room, "sala") == 0);
    CHECK(devices_check_token(&reg, ID, H1));
    CHECK(!devices_adopt_complete(&reg, ID, H2)); /* no se completa dos veces */
}

static void test_adopt_timeout(void)
{
    fresh();
    devices_on_announce(&reg, ID, "", 0);
    devices_adopt_begin(&reg, ID, "Sala de estar", "sala", 0, 65000);
    devices_tick(&reg, 64999);
    CHECK(devices_find(&reg, ID)->adopt_phase == ADOPT_WAIT_BUTTON);
    devices_tick(&reg, 65000);
    CHECK(devices_find(&reg, ID)->adopt_phase == ADOPT_TIMEOUT);
    CHECK(!devices_adopt_confirmed(&reg, ID, 65001));
    CHECK(!devices_adopt_complete(&reg, ID, H1));
}

static void test_pending_expires(void)
{
    fresh();
    devices_on_announce(&reg, ID, "", 0);
    devices_on_announce(&reg, ID2, "", 0);
    devices_on_announce(&reg, ID2, "", 100000);   /* sigue anunciándose */
    devices_tick(&reg, 120000);
    CHECK(devices_find(&reg, ID) == NULL);         /* desapareció */
    CHECK(devices_find(&reg, ID2) != NULL);
    CHECK(reg.count == 1);
}

static void test_pending_waiting_does_not_expire(void)
{
    fresh();
    devices_on_announce(&reg, ID, "", 0);
    devices_adopt_begin(&reg, ID, "", "", 100000, 65000);
    devices_tick(&reg, 150000);                    /* ttl superado, pero hay un alta en curso */
    CHECK(devices_find(&reg, ID) != NULL);
}

static void test_adopt_login_spoofing(void)
{
    fresh();
    CHECK(devices_adopt_login_allowed(&reg, ID));      /* desconocido: puede anunciarse */
    CHECK(!devices_adopt_login_allowed(&reg, "central"));
    devices_load_adopted(&reg, ID, "Sala", "", H1);
    CHECK(devices_adopt_login_allowed(&reg, ID));      /* con alta pero fuera de línea: perdió el token */
    devices_on_status(&reg, ID, true, 0);
    CHECK(!devices_adopt_login_allowed(&reg, ID));     /* en línea: sería expulsarlo */
}

static void test_readvertised_adopted_device(void)
{
    fresh();
    devices_load_adopted(&reg, ID, "Sala", "sala", H1);
    devices_on_announce(&reg, ID, "otro", 0);          /* perdió el token y se anuncia */
    device_t *d = devices_find(&reg, ID);
    CHECK(d->pending && d->adopted && strcmp(d->name, "Sala") == 0);
    devices_on_status(&reg, ID, true, 10);             /* volvió con su token */
    CHECK(!d->pending && d->online);
}

static void test_revoke_and_remove(void)
{
    fresh();
    devices_load_adopted(&reg, ID, "Sala", "", H1);
    devices_load_adopted(&reg, ID2, "Cocina", "", H2);
    devices_on_status(&reg, ID, true, 0);
    devices_revoke(&reg, ID);
    device_t *d = devices_find(&reg, ID);
    CHECK(d->revoked && !d->adopted && !d->online);
    CHECK(!devices_check_token(&reg, ID, H1));
    devices_remove(&reg, ID);
    CHECK(reg.count == 1 && devices_find(&reg, ID) == NULL);
    CHECK(strcmp(reg.items[0].id, ID2) == 0);
}

static void test_commands(void)
{
    fresh();
    devices_load_adopted(&reg, ID, "Sala", "", H1);
    devices_cmd_sent(&reg, ID, "c00000001", 0, 5000);
    CHECK(!devices_cmd_ack(&reg, ID, "c00000002", true, ""));   /* cid de otra orden */
    CHECK(devices_cmd_ack(&reg, ID, "c00000001", false, "busy"));
    device_t *d = devices_find(&reg, ID);
    CHECK(d->cmd_status == CMD_FAILED && strcmp(d->cmd_error, "busy") == 0);
    CHECK(!devices_cmd_ack(&reg, ID, "c00000001", true, ""));   /* ack repetido */

    devices_cmd_sent(&reg, ID, "c00000003", 10000, 5000);
    devices_tick(&reg, 14999);
    CHECK(d->cmd_status == CMD_SENT);
    devices_tick(&reg, 15000);
    CHECK(d->cmd_status == CMD_NO_RESPONSE);
}

static void test_full(void)
{
    fresh();
    char id[16];
    for (int i = 0; i < DEVICES_MAX; i++) {
        snprintf(id, sizeof(id), "%012x", i);
        CHECK(devices_on_announce(&reg, id, "", 0) != NULL);
    }
    CHECK(devices_on_announce(&reg, ID, "", 0) == NULL);
    CHECK(reg.count == DEVICES_MAX);
}

static void test_wraparound(void)
{
    fresh();
    devices_load_adopted(&reg, ID, "Sala", "", H1);
    devices_on_status(&reg, ID, true, UINT32_MAX - 1000);
    devices_tick(&reg, 100000);   /* ~101 s reales */
    CHECK(devices_find(&reg, ID)->online);
    devices_tick(&reg, 179000);   /* 180 s */
    CHECK(!devices_find(&reg, ID)->online);
}

static void test_adopt_session_cannot_spoof_live_data(void)
{
    fresh();
    devices_load_adopted(&reg, ID, "Sala", "", H1);
    devices_mark_session(&reg, ID, true);            /* alguien entró como "adopt" con su id */
    CHECK(!devices_accepts_live_data(&reg, ID));
    devices_on_status(&reg, ID, true, 0);
    devices_on_state(&reg, ID, true, "s1", 0);
    CHECK(!devices_find(&reg, ID)->online && devices_find(&reg, ID)->state == DEVICE_STATE_UNKNOWN);
    devices_mark_session(&reg, ID, false);           /* reconecta con su token */
    CHECK(devices_accepts_live_data(&reg, ID));
    devices_on_state(&reg, ID, true, "s1", 0);
    CHECK(devices_find(&reg, ID)->state == DEVICE_STATE_ON);
}

int main(void)
{
    test_load_and_token();
    test_live_data_only_for_adopted();
    test_revision();
    test_offline_by_silence();
    test_adopt_flow();
    test_adopt_timeout();
    test_pending_expires();
    test_pending_waiting_does_not_expire();
    test_adopt_login_spoofing();
    test_readvertised_adopted_device();
    test_revoke_and_remove();
    test_commands();
    test_full();
    test_wraparound();
    test_adopt_session_cannot_spoof_live_data();
    if (s_fail) {
        printf("%d comprobaciones fallaron\n", s_fail);
        return EXIT_FAILURE;
    }
    printf("OK: todas las pruebas de devices pasan\n");
    return EXIT_SUCCESS;
}
