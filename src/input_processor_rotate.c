/*
 * Turns the ball's motion by angle-deg, for a sensor that sits at an angle in its case.
 * Positive = counter-clockwise in the sensor's own x/y (with the screen's y pointing down, the
 * cursor turns clockwise). Fractions of a count are kept, so slow rolls stay exact.
 *
 * Each turned report needs both new axes, but one input event carries only one. So the sensor's
 * own events are blanked out here (they carry on as nothing), and the turned report is sent again
 * as two events (REL_MISC = new x, REL_DIAL = new y). Those go straight to the input listeners,
 * inside this call (not back into the input queue, which made the cursor stall and jump), then
 * through the processors again; this one turns them into plain x / y and lets them through.
 * Put it first in every list of input-processors.
 *
 * Pacing: the sensor reads every 4 ms, Bluetooth carries one report per 7.5 ms. Readings are added
 * up here and sent at most once per min-interval-us, and only while ZMK's Bluetooth mouse queue is
 * empty, so reports never pile up there (a pile-up = the cursor trails behind, then catches up).
 * Motion left over when the ball stops goes out on the next slot (a timer nudges the input queue).
 *
 * Even steps: 4 ms readings into 7.5 ms slots means most slots got 2 readings and every ~8th only 1
 * (half a step, and a lower acceleration gain with it): a regular hitch, "low fps" next to a mouse.
 * So each reading is spread evenly over the time it covers (its own 4 ms), and each slot sends the
 * motion up to delay-us ago, read off that line. Same speed = same step every slot. The total stays
 * exact; it only shifts the motion delay-us later. Slow rolls (readings more than 6 ms apart) and the
 * first reading after a rest are not spread: they go out at once, as before.
 */
#define DT_DRV_COMPAT zmk_input_processor_rotate

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/input/input.h>
#include <zephyr/sys/iterable_sections.h>
#include <drivers/input_processor.h>
#include <math.h>

#include "ball_report.h"

struct ball_report ball_report_now;

#define CODE_NEW_X INPUT_REL_MISC
#define CODE_NEW_Y INPUT_REL_DIAL
#define CODE_FLUSH INPUT_REL_RZ   /* timer: send what is left (an axis nothing else uses) */

/* ZMK's Bluetooth mouse report queue (hog.c); weak, so a build without Bluetooth still links */
extern struct k_msgq zmk_hog_mouse_msgq __attribute__((weak));

struct rotate_config {
    int32_t angle_deg;
    int32_t min_interval_us;
    int32_t delay_us;
};

/* readings further apart than this (a slow roll, or the first after a rest) go out at once, not spread */
#define SPAN_MAX_US 6000

struct rotate_data {
    const struct device *src;   /* the sensor (for the timer's nudge) */
    float cos_a, sin_a;
    int32_t dx, dy;             /* this sensor reading, until sync */
    float px, py;               /* turned motion not sent yet (whole counts + fraction) */
    struct seg {                /* a reading's motion (turned), spread evenly over start..end */
        float x, y;
        int64_t start, end;
    } seg[2];                   /* [0] = latest reading, [1] = the one before */
    int64_t next_due_us;
    struct k_work_delayable flush_work;
};

/* hand an event to the input listeners now, the way Zephyr does when it takes one off its queue */
static void deliver(const struct device *dev, uint16_t code, int32_t value, bool sync) {
    struct input_event evt = {
        .dev = dev, .type = INPUT_EV_REL, .code = code, .value = value, .sync = sync,
    };
    STRUCT_SECTION_FOREACH(input_callback, cb) {
        if (cb->dev == NULL || cb->dev == dev) {
            cb->callback(&evt, cb->user_data);
        }
    }
}

static int64_t now_us(void) { return k_ticks_to_us_floor64(k_uptime_ticks()); }

static bool bt_queue_busy(void) {
    return &zmk_hog_mouse_msgq != NULL && k_msgq_num_used_get(&zmk_hog_mouse_msgq) > 0;
}

static bool pending(const struct rotate_data *d) {
    return fabsf(d->px) >= 0.5f || fabsf(d->py) >= 0.5f;
}

