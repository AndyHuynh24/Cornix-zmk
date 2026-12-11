/*
 * Runs on the Cornix LEFT half: sends layer name, batteries and Bluetooth state to the hub.
 * Sends on every change plus a full resend every CONFIG_ZMK_HUB_STATUS_RESEND_SEC seconds,
 * so a hub that was just switched on catches up on its own.
 */
#include <zephyr/kernel.h>
#include <string.h>
#include <stdio.h>

#include <zmk/behavior.h>
#include <zmk/keymap.h>
#include <zmk/battery.h>
#include <zmk/ble.h>
#include <zmk/event_manager.h>
#include <zmk/events/layer_state_changed.h>
#include <zmk/events/battery_state_changed.h>
#include <zmk/events/ble_active_profile_changed.h>
#include <zmk/events/position_state_changed.h>

#include <zephyr/logging/log.h>
LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#include "hub_status.h"

#define MAX_FOLLOWERS 4
static uint8_t follower_batt[MAX_FOLLOWERS];
static bool follower_known[MAX_FOLLOWERS];

static void send(uint32_t p1, uint32_t p2) {
    struct zmk_behavior_binding binding = {
        .behavior_dev = HUB_ST_BEHAVIOR_NAME,
        .param1 = p1,
        .param2 = p2,
    };
    struct zmk_behavior_binding_event event = {
        .layer = 0,
        .position = 0,
        .timestamp = k_uptime_get(),
#if IS_ENABLED(CONFIG_ZMK_SPLIT)
        .source = ZMK_POSITION_STATE_CHANGE_SOURCE_LOCAL,
#endif
    };
    zmk_behavior_invoke_binding(&binding, event, true);
}

static void send_layer(void) {
    zmk_keymap_layer_index_t idx = zmk_keymap_highest_layer_active();
    const char *name = zmk_keymap_layer_name(zmk_keymap_layer_index_to_id(idx));
    char buf[8] = {0};
    if (name && name[0]) {
        strncpy(buf, name, 7);
    } else {
        snprintf(buf, sizeof(buf), "L%d", idx);
    }
    uint32_t p1 = ((uint32_t)HUB_ST_LAYER << 24) | ((uint32_t)(uint8_t)buf[0] << 16) |
                  ((uint32_t)(uint8_t)buf[1] << 8) | (uint8_t)buf[2];
    uint32_t p2 = ((uint32_t)(uint8_t)buf[3] << 24) | ((uint32_t)(uint8_t)buf[4] << 16) |
                  ((uint32_t)(uint8_t)buf[5] << 8) | (uint8_t)buf[6];
    send(p1, p2);
}

static void send_left_batt(void) {
    send((uint32_t)HUB_ST_BATT_L << 24, zmk_battery_state_of_charge());
}

static void send_bt(void) {
#if IS_ENABLED(CONFIG_ZMK_BLE)
    send(((uint32_t)HUB_ST_BT << 24) | (uint8_t)zmk_ble_active_profile_index(),
         zmk_ble_active_profile_is_connected() ? 1 : 0);
#endif
}

static void send_follower(uint8_t slot) {
    if (slot < MAX_FOLLOWERS && follower_known[slot]) {
        send(((uint32_t)HUB_ST_BATT_P << 24) | slot, follower_batt[slot]);
    }
}

static void send_all(void) {
    send_layer();
    send_left_batt();
    send_bt();
    for (uint8_t i = 0; i < MAX_FOLLOWERS; i++) {
        send_follower(i);
    }
}

/* everything is sent from the system work queue, never from inside an event callback */
static void layer_work_cb(struct k_work *work) { send_layer(); }
static void batt_work_cb(struct k_work *work) {
    send_left_batt();
    for (uint8_t i = 0; i < MAX_FOLLOWERS; i++) {
        send_follower(i);
    }
}
static void bt_work_cb(struct k_work *work) { send_bt(); }
static K_WORK_DEFINE(layer_work, layer_work_cb);
static K_WORK_DEFINE(batt_work, batt_work_cb);
static K_WORK_DEFINE(bt_work, bt_work_cb);

static void resend_cb(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(resend_work, resend_cb);
static void resend_cb(struct k_work *work) {
    send_all();
    k_work_schedule(&resend_work, K_SECONDS(CONFIG_ZMK_HUB_STATUS_RESEND_SEC));
}

static int hub_status_listener(const zmk_event_t *eh) {
    if (as_zmk_layer_state_changed(eh)) {
        k_work_submit(&layer_work);
        return ZMK_EV_EVENT_BUBBLE;
    }
    const struct zmk_peripheral_battery_state_changed *pb =
        as_zmk_peripheral_battery_state_changed(eh);
    if (pb) {
        if (pb->source < MAX_FOLLOWERS) {
            follower_batt[pb->source] = pb->state_of_charge;
            follower_known[pb->source] = true;
        }
        k_work_submit(&batt_work);
        return ZMK_EV_EVENT_BUBBLE;
    }
    if (as_zmk_battery_state_changed(eh)) {
        k_work_submit(&batt_work);
        return ZMK_EV_EVENT_BUBBLE;
    }
#if IS_ENABLED(CONFIG_ZMK_BLE)
    if (as_zmk_ble_active_profile_changed(eh)) {
        k_work_submit(&bt_work);
    }
#endif
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(hub_status_sender, hub_status_listener);
ZMK_SUBSCRIPTION(hub_status_sender, zmk_layer_state_changed);
ZMK_SUBSCRIPTION(hub_status_sender, zmk_battery_state_changed);
ZMK_SUBSCRIPTION(hub_status_sender, zmk_peripheral_battery_state_changed);
#if IS_ENABLED(CONFIG_ZMK_BLE)
ZMK_SUBSCRIPTION(hub_status_sender, zmk_ble_active_profile_changed);
#endif

static int hub_status_sender_init(void) {
    k_work_schedule(&resend_work, K_SECONDS(5));
    return 0;
}

SYS_INIT(hub_status_sender_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
