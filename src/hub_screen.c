/*
 * Cornix Ball hub screen (128x64 SSD1306) - clean, modern layout:
 *
 *   800 CPI                 BT1 (o)
 *
 *               MOUSE                     <- active layer, large
 *
 *   L        82   R        79   B        64
 *   (=======   )  (=======   )  (=====     )   <- rounded progress bars
 *
 * Add-on mode: layer / left battery / right battery / Bluetooth come from the Cornix left
 * half (hub_status_sender.c); B is the hub's own battery.
 * Standalone mode (no keyboard): the hub shows its own layer, Bluetooth and one wide
 * battery bar. CPI is the trackball setting in both.
 */
#include <zephyr/kernel.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <lvgl.h>
#include <zephyr/devicetree.h>

#include <zmk/display.h>
#include <zmk/battery.h>
#include <zmk/event_manager.h>
#include <zmk/events/battery_state_changed.h>
#if IS_ENABLED(CONFIG_ZMK_SPLIT)
#include <zmk/events/split_peripheral_status_changed.h>
#else
/* standalone mouse: the hub knows its own layer and Bluetooth state */
#include <zmk/keymap.h>
#include <zmk/ble.h>
#include <zmk/events/layer_state_changed.h>
#include <zmk/events/ble_active_profile_changed.h>
#endif

#include <zephyr/logging/log.h>
LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#include "hub_status.h"

/* ---------------- state (written by messages/events, drawn on the display thread) ---------- */
#define MAX_FOLLOWERS 4
static struct {
    char layer[8];
    int batt_left;                  /* -1 = unknown */
    int batt_follower[MAX_FOLLOWERS];
    int batt_hub;
    int bt_profile;                 /* -1 = unknown */
    bool bt_connected;
    bool linked;                    /* hub <-> Cornix link */
} st = {.layer = "", .batt_left = -1, .batt_follower = {-1, -1, -1, -1},
        .batt_hub = -1, .bt_profile = -1};

#if !IS_ENABLED(CONFIG_ZMK_SPLIT)
static void read_own_layer(void);
static void read_own_bt(void);
#endif

/* the right half's level = the follower slot that is NOT this hub (furthest from our own %) */
static int right_battery(void) {
    int best = -1, best_diff = -1;
    for (int i = 0; i < MAX_FOLLOWERS; i++) {
        if (st.batt_follower[i] < 0) {
            continue;
        }
        int diff = (st.batt_hub < 0) ? 0 : abs(st.batt_follower[i] - st.batt_hub);
        if (diff > best_diff) {
            best_diff = diff;
            best = st.batt_follower[i];
        }
    }
    return best;
}

/* ---------------- LVGL objects ---------------- */
#define FONT_SMALL &lv_font_montserrat_12
#define FONT_LAYER &lv_font_montserrat_16

#if DT_NODE_HAS_PROP(DT_NODELABEL(trackball), cpi)
#define HUB_CPI DT_PROP(DT_NODELABEL(trackball), cpi)
#else
#define HUB_CPI 0
#endif

static lv_obj_t *lbl_bt, *bt_dot, *lbl_layer, *layer_box;
static char shown_layer[8];
static lv_obj_t *bar_fill[3], *bar_val[3];
static int bar_w[3];

/* layer switch animation: the new name rolls up into place (odometer style), 220 ms */
#define LAYER_BOX_Y 16
#define LAYER_BOX_H 22
#define LAYER_Y 2                  /* resting y inside the box */
#define LAYER_ANIM_MS 220

static void anim_y_cb(void *obj, int32_t v) { lv_obj_set_y((lv_obj_t *)obj, v); }

static void set_layer_text(const char *txt) {
    if (strncmp(shown_layer, txt, sizeof(shown_layer)) == 0) {
        return;                    /* same name (e.g. periodic resend): no animation */
    }
    bool first = shown_layer[0] == '\0';
    strncpy(shown_layer, txt, sizeof(shown_layer) - 1);
    lv_label_set_text(lbl_layer, txt);
    if (first) {
        lv_obj_set_y(lbl_layer, LAYER_Y);
        return;
    }
    lv_anim_delete(lbl_layer, anim_y_cb);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, lbl_layer);
    lv_anim_set_exec_cb(&a, anim_y_cb);
    lv_anim_set_values(&a, LAYER_BOX_H, LAYER_Y);      /* start just below the box (hidden) */
    lv_anim_set_duration(&a, LAYER_ANIM_MS);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
}

static lv_style_t base_style;

