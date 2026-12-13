/*
 * Ball speeds (ball side): cursor sensitivity (left knob) and scroll speed (scroll speed key + left
 * knob), both set on the keyboard. Remembered in flash, so they also hold while the keyboard is off. The sensor itself stays at its own resolution; the
 * movement is scaled, which allows fine steps. The cursor is scaled inside zip_accel (one rounding
 * only), scrolling by the input processor below. Swipes are not scaled.
 */
#define DT_DRV_COMPAT zmk_input_processor_hub_cpi

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/input/input.h>
#include <zephyr/settings/settings.h>
#include <string.h>
#include <drivers/input_processor.h>

#include "ball_cpi.h"

#define SAVE_MS 5000   /* write to flash once the knob has rested this long */

static int cpi = BALL_CPI_BASE;
static int scroll = BALL_SCROLL_BASE;   /* percent */

int hub_cpi_get(void) { return cpi; }
int hub_scroll_get(void) { return scroll; }

static void save_cb(struct k_work *w) {
    uint16_t v = cpi;
    settings_save_one("hub_cpi/value", &v, sizeof(v));
    v = scroll;
    settings_save_one("hub_cpi/scroll", &v, sizeof(v));
}
static K_WORK_DELAYABLE_DEFINE(save_work, save_cb);

void hub_cpi_set(int value) {
    value = CLAMP(value, BALL_CPI_MIN, BALL_CPI_MAX);
    if (value != cpi) {
        cpi = value;
        k_work_reschedule(&save_work, K_MSEC(SAVE_MS));
    }
}

void hub_scroll_set(int value) {
    value = CLAMP(value, BALL_SCROLL_MIN, BALL_SCROLL_MAX);
    if (value != scroll) {
        scroll = value;
        k_work_reschedule(&save_work, K_MSEC(SAVE_MS));
    }
}

static int load_cb(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg) {
    uint16_t v;
    if (len != sizeof(v)) {
        return -EINVAL;
    }
    int err = read_cb(cb_arg, &v, sizeof(v));
    if (err < 0) {
        return err;
    }
    if (!strcmp(name, "scroll")) {
        scroll = CLAMP(v, BALL_SCROLL_MIN, BALL_SCROLL_MAX);
    } else {
        cpi = CLAMP(v, BALL_CPI_MIN, BALL_CPI_MAX);
    }
    return 0;
}
SETTINGS_STATIC_HANDLER_DEFINE(hub_cpi, "hub_cpi", NULL, load_cb, NULL, NULL);

struct cpi_data {
    int32_t rem[2];
};

static int cpi_handle_event(const struct device *dev, struct input_event *ev, uint32_t p1,
                            uint32_t p2, struct zmk_input_processor_state *state) {
    struct cpi_data *d = dev->data;
    if (ev->type != INPUT_EV_REL || (ev->code != INPUT_REL_X && ev->code != INPUT_REL_Y)) {
        return ZMK_INPUT_PROC_CONTINUE;
    }
    int32_t *rem = &d->rem[ev->code == INPUT_REL_Y];
    int32_t total = ev->value * scroll + *rem;
    ev->value = total / BALL_SCROLL_BASE;
    *rem = total - ev->value * BALL_SCROLL_BASE;
    return ZMK_INPUT_PROC_CONTINUE;
}

static const struct zmk_input_processor_driver_api cpi_api = {
    .handle_event = cpi_handle_event,
};

#define CPI_INST(n)                                                                                \
    static struct cpi_data cpi_data_##n;                                                           \
    DEVICE_DT_INST_DEFINE(n, NULL, NULL, &cpi_data_##n, NULL, POST_KERNEL,                         \
                          CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &cpi_api);

DT_INST_FOREACH_STATUS_OKAY(CPI_INST)
