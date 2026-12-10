#ifndef LEDS_H
#define LEDS_H

#include <stddef.h>

#include <zephyr/drivers/led_strip.h>	/* struct led_rgb only */

/*
 * The PCB's WS2812B RGB LEDs on PB15 (6 on N2: D2-D7, 7 on N3: D8, D21-D27).
 * Threads only, not ISRs: sending waits on SPI.
 * Colors are 0..255 per channel, scaled by LEDS_BRIGHTNESS_PCT when sent.
 */

/* One knob for how bright every LED is, 0..100 % */
#define LEDS_BRIGHTNESS_PCT 5

/* Normal color on both nodes */
#define LEDS_NORMAL ((struct led_rgb){ .r = 0, .g = 0, .b = 255 })

/* Starts every LED at LEDS_NORMAL */
int leds_init(void);

/* Every LED one color, sent right away */
int leds_fill(struct led_rgb color);

/* One LED at a time: leds_set() only stores, leds_show() sends them all.
 * An out-of-range i is ignored. */
void leds_set(size_t i, struct led_rgb color);
int leds_show(void);

#endif
