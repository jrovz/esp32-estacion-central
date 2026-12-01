#include "ui.h"

#include <stdio.h>
#include <string.h>

#include "app_state.h"
#include "bsp/esp-bsp.h"
#include "esp_log.h"
#include "lvgl.h"

static const char *TAG = "ui";

#define COLOR_BG      lv_color_hex(0x10141a)
#define COLOR_CARD    lv_color_hex(0x1c232d)
#define COLOR_TEXT    lv_color_hex(0xe8edf2)
#define COLOR_MUTED   lv_color_hex(0x8a96a3)
#define COLOR_ON      lv_color_hex(0xf2b01e)
#define COLOR_OFF     lv_color_hex(0x4a5664)
#define COLOR_OFFLINE lv_color_hex(0xc0504d)

static lv_obj_t *s_net_label;
static lv_obj_t *s_count_label;
static lv_obj_t *s_grid;
static lv_obj_t *s_empty_label;

/* Copia del registro para dibujar sin retener su mutex. Estática: ~5 KB fuera de la pila de LVGL. */
static devices_t s_snapshot;
static uint32_t s_drawn_revision = UINT32_MAX;
static net_status_t s_drawn_net = (net_status_t)-1;

static const char *net_text(net_status_t st)
{
    switch (st) {
    case NET_STATUS_UP:             return LV_SYMBOL_WIFI "  Conectado";
    case NET_STATUS_CONNECTING:     return LV_SYMBOL_REFRESH "  Conectando...";
    case NET_STATUS_NOT_CONFIGURED: return LV_SYMBOL_WARNING "  WiFi sin configurar";
    default:                        return LV_SYMBOL_CLOSE "  Sin red";
    }
}

static void state_style(const device_t *d, const char **text, lv_color_t *color)
{
    if (!d->online) {
        *text = "Fuera de línea";
        *color = COLOR_OFFLINE;
    } else if (d->state == DEVICE_STATE_ON) {
        *text = "Encendido";
        *color = COLOR_ON;
    } else if (d->state == DEVICE_STATE_OFF) {
        *text = "Apagado";
        *color = COLOR_OFF;
    } else {
        *text = "Sin estado";
        *color = COLOR_MUTED;
    }
}

