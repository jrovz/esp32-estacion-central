/*
 * Panel principal: una tarjeta por dispositivo, actualizada en su sitio (sin reconstruir),
 * menú por pulsación larga y diálogo de alta.
 *
 * Todo corre en la tarea de LVGL. La UI no publica nada: pide las acciones con central_*().
 * Fuente: Montserrat TrueType (TinyTTF) para tener tildes y eñes; los iconos LV_SYMBOL_*
 * salen de la fuente integrada, que se usa como respaldo.
 */
#include "ui.h"

#include <stdio.h>
#include <string.h>

#include "app_state.h"
#include "bsp/esp-bsp.h"
#include "central.h"
#include "esp_log.h"
#include "lvgl.h"

static const char *TAG = "ui";

#define COLOR_BG      lv_color_hex(0x10141a)
#define COLOR_CARD    lv_color_hex(0x1c232d)
#define COLOR_TEXT    lv_color_hex(0xe8edf2)
#define COLOR_MUTED   lv_color_hex(0x8a96a3)
#define COLOR_ON      lv_color_hex(0xf2b01e)
#define COLOR_OFF     lv_color_hex(0x4a5664)
#define COLOR_BAD     lv_color_hex(0xc0504d)
#define COLOR_NEW     lv_color_hex(0x3d8bd9)

#define BAR_H         72
#define CARD_W        300
#define CARD_H        150
#define REFRESH_MS    300

/* ------------------------------------------------------------------ fuentes */

extern const uint8_t ttf_start[] asm("_binary_Montserrat_Medium_ttf_start");
extern const uint8_t ttf_end[] asm("_binary_Montserrat_Medium_ttf_end");

static const lv_font_t *s_f16 = &lv_font_montserrat_16;
static const lv_font_t *s_f20 = &lv_font_montserrat_20;
static const lv_font_t *s_f28 = &lv_font_montserrat_28;

static const lv_font_t *make_font(int size, const lv_font_t *builtin)
{
    lv_font_t *f = lv_tiny_ttf_create_data(ttf_start, (size_t)(ttf_end - ttf_start), size);
    if (!f) {
        ESP_LOGW(TAG, "TinyTTF %d px no disponible: se usa la fuente integrada (sin tildes)", size);
        return builtin;
    }
    f->fallback = builtin; /* iconos LV_SYMBOL_* */
    return f;
}

/* ------------------------------------------------------------------ teclado con tildes y eñe */

static const char *const KB_MAP_LC[] = {
    "1#", "q", "w", "e", "r", "t", "y", "u", "i", "o", "p", LV_SYMBOL_BACKSPACE, "\n",
    "ABC", "a", "s", "d", "f", "g", "h", "j", "k", "l", "ñ", "\n",
    "_", "-", "z", "x", "c", "v", "b", "n", "m", ".", ",", "\n",
    "á", "é", "í", "ó", "ú", LV_SYMBOL_LEFT, " ", LV_SYMBOL_RIGHT, LV_SYMBOL_OK, "",
};

#define KB_BTN(w) (LV_BUTTONMATRIX_CTRL_POPOVER | (w))
static const lv_buttonmatrix_ctrl_t KB_CTRL_LC[] = {
    LV_KEYBOARD_CTRL_BUTTON_FLAGS | 5, KB_BTN(4), KB_BTN(4), KB_BTN(4), KB_BTN(4), KB_BTN(4), KB_BTN(4),
    KB_BTN(4), KB_BTN(4), KB_BTN(4), KB_BTN(4), LV_BUTTONMATRIX_CTRL_CHECKED | 7,
    LV_KEYBOARD_CTRL_BUTTON_FLAGS | 6, KB_BTN(3), KB_BTN(3), KB_BTN(3), KB_BTN(3), KB_BTN(3), KB_BTN(3),
    KB_BTN(3), KB_BTN(3), KB_BTN(3), KB_BTN(3),
    KB_BTN(1), KB_BTN(1), KB_BTN(1), KB_BTN(1), KB_BTN(1), KB_BTN(1), KB_BTN(1), KB_BTN(1), KB_BTN(1),
    KB_BTN(1), KB_BTN(1),
    KB_BTN(1), KB_BTN(1), KB_BTN(1), KB_BTN(1), KB_BTN(1), LV_KEYBOARD_CTRL_BUTTON_FLAGS | 1, 4,
    LV_KEYBOARD_CTRL_BUTTON_FLAGS | 1, LV_KEYBOARD_CTRL_BUTTON_FLAGS | 2,
};

