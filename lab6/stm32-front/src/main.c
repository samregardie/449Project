#include <errno.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#include "blinker.h"
#include "buzzer.h"
#include "canbus.h"
#include "ctrl.h"
#include "errorstate.h"
#include "globaltime.h"
#include "leds.h"
#include "raft.h"
#include "relay.h"
#include "servo.h"
#include "sense.h"

#define FORCE_PERIOD_MS 50

static void on_ctrl(const struct can_frame *f)
{
	struct ctrl c;
	int ret = ctrl_parse(f, &c);

	if (ret == -ERANGE) {
		errorstate_bad_ctrl();
	}
	if (ret != 0) {
		return;
	}

	/* First, so the servo has left the error state */
	errorstate_ctrl_ok();
	servo_command(c.steer);
}

/* Battery and servo current (one direction only: the INA181's REF is grounded) */
static const struct sense_input sense_inputs[] = {
	{ "batt", 'V', ADC_DT_SPEC_GET_BY_NAME(DT_PATH(zephyr_user), batt), SENSE_BATT_MV_PER_V, 0, false },
	{ "servo", 'A', ADC_DT_SPEC_GET_BY_NAME(DT_PATH(zephyr_user), i_servo), SENSE_INA181_MV_PER_A, 0,
	  false },
};

int main(void)
{
	if (servo_init() != 0 || errorstate_init(servo_set_error) != 0 ||
	    blinker_init() != 0 || relay_init() != 0 || globaltime_init() != 0 ||
	    raft_init() != 0 ||
	    canbus_on(CAN_ID_CTRL, on_ctrl) != 0 || canbus_init() != 0) {
		printk("init failed\n");
		return 1;
	}

	/* Not needed to drive safely, so a failure here doesn't stop the node */
	if (buzzer_init() != 0) {
		printk("buzzer init failed\n");
	}
	if (sense_start(sense_inputs, ARRAY_SIZE(sense_inputs)) != 0) {
		printk("sense init failed\n");
	}
	/* After the init above: the LEDs run off the regulator it turns on */
	if (leds_init() != 0) {
		printk("LED init failed\n");
	}

	/* FORCE_TX: a dummy counter every 50 ms, at main's priority (the lowest) */
	struct k_timer timer;
	uint8_t force = 0;

	k_timer_init(&timer, NULL, NULL);
	k_timer_start(&timer, K_MSEC(FORCE_PERIOD_MS), K_MSEC(FORCE_PERIOD_MS));

	while (1) {
		k_timer_status_sync(&timer);

		uint8_t data[8] = { 0, force++ };

		canbus_send(CAN_ID_FORCE, data);
	}
}
