#include "central.h"

#include <stdio.h>
#include <string.h>

#include "app_state.h"
#include "broker.h"
#include "dev_store.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "mqtt_client.h"
#include "psa/crypto.h"
#include "sdkconfig.h"

static const char *TAG = "central";

#define INBOX_LEN          32
#define PAYLOAD_MAX        512
#define TOPIC_MAX          72
#define CMD_TIMEOUT_MS     5000
#define ADOPT_WINDOW_MS    65000 /* 60 s del interruptor + margen de red */
#define TICK_MS            500

typedef enum {
    IN_BROKER,       /* mensaje publicado por un dispositivo (remitente verificado por el broker) */
    IN_LOCAL_STATUS, /* status recibido por el cliente interno: última voluntad */
    IN_UI_CMD,
    IN_UI_ADOPT,
    IN_UI_REJECT,
    IN_UI_FORGET,
} in_type_t;

typedef struct {
    in_type_t type;
    char sender[24];
    char topic[TOPIC_MAX];
    uint16_t len;
    char payload[PAYLOAD_MAX];
    /* Peticiones de la UI */
    char id[DEVICE_ID_LEN];
    cp_op_t op;
    int arg;
    char name[DEVICE_NAME_LEN];
    char room[DEVICE_ROOM_LEN];
} inbox_t;

static QueueHandle_t s_inbox;
static esp_mqtt_client_handle_t s_client;
static volatile bool s_client_up;
static char s_secret[CP_TOKEN_LEN + 1];
static uint32_t s_cid_counter;

/* Elementos de trabajo estáticos: el de la tarea central y el de cada productor que los arma
 * fuera de la pila (las tareas del broker y de MQTT tienen poca). */
static inbox_t s_work;
static inbox_t s_from_broker;   /* solo la tarea del broker */
static inbox_t s_from_client;   /* solo la tarea del cliente MQTT */

/* ------------------------------------------------------------------ entrada */

const char *central_secret(void)
{
    return s_secret;
}

static bool copy_msg(inbox_t *m, in_type_t type, const char *sender, const char *topic, const char *data, int len)
{
    if (len < 0 || len > PAYLOAD_MAX || strlen(topic) >= TOPIC_MAX) {
        ESP_LOGW(TAG, "mensaje descartado por tamaño (%s, %d bytes)", topic, len);
        return false;
    }
    m->type = type;
    strlcpy(m->sender, sender ? sender : "", sizeof(m->sender));
    strlcpy(m->topic, topic, sizeof(m->topic));
    m->len = (uint16_t)len;
    if (len) {
        memcpy(m->payload, data, (size_t)len);
    }
    return true;
}

void central_ingest(const char *sender, const char *topic, const char *data, int len)
{
    if (s_inbox && copy_msg(&s_from_broker, IN_BROKER, sender, topic, data, len) &&
        xQueueSend(s_inbox, &s_from_broker, 0) != pdTRUE) {
        ESP_LOGW(TAG, "bandeja llena: mensaje de %s descartado", sender);
    }
}

static bool post_ui(const inbox_t *m)
{
    if (!s_inbox) {
        return false;
    }
    return xQueueSend(s_inbox, m, 0) == pdTRUE; /* copia: el estático del llamador queda libre */
}

bool central_cmd(const char *id, cp_op_t op, int arg)
{
    static inbox_t m; /* solo la tarea de LVGL llama a las funciones central_* */
    memset(&m, 0, sizeof(m));
    m.type = IN_UI_CMD;
    strlcpy(m.id, id, sizeof(m.id));
    m.op = op;
    m.arg = arg;
    return post_ui(&m);
}

bool central_adopt_approve(const char *id, const char *name, const char *room)
{
    static inbox_t m;
    memset(&m, 0, sizeof(m));
    m.type = IN_UI_ADOPT;
    strlcpy(m.id, id, sizeof(m.id));
    strlcpy(m.name, name ? name : "", sizeof(m.name));
    strlcpy(m.room, room ? room : "", sizeof(m.room));
    return post_ui(&m);
}

bool central_adopt_reject(const char *id)
{
    static inbox_t m;
    memset(&m, 0, sizeof(m));
    m.type = IN_UI_REJECT;
    strlcpy(m.id, id, sizeof(m.id));
    return post_ui(&m);
}

