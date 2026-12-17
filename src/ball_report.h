/*
 * The turned report zip_rotate is handing out right now (its x and y are delivered one after the
 * other in the same call). zip_accel reads it on the first of the two events, so the speed of THIS
 * report sets its own gain (it used to be the previous report's speed: one report late).
 */
#pragma once
#include <stdint.h>

struct ball_report {
    int32_t dx, dy;
    uint32_t seq;   /* +1 per report */
};

extern struct ball_report ball_report_now;
