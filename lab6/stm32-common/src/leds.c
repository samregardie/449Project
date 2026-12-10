#include <zephyr/kernel.h>

#include "leds.h"

#define STRIP DT_NODELABEL(led_strip)
#define COUNT DT_PROP(STRIP, chain_length)

static const struct device *const strip = DEVICE_DT_GET(STRIP);

/* Any thread may set or show, so the colors are under the lock */
static K_MUTEX_DEFINE(lock);
static struct led_rgb pixels[COUNT];

int leds_init(void)
{
	if (!device_is_ready(strip)) {
		return -ENODEV;
	}

	return leds_fill(LEDS_NORMAL);
}

void leds_set(size_t i, struct led_rgb color)
{
	if (i >= COUNT) {
		return;
	}

	k_mutex_lock(&lock, K_FOREVER);
	pixels[i] = color;
	k_mutex_unlock(&lock);
}

int leds_show(void)
{
	if (!device_is_ready(strip)) {
		return -ENODEV;
	}

	k_mutex_lock(&lock, K_FOREVER);
	int ret = led_strip_update_rgb(strip, pixels, COUNT);
	k_mutex_unlock(&lock);

	return ret;
}

int leds_fill(struct led_rgb color)
{
	for (size_t i = 0; i < COUNT; i++) {
		leds_set(i, color);
	}

	return leds_show();
}
