/*
 * WS2812B chain on SPI2 MOSI (PB15). Each LED bit is one SPI byte
 * (spi-zero-frame / spi-one-frame in pcb.dtsi), sent G, R, B, MSB first.
 *
 * Why not Zephyr's ws2812-spi driver: it turns SPI2 off after every update,
 * and with SPI off the level shifter's pull-up (R99/R101) pulls the data line
 * high. The LEDs then never see the low reset that makes them show new
 * colors, and read the long highs as 1s (white). SPI_HOLD_ON_CS keeps SPI2 on,
 * so the line stays low between updates; each update also starts with a low
 * reset, so the LEDs start counting bits from the first one.
 */

#include <zephyr/kernel.h>
#include <zephyr/drivers/spi.h>

#include "leds.h"

#define STRIP DT_NODELABEL(led_strip)
#define COUNT DT_PROP(STRIP, chain_length)
#define ZERO DT_PROP(STRIP, spi_zero_frame)
#define ONE DT_PROP(STRIP, spi_one_frame)

/* Low for reset-delay us before the data: bytes at spi-max-frequency, rounded up */
#define RESET_BYTES (DT_PROP(STRIP, reset_delay) * (DT_PROP(STRIP, spi_max_frequency) / 1000) / 8000 + 1)

static const struct spi_dt_spec spi = SPI_DT_SPEC_GET(STRIP,
	SPI_OP_MODE_CONTROLLER | SPI_TRANSFER_MSB | SPI_WORD_SET(8) | SPI_HOLD_ON_CS);

/* Any thread may set or show, so these are under the lock */
static K_MUTEX_DEFINE(lock);
static struct led_rgb pixels[COUNT];
static uint8_t tx[RESET_BYTES + COUNT * 24];	/* reset (stays 0), then 24 bits per LED */

int leds_init(void)
{
	if (!spi_is_ready_dt(&spi)) {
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

/* One color channel: 8 SPI bytes, MSB first, after the brightness scaling */
static uint8_t *encode(uint8_t *p, uint8_t value)
{
	value = value * LEDS_BRIGHTNESS_PCT / 100;

	for (int bit = 7; bit >= 0; bit--) {
		*p++ = (value & BIT(bit)) ? ONE : ZERO;
	}

	return p;
}

int leds_show(void)
{
	if (!spi_is_ready_dt(&spi)) {
		return -ENODEV;
	}

	k_mutex_lock(&lock, K_FOREVER);

	uint8_t *p = &tx[RESET_BYTES];

	for (size_t i = 0; i < COUNT; i++) {
		p = encode(p, pixels[i].g);	/* WS2812B order is G, R, B */
		p = encode(p, pixels[i].r);
		p = encode(p, pixels[i].b);
	}

	const struct spi_buf buf = { .buf = tx, .len = sizeof(tx) };
	const struct spi_buf_set bufs = { .buffers = &buf, .count = 1 };
	int ret = spi_write_dt(&spi, &bufs);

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
