/*
 * Axis snap for ball scrolling: at the start of each scroll stroke, look at the first few counts,
 * then lock to the stronger axis (mostly up/down -> vertical only, mostly sideways -> horizontal
 * only) until the ball rests for idle-ms.
 * axis = 1 / 2: always vertical only / horizontal only (no guessing).
 */
#define DT_DRV_COMPAT zmk_input_processor_axis_snap

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/input/input.h>
#include <drivers/input_processor.h>
#include <stdlib.h>

enum { LOCK_NONE, LOCK_X, LOCK_Y };

struct snap_config {
    int32_t threshold, idle_ms, axis;
};

struct snap_data {
    int64_t last;
    int32_t ax, ay;
    int lock;
};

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
        /* new stroke: decide the axis again */
        d->lock = LOCK_NONE;
        d->ax = d->ay = 0;
    }
    d->last = now;

    if (d->lock == LOCK_NONE) {
        if (ev->code == INPUT_REL_X) {
            d->ax += abs(ev->value);
        } else {
            d->ay += abs(ev->value);
        }
        if (d->ax + d->ay >= c->threshold) {
            d->lock = (d->ay >= d->ax) ? LOCK_Y : LOCK_X;
        } else {
            ev->value = 0; /* still deciding */
            return ZMK_INPUT_PROC_CONTINUE;
        }
    }

    if ((d->lock == LOCK_Y && ev->code == INPUT_REL_X) ||
        (d->lock == LOCK_X && ev->code == INPUT_REL_Y)) {
        ev->value = 0;
    }
    return ZMK_INPUT_PROC_CONTINUE;
}

static const struct zmk_input_processor_driver_api snap_api = {
    .handle_event = snap_handle_event,
};

#define SNAP_INST(n)                                                                               \
    static struct snap_data snap_data_##n;                                                         \
    static const struct snap_config snap_config_##n = {                                            \
        .threshold = DT_INST_PROP(n, threshold), .idle_ms = DT_INST_PROP(n, idle_ms),              \
        .axis = DT_INST_PROP(n, axis),                                                             \
    };                                                                                             \
    DEVICE_DT_INST_DEFINE(n, NULL, NULL, &snap_data_##n, &snap_config_##n, POST_KERNEL,            \
                          CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &snap_api);

DT_INST_FOREACH_STATUS_OKAY(SNAP_INST)
