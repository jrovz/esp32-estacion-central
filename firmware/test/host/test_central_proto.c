/*
 * Tests en el PC de main/central_proto.c.
 *   make -C firmware/test/host
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "central_proto.h"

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

static cp_topic_t topic(const char *s)
{
    cp_topic_t t;
    cp_parse_topic(s, &t);
    return t;
}

static void test_parse_topic(void)
{
    cp_topic_t t = topic("plc/v1/dev/" ID "/state");
    CHECK(t.kind == CP_T_STATE && strcmp(t.id, ID) == 0);
    CHECK(topic("plc/v1/dev/" ID "/status").kind == CP_T_STATUS);
    CHECK(topic("plc/v1/dev/" ID "/config/reported").kind == CP_T_CONFIG_REPORTED);
    CHECK(topic("plc/v1/dev/" ID "/cmd").kind == CP_T_CMD);
    CHECK(topic("plc/v1/adopt/" ID).kind == CP_T_ADOPT);
    CHECK(topic("plc/v1/adopt/" ID "/reply").kind == CP_T_ADOPT_REPLY);
    CHECK(topic("plc/v1/group/planta-baja/cmd").kind == CP_T_GROUP_CMD);

    CHECK(topic("plc/v1/dev/" ID "/otra").kind == CP_T_OTHER);
    CHECK(topic("plc/v1/dev/" ID "/state/x").kind == CP_T_OTHER);
    CHECK(topic("plc/v1/dev/A1B2C3D4E5F6/state").kind == CP_T_OTHER);  /* mayúsculas */
    CHECK(topic("plc/v1/dev/a1b2c3d4e5f/state").kind == CP_T_OTHER);   /* 11 caracteres */
    CHECK(topic("plc/v1/dev/a1b2c3d4e5f6a/state").kind == CP_T_OTHER); /* 13 caracteres */
    CHECK(topic("plc/v1/adopt/" ID "/otra").kind == CP_T_OTHER);
    CHECK(topic("plc/v1/group//cmd").kind == CP_T_OTHER);
    CHECK(topic("casa/luz").kind == CP_T_OTHER);
    CHECK(topic(NULL).kind == CP_T_OTHER);
    CHECK(topic("plc/v1/dev/").kind == CP_T_OTHER);
}

static void test_sender_allowed(void)
{
    cp_topic_t t = topic("plc/v1/dev/" ID "/state");
    CHECK(cp_sender_allowed(ID, &t));
    CHECK(!cp_sender_allowed(ID2, &t));          /* publica en nombre de otro */
    CHECK(cp_sender_allowed("central", &t));
    CHECK(!cp_sender_allowed("adopt", &t));
    CHECK(!cp_sender_allowed(NULL, &t));

    t = topic("plc/v1/dev/" ID "/cmd");
    CHECK(!cp_sender_allowed(ID, &t));           /* órdenes: solo la central */
    CHECK(cp_sender_allowed("central", &t));
    t = topic("plc/v1/dev/" ID "/config");
    CHECK(!cp_sender_allowed(ID, &t));
    t = topic("plc/v1/adopt/" ID);
    CHECK(cp_sender_allowed(ID, &t));
    CHECK(!cp_sender_allowed(ID2, &t));
    t = topic("plc/v1/adopt/" ID "/reply");
    CHECK(!cp_sender_allowed(ID, &t));           /* no puede aprobarse a sí mismo */
    t = topic("plc/v1/group/sala/cmd");
    CHECK(!cp_sender_allowed(ID, &t));
    t = topic("casa/otra/cosa");
    CHECK(!cp_sender_allowed(ID, &t));
}

#define P(s) s, strlen(s)

