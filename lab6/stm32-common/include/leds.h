#ifndef LEDS_H
#define LEDS_H

#include <stddef.h>

#include <zephyr/drivers/led_strip.h>

/*
 * The PCB's WS2812B RGB LEDs on PB15 (6 on N2: D2-D7, 7 on N3: D8, D21-D27).
 * Threads only, not ISRs: sending waits on SPI.
 * Colors are 0..255 per channel; lower values are also dimmer.
 */

/* Normal color on both nodes */
#define LEDS_NORMAL ((struct led_rgb){ .r = 0, .g = 0, .b = 64 })

/* Starts every LED at LEDS_NORMAL */
int leds_init(void);

/* Every LED one color, sent right away */
int leds_fill(struct led_rgb color);

/* One LED at a time: leds_set() only stores, leds_show() sends them all.
 * An out-of-range i is ignored. */
void leds_set(size_t i, struct led_rgb color);
int leds_show(void);

#endif
