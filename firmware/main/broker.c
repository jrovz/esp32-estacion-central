#include "broker.h"

#include <string.h>

#include "app_state.h"
#include "central.h"
#include "central_proto.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mosq_broker.h"
#include "psa/crypto.h"

static const char *TAG = "broker";

#define BROKER_PORT       1883
#define BROKER_STACK      8192
#define BROKER_RETRY_MS   5000

/*
 * Política de conexión (corre dentro del broker: debe ser rápida y no bloquear más que el
 * mutex del registro). Devuelve 0 para aceptar.
 *
 *   central  -> client id "central" y el secreto de esta sesión
 *   adopt    -> client id con forma de id; nunca el de un dispositivo con alta en línea
 *   <id>     -> usuario == client id, dado de alta y SHA-256(contraseña) == hash guardado
 */
static int on_connect(const char *client_id, const char *username, const char *password, int password_len)
{
    if (!client_id || !username) {
        ESP_LOGW(TAG, "conexión sin usuario rechazada");
        return 1;
    }

    if (strcmp(username, CP_CENTRAL_USER) == 0) {
        const char *secret = central_secret();
        bool ok = strcmp(client_id, CP_CENTRAL_USER) == 0 && password && password_len == CP_TOKEN_LEN &&
                  cp_equal_ct((const uint8_t *)password, (const uint8_t *)secret, CP_TOKEN_LEN);
        if (!ok) {
            ESP_LOGW(TAG, "usuario central rechazado (client id \"%s\")", client_id);
        }
        return ok ? 0 : 1;
    }

    if (strcmp(username, "adopt") == 0) {
        bool ok = password && strcmp(password, "adopt") == 0;
        if (ok) {
            devices_t *reg = app_devices_lock();
            ok = devices_adopt_login_allowed(reg, client_id);
            if (ok) {
                devices_mark_session(reg, client_id, true);
            }
            app_devices_unlock();
        }
        if (!ok) {
            ESP_LOGW(TAG, "adopt rechazado para \"%s\" (id inválido o dispositivo con alta en línea)", client_id);
        }
        return ok ? 0 : 1;
    }

    if (strcmp(username, client_id) == 0 && cp_id_valid(client_id) && password && password_len == CP_TOKEN_LEN) {
        uint8_t hash[32];
        size_t hash_len = 0;
        if (psa_hash_compute(PSA_ALG_SHA_256, (const uint8_t *)password, CP_TOKEN_LEN, hash, sizeof(hash),
                             &hash_len) != PSA_SUCCESS || hash_len != sizeof(hash)) {
            ESP_LOGE(TAG, "no se pudo calcular el hash");
            return 1;
        }
        devices_t *reg = app_devices_lock();
        bool ok = devices_check_token(reg, client_id, hash);
        if (ok) {
            devices_mark_session(reg, client_id, false);
        }
        app_devices_unlock();
        memset(hash, 0, sizeof(hash));
        if (!ok) {
            ESP_LOGW(TAG, "token incorrecto o dispositivo sin alta: %s", client_id);
        }
        return ok ? 0 : 1;
    }

    ESP_LOGW(TAG, "usuario desconocido rechazado (client id \"%s\")", client_id);
    return 1;
}

/* Llega cada mensaje publicado, con el client id REAL del remitente. Solo se copia a la bandeja. */
static void on_message(char *client, char *topic, char *data, int len, int qos, int retain)
{
    if (!client || !topic || strcmp(client, CP_CENTRAL_USER) == 0) {
        return; /* lo que publica la propia central no se vuelve a procesar */
    }
    central_ingest(client, topic, data, len);
}

static void broker_task(void *arg)
{
    struct mosq_broker_config cfg = {
        .host = "0.0.0.0",
        .port = BROKER_PORT,
        .tls_cfg = NULL, /* TLS: fase posterior (docs/arquitectura.md §6) */
        .handle_message_cb = on_message,
        .handle_connect_cb = on_connect,
    };
    for (;;) {
        ESP_LOGI(TAG, "broker MQTT escuchando en el puerto %d", BROKER_PORT);
        int rc = mosq_broker_run(&cfg);
        ESP_LOGE(TAG, "el broker terminó (código %d): se reinicia en %d ms", rc, BROKER_RETRY_MS);
        vTaskDelay(pdMS_TO_TICKS(BROKER_RETRY_MS));
    }
}

void broker_start(void)
{
    if (xTaskCreate(broker_task, "broker", BROKER_STACK, NULL, 5, NULL) != pdPASS) {
        ESP_LOGE(TAG, "no se pudo crear la tarea del broker");
    }
}