bool central_forget(const char *id)
{
    static inbox_t m;
    memset(&m, 0, sizeof(m));
    m.type = IN_UI_FORGET;
    strlcpy(m.id, id, sizeof(m.id));
    return post_ui(&m);
}

/* ------------------------------------------------------------------ publicar */

static bool publish(const char *topic, const char *data, int len)
{
    if (len < 0) {
        ESP_LOGE(TAG, "mensaje demasiado grande para %s", topic);
        return false;
    }
    if (!s_client || !s_client_up) {
        ESP_LOGW(TAG, "cliente interno sin conexión: no se publica %s", topic);
        return false;
    }
    return esp_mqtt_client_enqueue(s_client, topic, data, len, 1, 0, true) >= 0;
}

/* ------------------------------------------------------------------ mensajes de dispositivos */
/*
 * Regla: nunca se publica ni se escribe en NVS con el registro bloqueado. El callback de
 * conexión del broker también lo bloquea; si la tarea central lo retuviera mientras espera al
 * cliente MQTT (que a su vez espera al broker), podrían quedarse esperándose en círculo.
 */

static void complete_adoption(const char *id)
{
    char name[DEVICE_NAME_LEN], room[DEVICE_ROOM_LEN];
    devices_t *reg = app_devices_lock();
    bool ok = devices_adopt_confirmed(reg, id, app_now_ms());
    const device_t *d = devices_find_const(reg, id);
    if (ok && d) {
        strlcpy(name, d->adopt_name, sizeof(name));
        strlcpy(room, d->adopt_room, sizeof(room));
    }
    app_devices_unlock();
    if (!ok || !d) {
        ESP_LOGW(TAG, "confirmación de %s sin alta en curso: ignorada", id);
        return;
    }

    /* Token nuevo: se envía una vez y solo se guarda su hash. */
    uint8_t raw[16], hash[32];
    char token[CP_TOKEN_LEN + 1], topic[TOPIC_MAX], buf[256];
    size_t hash_len = 0;
    esp_fill_random(raw, sizeof(raw));
    cp_hex(raw, sizeof(raw), token);
    ok = psa_hash_compute(PSA_ALG_SHA_256, (const uint8_t *)token, CP_TOKEN_LEN, hash, sizeof(hash),
                          &hash_len) == PSA_SUCCESS && hash_len == sizeof(hash);
    if (ok) {
        cp_topic_adopt_reply(topic, sizeof(topic), id);
        ok = publish(topic, buf, cp_build_adopt_credentials(buf, sizeof(buf), token, name, room));
    }
    device_t copy;
    if (ok) {
        reg = app_devices_lock();
        ok = devices_adopt_complete(reg, id, hash);
        if (ok) {
            copy = *devices_find(reg, id);
        }
        app_devices_unlock();
    }
    if (ok) {
        dev_store_save(&copy);
        memset(&copy, 0, sizeof(copy));
        ESP_LOGI(TAG, "alta completada: %s", id);
    } else {
        ESP_LOGE(TAG, "no se pudo completar el alta de %s", id);
    }
    memset(raw, 0, sizeof(raw));
    memset(token, 0, sizeof(token));
    memset(hash, 0, sizeof(hash));
    memset(buf, 0, sizeof(buf));
}

