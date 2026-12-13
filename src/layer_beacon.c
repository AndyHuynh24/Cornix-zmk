/*
 * Layer beacon (keyboard side): broadcasts the current layer name, plus both halves' battery
 * levels, in a tiny non-connectable Bluetooth advertisement, so the trackball hub can show them
 * on its screen without being paired or connected to the keyboard.
 *   payload: manufacturer data 0xFFFF 'E' 'S' 'H' <name, up to 7 chars> 0x00 <left %> <right %>
 *            <cursor sensitivity / 50> <scroll speed / 10 %>
 *            (battery 0xFF = not known yet)
 *   fast (20 ms) for 1.5 s after a layer change, then slow (500 ms) as a keep-alive.
 *   Battery numbers ride along in the same broadcast and are refreshed only every
 *   CONFIG_ZMK_LAYER_BEACON_BATT_SEC seconds (default 15 min), or as soon as one is first known.
 */
#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <string.h>
#include <stdio.h>
#include <zmk/event_manager.h>
#include <zmk/events/layer_state_changed.h>
#include <zmk/events/battery_state_changed.h>
#include <zmk/battery.h>
#include <zmk/keymap.h>
#include <zephyr/settings/settings.h>
#include <zephyr/input/input.h>

#include "ball_cpi.h"

#define FAST_INT 0x20   /* 20 ms   */
#define SLOW_INT 0x320  /* 500 ms  */
#define FAST_MS 1500

#define BATT_UNKNOWN 0xFF

static struct bt_le_ext_adv *adv;
static uint8_t mfg[2 + 3 + 7 + 1 + 2 + 2] = {0xFF, 0xFF, 'E', 'S', 'H'};
static uint8_t mfg_len = 5;
static bool fast;
static bool scroll_on;     /* the broadcast says SCROLL (held, or locked with the scroll lock key) */
static uint8_t cpi_steps = BALL_CPI_BASE / BALL_CPI_STEP;   /* set with the left knob */
static uint8_t scroll_steps = BALL_SCROLL_BASE / BALL_SCROLL_STEP;   /* scroll speed key + left knob */

/* what the broadcast currently says (only changed by the battery refresh) */
static uint8_t sent_left = BATT_UNKNOWN, sent_right = BATT_UNKNOWN;
/* latest readings */
static uint8_t now_left = BATT_UNKNOWN, now_right = BATT_UNKNOWN;

static void fill_payload(void) {
    /* highest active layer, skipping helper layers (display-name starting with '~') */
    zmk_keymap_layer_index_t idx = zmk_keymap_highest_layer_active();
    const char *name = zmk_keymap_layer_name(zmk_keymap_layer_index_to_id(idx));
    while (idx > 0 && name && name[0] == '~') {
        idx--;
        zmk_keymap_layer_id_t id = zmk_keymap_layer_index_to_id(idx);
        if (zmk_keymap_layer_active(id)) {
            name = zmk_keymap_layer_name(id);
        }
    }
    char buf[8] = {0};
    if (name && name[0]) {
        strncpy(buf, name, 7);
    } else {
        snprintf(buf, sizeof(buf), "L%d", idx);
    }
    scroll_on = strcmp(buf, "SCROLL") == 0;
    size_t n = strlen(buf);
    memcpy(&mfg[5], buf, n);
    mfg[5 + n] = 0x00;
    mfg[5 + n + 1] = sent_left;
    mfg[5 + n + 2] = sent_right;
    mfg[5 + n + 3] = cpi_steps;
    mfg[5 + n + 4] = scroll_steps;
    mfg_len = 5 + n + 5;
}

static int restart(uint16_t interval) {
    struct bt_le_adv_param p = BT_LE_ADV_PARAM_INIT(0, interval, interval + 0x10, NULL);
    struct bt_data ad[] = {BT_DATA(BT_DATA_MANUFACTURER_DATA, mfg, mfg_len)};
    int err;

    if (!adv) {
        err = bt_le_ext_adv_create(&p, NULL, &adv);
        if (err) {
            return err;
        }
    } else {
        bt_le_ext_adv_stop(adv);
        err = bt_le_ext_adv_update_param(adv, &p);
        if (err) {
            return err;
        }
    }
    err = bt_le_ext_adv_set_data(adv, ad, ARRAY_SIZE(ad), NULL, 0);
    if (err) {
        return err;
    }
    return bt_le_ext_adv_start(adv, BT_LE_EXT_ADV_START_DEFAULT);
}

static void slow_cb(struct k_work *w) {
    fast = false;
    restart(SLOW_INT);
}
static K_WORK_DELAYABLE_DEFINE(slow_work, slow_cb);

static void update_cb(struct k_work *w) {
    fill_payload();
    fast = true;
    restart(FAST_INT);
    k_work_reschedule(&slow_work, K_MSEC(FAST_MS));
}
static K_WORK_DELAYABLE_DEFINE(update_work, update_cb);

/* ---- scroll lock: deep sleep would end it in the middle of reading (no key is pressed then), so
 * count as "in use" while it is on. Gives up after AWAKE_MAX_MIN, in case the lock was forgotten. */
