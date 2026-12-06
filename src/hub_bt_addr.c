/*
 * Give the standalone hub its own Bluetooth address (factory address mixed with a salt).
 * Stable across reboots, unique per chip. Change CONFIG_ZMK_HUB_BT_ADDR_SALT for another fresh
 * address. Runs before ZMK starts Bluetooth (ZMK_BLE_INIT_PRIORITY, APPLICATION level).
 */
#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <zephyr/logging/log.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/addr.h>
#include <soc.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

static int hub_bt_addr_init(void) {
    uint32_t lo = NRF_FICR->DEVICEADDR[0] ^ (uint32_t)CONFIG_ZMK_HUB_BT_ADDR_SALT;
    uint32_t hi = NRF_FICR->DEVICEADDR[1];
    bt_addr_le_t addr = {.type = BT_ADDR_LE_RANDOM};

    addr.a.val[0] = (uint8_t)lo;
    addr.a.val[1] = (uint8_t)(lo >> 8);
    addr.a.val[2] = (uint8_t)(lo >> 16);
    addr.a.val[3] = (uint8_t)(lo >> 24);
    addr.a.val[4] = (uint8_t)hi;
    addr.a.val[5] = (uint8_t)(hi >> 8) | 0xC0; /* top 2 bits set = valid static random address */

#if IS_ENABLED(CONFIG_BT_PRIVACY)
    uint8_t irk[16];
    for (int i = 0; i < 16; i++) {
        irk[i] = (uint8_t)(NRF_FICR->IR[i / 4] >> (8 * (i % 4))) ^ (uint8_t)(i * 37);
    }
    int err = bt_id_create(&addr, irk);
#else
    int err = bt_id_create(&addr, NULL);
#endif

    if (err < 0) {
        LOG_ERR("hub address: bt_id_create failed (%d), keeping the factory address", err);
    }
    return 0;
}

SYS_INIT(hub_bt_addr_init, APPLICATION, 0);
