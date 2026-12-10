#include <zephyr/kernel.h>
#include <zephyr/drivers/led_strip.h>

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

	return leds_fill(0, 0, 0);
}

void leds_set(size_t i, uint8_t r, uint8_t g, uint8_t b)
{
	if (i >= COUNT) {
		return;
	}

	k_mutex_lock(&lock, K_FOREVER);
	pixels[i] = (struct led_rgb){ .r = r, .g = g, .b = b };
	k_mutex_unlock(&lock);
}

int leds_show(void)
{
	k_mutex_lock(&lock, K_FOREVER);
	int ret = led_strip_update_rgb(strip, pixels, COUNT);
	k_mutex_unlock(&lock);

	return ret;
}

int leds_fill(uint8_t r, uint8_t g, uint8_t b)
{
	for (size_t i = 0; i < COUNT; i++) {
		leds_set(i, r, g, b);
	}

	return leds_show();
}
