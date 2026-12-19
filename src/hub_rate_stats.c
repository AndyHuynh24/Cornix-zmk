/*
 * Test build only (CONFIG_ZMK_HUB_RATE_STATS): once a second, print over the USB log what the ball
 * did in that second, so the Mac side can read it (screen /dev/cu.usbmodem*):
 *   RATE rd=<sensor readings> tx=<reports sent> slot=<waited for the slot> busy=<waited for ZMK's queue>
 *        fl=<timer nudges> gap=<longest gap between readings, us> dl=<longest send, us>
 *        late=<worst timer lateness, us> int=<connection interval, us> lat=<allowed skipped slots>
 */
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/bluetooth/conn.h>
#include <zmk/ble.h>

#include "ball_report.h"

static void stats_cb(struct k_work *w) {
    struct hub_rate_stats s = hub_stats;
    memset(&hub_stats, 0, sizeof(hub_stats));

    uint32_t interval_us = 0, latency = 0;
    struct bt_conn *conn = zmk_ble_active_profile_conn();
    if (conn) {
        struct bt_conn_info info;
        if (bt_conn_get_info(conn, &info) == 0) {
            interval_us = info.le.interval * 1250U;
            latency = info.le.latency;
        }
        bt_conn_unref(conn);
    }
    if (s.readings || s.sends) {
        printk("RATE rd=%u tx=%u slot=%u busy=%u fl=%u gap=%u dl=%u late=%u int=%u lat=%u\n",
               s.readings, s.sends, s.wait_slot, s.wait_busy, s.flushes, s.gap_max_us,
               s.deliver_max_us, s.timer_late_max_us, interval_us, latency);
    }
    k_work_schedule((struct k_work_delayable *)w, K_SECONDS(1));
}
static K_WORK_DELAYABLE_DEFINE(stats_work, stats_cb);

static int stats_init(void) {
    k_work_schedule(&stats_work, K_SECONDS(3));
    return 0;
}
SYS_INIT(stats_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