/* ------------------------------------------------------------------ estado de la UI */

typedef enum { CARD_DEVICE, CARD_PENDING } card_kind_t;

typedef struct {
    char id[DEVICE_ID_LEN];
    card_kind_t kind;
    lv_obj_t *obj;
    lv_obj_t *name;
    lv_obj_t *state;
    lv_obj_t *info;
    lv_obj_t *sw;  /* CARD_DEVICE */
} card_t;

static card_t *s_cards[DEVICES_MAX]; /* memoria estable: los eventos guardan el puntero */
static size_t s_ncards;

static lv_obj_t *s_net_label;
static lv_obj_t *s_count_label;
static lv_obj_t *s_grid;
static lv_obj_t *s_empty_label;

static devices_t s_snapshot; /* copia del registro para dibujar sin retener su mutex */
static uint32_t s_drawn_revision = UINT32_MAX;
static net_status_t s_drawn_net = (net_status_t)-1;

/* Diálogo de alta (uno a la vez) */
static lv_obj_t *s_adopt_backdrop;
static lv_obj_t *s_adopt_status;
static lv_obj_t *s_adopt_form;
static lv_obj_t *s_adopt_kb;
static lv_obj_t *s_adopt_ta_name;
static lv_obj_t *s_adopt_ta_room;
static lv_obj_t *s_adopt_btns;
static lv_obj_t *s_adopt_close;
static char s_adopt_id[DEVICE_ID_LEN];
static bool s_adopt_sent;

/* Menú del dispositivo (uno a la vez) */
static lv_obj_t *s_menu;
static char s_menu_id[DEVICE_ID_LEN];

/* ------------------------------------------------------------------ utilidades */

static const device_t *snap_find(const char *id)
{
    return devices_find_const(&s_snapshot, id);
}

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, lv_color_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    return l;
}

static void set_text_if_changed(lv_obj_t *l, const char *text)
{
    if (strcmp(lv_label_get_text(l), text) != 0) {
        lv_label_set_text(l, text);
    }
}

static const char *net_text(net_status_t st)
{
    switch (st) {
    case NET_STATUS_UP:             return LV_SYMBOL_WIFI "  Conectado";
    case NET_STATUS_CONNECTING:     return LV_SYMBOL_REFRESH "  Conectando...";
    case NET_STATUS_NOT_CONFIGURED: return LV_SYMBOL_WARNING "  WiFi sin configurar";
    default:                        return LV_SYMBOL_CLOSE "  Sin red";
    }
}

/* ------------------------------------------------------------------ menú del dispositivo */

/* Los diálogos se cierran desde los eventos de sus propios botones: siempre en diferido, para
 * no borrar un objeto mientras LVGL todavía procesa su evento. */
static void menu_close(void)
{
    if (s_menu) {
        lv_msgbox_close_async(s_menu);
        s_menu = NULL;
    }
}

static void confirm_forget_cb(lv_event_t *e)
{
    lv_obj_t *mbox = lv_event_get_user_data(e);
    central_forget(s_menu_id);
    lv_msgbox_close_async(mbox);
}

static void cancel_cb(lv_event_t *e)
{
    lv_msgbox_close_async(lv_event_get_user_data(e));
}

static void menu_action_cb(lv_event_t *e)
{
    intptr_t action = (intptr_t)lv_event_get_user_data(e);
    const device_t *d = snap_find(s_menu_id);
    char name[DEVICE_NAME_LEN];
    strlcpy(name, d ? d->name : s_menu_id, sizeof(name));
    menu_close();

    switch (action) {
    case 0:
        central_cmd(s_menu_id, CP_OP_IDENTIFY, 10);
        break;
    case 1:
        central_cmd(s_menu_id, CP_OP_REBOOT, 0);
        break;
    case 2: {
        lv_obj_t *mb = lv_msgbox_create(NULL);
        lv_obj_set_style_text_font(mb, s_f16, 0);
        lv_msgbox_add_title(mb, "Dar de baja");
        lv_msgbox_add_text_fmt(mb,
                               "¿Dar de baja \"%s\"? Dejará de responder a la central y tendrá que volver "
                               "a darse de alta.",
                               name);
        lv_obj_t *yes = lv_msgbox_add_footer_button(mb, "Dar de baja");
        lv_obj_set_style_bg_color(yes, COLOR_BAD, 0);
        lv_obj_add_event_cb(yes, confirm_forget_cb, LV_EVENT_CLICKED, mb);
        lv_obj_t *no = lv_msgbox_add_footer_button(mb, "Cancelar");
        lv_obj_add_event_cb(no, cancel_cb, LV_EVENT_CLICKED, mb);
        break;
    }
    }
}

