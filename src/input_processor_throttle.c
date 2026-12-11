/*
 * Report throttle for the trackball over Bluetooth.
 *
 * The PMW3610 reports every few hundred microseconds while the ball moves. Each report became
 * its own Bluetooth packet, so ZMK's 20-deep mouse queue filled up: the cursor ran up to 20
 * packets behind the ball, and once full ZMK blocked for 100 ms and dropped packets.
 *
 * This adds up the movement and lets one report through every interval-ms. Nothing is
 * thrown away: leftover counts go out with the next report, or on their own after interval-ms
 * if the ball has stopped. (The driver's own REPORT_INTERVAL_MIN drops slow movement.)
 */
#define DT_DRV_COMPAT zmk_input_processor_throttle

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/input/input.h>
#include <drivers/input_processor.h>

struct thr_config {
    int32_t interval_ms;
};

struct thr_data {
    const struct device *src;     /* the sensor, for the leftover flush */
    int64_t last_emit;
    int32_t pend_x, pend_y;
    bool in_frame, emit;
    struct k_work_delayable flush_work;
};

static void flush_cb(struct k_work *w) {
    struct k_work_delayable *dw = k_work_delayable_from_work(w);
    struct thr_data *d = CONTAINER_OF(dw, struct thr_data, flush_work);
    if (d->src && (d->pend_x || d->pend_y)) {
        /* zero-size report: on its way through, the throttle adds the leftover */
        input_report_rel(d->src, INPUT_REL_X, 0, false, K_NO_WAIT);
        input_report_rel(d->src, INPUT_REL_Y, 0, true, K_NO_WAIT);
    }
}

static int thr_handle_event(const struct device *dev, struct input_event *ev, uint32_t p1,
                            uint32_t p2, struct zmk_input_processor_state *state) {
    const struct thr_config *c = dev->config;
    struct thr_data *d = dev->data;

    if (ev->type != INPUT_EV_REL || (ev->code != INPUT_REL_X && ev->code != INPUT_REL_Y)) {
        return ZMK_INPUT_PROC_CONTINUE;
    }
    d->src = ev->dev;

    int64_t now = k_uptime_get();
    if (!d->in_frame) {
        /* decide once per sensor report (X and Y belong together) */
        d->in_frame = true;
        d->emit = (now - d->last_emit) >= c->interval_ms;
    }

    int32_t *pend = (ev->code == INPUT_REL_X) ? &d->pend_x : &d->pend_y;
    if (d->emit) {
        ev->value += *pend;
        *pend = 0;
    } else {
        *pend += ev->value;
    }

    if (ev->sync) {
        d->in_frame = false;
        if (d->emit) {
            d->last_emit = now;
        }
        if (d->pend_x || d->pend_y) {
            int32_t wait = c->interval_ms - (int32_t)(now - d->last_emit);
            k_work_reschedule(&d->flush_work, K_MSEC(wait > 0 ? wait : 1));
        }
    }

    return d->emit ? ZMK_INPUT_PROC_CONTINUE : ZMK_INPUT_PROC_STOP;
}

static int thr_init(const struct device *dev) {
    struct thr_data *d = dev->data;
    k_work_init_delayable(&d->flush_work, flush_cb);
    return 0;
}

static const struct zmk_input_processor_driver_api thr_api = {
    .handle_event = thr_handle_event,
};

#define THR_INST(n)                                                                                \
    static struct thr_data thr_data_##n;                                                           \
    static const struct thr_config thr_config_##n = {                                              \
        .interval_ms = DT_INST_PROP(n, interval_ms),                                               \
    };                                                                                             \
    DEVICE_DT_INST_DEFINE(n, thr_init, NULL, &thr_data_##n, &thr_config_##n, POST_KERNEL,          \
                          CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &thr_api);

DT_INST_FOREACH_STATUS_OKAY(THR_INST)