/* send the motion added up so far, if its slot has come; else make sure the timer will */
static void send_paced(const struct device *dev) {
    const struct rotate_config *c = dev->config;
    struct rotate_data *d = dev->data;
    if (!pending(d)) {
        return;   /* under half a count: keep it for later */
    }
    int64_t now = now_us();
    if (now - d->next_due_us > c->min_interval_us) {
        d->next_due_us = now;   /* after a pause: the next slot is now */
    }
    if (now < d->next_due_us || bt_queue_busy()) {
        int64_t wait = MAX(d->next_due_us - now, 1000);
        k_work_reschedule(&d->flush_work, K_USEC(wait));
        return;
    }
    d->next_due_us += c->min_interval_us;

    /* motion up to delay-us ago: the part of the last readings that lies after that moment waits */
    float wx = 0.0f, wy = 0.0f;
    int64_t q = now - c->delay_us;
    for (int i = 0; i < 2; i++) {
        const struct seg *g = &d->seg[i];
        if (q >= g->end || g->end <= g->start) {
            continue;   /* all of it is due (or it is not spread: slow roll / first after a rest) */
        }
        float f = (q <= g->start) ? 1.0f : (float)(g->end - q) / (float)(g->end - g->start);
        wx += g->x * f;
        wy += g->y * f;
    }
    /* nearest whole count (not rounded down): 0.96 of a count goes out now as 1, not with the next
       count; the leftover (+-0.5) stays for later, so the total stays exact. Slow rolls react at once. */
    int32_t ox = (int32_t)lroundf(d->px - wx);
    int32_t oy = (int32_t)lroundf(d->py - wy);
    if (ox == 0 && oy == 0) {
        k_work_reschedule(&d->flush_work, K_USEC(MAX(d->next_due_us - now, 1000)));
        return;   /* nothing whole for this slot yet: try the next one */
    }
    d->px -= ox;
    d->py -= oy;
    ball_report_now.dx = ox;
    ball_report_now.dy = oy;
    ball_report_now.seq++;
    if (ox != 0) {
        deliver(d->src, CODE_NEW_X, ox, oy == 0);
    }
    if (oy != 0) {
        deliver(d->src, CODE_NEW_Y, oy, true);
    }
    if (pending(d)) {
        k_work_reschedule(&d->flush_work, K_USEC(MAX(d->next_due_us - now_us(), 1000)));
    }
}

/* timer: ask the input thread (where all of this runs) to send the rest */
static void flush_cb(struct k_work *w) {
    struct k_work_delayable *dw = k_work_delayable_from_work(w);
    struct rotate_data *d = CONTAINER_OF(dw, struct rotate_data, flush_work);
    if (d->src) {
        input_report(d->src, INPUT_EV_REL, CODE_FLUSH, 0, true, K_NO_WAIT);
    }
}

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
    if (ev->code == CODE_FLUSH) {
        ev->code = CODE_NEW_X;   /* blank: nothing for the processors after this one */
        ev->value = 0;
        ev->sync = false;
        send_paced(dev);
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

    float rx = d->dx * d->cos_a - d->dy * d->sin_a;
    float ry = d->dx * d->sin_a + d->dy * d->cos_a;
    d->px += rx;
    d->py += ry;
    d->dx = d->dy = 0;

    /* this reading covers the time since the last one; slow roll / after a rest: not spread */
    int64_t t = now_us();
    int64_t span = t - d->seg[0].end;
    if (span > SPAN_MAX_US) {
        span = 0;
    }
    d->seg[1] = d->seg[0];
    d->seg[0] = (struct seg){.x = rx, .y = ry, .start = t - span, .end = t};
    d->src = ev->dev;
    send_paced(dev);
    return ZMK_INPUT_PROC_CONTINUE;
}

static int rotate_init(const struct device *dev) {
    const struct rotate_config *c = dev->config;
    struct rotate_data *d = dev->data;
    k_work_init_delayable(&d->flush_work, flush_cb);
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
        .min_interval_us = DT_INST_PROP(n, min_interval_us),                                       \
        .delay_us = DT_INST_PROP(n, delay_us),                                                     \
    };                                                                                             \
    DEVICE_DT_INST_DEFINE(n, rotate_init, NULL, &rotate_data_##n, &rotate_config_##n, POST_KERNEL, \
                          CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &rotate_api);

DT_INST_FOREACH_STATUS_OKAY(ROTATE_INST)