#define COL_W 39       /* each battery column */
#define COL_STEP 44
#define BAR_Y 57
#define BAR_H 5

/* black = lit pixel on this OLED (same convention as ZMK's other screens) */
static lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h, bool filled, int radius) {
    lv_obj_t *r = lv_obj_create(parent);
    lv_obj_remove_style_all(r);
    lv_obj_set_pos(r, x, y);
    lv_obj_set_size(r, w, h);
    lv_obj_set_style_radius(r, radius, 0);
    lv_obj_set_style_bg_color(r, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(r, filled ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    if (!filled) {
        lv_obj_set_style_border_color(r, lv_color_black(), 0);
        lv_obj_set_style_border_width(r, 1, 0);
        lv_obj_set_style_border_opa(r, LV_OPA_COVER, 0);
    }
    return r;
}

static void make_battery(lv_obj_t *parent, int i, const char *name, int x0, int w) {
    bar_w[i] = w;
    lv_obj_t *cap = lv_label_create(parent);
    lv_label_set_text(cap, name);
    lv_obj_set_pos(cap, x0, 41);

    bar_val[i] = lv_label_create(parent);
    lv_obj_set_width(bar_val[i], w - 10);
    lv_obj_set_style_text_align(bar_val[i], LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_pos(bar_val[i], x0 + 10, 41);
    lv_label_set_text(bar_val[i], "--");

    box(parent, x0, BAR_Y, w, BAR_H, false, 0);                     /* outline */
    bar_fill[i] = box(parent, x0, BAR_Y, 0, BAR_H, true, 0);        /* fill */
}

static void set_battery(int i, int pct) {
    if (!bar_fill[i]) {
        return;
    }
    if (pct < 0) {
        lv_obj_set_width(bar_fill[i], 0);
        lv_label_set_text(bar_val[i], "--");
        return;
    }
    if (pct > 100) {
        pct = 100;
    }
    int w = (bar_w[i] * pct) / 100;
    if (pct > 0 && w < 4) {
        w = 4;      /* keep a visible sliver */
    }
    lv_obj_set_width(bar_fill[i], w);
    lv_label_set_text_fmt(bar_val[i], "%d", pct);
}

static void redraw(void) {
    if (!lbl_layer) {
        return;
    }
    if (!st.linked) {
        set_layer_text("NO LINK");
    } else if (st.layer[0] == '\0') {
        set_layer_text("...");
    } else {
        set_layer_text(st.layer);
    }

    if (st.bt_profile < 0) {
        lv_label_set_text(lbl_bt, "BT");
    } else {
        lv_label_set_text_fmt(lbl_bt, "BT%d", st.bt_profile + 1);
    }
    lv_obj_set_style_bg_opa(bt_dot, st.bt_connected ? LV_OPA_COVER : LV_OPA_TRANSP, 0);

    set_battery(0, st.linked ? st.batt_left : -1);
    set_battery(1, st.linked ? right_battery() : -1);
    set_battery(2, st.batt_hub);
}

static void redraw_work_cb(struct k_work *work) { redraw(); }
static K_WORK_DEFINE(redraw_work, redraw_work_cb);

static void request_redraw(void) {
    if (zmk_display_is_initialized()) {
        k_work_submit_to_queue(zmk_display_work_q(), &redraw_work);
    }
}

lv_obj_t *zmk_display_status_screen(void) {
    lv_obj_t *screen = lv_obj_create(NULL);

    lv_style_init(&base_style);
    lv_style_set_bg_color(&base_style, lv_color_white());
    lv_style_set_bg_opa(&base_style, LV_OPA_COVER);
    lv_style_set_text_color(&base_style, lv_color_black());
    lv_style_set_text_font(&base_style, FONT_SMALL);
    lv_obj_add_style(screen, &base_style, LV_PART_MAIN);

    /* top row: CPI left, Bluetooth right */
    lv_obj_t *cpi = lv_label_create(screen);
    lv_label_set_text_fmt(cpi, "%d CPI", HUB_CPI);
    lv_obj_set_pos(cpi, 0, 0);

    bt_dot = box(screen, 123, 3, 5, 5, false, 0);
    lbl_bt = lv_label_create(screen);
    lv_obj_set_width(lbl_bt, 40);
    lv_obj_set_style_text_align(lbl_bt, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_pos(lbl_bt, 80, 0);

    /* middle: active layer, inside a clipping box so the switch animation stays tidy */
    layer_box = lv_obj_create(screen);
    lv_obj_remove_style_all(layer_box);
    lv_obj_set_pos(layer_box, 0, LAYER_BOX_Y);
    lv_obj_set_size(layer_box, 128, LAYER_BOX_H);
    lv_obj_clear_flag(layer_box, LV_OBJ_FLAG_SCROLLABLE);

    lbl_layer = lv_label_create(layer_box);
    lv_obj_set_style_text_font(lbl_layer, FONT_LAYER, 0);
    lv_obj_set_style_text_letter_space(lbl_layer, 1, 0);
    lv_obj_set_width(lbl_layer, 128);
    lv_obj_set_style_text_align(lbl_layer, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(lbl_layer, 0, LAYER_Y);

    /* bottom: batteries */
#if IS_ENABLED(CONFIG_ZMK_SPLIT)
    make_battery(screen, 0, "L", 0 * COL_STEP, COL_W);
    make_battery(screen, 1, "R", 1 * COL_STEP, COL_W);
    make_battery(screen, 2, "B", 2 * COL_STEP, COL_W);
#else
    make_battery(screen, 2, "BATTERY", 0, 128);       /* standalone: one wide bar */
    st.linked = true;
#endif

    st.batt_hub = zmk_battery_state_of_charge();
#if !IS_ENABLED(CONFIG_ZMK_SPLIT)
    read_own_layer();
    read_own_bt();
#endif
    redraw();
    return screen;
}

/* ---------------- messages from the Cornix left half ---------------- */
void hub_screen_on_message(uint32_t p1, uint32_t p2) {
    switch (HUB_ST_KIND(p1)) {
    case HUB_ST_LAYER: {
        char n[8] = {(char)(p1 >> 16), (char)(p1 >> 8), (char)p1, (char)(p2 >> 24),
                     (char)(p2 >> 16), (char)(p2 >> 8), (char)p2, 0};
        memcpy(st.layer, n, sizeof(n));
        break;
    }
    case HUB_ST_BATT_L:
        st.batt_left = (int)p2;
        break;
    case HUB_ST_BATT_P:
        if ((p1 & 0xFF) < MAX_FOLLOWERS) {
            st.batt_follower[p1 & 0xFF] = (int)p2;
        }
        break;
    case HUB_ST_BT:
        st.bt_profile = (int)(p1 & 0xFF);
        st.bt_connected = p2 != 0;
        break;
    default:
        return;
    }
    st.linked = true;
    request_redraw();
}

/* ---------------- the hub's own events ---------------- */
#if !IS_ENABLED(CONFIG_ZMK_SPLIT)
static void read_own_layer(void) {
    zmk_keymap_layer_index_t idx = zmk_keymap_highest_layer_active();
    const char *name = zmk_keymap_layer_name(zmk_keymap_layer_index_to_id(idx));
    memset(st.layer, 0, sizeof(st.layer));
    if (name && name[0]) {
        strncpy(st.layer, name, sizeof(st.layer) - 1);
    } else {
        snprintf(st.layer, sizeof(st.layer), "L%d", idx);
    }
}

static void read_own_bt(void) {
    st.bt_profile = zmk_ble_active_profile_index();
    st.bt_connected = zmk_ble_active_profile_is_connected();
}
#endif

static int hub_screen_listener(const zmk_event_t *eh) {
    const struct zmk_battery_state_changed *b = as_zmk_battery_state_changed(eh);
    if (b) {
        st.batt_hub = b->state_of_charge;
        request_redraw();
        return ZMK_EV_EVENT_BUBBLE;
    }
#if IS_ENABLED(CONFIG_ZMK_SPLIT)
    const struct zmk_split_peripheral_status_changed *s =
        as_zmk_split_peripheral_status_changed(eh);
    if (s) {
        st.linked = s->connected;
        request_redraw();
    }
#else
    if (as_zmk_layer_state_changed(eh)) {
        read_own_layer();
        request_redraw();
    } else if (as_zmk_ble_active_profile_changed(eh)) {
        read_own_bt();
        request_redraw();
    }
#endif
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(hub_screen, hub_screen_listener);
ZMK_SUBSCRIPTION(hub_screen, zmk_battery_state_changed);
#if IS_ENABLED(CONFIG_ZMK_SPLIT)
ZMK_SUBSCRIPTION(hub_screen, zmk_split_peripheral_status_changed);
#else
ZMK_SUBSCRIPTION(hub_screen, zmk_layer_state_changed);
ZMK_SUBSCRIPTION(hub_screen, zmk_ble_active_profile_changed);
#endif
