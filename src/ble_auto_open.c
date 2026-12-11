/*
 * Auto-pairing helper (standalone hub).
 * ZMK only talks to the computer saved on the active Bluetooth profile, so a new computer can't pair
 * while that old one is still remembered. This flips between the remembered computer and a free profile:
 *   - remembered computer not connected for ZMK_BLE_AUTO_OPEN_WAIT s -> switch to a free profile (anyone can pair)
 *   - nobody pairs on the free profile for that long                  -> switch back so the old one can reconnect
 *   - whichever connects first, it stays there.
 */
#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <zmk/ble.h>

#define WAIT_S CONFIG_ZMK_BLE_AUTO_OPEN_WAIT

static int home = -1;      /* last profile that had a computer */
static int idle_s;

static int first_open_profile(void) {
    for (int i = 0; i < ZMK_BLE_PROFILE_COUNT; i++) {
        if (zmk_ble_profile_is_open(i)) {
            return i;
        }
    }
    return -1;
}

static void tick(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(auto_open_work, tick);

static void tick(struct k_work *work) {
    int act = zmk_ble_active_profile_index();
    if (zmk_ble_active_profile_is_connected()) {
        idle_s = 0;
        if (!zmk_ble_active_profile_is_open()) {
            home = act;
        }
    } else if (++idle_s >= WAIT_S) {
        idle_s = 0;
        if (!zmk_ble_active_profile_is_open()) {
            /* remembered computer is away: open a free profile for new devices */
            home = act;
            int f = first_open_profile();
            if (f >= 0) {
                zmk_ble_prof_select(f);
            }
        } else if (home >= 0 && home != act && !zmk_ble_profile_is_open(home)) {
            /* nobody new paired: give the remembered computer a chance again */
            zmk_ble_prof_select(home);
        }
    }
    k_work_schedule(&auto_open_work, K_SECONDS(1));
}

static int auto_open_init(void) {
    k_work_schedule(&auto_open_work, K_SECONDS(3));
    return 0;
}

SYS_INIT(auto_open_init, APPLICATION, 99);
