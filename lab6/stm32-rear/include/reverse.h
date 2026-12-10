#ifndef REVERSE_H
#define REVERSE_H

#include <stdbool.h>

/*
 * Reverse beeper (N3): while reverse is selected (A held) and we are not in
 * the error state, the buzzer beeps; otherwise it is off.
 * (The LEDs are not driven for now: see leds.c and lab6/CLAUDE.md.)
 * Both setters are safe from any thread or ISR.
 */

/* From every valid CTRL: is A held? */
void reverse_select(bool selected);

/* From the error-state callback */
void reverse_set_error(bool error);

#endif
