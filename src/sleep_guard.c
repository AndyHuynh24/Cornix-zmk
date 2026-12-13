/*
 * Deep sleep guard for the trackball hub.
 *
 * In deep sleep the sensor's MOTION pin wakes the hub (its interrupt stays armed). But a roll in the
 * very moment the hub falls asleep would use up that interrupt and nothing could wake it any more.
 * The sensor keeps MOTION asserted until it is read, so look at the pin as the last thing before
 * power-off: still asserted = the ball is moving, cancel the sleep (ZMK resumes everything).
 *
 * ZMK suspends devices in reverse init order, so this one starts first to be asked last.
 */
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/pm/device.h>

static const struct gpio_dt_spec motion = GPIO_DT_SPEC_GET(DT_NODELABEL(trackball), irq_gpios);

static int sleep_guard_pm(const struct device *dev, enum pm_device_action action) {
    if (action == PM_DEVICE_ACTION_SUSPEND && gpio_pin_get_dt(&motion) > 0) {
        return -EBUSY;
    }
    return 0;
}

static int sleep_guard_init(const struct device *dev) { return 0; }

PM_DEVICE_DEFINE(hub_sleep_guard, sleep_guard_pm);
DEVICE_DEFINE(hub_sleep_guard, "hub_sleep_guard", sleep_guard_init, PM_DEVICE_GET(hub_sleep_guard),
              NULL, NULL, PRE_KERNEL_1, 0, NULL);
