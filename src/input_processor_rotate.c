/*
 * Turns the ball's motion by angle-deg, for a sensor that sits at an angle in its case.
 * Positive = counter-clockwise in the sensor's own x/y (with the screen's y pointing down, the
 * cursor turns clockwise). Fractions of a count are kept, so slow rolls stay exact.
 *
 * Each turned report needs both new axes, but one input event carries only one. So the sensor's
 * own events are blanked out here (they carry on as nothing), and the turned report is sent again
 * as two events (REL_MISC = new x, REL_DIAL = new y). Those come back through the processors; this
 * one turns them into plain x / y and lets them through. Put it first in every list of
 * input-processors. With CONFIG_INPUT_MODE_SYNCHRONOUS (cornix_ball.conf) the two new events are
 * handled at once, inside this call, so no queue and no delay.
 */
#define DT_DRV_COMPAT zmk_input_processor_rotate

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/input/input.h>
#include <drivers/input_processor.h>
#include <math.h>

#define CODE_NEW_X INPUT_REL_MISC
#define CODE_NEW_Y INPUT_REL_DIAL

struct rotate_config {
    int32_t angle_deg;
};

struct rotate_data {
    float cos_a, sin_a;
    int32_t dx, dy;   /* this report, until sync */
    float rem_x, rem_y;
};

static int rotate_handle_event(const struct device *dev, struct input_event *ev, uint32_t p1,
                               uint32_t p2, struct zmk_input_processor_state *state) {
    struct rotate_data *d = dev->data;

    if (ev->type != INPUT_EV_REL) {
        return ZMK_INPUT_PROC_CONTINUE;
    }

    /* the turned report coming back: plain x / y from here on */
    if (ev->code == CODE_NEW_X) {
        ev->code = INPUT_REL_X;
        return ZMK_INPUT_PROC_CONTINUE;
    }
    if (ev->code == CODE_NEW_Y) {
        ev->code = INPUT_REL_Y;
        return ZMK_INPUT_PROC_CONTINUE;
    }
    if (ev->code != INPUT_REL_X && ev->code != INPUT_REL_Y) {
        return ZMK_INPUT_PROC_CONTINUE;
    }

    if (ev->code == INPUT_REL_X) {
        d->dx += ev->value;
    } else {
        d->dy += ev->value;
    }

    /* Blank out the sensor's own event (no axis, no value, no report): it carries on through the
       other processors and the listener as nothing. Returning STOP is not enough: in a layer
       override (scroll / swipes) ZMK turns STOP into "carry on", and the unturned motion moved
       the cursor while scrolling. */
    bool was_sync = ev->sync;
    ev->code = CODE_NEW_X;   /* the listener ignores this code; the processors after this one too */
    ev->value = 0;
    ev->sync = false;
    if (!was_sync) {
        return ZMK_INPUT_PROC_CONTINUE;   /* wait for the other axis of this report */
    }

    float x = d->dx * d->cos_a - d->dy * d->sin_a + d->rem_x;
    float y = d->dx * d->sin_a + d->dy * d->cos_a + d->rem_y;
    d->dx = d->dy = 0;
    int32_t ox = (int32_t)x;
    int32_t oy = (int32_t)y;
    d->rem_x = x - ox;
    d->rem_y = y - oy;

    if (ox != 0) {
        input_report(ev->dev, INPUT_EV_REL, CODE_NEW_X, ox, oy == 0, K_NO_WAIT);
    }
    if (oy != 0) {
        input_report(ev->dev, INPUT_EV_REL, CODE_NEW_Y, oy, true, K_NO_WAIT);
    }
    return ZMK_INPUT_PROC_CONTINUE;
}

static int rotate_init(const struct device *dev) {
    const struct rotate_config *c = dev->config;
    struct rotate_data *d = dev->data;
    float a = c->angle_deg * 3.14159265f / 180.0f;
    d->cos_a = cosf(a);
    d->sin_a = sinf(a);
    return 0;
}

static const struct zmk_input_processor_driver_api rotate_api = {
    .handle_event = rotate_handle_event,
};

#define ROTATE_INST(n)                                                                             \
    static struct rotate_data rotate_data_##n;                                                     \
    static const struct rotate_config rotate_config_##n = {                                        \
        .angle_deg = DT_INST_PROP(n, angle_deg),                                                   \
    };                                                                                             \
    DEVICE_DT_INST_DEFINE(n, rotate_init, NULL, &rotate_data_##n, &rotate_config_##n, POST_KERNEL, \
                          CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &rotate_api);

DT_INST_FOREACH_STATUS_OKAY(ROTATE_INST)
