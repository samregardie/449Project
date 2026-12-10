#ifndef LEDS_H
#define LEDS_H

#include <stddef.h>
#include <stdint.h>

/*
 * The PCB's WS2812B RGB LEDs on PB15 (6 on N2: D2-D7, 7 on N3: D8, D21-D27).
 * Threads only, not ISRs: sending waits on SPI.
 */

/* Starts with every LED off */
int leds_init(void);

/* Every LED one color (0..255 each), sent right away */
int leds_fill(uint8_t r, uint8_t g, uint8_t b);

/* One LED at a time: leds_set() only stores, leds_show() sends them all.
 * An out-of-range i is ignored. */
void leds_set(size_t i, uint8_t r, uint8_t g, uint8_t b);
int leds_show(void);

#endif
