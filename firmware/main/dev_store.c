#include "dev_store.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "nvs.h"

static const char *TAG = "dev_store";
static const char *NS = "devs";

#define RECORD_VERSION 1

/* Formato fijo y versionado: si cambia, se sube RECORD_VERSION y se descartan los antiguos. */
typedef struct {
    uint8_t version;
    char name[DEVICE_NAME_LEN];
    char room[DEVICE_ROOM_LEN];
    uint8_t token_hash[DEVICE_HASH_LEN];
} record_t;

/* Clave NVS: "d" + id (13 caracteres; el máximo de NVS es 15). */
static void key_for(const char *id, char key[16])
{
    snprintf(key, 16, "d%s", id);
}

void dev_store_load_all(devices_t *reg)
{
    nvs_iterator_t it = NULL;
    esp_err_t err = nvs_entry_find(NVS_DEFAULT_PART_NAME, NS, NVS_TYPE_BLOB, &it);
    nvs_handle_t h;
    if (err != ESP_OK || nvs_open(NS, NVS_READONLY, &h) != ESP_OK) {
        nvs_release_iterator(it);
        ESP_LOGI(TAG, "sin dispositivos guardados");
        return;
    }
    int loaded = 0;
    while (err == ESP_OK) {
        nvs_entry_info_t info;
        nvs_entry_info(it, &info);
        record_t rec;
        size_t len = sizeof(rec);
        if (info.key[0] == 'd' && nvs_get_blob(h, info.key, &rec, &len) == ESP_OK && len == sizeof(rec) &&
            rec.version == RECORD_VERSION) {
            rec.name[DEVICE_NAME_LEN - 1] = '\0';
            rec.room[DEVICE_ROOM_LEN - 1] = '\0';
            if (devices_load_adopted(reg, info.key + 1, rec.name, rec.room, rec.token_hash)) {
                loaded++;
            } else {
                ESP_LOGW(TAG, "entrada %s descartada (id inválido o registro lleno)", info.key);
            }
        }
        memset(&rec, 0, sizeof(rec));
        err = nvs_entry_next(&it);
    }
    nvs_release_iterator(it);
    nvs_close(h);
    ESP_LOGI(TAG, "%d dispositivos cargados", loaded);
}

esp_err_t dev_store_save(const device_t *d)
{
    record_t rec = {.version = RECORD_VERSION};
    memcpy(rec.name, d->name, sizeof(rec.name));
    memcpy(rec.room, d->room, sizeof(rec.room));
    memcpy(rec.token_hash, d->token_hash, sizeof(rec.token_hash));

    char key[16];
    key_for(d->id, key);
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_blob(h, key, &rec, sizeof(rec));
        if (err == ESP_OK) {
            err = nvs_commit(h);
        }
        nvs_close(h);
    }
    memset(&rec, 0, sizeof(rec));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "no se pudo guardar %s: %s", d->id, esp_err_to_name(err));
    }
    return err;
}

esp_err_t dev_store_erase(const char *id)
{
    char key[16];
    key_for(id, key);
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_erase_key(h, key);
        if (err == ESP_ERR_NVS_NOT_FOUND) {
            err = ESP_OK;
        }
        if (err == ESP_OK) {
            err = nvs_commit(h);
        }
        nvs_close(h);
    }
    return err;
}
