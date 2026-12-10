#include <zephyr/drivers/pwm.h>
#include <zephyr/sys/util.h>

#include "buzzer.h"

static const struct pwm_dt_spec buzzer = PWM_DT_SPEC_GET_BY_NAME(DT_PATH(zephyr_user), buzzer);

int buzzer_init(void)
{
	if (!pwm_is_ready_dt(&buzzer)) {
		return -ENODEV;
	}

	return buzzer_off();
}

int buzzer_on(uint32_t freq_hz, uint32_t volume_pct)
{
	if (!pwm_is_ready_dt(&buzzer) || freq_hz == 0) {
		return -EINVAL;
	}

	uint32_t period_ns = NSEC_PER_SEC / freq_hz;
	uint32_t pulse_ns = period_ns / 2 * MIN(volume_pct, 100) / 100;

	return pwm_set_dt(&buzzer, period_ns, pulse_ns);
}

int buzzer_off(void)
{
	if (!pwm_is_ready_dt(&buzzer)) {
		return -ENODEV;
	}

	/* Pulse 0 holds the pin low: no current through the piezo */
	return pwm_set_pulse_dt(&buzzer, 0);
}
