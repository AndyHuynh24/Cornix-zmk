#include <errno.h>
#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <zephyr/logging/log.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/settings/settings.h>
#include <zmk/ble.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#define AUTO_OPEN_TICK_MS 2000

static struct k_work_delayable auto_open_work;
static struct k_work make_room_work;
static int32_t away_ms;

static uint32_t lru_seq[ZMK_BLE_PROFILE_COUNT]; /* bigger = used more recently, 0 = never */
static uint32_t lru_next = 1;

static void lru_mark_used(int index) {
    if (index < 0 || index >= ZMK_BLE_PROFILE_COUNT) {
        return;
    }
    if (lru_seq[index] != 0 && lru_seq[index] == lru_next - 1) {
        return;
    }
    lru_seq[index] = lru_next++;
#if IS_ENABLED(CONFIG_SETTINGS)
    settings_save_one("cbao/seq", lru_seq, sizeof(lru_seq));
#endif
}

#if IS_ENABLED(CONFIG_SETTINGS)
static int lru_settings_set(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg) {
    const char *next;
    if (settings_name_steq(name, "seq", &next) && !next) {
        if (len != sizeof(lru_seq)) {
            return -EINVAL;
        }
        int rc = read_cb(cb_arg, lru_seq, sizeof(lru_seq));
        if (rc < 0) {
            return rc;
        }
        for (int i = 0; i < ZMK_BLE_PROFILE_COUNT; i++) {
            if (lru_seq[i] >= lru_next) {
                lru_next = lru_seq[i] + 1;
            }
        }
        return 0;
    }
    return -ENOENT;
}
SETTINGS_STATIC_HANDLER_DEFINE(cbao, "cbao", NULL, lru_settings_set, NULL, NULL);
#endif

static int first_open_profile(void) {
    for (int i = 0; i < ZMK_BLE_PROFILE_COUNT; i++) {
        if (zmk_ble_profile_is_open(i)) {
            return i;
        }
    }
    return -1;
}

static bool any_profile_connected(void) {
    for (int i = 0; i < ZMK_BLE_PROFILE_COUNT; i++) {
        if (zmk_ble_profile_is_connected(i)) {
            return true;
        }
    }
    return false;
}

static void make_room(struct k_work *work) {
    if (any_profile_connected()) {
        return;
    }
    int open = first_open_profile();
    if (open >= 0) {
        if (open != zmk_ble_active_profile_index()) {
            LOG_INF("auto-open: new computer, switching to free profile %d", open);
            zmk_ble_prof_select(open);
        }
        away_ms = 0;
        return;
    }
#if IS_ENABLED(CONFIG_ZMK_BLE_AUTO_OPEN_EVICT_LRU)
    int lru = -1;
    for (int i = 0; i < ZMK_BLE_PROFILE_COUNT; i++) {
        if (lru < 0 || lru_seq[i] < lru_seq[lru]) {
            lru = i;
        }
    }
    LOG_INF("auto-open: all profiles full, forgetting least recently used profile %d", lru);
    zmk_ble_prof_select(lru);
    zmk_ble_clear_bonds(); /* clears the ACTIVE profile only = the one just selected */
    lru_seq[lru] = 0;
    away_ms = 0;
#else
    LOG_WRN("auto-open: all profiles are paired, none free for a new computer");
#endif
}

/* bt_addr_le_is_bonded() is Zephyr-internal (not in a public header): use bt_foreach_bond() */
struct bond_lookup {
    const bt_addr_le_t *addr;
    bool found;
};

static void bond_lookup_cb(const struct bt_bond_info *info, void *user_data) {
    struct bond_lookup *lookup = user_data;
    if (bt_addr_le_cmp(&info->addr, lookup->addr) == 0) {
        lookup->found = true;
    }
}

static bool addr_is_bonded(const bt_addr_le_t *addr) {
    struct bond_lookup lookup = {.addr = addr, .found = false};
    bt_foreach_bond(BT_ID_DEFAULT, bond_lookup_cb, &lookup);
    return lookup.found;
}

static void on_connected(struct bt_conn *conn, uint8_t err) {
    struct bt_conn_info info;
    if (err || bt_conn_get_info(conn, &info) < 0 || info.role != BT_CONN_ROLE_PERIPHERAL) {
        return;
    }
    const bt_addr_le_t *dst = bt_conn_get_dst(conn);
    if (zmk_ble_profile_index(dst) >= 0 || addr_is_bonded(dst)) {
        return;
    }
    k_work_submit(&make_room_work);
}

BT_CONN_CB_DEFINE(auto_open_conn_cb) = {
    .connected = on_connected,
};

static void auto_open_tick(struct k_work *work) {
    int active = zmk_ble_active_profile_index();

    if (zmk_ble_active_profile_is_connected()) {
        lru_mark_used(active);
        away_ms = 0;
        goto again;
    }
    for (int i = 0; i < ZMK_BLE_PROFILE_COUNT; i++) {
        if (i != active && zmk_ble_profile_is_connected(i)) {
            LOG_INF("auto-open: profile %d is connected again, switching to it", i);
            zmk_ble_prof_select(i);
            lru_mark_used(i);
            away_ms = 0;
            goto again;
        }
    }
    if (zmk_ble_active_profile_is_open()) {
        away_ms = 0;
        goto again;
    }
    away_ms += AUTO_OPEN_TICK_MS;
    if (away_ms >= CONFIG_ZMK_BLE_AUTO_OPEN_AFTER_SEC * 1000) {
        int open = first_open_profile();
        if (open >= 0) {
            LOG_INF("auto-open: profile %d's computer is away, moving to free profile %d",
                    active, open);
            zmk_ble_prof_select(open);
        }
        away_ms = 0;
    }
again:
    k_work_schedule(&auto_open_work, K_MSEC(AUTO_OPEN_TICK_MS));
}

static int auto_open_init(void) {
    k_work_init(&make_room_work, make_room);
    k_work_init_delayable(&auto_open_work, auto_open_tick);
    k_work_schedule(&auto_open_work, K_SECONDS(5));
    return 0;
}

SYS_INIT(auto_open_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
