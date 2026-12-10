#ifndef REVERSE_H
#define REVERSE_H

#include <stdbool.h>

/*
 * Reverse lights and beeper (N3): while reverse is selected (A held) and we
 * are not in the error state, the rear LEDs are white and the buzzer beeps.
 * Otherwise the LEDs are LEDS_NORMAL and the buzzer is off.
 * Both setters are safe from any thread or ISR.
 */

/* From every valid CTRL: is A held? */
void reverse_select(bool selected);

/* From the error-state callback */
void reverse_set_error(bool error);

#endif