static void add_card(const device_t *d)
{
    const char *state_text;
    lv_color_t accent;
    state_style(d, &state_text, &accent);

    lv_obj_t *card = lv_obj_create(s_grid);
    lv_obj_set_size(card, 300, 140);
    lv_obj_set_style_bg_color(card, COLOR_CARD, 0);
    lv_obj_set_style_border_side(card, LV_BORDER_SIDE_LEFT, 0);
    lv_obj_set_style_border_color(card, accent, 0);
    lv_obj_set_style_border_width(card, 6, 0);
    lv_obj_set_style_radius(card, 12, 0);
    lv_obj_set_style_pad_all(card, 16, 0);
    lv_obj_set_scrollable(card, false);

    lv_obj_t *name = lv_label_create(card);
    lv_label_set_text(name, d->name);
    lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
    lv_obj_set_width(name, lv_pct(100));
    lv_obj_set_style_text_font(name, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(name, COLOR_TEXT, 0);
    lv_obj_align(name, LV_ALIGN_TOP_LEFT, 0, 0);

    lv_obj_t *state = lv_label_create(card);
    lv_label_set_text(state, state_text);
    lv_obj_set_style_text_color(state, accent, 0);
    lv_obj_align(state, LV_ALIGN_BOTTOM_LEFT, 0, 0);

    lv_obj_t *host = lv_label_create(card);
    lv_label_set_text(host, d->host[0] ? d->host : d->id);
    lv_label_set_long_mode(host, LV_LABEL_LONG_DOT);
    lv_obj_set_width(host, lv_pct(100));
    lv_obj_set_style_text_color(host, COLOR_MUTED, 0);
    lv_obj_align(host, LV_ALIGN_LEFT_MID, 0, 4);

    /* El mando se habilitará cuando exista el cliente HTTP/WebSocket (docs/protocolo.md). */
    lv_obj_t *sw = lv_switch_create(card);
    lv_obj_align(sw, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    if (d->state == DEVICE_STATE_ON) {
        lv_obj_add_state(sw, LV_STATE_CHECKED);
    }
    lv_obj_add_state(sw, LV_STATE_DISABLED);
}

/* Corre dentro de la tarea de LVGL (con su bloqueo ya tomado). */
static void refresh_cb(lv_timer_t *t)
{
    net_status_t net = app_net_status();
    if (net != s_drawn_net) {
        lv_label_set_text(s_net_label, net_text(net));
        s_drawn_net = net;
    }

    devices_t *reg = app_devices_lock();
    devices_expire(reg, app_now_ms());
    bool changed = reg->revision != s_drawn_revision;
    if (changed) {
        memcpy(&s_snapshot, reg, sizeof(s_snapshot));
    }
    app_devices_unlock();
    if (!changed) {
        return;
    }
    s_drawn_revision = s_snapshot.revision;

    size_t online = 0;
    for (size_t i = 0; i < s_snapshot.count; i++) {
        online += s_snapshot.items[i].online;
    }
    lv_label_set_text_fmt(s_count_label, "%u de %u en línea", (unsigned)online, (unsigned)s_snapshot.count);

    lv_obj_clean(s_grid);
    for (size_t i = 0; i < s_snapshot.count; i++) {
        add_card(&s_snapshot.items[i]);
    }
    lv_obj_set_hidden(s_empty_label, s_snapshot.count > 0);
}

static void build_screen(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, COLOR_BG, 0);
    lv_obj_set_style_text_color(scr, COLOR_TEXT, 0);

    lv_obj_t *bar = lv_obj_create(scr);
    lv_obj_set_size(bar, lv_pct(100), 72);
    lv_obj_align(bar, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_bg_color(bar, COLOR_CARD, 0);
    lv_obj_set_style_border_width(bar, 0, 0);
    lv_obj_set_style_radius(bar, 0, 0);
    lv_obj_set_style_pad_hor(bar, 24, 0);
    lv_obj_set_scrollable(bar, false);

    lv_obj_t *title = lv_label_create(bar);
    lv_label_set_text(title, LV_SYMBOL_HOME "  Casa");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_28, 0);
    lv_obj_align(title, LV_ALIGN_LEFT_MID, 0, 0);

    s_net_label = lv_label_create(bar);
    lv_obj_set_style_text_color(s_net_label, COLOR_MUTED, 0);
    lv_obj_align(s_net_label, LV_ALIGN_RIGHT_MID, 0, 0);

    s_count_label = lv_label_create(bar);
    lv_obj_set_style_text_color(s_count_label, COLOR_MUTED, 0);
    lv_obj_align(s_count_label, LV_ALIGN_CENTER, 0, 0);

    s_grid = lv_obj_create(scr);
    lv_obj_set_size(s_grid, lv_pct(100), lv_pct(100));
    lv_obj_set_style_pad_top(s_grid, 72 + 24, 0);
    lv_obj_set_style_pad_hor(s_grid, 24, 0);
    lv_obj_set_style_pad_gap(s_grid, 20, 0);
    lv_obj_set_style_bg_opa(s_grid, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_grid, 0, 0);
    lv_obj_set_flex_flow(s_grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_move_background(s_grid);

    s_empty_label = lv_label_create(scr);
    lv_label_set_text(s_empty_label, "Buscando interruptores en la red...");
    lv_obj_set_style_text_color(s_empty_label, COLOR_MUTED, 0);
    lv_obj_align(s_empty_label, LV_ALIGN_CENTER, 0, 36);

    lv_timer_create(refresh_cb, 500, NULL);
}

esp_err_t ui_start(void)
{
    lv_display_t *disp = bsp_display_start();
    if (!disp) {
        ESP_LOGE(TAG, "no se pudo iniciar la pantalla");
        return ESP_FAIL;
    }
    bsp_display_backlight_on();

    bsp_display_lock(0);
    build_screen();
    bsp_display_unlock();
    return ESP_OK;
}