static void handle_device_msg(const inbox_t *m)
{
    cp_topic_t t;
    cp_parse_topic(m->topic, &t);
    uint32_t now = app_now_ms();

    if (!cp_sender_allowed(m->sender, &t)) {
        /* El broker no puede impedirlo (sin ACL): se registra y se revoca (docs/arquitectura.md §6). */
        ESP_LOGE(TAG, "INCIDENTE: %s publicó en \"%s\", fuera de sus temas", m->sender, m->topic);
        devices_t *reg = app_devices_lock();
        device_t *d = devices_find(reg, m->sender);
        bool revoke = d && d->adopted;
        if (revoke) {
            devices_revoke(reg, m->sender);
        }
        app_devices_unlock();
        if (revoke) {
            dev_store_erase(m->sender);
            ESP_LOGE(TAG, "token de %s revocado: no podrá volver a conectarse con él", m->sender);
        }
        return;
    }

    if (t.kind == CP_T_ADOPT) {
        cp_announce_t an;
        if (!cp_parse_announce(m->payload, m->len, &an)) {
            return;
        }
        if (an.confirmed) {
            complete_adoption(t.id);
            return;
        }
        devices_t *reg = app_devices_lock();
        bool is_new = devices_find(reg, t.id) == NULL;
        bool ok = devices_on_announce(reg, t.id, an.name, now) != NULL;
        app_devices_unlock();
        if (ok && is_new) {
            ESP_LOGI(TAG, "interruptor nuevo pendiente de alta: %s (\"%s\")", t.id, an.name);
        }
        return;
    }

    devices_t *reg = app_devices_lock();
    /* Datos en vivo: solo de dispositivos con alta y conectados con su token. */
    if (devices_accepts_live_data(reg, t.id)) {
        switch (t.kind) {
        case CP_T_STATUS: {
            bool online;
            if (cp_parse_status(m->payload, m->len, &online)) {
                devices_on_status(reg, t.id, online, now);
            }
            break;
        }
        case CP_T_INFO: {
            cp_info_t in;
            if (cp_parse_info(m->payload, m->len, &in)) {
                devices_on_info(reg, t.id, in.name, in.room, in.fw, in.ip, now);
            }
            break;
        }
        case CP_T_STATE: {
            cp_state_t st;
            if (cp_parse_state(m->payload, m->len, &st)) {
                devices_on_state(reg, t.id, st.relay, st.source, now);
            }
            break;
        }
        case CP_T_HEALTH: {
            cp_health_t h;
            if (cp_parse_health(m->payload, m->len, &h)) {
                devices_on_health(reg, t.id, h.rssi, h.uptime_s, h.reboots, now);
            }
            break;
        }
        case CP_T_ACK: {
            cp_ack_t a;
            if (cp_parse_ack(m->payload, m->len, &a)) {
                devices_cmd_ack(reg, t.id, a.cid, a.ok, a.error);
            }
            break;
        }
        default:
            break; /* config/reported: llega con la configuración remota */
        }
    }
    app_devices_unlock();
}

/* La última voluntad la publica el broker en nombre del dispositivo caído: llega por el cliente
 * interno. Solo se acepta "fuera de línea" (un "en línea" falso no se cuela por aquí). */
static void handle_local_status(const inbox_t *m)
{
    cp_topic_t t;
    cp_parse_topic(m->topic, &t);
    bool online = true;
    if (t.kind == CP_T_STATUS && cp_parse_status(m->payload, m->len, &online) && !online) {
        devices_t *reg = app_devices_lock();
        devices_on_status(reg, t.id, false, app_now_ms());
        app_devices_unlock();
    }
}

/* ------------------------------------------------------------------ peticiones de la UI */

static void handle_ui(const inbox_t *m)
{
    char topic[TOPIC_MAX], buf[160], cid[CP_CID_MAX + 1];

    devices_t *reg = app_devices_lock();
    const device_t *d = devices_find_const(reg, m->id);
    bool exists = d != NULL;
    bool adopted = d && d->adopted;
    bool online = d && d->online;
    app_devices_unlock();
    if (!exists) {
        return;
    }

    switch (m->type) {
    case IN_UI_CMD: {
        cp_make_cid(++s_cid_counter, cid);
        cp_topic_dev(topic, sizeof(topic), m->id, "cmd");
        bool sent = adopted && publish(topic, buf, cp_build_cmd(buf, sizeof(buf), cid, m->op, m->arg));
        reg = app_devices_lock();
        if (sent) {
            devices_cmd_sent(reg, m->id, cid, app_now_ms(), CMD_TIMEOUT_MS);
        } else {
            devices_cmd_sent(reg, m->id, cid, app_now_ms(), 0);
            devices_cmd_ack(reg, m->id, cid, false, adopted ? "sin conexión" : "sin alta");
        }
        app_devices_unlock();
        break;
    }
    case IN_UI_ADOPT: {
        const char *name = cp_name_valid(m->name) ? m->name : NULL;
        const char *room = cp_room_valid(m->room) ? m->room : "";
        reg = app_devices_lock();
        bool begun = devices_adopt_begin(reg, m->id, name, room, app_now_ms(), ADOPT_WINDOW_MS);
        app_devices_unlock();
        cp_topic_adopt_reply(topic, sizeof(topic), m->id);
        if (begun && publish(topic, buf, cp_build_adopt_confirm(buf, sizeof(buf)))) {
            ESP_LOGI(TAG, "alta de %s aprobada: esperando la pulsación en la tapa", m->id);
        }
        break;
    }
    case IN_UI_REJECT:
        cp_topic_adopt_reply(topic, sizeof(topic), m->id);
        publish(topic, buf, cp_build_adopt_reject(buf, sizeof(buf)));
        reg = app_devices_lock();
        devices_remove(reg, m->id);
        app_devices_unlock();
        break;
    case IN_UI_FORGET:
        if (adopted && online) {
            cp_make_cid(++s_cid_counter, cid);
            cp_topic_dev(topic, sizeof(topic), m->id, "cmd");
            publish(topic, buf, cp_build_cmd(buf, sizeof(buf), cid, CP_OP_UNADOPT, 0));
        } else if (adopted) {
            ESP_LOGW(TAG, "%s se da de baja fuera de línea: tendrá que reconfigurarse en el propio equipo", m->id);
        }
        dev_store_erase(m->id);
        reg = app_devices_lock();
        devices_remove(reg, m->id);
        app_devices_unlock();
        break;
    default:
        break;
    }
}

