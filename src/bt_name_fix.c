/*
 * The BT name is "dynamic" in ZMK, so Zephyr saves it in flash on first boot and then keeps loading the
 * saved one. An old firmware's name ("Cornix Ball") therefore survives reflashing. This puts the name from
 * this firmware back (and saves it) a moment after boot, once the stored settings have been loaded.
 */
#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <string.h>

static void name_fix_work_cb(struct k_work *work) {
    const char *cur = bt_get_name();
    if (cur && strcmp(cur, CONFIG_BT_DEVICE_NAME) != 0) {
        bt_set_name(CONFIG_BT_DEVICE_NAME);
    }
}

static K_WORK_DELAYABLE_DEFINE(name_fix_work, name_fix_work_cb);

static int name_fix_init(void) {
    k_work_schedule(&name_fix_work, K_MSEC(1500));
    return 0;
}

SYS_INIT(name_fix_init, APPLICATION, 99);
