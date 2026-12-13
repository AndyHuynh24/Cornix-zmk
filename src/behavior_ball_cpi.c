/* Knob behavior (keyboard side): change the trackball's cursor sensitivity, or with `scroll;` its
 * scroll speed, by param1 steps. */
#define DT_DRV_COMPAT zmk_behavior_ball_cpi

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <drivers/behavior.h>
#include <zmk/behavior.h>

#include "ball_cpi.h"

struct ball_cpi_config {
    bool scroll;
};

static int on_pressed(struct zmk_behavior_binding *binding,
                      struct zmk_behavior_binding_event event) {
    const struct ball_cpi_config *c = zmk_behavior_get_binding(binding->behavior_dev)->config;
    if (c->scroll) {
        ball_scroll_step((int32_t)binding->param1);
    } else {
        ball_cpi_step((int32_t)binding->param1);
    }
    return ZMK_BEHAVIOR_OPAQUE;
}

static int on_released(struct zmk_behavior_binding *binding,
                       struct zmk_behavior_binding_event event) {
    return ZMK_BEHAVIOR_OPAQUE;
}

static const struct behavior_driver_api ball_cpi_api = {
    .binding_pressed = on_pressed,
    .binding_released = on_released,
};

#define BALL_CPI_INST(n)                                                                           \
    static const struct ball_cpi_config ball_cpi_config_##n = {.scroll = DT_INST_PROP(n, scroll)}; \
    BEHAVIOR_DT_INST_DEFINE(n, NULL, NULL, NULL, &ball_cpi_config_##n, POST_KERNEL,                \
                            CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &ball_cpi_api);

DT_INST_FOREACH_STATUS_OKAY(BALL_CPI_INST)
