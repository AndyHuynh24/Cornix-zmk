/*
 * Cornix Ball hub screen: SSD1306 128x64 standing upright in the case, drawn as a 64 x 128 portrait
 * screen (turned in software, see "portrait" below). Static, no animation:
 *
 *      MOUSE        <- active layer, largest font that fits
 *   ----------
 *   BT1        o    <- Bluetooth profile, dot filled = connected
 *   800 CPI
 *
 *   LEFT     82%
 *   [=======   ]
 *   RIGHT    79%
 *   [=======   ]
 *   BALL     64%
 *   [=====     ]
 *
 * Add-on mode: layer / left battery / right battery / Bluetooth come from the Cornix left
 * half (hub_status_sender.c); BALL is the hub's own battery.
 * Standalone mode: the hub shows its own Bluetooth. If the Cornix's broadcast is heard
 * (CONFIG_ZMK_HUB_LAYER_BEACON_RX), the layer and LEFT / RIGHT batteries come from it, else one
 * battery bar. CPI is the trackball setting in all modes.
 */
#include <zephyr/kernel.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <lvgl.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/display.h>

#include <zmk/display.h>
#include <zmk/battery.h>
#include <zmk/event_manager.h>
#include <zmk/events/battery_state_changed.h>

/* HUB_ADDON: hub is a side device of the Cornix left half (gets status messages).
 * otherwise the hub runs the show itself: standalone mouse, or BRAIN (Cornix main controller). */
#define HUB_ADDON (IS_ENABLED(CONFIG_ZMK_SPLIT) && !IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL))
#define HUB_BRAIN (IS_ENABLED(CONFIG_ZMK_SPLIT) && IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL))

#if HUB_ADDON
#include <zmk/events/split_peripheral_status_changed.h>
#else
#include <zmk/keymap.h>
#include <zmk/ble.h>
#include <zmk/events/layer_state_changed.h>
#include <zmk/events/ble_active_profile_changed.h>
#endif
#if HUB_BRAIN
#include <zmk/events/position_state_changed.h>
#endif

#include <zephyr/logging/log.h>
LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#include "hub_status.h"
#include "ball_cpi.h"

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

#if !HUB_ADDON
static void read_own_layer(void);
static void read_own_bt(void);
#endif

#if HUB_BRAIN
/* which split source is the left half: learned from which keys it sends */
static int src_batt[2] = {-1, -1};
static int left_src = 0;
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

/* ---------------- portrait: LVGL draws 64 x 128, turned onto the 128 x 64 panel ----------------
 * The SSD1306 itself can only flip by 180 degrees, so the quarter turn is done here: LVGL is told
 * the screen is 64 wide and 128 tall, and this flush puts each pixel where it belongs on the
 * panel, keeps a copy of the whole panel, and sends only the part that changed. */
#define PHYS_W 128
#define PHYS_H 64
#define SCR_W 64
#define SCR_H 128
#define ROTATION CONFIG_ZMK_HUB_SCREEN_ROTATION   /* 90 or 270: upside down? switch it in the .conf */
BUILD_ASSERT(ROTATION == 90 || ROTATION == 270, "CONFIG_ZMK_HUB_SCREEN_ROTATION must be 90 or 270");

static const struct device *oled = DEVICE_DT_GET(DT_CHOSEN(zephyr_display));
static uint8_t panel[PHYS_W * PHYS_H / 8];   /* the panel's own layout: 8 rows per byte */
static uint8_t panel_out[PHYS_W * PHYS_H / 8];
static bool panel_ready;

static void portrait_flush(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map) {
    struct display_capabilities caps;
    display_get_capabilities(oled, &caps);
    const bool inverted = caps.current_pixel_format == PIXEL_FORMAT_MONO01;
    if (!panel_ready) {
        memset(panel, inverted ? 0xFF : 0x00, sizeof(panel));
        panel_ready = true;
    }

    const uint8_t *src = px_map + 8;   /* LVGL puts a 2-colour palette first */
    const int w = lv_area_get_width(area);
    const int h = lv_area_get_height(area);
    const uint32_t stride = lv_draw_buf_width_to_stride(w, LV_COLOR_FORMAT_I1);

    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            bool lit = (src[y * stride + x / 8] >> (7 - x % 8)) & 1;
            int sx = area->x1 + x, sy = area->y1 + y;
#if ROTATION == 90
            int px = sy, py = PHYS_H - 1 - sx;
#else
            int px = PHYS_W - 1 - sy, py = sx;
#endif
            uint8_t *b = &panel[px + (py / 8) * PHYS_W];
            if (lit != inverted) {
                *b |= BIT(py % 8);
            } else {
                *b &= ~BIT(py % 8);
            }
        }
    }

    /* the changed part, in panel coordinates (whole 8-row pages) */
