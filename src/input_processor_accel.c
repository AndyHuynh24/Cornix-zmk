/*
 * Raw Accel style pointer acceleration for the Cornix trackball hub (classic / natural / synchronous). Keeps fractional remainders per axis so slow moves are not lost.
 */
#define DT_DRV_COMPAT zmk_input_processor_accel

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/input/input.h>
#include <drivers/input_processor.h>
#include <stdlib.h>
#include <math.h>

#include "ball_cpi.h"
#include "ball_report.h"

/* set by zip_rotate (weak: without it, the speed is measured on the sync event, one report late) */
extern struct ball_report ball_report_now __attribute__((weak));

/* sensitivity set with the keyboard's knob (hub_cpi.c); without it: the tuned speed */
__weak int hub_cpi_get(void) { return BALL_CPI_BASE; }

struct accel_config {
    int32_t mode, sens, sync, motiv, gamma, rate, expo, offset, cap, smooth;
};

struct accel_data {
    int32_t dx, dy;          /* motion of the current report */
    int32_t speed;           /* smoothed speed, counts per second */
    int64_t last_sync;       /* time of the last report (us) */
    int32_t rem_x, rem_y;    /* fractional remainders (x100 x BALL_CPI_BASE) */
    int32_t factor;          /* gain in percent used for the current report */
    bool fresh;              /* first report after a rest: take its speed as-is */
    uint32_t seen_seq;       /* last zip_rotate report whose speed was taken */
};



static int32_t isqrt(int32_t v) {
    if (v <= 0) {
        return 0;
    }
    int32_t r = v, y = (r + 1) / 2;
    while (y < r) {
        r = y;
        y = (r + v / r) / 2;
    }
    return r;
}

/* Raw Accel style sensitivity, returns percent. speed_cps = counts per second */
static int32_t gain(const struct accel_config *c, int32_t speed_cps) {
    float v = speed_cps / 1000.0f;               /* counts per ms */
    float f = 1.0f;
    float cap = c->cap / 1000.0f;
    float off = c->offset / 1000.0f;
    float x = v > off ? v - off : 0.0f;
    switch (c->mode) {
    case 0: /* classic */
        f = 1.0f + powf((c->rate / 1000.0f) * x, (c->expo / 1000.0f) - 1.0f);   /* exponent 2 = linear */
        if (f > cap) {
            f = cap;
        }
        break;
    case 1: /* natural */
        f = 1.0f + (cap - 1.0f) * (1.0f - expf(-(c->rate / 1000.0f) * x));
        break;
    default: { /* synchronous */
        float s = c->sync / 1000.0f;
        float m = c->motiv / 1000.0f;
        float g = c->gamma / 1000.0f;
        if (v < 0.01f) {
            v = 0.01f;
        }
        f = powf(m, tanhf(g * logf(v / s)));
        if (f > 1.0f && cap > 1.0f) {
            /* soft ceiling on the fast side only: slow side untouched */
            f = 1.0f + (cap - 1.0f) * tanhf((f - 1.0f) / (cap - 1.0f));
        }
        break;
    }
    }
    return (int32_t)(f * c->sens / 10.0f + 0.5f);   /* sens x1000 -> percent */
}

/* new speed sample (counts in this report, time since the last one) -> gain for this report */
static void take_speed(const struct accel_config *c, struct accel_data *d, int32_t dx, int32_t dy,
                       int64_t now) {
    int64_t dt = now - d->last_sync;
    if (dt < 500) {
        dt = 500;
    }
    int32_t mag = isqrt(dx * dx + dy * dy);
    int32_t v = (int32_t)(mag * 1000000LL / dt); /* counts per second */
    if (d->fresh) {
        /* starting from rest: no easing in from zero, or the cursor lags behind the ball */
        d->speed = v;
        d->fresh = false;
    } else {
        d->speed = (d->speed * (100 - c->smooth) + v * c->smooth) / 100;
    }
    d->factor = gain(c, d->speed);
    d->last_sync = now;
}

static int accel_handle_event(const struct device *dev, struct input_event *ev, uint32_t p1,
                              uint32_t p2, struct zmk_input_processor_state *state) {
    const struct accel_config *c = dev->config;
    struct accel_data *d = dev->data;

    if (ev->type != INPUT_EV_REL || (ev->code != INPUT_REL_X && ev->code != INPUT_REL_Y)) {
        return ZMK_INPUT_PROC_CONTINUE;
    }

    /* microseconds: reports come ~7.5 ms apart, whole milliseconds made the speed wobble ~13% */
    int64_t now = k_ticks_to_us_floor64(k_uptime_ticks());
    if (d->last_sync == 0 || now - d->last_sync > 120000) {
        /* ball was resting: start from slow so the first counts stay precise */
        d->speed = 0;
        d->factor = gain(c, 0);
        /* keep rem_x / rem_y: a tiny nudge smaller than one pixel adds up with the next one
           instead of being thrown away (that was the rare "it didn't move" on small moves) */
        d->last_sync = now - 8000;
        d->fresh = true;
    }

    /* this report's own speed sets its gain, before any of it is scaled */
    bool own_speed = &ball_report_now != NULL && ball_report_now.seq != 0;
    if (own_speed && ball_report_now.seq != d->seen_seq) {
        d->seen_seq = ball_report_now.seq;
        take_speed(c, d, ball_report_now.dx, ball_report_now.dy, now);
    }

    int32_t *rem = (ev->code == INPUT_REL_X) ? &d->rem_x : &d->rem_y;
    if (ev->code == INPUT_REL_X) {
        d->dx += ev->value;
    } else {
        d->dy += ev->value;
    }

    /* nearest whole pixel, leftover kept (+-half a pixel): a slow roll moves the cursor as soon as
       half a pixel is reached, not a full one */
    const int32_t one = 100 * BALL_CPI_BASE;
    int32_t total = ev->value * d->factor * hub_cpi_get() + *rem;
    int32_t out = (total >= 0 ? total + one / 2 : total - one / 2) / one;
    *rem = total - out * one;
    ev->value = out;

    if (ev->sync) {
        if (!own_speed) {
            take_speed(c, d, d->dx, d->dy, now);   /* no zip_rotate: measured afterwards */
        }
        d->dx = d->dy = 0;
    }
    return ZMK_INPUT_PROC_CONTINUE;
}

static const struct zmk_input_processor_driver_api accel_api = {
    .handle_event = accel_handle_event,
};

#define ACCEL_INST(n)                                                                              \
    static struct accel_data accel_data_##n;                                                       \
    static const struct accel_config accel_config_##n = {                                         \
        .mode = DT_INST_PROP(n, mode), .sens = DT_INST_PROP(n, sens),                              \
        .sync = DT_INST_PROP(n, sync_speed), .motiv = DT_INST_PROP(n, motivity),                   \
        .gamma = DT_INST_PROP(n, gamma), .rate = DT_INST_PROP(n, rate),                            \
        .expo = DT_INST_PROP(n, exponent), .offset = DT_INST_PROP(n, offset),                      \
        .cap = DT_INST_PROP(n, cap), .smooth = DT_INST_PROP(n, smoothing),                         \
    };                                                                                             \
    DEVICE_DT_INST_DEFINE(n, NULL, NULL, &accel_data_##n, &accel_config_##n, POST_KERNEL,          \
                          CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &accel_api);

DT_INST_FOREACH_STATUS_OKAY(ACCEL_INST)
