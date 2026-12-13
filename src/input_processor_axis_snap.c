/*
 * Ball scrolling direction.
 *
 * axis = 0 (merged): one scroll mode for both directions. The roll's main direction picks the
 *   axis (more up/down -> vertical, more sideways -> horizontal).
 *   The whole length of the roll counts, whatever its angle. A finger moves in a curve, so keeping
 *   only the up/down part made the scroll slow down in the middle of a roll, like friction.
 *   The direction is averaged over the last smooth-travel counts, and the axis only changes when
 *   the other one is clearly stronger (switch-percent), so a wobbly roll does not flicker.
 * axis = 1 / 2: always vertical only / horizontal only.
 *
 * The sensor sends X then Y, the last one with sync = true. X is held back until the sync event,
 * which then carries the result for whichever axis won (its code is rewritten).
 */
#define DT_DRV_COMPAT zmk_input_processor_axis_snap

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/input/input.h>
#include <drivers/input_processor.h>
#include <stdlib.h>
#include <math.h>

enum { LOCK_NONE, LOCK_X, LOCK_Y };

struct snap_config {
    int32_t smooth_travel, switch_percent, idle_ms, axis;
};

struct snap_data {
    int64_t last;
    int32_t dx, dy;   /* this report, until sync */
    float fx, fy;     /* averaged direction */
    float rem;        /* fraction of a count left over */
    int lock;
};

static int32_t merge_axes(const struct snap_config *c, struct snap_data *d, int32_t dx,
                          int32_t dy) {
    float keep = (float)c->smooth_travel / (float)(c->smooth_travel + abs(dx) + abs(dy));
    d->fx = d->fx * keep + dx;
    d->fy = d->fy * keep + dy;

    float ax = fabsf(d->fx), ay = fabsf(d->fy);
    float need = c->switch_percent / 100.0f;
    int old = d->lock;
    if (d->lock == LOCK_NONE) {
        d->lock = (ay >= ax) ? LOCK_Y : LOCK_X;
    } else if (d->lock == LOCK_Y && ax > ay * need) {
        d->lock = LOCK_X;
    } else if (d->lock == LOCK_X && ay > ax * need) {
        d->lock = LOCK_Y;
    }
    if (d->lock != old) {
        d->rem = 0.0f;
    }

    /* travel along the roll's own direction; the sign comes from the axis that won, so rolling
       back scrolls back at once */
    float len = sqrtf(ax * ax + ay * ay);
    if (len < 0.5f) {
        return (d->lock == LOCK_Y) ? dy : dx;
    }
    float along = (dx * d->fx + dy * d->fy) / len;
    if (((d->lock == LOCK_Y) ? d->fy : d->fx) < 0.0f) {
        along = -along;
    }
    float out = along + d->rem;
    int32_t whole = (int32_t)out;
    d->rem = out - whole;
    return whole;
}

static int snap_handle_event(const struct device *dev, struct input_event *ev, uint32_t p1,
                             uint32_t p2, struct zmk_input_processor_state *state) {
    const struct snap_config *c = dev->config;
    struct snap_data *d = dev->data;

    if (ev->type != INPUT_EV_REL || (ev->code != INPUT_REL_X && ev->code != INPUT_REL_Y)) {
        return ZMK_INPUT_PROC_CONTINUE;
    }

    if (c->axis == 1 || c->axis == 2) {
        /* fixed: 1 = keep only up/down, 2 = keep only sideways */
        if ((c->axis == 1 && ev->code == INPUT_REL_X) || (c->axis == 2 && ev->code == INPUT_REL_Y)) {
            ev->value = 0;
        }
        return ZMK_INPUT_PROC_CONTINUE;
    }

    int64_t now = k_uptime_get();
    if (now - d->last > c->idle_ms) {
        /* new roll: forget the old direction */
        d->lock = LOCK_NONE;
        d->fx = d->fy = 0.0f;
        d->dx = d->dy = 0;
    }
    d->last = now;

    if (ev->code == INPUT_REL_X) {
        d->dx += ev->value;
    } else {
        d->dy += ev->value;
    }
    if (!ev->sync) {
        ev->value = 0;   /* wait for the other axis of this report */
        return ZMK_INPUT_PROC_CONTINUE;
    }

    ev->value = merge_axes(c, d, d->dx, d->dy);
    ev->code = (d->lock == LOCK_X) ? INPUT_REL_X : INPUT_REL_Y;
    d->dx = d->dy = 0;
    return ZMK_INPUT_PROC_CONTINUE;
}

static const struct zmk_input_processor_driver_api snap_api = {
    .handle_event = snap_handle_event,
};

#define SNAP_INST(n)                                                                               \
    static struct snap_data snap_data_##n;                                                         \
    static const struct snap_config snap_config_##n = {                                            \
        .smooth_travel = DT_INST_PROP(n, smooth_travel),                                           \
        .switch_percent = DT_INST_PROP(n, switch_percent),                                         \
        .idle_ms = DT_INST_PROP(n, idle_ms), .axis = DT_INST_PROP(n, axis),                        \
    };                                                                                             \
    BUILD_ASSERT(DT_INST_PROP(n, smooth_travel) > 0, "smooth-travel must be above 0");             \
    DEVICE_DT_INST_DEFINE(n, NULL, NULL, &snap_data_##n, &snap_config_##n, POST_KERNEL,            \
                          CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &snap_api);

DT_INST_FOREACH_STATUS_OKAY(SNAP_INST)
