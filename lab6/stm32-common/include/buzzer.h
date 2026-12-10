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

/* Sound at freq_hz until buzzer_off(). Volume 0..100 % sets the duty cycle
 * (100 % = a 50 % square wave, the loudest; lower is quieter, not linear) */
int buzzer_on(uint32_t freq_hz, uint32_t volume_pct);
int buzzer_off(void);

#endif