/* ------------------------------------------------------------------ cliente interno */

static void on_client_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    esp_mqtt_event_handle_t e = data;
    switch ((esp_mqtt_event_id_t)id) {
    case MQTT_EVENT_CONNECTED:
        s_client_up = true;
        esp_mqtt_client_subscribe_single(e->client, "plc/v1/dev/+/status", 1);
        ESP_LOGI(TAG, "cliente interno conectado al broker");
        break;
    case MQTT_EVENT_DISCONNECTED:
        s_client_up = false;
        break;
    case MQTT_EVENT_DATA: {
        if (e->current_data_offset != 0 || e->data_len != e->total_data_len || e->topic_len >= TOPIC_MAX) {
            break;
        }
        char topic[TOPIC_MAX];
        memcpy(topic, e->topic, (size_t)e->topic_len);
        topic[e->topic_len] = '\0';
        if (copy_msg(&s_from_client, IN_LOCAL_STATUS, "", topic, e->data, e->data_len)) {
            xQueueSend(s_inbox, &s_from_client, 0);
        }
        break;
    }
    default:
        break;
    }
}

static void start_client(void)
{
    const esp_mqtt_client_config_t cfg = {
        .broker.address.uri = "mqtt://127.0.0.1:1883",
        .credentials = {
            .client_id = CP_CENTRAL_USER,
            .username = CP_CENTRAL_USER,
            .authentication.password = s_secret,
        },
        .session.keepalive = 30,
        .network.reconnect_timeout_ms = 2000,
    };
    s_client = esp_mqtt_client_init(&cfg);
    if (!s_client) {
        ESP_LOGE(TAG, "no se pudo crear el cliente interno");
        return;
    }
    esp_mqtt_client_register_event(s_client, ESP_EVENT_ANY_ID, on_client_event, NULL);
    esp_mqtt_client_start(s_client);
}

/* ------------------------------------------------------------------ tarea */

static void central_task(void *arg)
{
    TickType_t next_tick = xTaskGetTickCount();
    for (;;) {
        if (xQueueReceive(s_inbox, &s_work, pdMS_TO_TICKS(TICK_MS)) == pdTRUE) {
            switch (s_work.type) {
            case IN_BROKER:
                handle_device_msg(&s_work);
                break;
            case IN_LOCAL_STATUS:
                handle_local_status(&s_work);
                break;
            default:
                handle_ui(&s_work);
                break;
            }
        }
        if ((int32_t)(xTaskGetTickCount() - next_tick) >= 0) {
            devices_t *reg = app_devices_lock();
            devices_tick(reg, app_now_ms());
            app_devices_unlock();
            next_tick = xTaskGetTickCount() + pdMS_TO_TICKS(TICK_MS);
        }
    }
}

void central_start(void)
{
    uint8_t raw[16];
    esp_fill_random(raw, sizeof(raw));
    cp_hex(raw, sizeof(raw), s_secret);
    memset(raw, 0, sizeof(raw));

    /* ~22 KB: la cola va en PSRAM. */
    s_inbox = xQueueCreateWithCaps(INBOX_LEN, sizeof(inbox_t), MALLOC_CAP_SPIRAM);
    configASSERT(s_inbox);

    devices_t *reg = app_devices_lock();
    dev_store_load_all(reg);
    app_devices_unlock();

    broker_start();
    xTaskCreate(central_task, "central", 6144, NULL, 4, NULL);
    start_client();
}