#if ROTATION == 90
    int px0 = area->y1, px1 = area->y2;
    int py0 = PHYS_H - 1 - area->x2, py1 = PHYS_H - 1 - area->x1;
#else
    int px0 = PHYS_W - 1 - area->y2, px1 = PHYS_W - 1 - area->y1;
    int py0 = area->x1, py1 = area->x2;
#endif
    px0 = CLAMP(px0, 0, PHYS_W - 1);
    px1 = CLAMP(px1, 0, PHYS_W - 1);
    int page0 = CLAMP(py0, 0, PHYS_H - 1) / 8;
    int page1 = CLAMP(py1, 0, PHYS_H - 1) / 8;
    int pw = px1 - px0 + 1;
    int pages = page1 - page0 + 1;
    for (int p = 0; p < pages; p++) {
        memcpy(&panel_out[p * pw], &panel[(page0 + p) * PHYS_W + px0], pw);
    }
    struct display_buffer_descriptor desc = {
        .buf_size = pw * pages,
        .width = pw,
        .pitch = pw,
        .height = pages * 8,
        .frame_incomplete = !lv_display_flush_is_last(disp),
    };
    display_write(oled, px0, page0 * 8, &desc, panel_out);
    lv_display_flush_ready(disp);
}

static void portrait_start(void) {
    lv_display_t *disp = lv_display_get_default();
    lv_display_set_flush_cb(disp, portrait_flush);
    lv_display_set_resolution(disp, SCR_W, SCR_H);
}

/* ---------------- LVGL objects ---------------- */
#define FONT_SMALL &lv_font_montserrat_12

/* largest font in the list whose text fits the width */
static const lv_font_t *fit_font(const char *txt, const lv_font_t *const *fonts, int n, int max_w,
                                 int letter_space) {
    for (int i = 0; i < n; i++) {
        if (lv_text_get_width(txt, strlen(txt), fonts[i], letter_space) <= max_w) {
            return fonts[i];
        }
    }
    return fonts[n - 1];
}

static const lv_font_t *const layer_fonts[] = {&lv_font_montserrat_20, &lv_font_montserrat_16,
                                               &lv_font_montserrat_12};
static const lv_font_t *const number_fonts[] = {&lv_font_montserrat_28, &lv_font_montserrat_20,
                                                &lv_font_montserrat_16};

static lv_obj_t *lbl_bt, *bt_dot, *lbl_layer, *layer_box;
static char shown_layer[8];
static lv_obj_t *lbl_cpi;
static lv_obj_t *cpi_panel, *cpi_cap, *cpi_num, *cpi_fill;   /* full screen, only while the knob turns */
#define CPI_BAR_W (SCR_W - 4)
#define CPI_NUM_Y 46
#define CPI_NUM_H 34
#if IS_ENABLED(CONFIG_ZMK_HUB_LAYER_BEACON_RX)
static char remote_layer[8];
static bool remote_fresh(void);
static int remote_batt[2] = {-1, -1};   /* left, right: from the keyboard's broadcast */
static bool kb_around(void);
#endif
static lv_obj_t *bar_fill[3], *bar_val[3];
static int bar_w[3];

/* layer name box (top) */
#define LAYER_BOX_Y 2
#define LAYER_BOX_H 28
#define LAYER_SPACE 1              /* letter spacing */

static void set_layer_text(const char *txt) {
    if (strncmp(shown_layer, txt, sizeof(shown_layer)) == 0) {
        return;                    /* same name (e.g. periodic resend): nothing to redraw */
    }
    strncpy(shown_layer, txt, sizeof(shown_layer) - 1);
    const lv_font_t *f = fit_font(txt, layer_fonts, ARRAY_SIZE(layer_fonts), SCR_W, LAYER_SPACE);
    lv_obj_set_style_text_font(lbl_layer, f, 0);
    lv_label_set_text(lbl_layer, txt);
    lv_obj_set_y(lbl_layer, (LAYER_BOX_H - lv_font_get_line_height(f)) / 2);
}