#define AWAKE_MAX_MIN 180

static void awake_cb(struct k_work *w) {
    static int minutes;
    minutes = scroll_on ? minutes + 1 : 0;
    if (scroll_on && minutes <= AWAKE_MAX_MIN) {
        /* an empty movement: ZMK only notes that something happened, nothing is sent */
        input_report(NULL, INPUT_EV_REL, INPUT_REL_MISC, 0, true, K_NO_WAIT);
    }
    k_work_reschedule((struct k_work_delayable *)w, K_MINUTES(1));
}
static K_WORK_DELAYABLE_DEFINE(awake_work, awake_cb);

/* ---- cursor sensitivity and scroll speed: kept here (and in flash), the ball follows the broadcast ---- */
static void cpi_save_cb(struct k_work *w) {
    settings_save_one("ball_cpi/steps", &cpi_steps, sizeof(cpi_steps));
    settings_save_one("ball_cpi/scroll", &scroll_steps, sizeof(scroll_steps));
}
static K_WORK_DELAYABLE_DEFINE(cpi_save_work, cpi_save_cb);

static void set_steps(uint8_t *value, int v) {
    if (v != *value) {
        *value = v;
        k_work_reschedule(&cpi_save_work, K_SECONDS(5));
    }
    k_work_reschedule(&update_work, K_NO_WAIT);
}

static int cpi_clamp(int v) {
    return CLAMP(v, BALL_CPI_MIN / BALL_CPI_STEP, BALL_CPI_MAX / BALL_CPI_STEP);
}

static int scroll_clamp(int v) {
    return CLAMP(v, BALL_SCROLL_MIN / BALL_SCROLL_STEP, BALL_SCROLL_MAX / BALL_SCROLL_STEP);
}

void ball_cpi_step(int steps) { set_steps(&cpi_steps, cpi_clamp(cpi_steps + steps)); }

void ball_scroll_step(int steps) { set_steps(&scroll_steps, scroll_clamp(scroll_steps + steps)); }

static int cpi_load_cb(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg) {
    uint8_t v;
    if (len != sizeof(v)) {
        return -EINVAL;
    }
    int err = read_cb(cb_arg, &v, sizeof(v));
    if (err < 0) {
        return err;
    }
    if (!strcmp(name, "scroll")) {
        scroll_steps = scroll_clamp(v);
    } else {
        cpi_steps = cpi_clamp(v);
    }
    return 0;
}
SETTINGS_STATIC_HANDLER_DEFINE(ball_cpi, "ball_cpi", NULL, cpi_load_cb, NULL, NULL);

/* put the latest battery readings into the broadcast (keeps the current speed) */
static void push_batteries(void) {
    sent_left = now_left;
    sent_right = now_right;
    if (adv) {
        fill_payload();
        restart(fast ? FAST_INT : SLOW_INT);
    }
}

static void batt_tick_cb(struct k_work *w) {
    now_left = zmk_battery_state_of_charge();
    push_batteries();
    k_work_reschedule((struct k_work_delayable *)w, K_SECONDS(CONFIG_ZMK_LAYER_BEACON_BATT_SEC));
}
static K_WORK_DELAYABLE_DEFINE(batt_tick_work, batt_tick_cb);

/* a battery reading arrived: remember it; only broadcast right away if it was still unknown */
static void batt_first_cb(struct k_work *w) {
    if ((sent_left == BATT_UNKNOWN && now_left != BATT_UNKNOWN) ||
        (sent_right == BATT_UNKNOWN && now_right != BATT_UNKNOWN)) {
        push_batteries();
    }
}
static K_WORK_DEFINE(batt_first_work, batt_first_cb);

static int beacon_listener(const zmk_event_t *eh) {
    const struct zmk_battery_state_changed *b = as_zmk_battery_state_changed(eh);
    if (b) {
        now_left = b->state_of_charge;
        k_work_submit(&batt_first_work);
        return ZMK_EV_EVENT_BUBBLE;
    }
    const struct zmk_peripheral_battery_state_changed *pb =
        as_zmk_peripheral_battery_state_changed(eh);
    if (pb) {
        if (pb->source == 0) {           /* the right half */
            now_right = pb->state_of_charge;
            k_work_submit(&batt_first_work);
        }
        return ZMK_EV_EVENT_BUBBLE;
    }
    k_work_reschedule(&update_work, K_NO_WAIT);   /* layer changed */
    return ZMK_EV_EVENT_BUBBLE;
}
ZMK_LISTENER(layer_beacon, beacon_listener);
ZMK_SUBSCRIPTION(layer_beacon, zmk_layer_state_changed);
ZMK_SUBSCRIPTION(layer_beacon, zmk_battery_state_changed);
ZMK_SUBSCRIPTION(layer_beacon, zmk_peripheral_battery_state_changed);

/* start once Bluetooth is up */
static int beacon_init(void) {
    k_work_reschedule(&update_work, K_SECONDS(3));
    k_work_reschedule(&batt_tick_work, K_SECONDS(10));
    k_work_reschedule(&awake_work, K_MINUTES(1));
    return 0;
}
SYS_INIT(beacon_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
