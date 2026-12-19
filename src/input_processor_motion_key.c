/*
 * Motion key: while the ball is moving, hold a signal key (F20 by default) and release it
 * hold-ms after the ball stops. Karabiner on the Mac uses it to know "the ball is in use"
 * (auto mouse mode: F/D click, S scroll ...). Motion is passed through untouched.
 *
 * Starting takes a real movement: the ball has to travel start-distance away from where it rested.
 * A bump of the table or a brush while typing is shorter, or goes back and forth and cancels out.
 * Once the key is held, any movement, however small, keeps it held.
 */
#define DT_DRV_COMPAT zmk_input_processor_motion_key

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/input/input.h>
#include <drivers/input_processor.h>
#include <zmk/events/keycode_state_changed.h>

/* the hub screen cuts its layer listening to short bursts while the ball moves (keeps the cursor smooth) */
__weak void hub_ball_active(bool active) {}

struct mk_config {
    uint32_t keycode;
    int32_t hold_ms;
    int32_t start_distance;
};

/* a pause this long = the ball rests again, the start distance is counted from zero */
#define START_PAUSE_MS 150

/* the hub screen only needs "rolling right now": back to idle this soon after the ball stops,
   so it listens for the keyboard's layer at full speed again (scroll / tabs switch at once) */
#define ACTIVE_MS 500

struct mk_data {
    const struct device *dev;
    bool held;                 /* signal key is down (hold-ms after the last motion) */
    bool active;               /* ball rolling (ACTIVE_MS after the last motion) */
    bool want_press, want_active;
    int32_t start_x, start_y;  /* travelled so far while the key is not held yet */
    int64_t last_motion;
    struct k_work press_work;
    struct k_work_delayable release_work;
    struct k_work_delayable idle_work;
};

static void press_cb(struct k_work *w) {
    struct mk_data *d = CONTAINER_OF(w, struct mk_data, press_work);
    const struct mk_config *c = d->dev->config;
    if (d->want_active) {
        d->want_active = false;
        hub_ball_active(true);
    }
    if (d->want_press) {
        d->want_press = false;
        if (IS_ENABLED(CONFIG_ZMK_MOTION_KEY_SEND)) {
            raise_zmk_keycode_state_changed_from_encoded(c->keycode, true, k_uptime_get());
        }
    }
}

static void release_cb(struct k_work *w) {
    struct k_work_delayable *dw = k_work_delayable_from_work(w);
    struct mk_data *d = CONTAINER_OF(dw, struct mk_data, release_work);
    const struct mk_config *c = d->dev->config;
    d->held = false;
    if (IS_ENABLED(CONFIG_ZMK_MOTION_KEY_SEND)) {
        raise_zmk_keycode_state_changed_from_encoded(c->keycode, false, k_uptime_get());
    }
}

static void idle_cb(struct k_work *w) {
    struct k_work_delayable *dw = k_work_delayable_from_work(w);
    struct mk_data *d = CONTAINER_OF(dw, struct mk_data, idle_work);
    d->active = false;
    hub_ball_active(false);
}

/* has the ball travelled far enough to count as a real movement? */
static bool real_movement(const struct mk_config *c, struct mk_data *d, struct input_event *ev) {
    int64_t now = k_uptime_get();
    if (now - d->last_motion > START_PAUSE_MS) {
        d->start_x = 0;
        d->start_y = 0;
    }
    d->last_motion = now;
    if (ev->code == INPUT_REL_X) {
        d->start_x += ev->value;
    } else if (ev->code == INPUT_REL_Y) {
        d->start_y += ev->value;
    }
    if (d->start_x * d->start_x + d->start_y * d->start_y <
        c->start_distance * c->start_distance) {
        return false;
    }
    d->start_x = 0;
    d->start_y = 0;
    return true;
}

static int mk_handle_event(const struct device *dev, struct input_event *ev, uint32_t p1,
                           uint32_t p2, struct zmk_input_processor_state *state) {
    const struct mk_config *c = dev->config;
    struct mk_data *d = dev->data;

    if (ev->type != INPUT_EV_REL || ev->value == 0) {
        return ZMK_INPUT_PROC_CONTINUE;
    }
    bool go = false;
    if (!d->held && real_movement(c, d, ev)) {
        d->held = true;
        d->want_press = true;
        go = true;
    }
    if (!d->active) {
        d->active = true;
        d->want_active = true;
        go = true;
    }
    if (go) {
        k_work_submit(&d->press_work);
    }
    if (d->held) {
        k_work_reschedule(&d->release_work, K_MSEC(c->hold_ms));
    }
    k_work_reschedule(&d->idle_work, K_MSEC(ACTIVE_MS));
    return ZMK_INPUT_PROC_CONTINUE;
}

static int mk_init(const struct device *dev) {
    struct mk_data *d = dev->data;
    d->dev = dev;
    k_work_init(&d->press_work, press_cb);
    k_work_init_delayable(&d->release_work, release_cb);
    k_work_init_delayable(&d->idle_work, idle_cb);
    return 0;
}

static const struct zmk_input_processor_driver_api mk_api = {
    .handle_event = mk_handle_event,
};

#define MK_INST(n)                                                                                 \
    static struct mk_data mk_data_##n;                                                             \
    static const struct mk_config mk_config_##n = {                                                \
        .keycode = DT_INST_PROP(n, keycode), .hold_ms = DT_INST_PROP(n, hold_ms),                  \
        .start_distance = DT_INST_PROP(n, start_distance),                                         \
    };                                                                                             \
    DEVICE_DT_INST_DEFINE(n, mk_init, NULL, &mk_data_##n, &mk_config_##n, POST_KERNEL,             \
                          CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &mk_api);

DT_INST_FOREACH_STATUS_OKAY(MK_INST)
