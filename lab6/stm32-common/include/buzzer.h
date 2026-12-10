#ifndef BUZZER_H
#define BUZZER_H

#include <stdint.h>

/*
 * The PCB's piezo (LS1 on N2, LS2 on N3, a PS1240: externally driven, so it
 * needs a square wave, loudest near 4 kHz). Safe from any thread or ISR.
 */
#define BUZZER_LOUDEST_HZ 4000

/* Starts silent */
int buzzer_init(void);

/* Play a 50% square wave at freq_hz until the next call; 0 = silent */
int buzzer_tone(uint32_t freq_hz);

#endif
