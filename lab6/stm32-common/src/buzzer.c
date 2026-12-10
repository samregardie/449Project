#include <zephyr/drivers/pwm.h>

#include "buzzer.h"

static const struct pwm_dt_spec buzzer = PWM_DT_SPEC_GET_BY_NAME(DT_PATH(zephyr_user), buzzer);

int buzzer_init(void)
{
	if (!pwm_is_ready_dt(&buzzer)) {
		return -ENODEV;
	}

	return buzzer_tone(0);
}

int buzzer_tone(uint32_t freq_hz)
{
	if (freq_hz == 0) {
		/* Pulse 0 holds the pin low: no current through the piezo */
		return pwm_set_pulse_dt(&buzzer, 0);
	}

	uint32_t period_ns = NSEC_PER_SEC / freq_hz;

	return pwm_set_dt(&buzzer, period_ns, period_ns / 2);
}
