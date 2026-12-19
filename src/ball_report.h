/*
 * The turned report zip_rotate is handing out right now (its x and y are delivered one after the
 * other in the same call). zip_accel reads it on the first of the two events, so the speed of THIS
 * report sets its own gain (it used to be the previous report's speed: one report late).
 */
#pragma once
#include <stdint.h>
#include <zephyr/sys/util.h>

struct ball_report {
    int32_t dx, dy;
    uint32_t seq;   /* +1 per report */
};

extern struct ball_report ball_report_now;

#if IS_ENABLED(CONFIG_ZMK_HUB_RATE_STATS)
/* test build: what the ball did in the last second (src/hub_rate_stats.c prints and clears it) */
struct hub_rate_stats {
    uint32_t readings;        /* sensor readings that reached zip_rotate */
    uint32_t sends;           /* reports handed to the listener */
    uint32_t wait_slot;       /* a reading came before its 7.5 ms slot */
    uint32_t wait_busy;       /* ZMK's Bluetooth mouse queue still held a report */
    uint32_t flushes;         /* timer nudges that arrived */
    uint32_t gap_max_us;      /* longest time between two readings (while moving) */
    uint32_t deliver_max_us;  /* longest time the listener + ZMK took for one report */
    uint32_t timer_late_max_us; /* worst lateness of the pacing timer */
};
extern struct hub_rate_stats hub_stats;
#define STAT(x) (x)
#else
#define STAT(x) ((void)0)
#endif