static void open_menu(const char *id)
{
    const device_t *d = snap_find(id);
    if (!d) {
        return;
    }
    menu_close();
    strlcpy(s_menu_id, id, sizeof(s_menu_id));

    s_menu = lv_msgbox_create(NULL);
    lv_obj_set_style_text_font(s_menu, s_f16, 0);
    lv_msgbox_add_title(s_menu, d->name);
    lv_msgbox_add_close_button(s_menu);
    lv_msgbox_add_text_fmt(s_menu,
                           "Id: %s\nHabitación: %s\nFirmware: %s\nIP: %s\nSeñal: %d dBm\nReinicios: %u",
                           d->id, d->room[0] ? d->room : "-", d->fw[0] ? d->fw : "-", d->ip[0] ? d->ip : "-",
                           d->rssi, (unsigned)d->reboots);

    if (d->adopted) {
        lv_obj_t *b = lv_msgbox_add_footer_button(s_menu, LV_SYMBOL_EYE_OPEN " Identificar");
        lv_obj_add_event_cb(b, menu_action_cb, LV_EVENT_CLICKED, (void *)0);
        b = lv_msgbox_add_footer_button(s_menu, LV_SYMBOL_REFRESH " Reiniciar");
        lv_obj_add_event_cb(b, menu_action_cb, LV_EVENT_CLICKED, (void *)1);
        if (!d->online) {
            lv_obj_add_state(lv_obj_get_child(lv_msgbox_get_footer(s_menu), 0), LV_STATE_DISABLED);
            lv_obj_add_state(b, LV_STATE_DISABLED);
        }
    }
    lv_obj_t *b = lv_msgbox_add_footer_button(s_menu, d->adopted ? LV_SYMBOL_TRASH " Dar de baja"
                                                                   : LV_SYMBOL_TRASH " Olvidar");
    lv_obj_add_event_cb(b, menu_action_cb, LV_EVENT_CLICKED, (void *)2);
}

/* ------------------------------------------------------------------ diálogo de alta */

static void adopt_close(void)
{
    if (s_adopt_backdrop) {
        lv_obj_delete_async(s_adopt_backdrop); /* borra también el teclado y el formulario */
        s_adopt_backdrop = NULL;
        s_adopt_kb = NULL;
    }
    s_adopt_id[0] = '\0';
    s_adopt_sent = false;
}

static void adopt_close_cb(lv_event_t *e)
{
    adopt_close();
}

static void adopt_reject_cb(lv_event_t *e)
{
    central_adopt_reject(s_adopt_id);
    adopt_close();
}

static void adopt_approve_cb(lv_event_t *e)
{
    const char *name = lv_textarea_get_text(s_adopt_ta_name);
    const char *room = lv_textarea_get_text(s_adopt_ta_room);
    if (!cp_name_valid(name)) {
        lv_label_set_text(s_adopt_status, "El nombre debe tener entre 1 y 31 bytes (las tildes ocupan 2).");
        lv_obj_set_style_text_color(s_adopt_status, COLOR_BAD, 0);
        return;
    }
    if (!cp_room_valid(room)) {
        lv_label_set_text(s_adopt_status, "La habitación solo admite a-z, 0-9 y guiones.");
        lv_obj_set_style_text_color(s_adopt_status, COLOR_BAD, 0);
        return;
    }
    if (!central_adopt_approve(s_adopt_id, name, room)) {
        lv_label_set_text(s_adopt_status, "La central está ocupada: inténtalo de nuevo.");
        return;
    }
    s_adopt_sent = true;
    lv_obj_set_hidden(s_adopt_form, true);
    lv_obj_set_hidden(s_adopt_kb, true);
    lv_obj_set_hidden(s_adopt_btns, true);
    lv_obj_set_hidden(s_adopt_close, false);
    lv_obj_set_style_text_color(s_adopt_status, COLOR_ON, 0);
    lv_label_set_text(s_adopt_status, "Aprobado. Ahora toca la tapa del interruptor (tienes 60 s).");
}