static lv_style_t base_style;

/* middle: Bluetooth and CPI */
#define BT_Y 35
#define CPI_Y 50
/* bottom: one row per battery (name + % on one line, bar under it) */
#define BATT_Y 68
#define BATT_STEP 20
#define BAR_DY 14                  /* bar below the row's text */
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

static void make_battery(lv_obj_t *parent, int i, const char *name, int y) {
    bar_w[i] = SCR_W;
    lv_obj_t *cap = lv_label_create(parent);
    lv_label_set_text(cap, name);
    lv_obj_set_pos(cap, 0, y);

    bar_val[i] = lv_label_create(parent);
    lv_obj_set_width(bar_val[i], SCR_W);
    lv_obj_set_style_text_align(bar_val[i], LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_pos(bar_val[i], 0, y);
    lv_label_set_text(bar_val[i], "--");

    box(parent, 0, y + BAR_DY, SCR_W, BAR_H, false, 0);                  /* outline */
    bar_fill[i] = box(parent, 0, y + BAR_DY, 0, BAR_H, true, 0);         /* fill */
}

/* only touch the screen when a value really changed (every change = an I2C refresh) */
static int shown_batt[3] = {-2, -2, -2};

static void set_battery(int i, int pct) {
    if (!bar_fill[i]) {
        return;
    }
    if (pct > 100) {
        pct = 100;
    }
    if (pct == shown_batt[i]) {
        return;
    }
    shown_batt[i] = pct;
    if (pct < 0) {
        lv_obj_set_width(bar_fill[i], 0);
        lv_label_set_text(bar_val[i], "--");
        return;
    }
    int w = (bar_w[i] * pct) / 100;
    if (pct > 0 && w < 4) {
        w = 4;      /* keep a visible sliver */
    }
    lv_obj_set_width(bar_fill[i], w);
    lv_label_set_text_fmt(bar_val[i], "%d%%", pct);
}

static void redraw(void) {
    if (!lbl_layer) {
        return;
    }
    if (!st.linked) {
        set_layer_text("NO LINK");
    }
#if IS_ENABLED(CONFIG_ZMK_HUB_LAYER_BEACON_RX)
    else if (remote_fresh() && remote_layer[0]) {
        set_layer_text(remote_layer);   /* the keyboard's layer */
    }
#endif
    else if (st.layer[0] == '\0') {
        set_layer_text("...");
    } else {
        set_layer_text(st.layer);
    }

    static int shown_cpi = -1;
    if (hub_cpi_get() != shown_cpi) {
        shown_cpi = hub_cpi_get();
        lv_label_set_text_fmt(lbl_cpi, "%d CPI", shown_cpi);
    }

    static int shown_profile = -2;
    static int shown_conn = -1;
    if (st.bt_profile != shown_profile) {
        shown_profile = st.bt_profile;
        if (st.bt_profile < 0) {
            lv_label_set_text(lbl_bt, "BT");
        } else {
            lv_label_set_text_fmt(lbl_bt, "BT%d", st.bt_profile + 1);
        }
    }
    if ((int)st.bt_connected != shown_conn) {
        shown_conn = st.bt_connected;
        lv_obj_set_style_bg_opa(bt_dot, st.bt_connected ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    }

#if HUB_BRAIN
    set_battery(0, src_batt[left_src]);
    set_battery(1, src_batt[1 - left_src]);
#elif IS_ENABLED(CONFIG_ZMK_HUB_LAYER_BEACON_RX) && !HUB_ADDON
    set_battery(0, kb_around() ? remote_batt[0] : -1);
    set_battery(1, kb_around() ? remote_batt[1] : -1);
#else
    set_battery(0, st.linked ? st.batt_left : -1);
    set_battery(1, st.linked ? right_battery() : -1);
#endif
    set_battery(2, st.batt_hub);
}

static void redraw_work_cb(struct k_work *work) { redraw(); }
static K_WORK_DEFINE(redraw_work, redraw_work_cb);

static void request_redraw(void) {
    if (zmk_display_is_initialized()) {
        k_work_submit_to_queue(zmk_display_work_q(), &redraw_work);
    }
}

/* ---------------- screen rest ----------------
 * Only the screen turns off, SCREEN_OFF_MS after the ball stops. ZMK's own idle state is not used
 * (it also takes the sensor out of its always-awake mode -> slow first roll).
 * Everything here runs on the display thread. */
#define SCREEN_OFF_MS 30000
static bool screen_off;

static void screen_off_cb(struct k_work *w) {
    if (zmk_display_is_initialized() && !screen_off) {
        screen_off = display_blanking_on(oled) == 0;
    }
}
static K_WORK_DELAYABLE_DEFINE(screen_off_work, screen_off_cb);

static void screen_on_cb(struct k_work *w) {
    if (screen_off) {
        screen_off = display_blanking_off(oled) != 0;
    }
}
static K_WORK_DEFINE(screen_on_work, screen_on_cb);

static void screen_ball_active(bool active) {
    if (active) {
        k_work_cancel_delayable(&screen_off_work);
        k_work_submit_to_queue(zmk_display_work_q(), &screen_on_work);
    } else {
        k_work_reschedule_for_queue(zmk_display_work_q(), &screen_off_work, K_MSEC(SCREEN_OFF_MS));
    }
}

lv_obj_t *zmk_display_status_screen(void) {
    portrait_start();
    lv_obj_t *screen = lv_obj_create(NULL);

    lv_style_init(&base_style);
    lv_style_set_bg_color(&base_style, lv_color_white());
    lv_style_set_bg_opa(&base_style, LV_OPA_COVER);
    lv_style_set_text_color(&base_style, lv_color_black());
    lv_style_set_text_font(&base_style, FONT_SMALL);
    lv_obj_add_style(screen, &base_style, LV_PART_MAIN);
    lv_obj_clear_flag(screen, LV_OBJ_FLAG_SCROLLABLE);

    /* top: active layer, inside a clipping box */
    layer_box = lv_obj_create(screen);
    lv_obj_remove_style_all(layer_box);
    lv_obj_set_pos(layer_box, 0, LAYER_BOX_Y);
    lv_obj_set_size(layer_box, SCR_W, LAYER_BOX_H);
    lv_obj_clear_flag(layer_box, LV_OBJ_FLAG_SCROLLABLE);

    lbl_layer = lv_label_create(layer_box);
    lv_obj_set_style_text_letter_space(lbl_layer, LAYER_SPACE, 0);
    lv_obj_set_width(lbl_layer, SCR_W);
    lv_obj_set_style_text_align(lbl_layer, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(lbl_layer, 0, 0);

    box(screen, 6, LAYER_BOX_Y + LAYER_BOX_H + 2, SCR_W - 12, 1, true, 0);   /* divider */

    /* middle: Bluetooth (dot filled = connected), then CPI */
    lbl_bt = lv_label_create(screen);
    lv_obj_set_pos(lbl_bt, 0, BT_Y);
    bt_dot = box(screen, SCR_W - 8, BT_Y + 4, 7, 7, false, 0);

    lbl_cpi = lv_label_create(screen);
    lv_obj_set_pos(lbl_cpi, 0, CPI_Y);

    /* bottom: batteries */
#if HUB_ADDON || HUB_BRAIN || IS_ENABLED(CONFIG_ZMK_HUB_LAYER_BEACON_RX)
    make_battery(screen, 0, "LEFT", BATT_Y + 0 * BATT_STEP);
    make_battery(screen, 1, "RIGHT", BATT_Y + 1 * BATT_STEP);
    make_battery(screen, 2, "BALL", BATT_Y + 2 * BATT_STEP);
#else
    make_battery(screen, 2, "BATTERY", BATT_Y);       /* standalone: one bar */
#endif

    /* speed screen: covers everything while the keyboard's knob turns */
    cpi_panel = lv_obj_create(screen);
    lv_obj_remove_style_all(cpi_panel);
    lv_obj_add_style(cpi_panel, &base_style, LV_PART_MAIN);
    lv_obj_set_pos(cpi_panel, 0, 0);
    lv_obj_set_size(cpi_panel, SCR_W, SCR_H);
    lv_obj_clear_flag(cpi_panel, LV_OBJ_FLAG_SCROLLABLE);
    cpi_cap = lv_label_create(cpi_panel);
    lv_label_set_text(cpi_cap, "CURSOR\nSPEED");
    lv_obj_set_width(cpi_cap, SCR_W);
    lv_obj_set_style_text_align(cpi_cap, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(cpi_cap, 0, 8);
    cpi_num = lv_label_create(cpi_panel);
    lv_obj_set_width(cpi_num, SCR_W);
    lv_obj_set_style_text_align(cpi_num, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(cpi_num, 0, CPI_NUM_Y);
    box(cpi_panel, 0, 100, SCR_W, 9, false, 0);
    cpi_fill = box(cpi_panel, 2, 102, 0, 5, true, 0);
    lv_obj_add_flag(cpi_panel, LV_OBJ_FLAG_HIDDEN);

#if !HUB_ADDON
    st.linked = true;
#endif

    st.batt_hub = zmk_battery_state_of_charge();
#if !HUB_ADDON
    read_own_layer();
    read_own_bt();
#endif
    redraw();
    screen_ball_active(false);   /* start the screen-off countdown */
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

/* ---------------- keyboard layer from the Cornix's broadcast ---------------- */
#if IS_ENABLED(CONFIG_ZMK_HUB_LAYER_BEACON_RX)
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/input/input.h>

#define REMOTE_FRESH_MS 4000   /* no broadcast for this long = keyboard off/away */
#define KB_GONE_MS 120000      /* batteries: hide them after 2 min without a broadcast */
static int64_t remote_seen = -100000;
static int64_t kb_seen = -1000000;
static bool ball_moving;

/* hub mode follows the Cornix layer: 0 = normal, 1 = SCROLL, 2 = DESKTOP, 3 = TABS, 4 = HSCROLL
   (= the hub's own keymap layers 1..3, whose listener overrides do the scrolling / swiping) */
static int mode, want_mode;

/* ---- sensitivity screen: shown while the knob turns, then back to the normal screen ---- */
#define CPI_SHOW_MS 1500

static void cpi_hide_cb(struct k_work *w) {
    lv_obj_add_flag(cpi_panel, LV_OBJ_FLAG_HIDDEN);
    if (!ball_moving) {
        screen_ball_active(false);   /* restart the screen-off countdown */
    }
}
static K_WORK_DELAYABLE_DEFINE(cpi_hide_work, cpi_hide_cb);

static bool show_scroll;   /* the knob is setting the scroll speed, not the cursor */

static void cpi_show_cb(struct k_work *w) {
    if (!cpi_panel) {
        return;
    }
    int v, min, max;
    if (show_scroll) {
        v = hub_scroll_get();
        min = BALL_SCROLL_MIN;
        max = BALL_SCROLL_MAX;
        lv_label_set_text(cpi_cap, "SCROLL\nSPEED");
        lv_label_set_text_fmt(cpi_num, "%d%%", v);
    } else {
        v = hub_cpi_get();
        min = BALL_CPI_MIN;
        max = BALL_CPI_MAX;
        lv_label_set_text(cpi_cap, "CURSOR\nSPEED");
        lv_label_set_text_fmt(cpi_num, "%d", v);
    }
    /* biggest font that fits the 64-pixel width, centred in its space */
    const lv_font_t *f = fit_font(lv_label_get_text(cpi_num), number_fonts, ARRAY_SIZE(number_fonts),
                                  SCR_W, 0);
    lv_obj_set_style_text_font(cpi_num, f, 0);
    lv_obj_set_y(cpi_num, CPI_NUM_Y + (CPI_NUM_H - lv_font_get_line_height(f)) / 2);
    lv_obj_set_width(cpi_fill, MAX(2, CPI_BAR_W * (v - min) / (max - min)));
    lv_obj_clear_flag(cpi_panel, LV_OBJ_FLAG_HIDDEN);
    screen_ball_active(true);        /* wake the screen if it was resting */
    k_work_reschedule_for_queue(zmk_display_work_q(), &cpi_hide_work, K_MSEC(CPI_SHOW_MS));
}
static K_WORK_DEFINE(cpi_show_work, cpi_show_cb);

/* sensitivity from the keyboard's broadcast */
static void remote_cpi(int cpi) {
    static bool synced;
    bool turned = synced && cpi != hub_cpi_get();   /* the first one after power-on: no pop-up */
    synced = true;
    hub_cpi_set(cpi);
    if (turned && zmk_display_is_initialized()) {
        show_scroll = false;
        k_work_submit_to_queue(zmk_display_work_q(), &cpi_show_work);
    }
}

/* scroll speed from the keyboard's broadcast */
static void remote_scroll(int percent) {
    static bool synced;
    bool turned = synced && percent != hub_scroll_get();
    synced = true;
    hub_scroll_set(percent);
    if (turned && zmk_display_is_initialized()) {
        show_scroll = true;
        k_work_submit_to_queue(zmk_display_work_q(), &cpi_show_work);
    }
}

static bool remote_fresh(void) {
    return ball_moving || k_uptime_get() - remote_seen < REMOTE_FRESH_MS;
}

static bool kb_around(void) {
    return k_uptime_get() - kb_seen < KB_GONE_MS;
}

static int mode_for(const char *name) {
    if (!strcmp(name, "SCROLL")) return 1;
    if (!strcmp(name, "DESKTOP")) return 2;
    if (!strcmp(name, "TABS")) return 3;
    if (!strcmp(name, "HSCROLL")) return 4;
    return 0;
}

/* Listening for the keyboard's broadcast:
 *   ball moving the cursor      -> not at all. Measured on the Mac (Dec 18): with listening in every
 *                                  gap, the ball got only ~48 of its 133 Bluetooth slots per second
 *                                  (the MX: ~118), so the cursor ran at a third of the frame rate.
 *                                  Listening starts again ROLL_END_MS after the ball stops, so a
 *                                  layer key pressed while the ball is still is heard at once
 *                                  (the keyboard broadcasts every 20 ms for 1.5 s after a change).
 *   connected to the computer   -> in every gap the computer leaves (also while scrolling / swiping:
 *                                  letting go of the layer key must be heard during the roll).
 *   not connected, or connected
 *   less than SETTLE_MS ago     -> short bursts only (pairing / reconnecting gets the radio)
 * The start/stop runs on its own little thread so it never delays a sensor reading. */
#define SETTLE_MS 8000
#define LISTEN_GAPS 0x0140         /* 200 ms, window = interval = nonstop */
#define LISTEN_BURST_EVERY 0x0040  /* 40 ms */
#define LISTEN_BURST 0x0018        /* 15 ms */
#define LISTEN_BURST_CURSOR 0x0008 /* 5 ms: the ball is moving the cursor */
#define ROLL_END_MS 100            /* no motion for this long = the ball stopped: listen again */
static bool link_settled;
static volatile bool cursor_rolling;   /* motion in the last ROLL_END_MS (input thread sets it) */
static void apply_scan(void);
static void scan_light_cb(struct k_work *w);
static K_WORK_DEFINE(scan_light_work, scan_light_cb);
static struct k_work_q scan_q;
static K_THREAD_STACK_DEFINE(scan_q_stack, 1024);

static void mode_cb(struct k_work *w) {
    if (want_mode != mode) {
        if (mode) {
            zmk_keymap_layer_deactivate(zmk_keymap_layer_index_to_id(mode), false);
        }
        mode = want_mode;
        if (mode) {
            zmk_keymap_layer_activate(zmk_keymap_layer_index_to_id(mode), false);
        }
        k_work_submit_to_queue(&scan_q, &scan_light_work);
    }
}
static K_WORK_DEFINE(mode_work, mode_cb);

static bool parse_ad(struct bt_data *d, void *user) {
    /* 0xFFFF 'E' 'S' 'H' <name, max 7> [0x00 <left %> <right %> [<sensitivity / 50> [<scroll speed / 10 %>]]]
       (battery 0xFF = unknown) */
    if (d->type == BT_DATA_MANUFACTURER_DATA && d->data_len >= 5 && d->data_len <= 17 &&
        d->data[0] == 0xFF && d->data[1] == 0xFF && d->data[2] == 'E' && d->data[3] == 'S' &&
        d->data[4] == 'H') {
        const uint8_t *pl = &d->data[5];
        int n = d->data_len - 5;
        int name_len = 0;
        while (name_len < n && name_len < 7 && pl[name_len] != 0) {
            name_len++;
        }
        char buf[8] = {0};
        memcpy(buf, pl, name_len);
        bool changed = strcmp(buf, remote_layer) != 0 || !remote_fresh() || !kb_around();
        if (name_len + 3 <= n && pl[name_len] == 0) {
            int bl = pl[name_len + 1] == 0xFF ? -1 : pl[name_len + 1];
            int br = pl[name_len + 2] == 0xFF ? -1 : pl[name_len + 2];
            if (bl != remote_batt[0] || br != remote_batt[1]) {
                remote_batt[0] = bl;
                remote_batt[1] = br;
                changed = true;
            }
        }
        if (name_len + 4 <= n && pl[name_len] == 0) {
            int cpi = pl[name_len + 3] * BALL_CPI_STEP;
            if (cpi >= BALL_CPI_MIN && cpi <= BALL_CPI_MAX) {
                remote_cpi(cpi);
            }
        }
        if (name_len + 5 <= n && pl[name_len] == 0) {
            int percent = pl[name_len + 4] * BALL_SCROLL_STEP;
            if (percent >= BALL_SCROLL_MIN && percent <= BALL_SCROLL_MAX) {
                remote_scroll(percent);
            }
        }
        memcpy(remote_layer, buf, sizeof(buf));
        remote_seen = k_uptime_get();
        kb_seen = remote_seen;
        int m = mode_for(buf);
        if (m != want_mode) {
            want_mode = m;
            k_work_submit(&mode_work);
        }
        if (changed) {
            request_redraw();
        }
        return false;
    }
    return true;
}

static void scan_cb(const bt_addr_le_t *addr, int8_t rssi, uint8_t type, struct net_buf_simple *ad) {
    if (type == BT_GAP_ADV_TYPE_ADV_NONCONN_IND) {
        bt_data_parse(ad, parse_ad, NULL);
    }
}

static bool scan_ok;   /* the radio is doing what apply_scan wants (listening, or deliberately not) */
static void apply_scan(void) {
    static uint16_t cur_interval, cur_window;   /* 0 = not listening */
    if (cursor_rolling && mode == 0) {
        /* the cursor gets every Bluetooth slot */
        if (cur_window) {
            bt_le_scan_stop();
            cur_interval = cur_window = 0;
        }
        scan_ok = true;
        return;
    }
    struct bt_le_scan_param p = {
        .type = BT_LE_SCAN_TYPE_PASSIVE,
        .options = BT_LE_SCAN_OPT_NONE,
        .interval = LISTEN_GAPS,
        .window = LISTEN_GAPS,
    };
    if (!link_settled) {
        p.interval = LISTEN_BURST_EVERY;
        p.window = ball_moving && mode == 0 ? LISTEN_BURST_CURSOR : LISTEN_BURST;
    }
    if (scan_ok && cur_window && p.interval == cur_interval && p.window == cur_window) {
        return;   /* already listening this way: leave the radio alone */
    }
    bt_le_scan_stop();
    scan_ok = bt_le_scan_start(&p, scan_cb) == 0;
    cur_interval = scan_ok ? p.interval : 0;
    cur_window = scan_ok ? p.window : 0;
}

static void scan_start_cb(struct k_work *w) {
    apply_scan();
    if (!scan_ok) {
        /* Bluetooth not ready yet: try again */
        k_work_schedule_for_queue(&scan_q, (struct k_work_delayable *)w, K_SECONDS(2));
    }
}
static K_WORK_DELAYABLE_DEFINE(scan_start_work, scan_start_cb);

static void scan_light_cb(struct k_work *w) { k_work_reschedule_for_queue(&scan_q, &scan_start_work, K_NO_WAIT); }

/* connected long enough: listen in every gap from now on */
static void settle_cb(struct k_work *w) {
    link_settled = zmk_ble_active_profile_is_connected();
    k_work_submit_to_queue(&scan_q, &scan_light_work);
}
static K_WORK_DELAYABLE_DEFINE(settle_work, settle_cb);

static void link_changed(void) {
    link_settled = false;
    k_work_submit_to_queue(&scan_q, &scan_light_work);
    k_work_reschedule_for_queue(&scan_q, &settle_work, K_MSEC(SETTLE_MS));
}
static void link_up_cb(struct bt_conn *conn, uint8_t err) { link_changed(); }
static void link_down_cb(struct bt_conn *conn, uint8_t reason) { link_changed(); }
BT_CONN_CB_DEFINE(hub_screen_conn_cb) = {
    .connected = link_up_cb,
    .disconnected = link_down_cb,
};

void hub_ball_active(bool active) {
    ball_moving = active;
    screen_ball_active(active);
    if (!active && remote_layer[0]) {
        remote_seen = k_uptime_get();   /* grace period while we catch the next broadcast */
    }
    k_work_submit_to_queue(&scan_q, &scan_light_work);
}

/* every motion event of the ball (input thread): stop listening at the first one, listen again
   ROLL_END_MS after the last one. Cheap: a flag and a timer, the radio work is on scan_q. */
static void roll_end_cb(struct k_work *w) {
    cursor_rolling = false;
    k_work_submit_to_queue(&scan_q, &scan_light_work);
}
static K_WORK_DELAYABLE_DEFINE(roll_end_work, roll_end_cb);

static void ball_motion_cb(struct input_event *evt, void *user_data) {
    if (evt->type != INPUT_EV_REL) {
        return;
    }
    if (!cursor_rolling) {
        cursor_rolling = true;
        k_work_submit_to_queue(&scan_q, &scan_light_work);
    }
    k_work_reschedule_for_queue(&scan_q, &roll_end_work, K_MSEC(ROLL_END_MS));
}
INPUT_CALLBACK_DEFINE(DEVICE_DT_GET(DT_NODELABEL(trackball)), ball_motion_cb, NULL);

/* keyboard went quiet: drop any mode, fall back to the hub's own layer name */
static void stale_cb(struct k_work *w) {
    if (!remote_fresh() && want_mode) {
        want_mode = 0;
        mode_cb(NULL);
    }
    request_redraw();
    k_work_schedule((struct k_work_delayable *)w, K_MSEC(1000));
}
static K_WORK_DELAYABLE_DEFINE(stale_work, stale_cb);

static int beacon_rx_init(void) {
    k_work_queue_start(&scan_q, scan_q_stack, K_THREAD_STACK_SIZEOF(scan_q_stack),
                       K_LOWEST_APPLICATION_THREAD_PRIO, NULL);
    k_work_schedule_for_queue(&scan_q, &scan_start_work, K_SECONDS(3));
    k_work_schedule(&stale_work, K_SECONDS(5));
    return 0;
}
SYS_INIT(beacon_rx_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
#endif

/* ---------------- the hub's own events ---------------- */
#if !HUB_ADDON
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
#if HUB_BRAIN
    const struct zmk_peripheral_battery_state_changed *pb =
        as_zmk_peripheral_battery_state_changed(eh);
    if (pb) {
        if (pb->source < 2) {
            src_batt[pb->source] = pb->state_of_charge;
            request_redraw();
        }
        return ZMK_EV_EVENT_BUBBLE;
    }
    const struct zmk_position_state_changed *ps = as_zmk_position_state_changed(eh);
    if (ps) {
        if (ps->state && ps->source < 2) {
            /* left-half keys: row columns 0-5 of each 12/14-wide row */
            uint32_t p = ps->position;
            bool left = p < 6 || (p >= 12 && p < 18) || (p >= 24 && p < 31) || (p >= 38 && p < 44);
            int ls = left ? ps->source : 1 - ps->source;
            if (ls != left_src) {
                left_src = ls;
                request_redraw();
            }
        }
        return ZMK_EV_EVENT_BUBBLE;
    }
#endif
#if HUB_ADDON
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
#if HUB_ADDON
ZMK_SUBSCRIPTION(hub_screen, zmk_split_peripheral_status_changed);
#else
ZMK_SUBSCRIPTION(hub_screen, zmk_layer_state_changed);
ZMK_SUBSCRIPTION(hub_screen, zmk_ble_active_profile_changed);
#endif
#if HUB_BRAIN
ZMK_SUBSCRIPTION(hub_screen, zmk_peripheral_battery_state_changed);
ZMK_SUBSCRIPTION(hub_screen, zmk_position_state_changed);
#endif