static void test_parse_messages(void)
{
    cp_state_t st;
    CHECK(cp_parse_state(P("{\"relay\":true,\"source\":\"s1\",\"ts\":0}"), &st) && st.relay && strcmp(st.source, "s1") == 0);
    CHECK(!cp_parse_state(P("{\"relay\":1}"), &st));
    CHECK(!cp_parse_state(P("nada"), &st));

    cp_info_t in;
    CHECK(cp_parse_info(P("{\"id\":\"" ID "\",\"name\":\"Baño\",\"room\":\"bano\",\"fw\":\"0.2.0\",\"ip\":\"192.168.1.40\"}"), &in));
    CHECK(strcmp(in.name, "Baño") == 0 && strcmp(in.room, "bano") == 0 && strcmp(in.ip, "192.168.1.40") == 0);
    CHECK(cp_parse_info(P("{\"name\":\"X\",\"room\":\"Mala Hab\",\"ip\":null}"), &in) && in.room[0] == '\0' && in.ip[0] == '\0');
    CHECK(!cp_parse_info(P("{\"name\":\"\"}"), &in));

    cp_health_t h;
    CHECK(cp_parse_health(P("{\"uptime_s\":100,\"rssi\":-61,\"reboots\":3}"), &h) && h.rssi == -61 && h.reboots == 3);
    CHECK(!cp_parse_health(P("{\"uptime_s\":-1,\"rssi\":-61}"), &h));

    bool online = true;
    CHECK(cp_parse_status(P("{\"online\":false}"), &online) && !online);
    CHECK(!cp_parse_status(P("{\"online\":\"no\"}"), &online));

    cp_ack_t a;
    CHECK(cp_parse_ack(P("{\"cid\":\"c00000001\",\"ok\":false,\"error\":\"busy\"}"), &a));
    CHECK(!a.ok && strcmp(a.error, "busy") == 0 && strcmp(a.cid, "c00000001") == 0);
    CHECK(!cp_parse_ack(P("{\"ok\":true}"), &a));

    cp_announce_t an;
    CHECK(cp_parse_announce(P("{\"model\":\"plc-esp32-v2\",\"fw\":\"0.2.0\",\"name\":\"Sala\",\"api\":1}"), &an));
    CHECK(!an.confirmed && strcmp(an.name, "Sala") == 0);
    CHECK(cp_parse_announce(P("{\"confirmed\":true}"), &an) && an.confirmed);
    CHECK(!cp_parse_announce(P("{\"hola\":1}"), &an));

    /* Sin '\0' al final y demasiado grande */
    const char raw[] = "{\"online\":true}XXXX";
    CHECK(cp_parse_status(raw, strlen("{\"online\":true}"), &online) && online);
    char big[2000];
    memset(big, ' ', sizeof(big));
    CHECK(!cp_parse_status(big, sizeof(big), &online));
}

static void test_build(void)
{
    char buf[256];
    CHECK(cp_build_cmd(buf, sizeof(buf), "c1", CP_OP_SET, 1) > 0 && strcmp(buf, "{\"cid\":\"c1\",\"op\":\"set\",\"on\":true}") == 0);
    CHECK(cp_build_cmd(buf, sizeof(buf), "c1", CP_OP_IDENTIFY, 10) > 0 && strstr(buf, "\"seconds\":10"));
    CHECK(cp_build_cmd(buf, sizeof(buf), "c1", CP_OP_IDENTIFY, 0) == -1);
    CHECK(cp_build_cmd(buf, sizeof(buf), "c1", CP_OP_UNADOPT, 0) > 0 && strstr(buf, "unadopt"));
    CHECK(cp_build_adopt_confirm(buf, sizeof(buf)) > 0 && strcmp(buf, "{\"op\":\"confirm\"}") == 0);
    CHECK(cp_build_adopt_credentials(buf, sizeof(buf), "0123456789abcdef0123456789abcdef", "Sala \"1\"", "sala") > 0);
    CHECK(strstr(buf, "\"name\":\"Sala \\\"1\\\"\"") != NULL);
    CHECK(cp_build_adopt_credentials(buf, sizeof(buf), "0123456789abcdef0123456789abcdef", "", "") > 0);
    CHECK(strstr(buf, "name") == NULL && strstr(buf, "room") == NULL);
    char tiny[10];
    CHECK(cp_build_cmd(tiny, sizeof(tiny), "c1", CP_OP_TOGGLE, 0) == -1);
    CHECK(cp_topic_dev(buf, sizeof(buf), ID, "cmd") > 0 && strcmp(buf, "plc/v1/dev/" ID "/cmd") == 0);
    CHECK(cp_topic_adopt_reply(buf, sizeof(buf), ID) > 0 && strcmp(buf, "plc/v1/adopt/" ID "/reply") == 0);
}

static void test_utils(void)
{
    uint8_t b[3] = {0x00, 0xab, 0xff};
    char hex[7];
    cp_hex(b, 3, hex);
    CHECK(strcmp(hex, "00abff") == 0);
    char cid[CP_CID_MAX + 1];
    cp_make_cid(0x1234abcd, cid);
    CHECK(strcmp(cid, "c1234abcd") == 0);
    uint8_t x[4] = {1, 2, 3, 4}, y[4] = {1, 2, 3, 4}, z[4] = {1, 2, 3, 5};
    CHECK(cp_equal_ct(x, y, 4) && !cp_equal_ct(x, z, 4));
    CHECK(cp_id_valid(ID) && !cp_id_valid("central") && !cp_id_valid("a1b2c3d4e5fg"));
    CHECK(cp_name_valid("Cocina") && !cp_name_valid("") && !cp_name_valid("a\tb"));
    CHECK(cp_room_valid("") && cp_room_valid("planta-1") && !cp_room_valid("Sala"));
}

int main(void)
{
    test_parse_topic();
    test_sender_allowed();
    test_parse_messages();
    test_build();
    test_utils();
    if (s_fail) {
        printf("%d comprobaciones fallaron\n", s_fail);
        return EXIT_FAILURE;
    }
    printf("OK: todas las pruebas de central_proto pasan\n");
    return EXIT_SUCCESS;
}