static void ta_focus_cb(lv_event_t *e)
{
    if (s_adopt_kb) {
        lv_keyboard_set_textarea(s_adopt_kb, lv_event_get_target(e));
    }
}

static lv_obj_t *adopt_textarea(lv_obj_t *parent, const char *placeholder, uint32_t max_len)
{
    lv_obj_t *ta = lv_textarea_create(parent);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_max_length(ta, max_len);
    lv_textarea_set_placeholder_text(ta, placeholder);
    lv_obj_set_width(ta, lv_pct(100));
    lv_obj_set_style_text_font(ta, s_f20, 0);
    lv_obj_add_event_cb(ta, ta_focus_cb, LV_EVENT_FOCUSED, NULL);
    return ta;
}

static lv_obj_t *dialog_button(lv_obj_t *parent, const char *text, lv_color_t color, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_style_bg_color(b, color, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = label(b, s_f20, COLOR_TEXT);
    lv_label_set_text(l, text);
    lv_obj_center(l);
    return b;
}

static void open_adopt_dialog(const char *id)
{
    const device_t *d = snap_find(id);
    if (!d) {
        return;
    }
    adopt_close();
    menu_close();
    strlcpy(s_adopt_id, id, sizeof(s_adopt_id));

    s_adopt_backdrop = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_adopt_backdrop, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(s_adopt_backdrop, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_adopt_backdrop, LV_OPA_70, 0);
    lv_obj_set_style_border_width(s_adopt_backdrop, 0, 0);
    lv_obj_set_style_radius(s_adopt_backdrop, 0, 0);
    lv_obj_set_scrollable(s_adopt_backdrop, false);

    lv_obj_t *panel = lv_obj_create(s_adopt_backdrop);
    lv_obj_set_size(panel, 640, LV_SIZE_CONTENT);
    lv_obj_align(panel, LV_ALIGN_TOP_MID, 0, 24);
    lv_obj_set_style_bg_color(panel, COLOR_CARD, 0);
    lv_obj_set_style_border_width(panel, 0, 0);
    lv_obj_set_style_pad_all(panel, 20, 0);
    lv_obj_set_style_pad_gap(panel, 12, 0);
    lv_obj_set_flex_flow(panel, LV_FLEX_FLOW_COLUMN);

    lv_obj_t *title = label(panel, s_f28, COLOR_TEXT);
    lv_label_set_text(title, "Dar de alta un interruptor");
    lv_obj_t *sub = label(panel, s_f16, COLOR_MUTED);
    lv_label_set_text_fmt(sub, "Id %s", d->id);

    s_adopt_form = lv_obj_create(panel);
    lv_obj_set_size(s_adopt_form, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(s_adopt_form, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_adopt_form, 0, 0);
    lv_obj_set_style_pad_all(s_adopt_form, 0, 0);
    lv_obj_set_style_pad_gap(s_adopt_form, 8, 0);
    lv_obj_set_flex_flow(s_adopt_form, LV_FLEX_FLOW_COLUMN);
    s_adopt_ta_name = adopt_textarea(s_adopt_form, "Nombre (por ejemplo, Sala)", 31);
    lv_textarea_set_text(s_adopt_ta_name, strcmp(d->name, d->id) == 0 ? "" : d->name);
    s_adopt_ta_room = adopt_textarea(s_adopt_form, "Habitación (opcional: sala, cocina...)", 24);
    lv_textarea_set_accepted_chars(s_adopt_ta_room, "abcdefghijklmnopqrstuvwxyz0123456789-");

    s_adopt_status = label(panel, s_f16, COLOR_MUTED);
    lv_label_set_long_mode(s_adopt_status, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s_adopt_status, lv_pct(100));
    lv_label_set_text(s_adopt_status,
                      "Al aprobar, el LED del interruptor parpadea: confirma tocando su tapa.");

    s_adopt_btns = lv_obj_create(panel);
    lv_obj_set_size(s_adopt_btns, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(s_adopt_btns, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_adopt_btns, 0, 0);
    lv_obj_set_style_pad_all(s_adopt_btns, 0, 0);
    lv_obj_set_flex_flow(s_adopt_btns, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_gap(s_adopt_btns, 12, 0);
    dialog_button(s_adopt_btns, LV_SYMBOL_OK " Aprobar", lv_color_hex(0x2e7d32), adopt_approve_cb);
    dialog_button(s_adopt_btns, "Rechazar", COLOR_BAD, adopt_reject_cb);
    dialog_button(s_adopt_btns, "Cancelar", COLOR_OFF, adopt_close_cb);

    s_adopt_close = dialog_button(panel, "Cerrar", COLOR_OFF, adopt_close_cb);
    lv_obj_set_hidden(s_adopt_close, true);

    s_adopt_kb = lv_keyboard_create(s_adopt_backdrop);
    lv_obj_set_style_text_font(s_adopt_kb, s_f20, 0);
    lv_keyboard_set_map(s_adopt_kb, LV_KEYBOARD_MODE_TEXT_LOWER, KB_MAP_LC, KB_CTRL_LC);
    lv_keyboard_set_textarea(s_adopt_kb, s_adopt_ta_name);
}

/* Refleja en el diálogo abierto la fase del alta que lleva la central. */
static void adopt_dialog_refresh(void)
{
    if (!s_adopt_backdrop || !s_adopt_sent) {
        return;
    }
    const device_t *d = snap_find(s_adopt_id);
    if (!d) {
        lv_label_set_text(s_adopt_status, "El interruptor dejó de anunciarse.");
        lv_obj_set_style_text_color(s_adopt_status, COLOR_BAD, 0);
        return;
    }
    switch (d->adopt_phase) {
    case ADOPT_DONE:
        lv_obj_set_style_text_color(s_adopt_status, lv_color_hex(0x66bb6a), 0);
        set_text_if_changed(s_adopt_status, LV_SYMBOL_OK " Alta completada. El interruptor se conectará en unos segundos.");
        break;
    case ADOPT_TIMEOUT:
        lv_obj_set_style_text_color(s_adopt_status, COLOR_BAD, 0);
        set_text_if_changed(s_adopt_status, "No se tocó la tapa a tiempo. Cierra y vuelve a intentarlo.");
        break;
    default:
        break;
    }
}

/* ------------------------------------------------------------------ tarjetas */

static void card_sw_cb(lv_event_t *e)
{
    card_t *c = lv_event_get_user_data(e);
    bool on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    if (!central_cmd(c->id, CP_OP_SET, on)) {
        ESP_LOGW(TAG, "la central está ocupada: orden descartada");
    }
}

static void card_long_cb(lv_event_t *e)
{
    card_t *c = lv_event_get_user_data(e);
    if (c->kind == CARD_DEVICE) {
        open_menu(c->id);
    }
}

static void card_adopt_cb(lv_event_t *e)
{
    card_t *c = lv_event_get_user_data(e);
    open_adopt_dialog(c->id);
}

static card_t *card_create(const device_t *d)
{
    card_t *c = lv_malloc_zeroed(sizeof(card_t));
    if (!c) {
        return NULL;
    }
    strlcpy(c->id, d->id, sizeof(c->id));
    c->kind = (d->pending && !d->adopted) ? CARD_PENDING : CARD_DEVICE;

    c->obj = lv_obj_create(s_grid);
    lv_obj_set_size(c->obj, CARD_W, CARD_H);
    lv_obj_set_style_bg_color(c->obj, COLOR_CARD, 0);
    lv_obj_set_style_border_side(c->obj, LV_BORDER_SIDE_LEFT, 0);
    lv_obj_set_style_border_width(c->obj, 6, 0);
    lv_obj_set_style_radius(c->obj, 12, 0);
    lv_obj_set_style_pad_all(c->obj, 16, 0);
    lv_obj_set_scrollable(c->obj, false);
    lv_obj_add_event_cb(c->obj, card_long_cb, LV_EVENT_LONG_PRESSED, c);

    c->name = label(c->obj, s_f20, COLOR_TEXT);
    lv_label_set_long_mode(c->name, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(c->name, lv_pct(100));
    lv_obj_align(c->name, LV_ALIGN_TOP_LEFT, 0, 0);

    c->info = label(c->obj, s_f16, COLOR_MUTED);
    lv_label_set_long_mode(c->info, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(c->info, lv_pct(100));
    lv_obj_align(c->info, LV_ALIGN_LEFT_MID, 0, 0);

    c->state = label(c->obj, s_f16, COLOR_MUTED);
    lv_obj_align(c->state, LV_ALIGN_BOTTOM_LEFT, 0, 0);

    if (c->kind == CARD_DEVICE) {
        c->sw = lv_switch_create(c->obj);
        lv_obj_set_size(c->sw, 72, 36);
        lv_obj_align(c->sw, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
        lv_obj_add_event_cb(c->sw, card_sw_cb, LV_EVENT_VALUE_CHANGED, c);
    } else {
        lv_obj_t *b = lv_button_create(c->obj);
        lv_obj_align(b, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
        lv_obj_set_style_bg_color(b, COLOR_NEW, 0);
        lv_obj_add_event_cb(b, card_adopt_cb, LV_EVENT_CLICKED, c);
        lv_obj_t *l = label(b, s_f16, COLOR_TEXT);
        lv_label_set_text(l, LV_SYMBOL_PLUS " Dar de alta");
    }
    return c;
}

static void card_destroy(card_t *c)
{
    lv_obj_delete(c->obj);
    lv_free(c);
}

static void card_update(card_t *c, const device_t *d)
{
    char buf[96];
    lv_color_t accent;
    const char *state;

    set_text_if_changed(c->name, d->name);

    if (c->kind == CARD_PENDING) {
        accent = COLOR_NEW;
        state = d->adopt_phase == ADOPT_WAIT_BUTTON ? "Esperando la tapa..." : "Nuevo, sin alta";
        snprintf(buf, sizeof(buf), "Id %s", d->id);
    } else {
        if (d->revoked) {
            accent = COLOR_BAD;
            state = "Revocado (mantén pulsado)";
        } else if (!d->online) {
            accent = COLOR_BAD;
            state = "Fuera de línea";
        } else if (d->cmd_status == CMD_SENT) {
            accent = COLOR_MUTED;
            state = "Enviando...";
        } else if (d->cmd_status == CMD_NO_RESPONSE) {
            accent = COLOR_BAD;
            state = "Sin respuesta";
        } else if (d->cmd_status == CMD_FAILED) {
            accent = COLOR_BAD;
            state = "La orden falló";
        } else if (d->state == DEVICE_STATE_ON) {
            accent = COLOR_ON;
            state = "Encendida";
        } else if (d->state == DEVICE_STATE_OFF) {
            accent = COLOR_OFF;
            state = "Apagada";
        } else {
            accent = COLOR_MUTED;
            state = "Sin estado";
        }
        if (d->online) {
            snprintf(buf, sizeof(buf), "%s%s%d dBm", d->room, d->room[0] ? "  ·  " : "", d->rssi);
        } else {
            snprintf(buf, sizeof(buf), "%s", d->room);
        }

        /* El mando sigue al estado real; no se toca mientras el usuario lo está pulsando. */
        bool usable = d->adopted && d->online && d->cmd_status != CMD_SENT;
        if (usable) {
            lv_obj_remove_state(c->sw, LV_STATE_DISABLED);
        } else {
            lv_obj_add_state(c->sw, LV_STATE_DISABLED);
        }
        if (!lv_obj_has_state(c->sw, LV_STATE_PRESSED) && d->cmd_status != CMD_SENT) {
            if (d->state == DEVICE_STATE_ON) {
                lv_obj_add_state(c->sw, LV_STATE_CHECKED);
            } else {
                lv_obj_remove_state(c->sw, LV_STATE_CHECKED);
            }
        }
    }
    set_text_if_changed(c->info, buf);
    set_text_if_changed(c->state, state);
    lv_obj_set_style_border_color(c->obj, accent, 0);
    lv_obj_set_style_text_color(c->state, accent, 0);
}

static void sync_cards(void)
{
    /* 1. Quitar las tarjetas de dispositivos que ya no están o cambiaron de tipo. */
    for (size_t i = 0; i < s_ncards;) {
        const device_t *d = snap_find(s_cards[i]->id);
        card_kind_t kind = (d && d->pending && !d->adopted) ? CARD_PENDING : CARD_DEVICE;
        if (!d || kind != s_cards[i]->kind) {
            card_destroy(s_cards[i]);
            memmove(&s_cards[i], &s_cards[i + 1], (s_ncards - i - 1) * sizeof(card_t *));
            s_ncards--;
            continue;
        }
        i++;
    }
    /* 2. Crear las que faltan y actualizar todas en su sitio. */
    for (size_t i = 0; i < s_snapshot.count; i++) {
        const device_t *d = &s_snapshot.items[i];
        card_t *c = NULL;
        for (size_t j = 0; j < s_ncards; j++) {
            if (strcmp(s_cards[j]->id, d->id) == 0) {
                c = s_cards[j];
                break;
            }
        }
        if (!c && s_ncards < DEVICES_MAX) {
            c = card_create(d);
            if (c) {
                s_cards[s_ncards++] = c;
            }
        }
        if (c) {
            card_update(c, d);
        }
    }
}

/* ------------------------------------------------------------------ refresco */

/* Corre dentro de la tarea de LVGL (con su bloqueo ya tomado). */
static void refresh_cb(lv_timer_t *t)
{
    net_status_t net = app_net_status();
    if (net != s_drawn_net) {
        lv_label_set_text(s_net_label, net_text(net));
        s_drawn_net = net;
    }

    devices_t *reg = app_devices_lock();
    bool changed = reg->revision != s_drawn_revision;
    if (changed) {
        memcpy(&s_snapshot, reg, sizeof(s_snapshot));
    }
    app_devices_unlock();
    if (!changed) {
        return;
    }
    s_drawn_revision = s_snapshot.revision;

    size_t adopted = 0, online = 0, pending = 0;
    for (size_t i = 0; i < s_snapshot.count; i++) {
        const device_t *d = &s_snapshot.items[i];
        adopted += d->adopted;
        online += d->adopted && d->online;
        pending += d->pending && !d->adopted;
    }
    if (pending) {
        lv_label_set_text_fmt(s_count_label, "%u de %u en línea  ·  %u nuevo%s", (unsigned)online,
                              (unsigned)adopted, (unsigned)pending, pending == 1 ? "" : "s");
    } else {
        lv_label_set_text_fmt(s_count_label, "%u de %u en línea", (unsigned)online, (unsigned)adopted);
    }

    sync_cards();
    lv_obj_set_hidden(s_empty_label, s_snapshot.count > 0);
    adopt_dialog_refresh();
}

static void build_screen(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, COLOR_BG, 0);
    lv_obj_set_style_text_color(scr, COLOR_TEXT, 0);
    lv_obj_set_style_text_font(scr, s_f16, 0);

    lv_obj_t *bar = lv_obj_create(scr);
    lv_obj_set_size(bar, lv_pct(100), BAR_H);
    lv_obj_align(bar, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_bg_color(bar, COLOR_CARD, 0);
    lv_obj_set_style_border_width(bar, 0, 0);
    lv_obj_set_style_radius(bar, 0, 0);
    lv_obj_set_style_pad_hor(bar, 24, 0);
    lv_obj_set_scrollable(bar, false);

    lv_obj_t *title = label(bar, s_f28, COLOR_TEXT);
    lv_label_set_text(title, LV_SYMBOL_HOME "  Casa");
    lv_obj_align(title, LV_ALIGN_LEFT_MID, 0, 0);

    s_net_label = label(bar, s_f16, COLOR_MUTED);
    lv_obj_align(s_net_label, LV_ALIGN_RIGHT_MID, 0, 0);

    s_count_label = label(bar, s_f16, COLOR_MUTED);
    lv_obj_align(s_count_label, LV_ALIGN_CENTER, 0, 0);

    s_grid = lv_obj_create(scr);
    lv_obj_set_size(s_grid, lv_pct(100), lv_pct(100));
    lv_obj_set_style_pad_top(s_grid, BAR_H + 24, 0);
    lv_obj_set_style_pad_hor(s_grid, 24, 0);
    lv_obj_set_style_pad_gap(s_grid, 20, 0);
    lv_obj_set_style_bg_opa(s_grid, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_grid, 0, 0);
    lv_obj_set_flex_flow(s_grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_move_background(s_grid);

    s_empty_label = label(scr, s_f20, COLOR_MUTED);
    lv_label_set_text(s_empty_label, "Esperando interruptores...\nLos nuevos aparecen aquí para darlos de alta.");
    lv_obj_set_style_text_align(s_empty_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_empty_label, LV_ALIGN_CENTER, 0, 36);

    lv_timer_create(refresh_cb, REFRESH_MS, NULL);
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
    s_f16 = make_font(16, &lv_font_montserrat_16);
    s_f20 = make_font(20, &lv_font_montserrat_20);
    s_f28 = make_font(28, &lv_font_montserrat_28);
    build_screen();
    bsp_display_unlock();
    return ESP_OK;
}
