/*
 * Layer beacon (keyboard side): broadcasts the current layer name in a tiny non-connectable
 * Bluetooth advertisement, so the trackball hub can show it on its screen without being
 * paired or connected to the keyboard.
 *   payload: manufacturer data 0xFFFF 'E' 'S' 'H' <name, up to 7 chars>
 *   fast (20 ms) for 1.5 s after a layer change, then slow (500 ms) as a keep-alive.
 */
#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <string.h>
#include <zmk/event_manager.h>
#include <zmk/events/layer_state_changed.h>
#include <zmk/keymap.h>

#define FAST_INT 0x20   /* 20 ms   */
#define SLOW_INT 0x320  /* 500 ms  */
#define FAST_MS 1500

static struct bt_le_ext_adv *adv;
static uint8_t mfg[2 + 3 + 7] = {0xFF, 0xFF, 'E', 'S', 'H'};
static uint8_t mfg_len = 5;
static bool fast;

static void fill_name(void) {
    zmk_keymap_layer_index_t idx = zmk_keymap_highest_layer_active();
    const char *name = zmk_keymap_layer_name(zmk_keymap_layer_index_to_id(idx));
    char buf[8] = {0};
    if (name && name[0]) {
        strncpy(buf, name, 7);
    } else {
        snprintf(buf, sizeof(buf), "L%d", idx);
    }
    size_t n = strlen(buf);
    memcpy(&mfg[5], buf, n);
    mfg_len = 5 + n;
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
    fill_name();
    fast = true;
    restart(FAST_INT);
    k_work_reschedule(&slow_work, K_MSEC(FAST_MS));
}
static K_WORK_DELAYABLE_DEFINE(update_work, update_cb);

static int beacon_listener(const zmk_event_t *eh) {
    k_work_reschedule(&update_work, K_NO_WAIT);
    return ZMK_EV_EVENT_BUBBLE;
}
ZMK_LISTENER(layer_beacon, beacon_listener);
ZMK_SUBSCRIPTION(layer_beacon, zmk_layer_state_changed);

/* start once Bluetooth is up */
static int beacon_init(void) {
    k_work_reschedule(&update_work, K_SECONDS(3));
    return 0;
}
SYS_INIT(beacon_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
