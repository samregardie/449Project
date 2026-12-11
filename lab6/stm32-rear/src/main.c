#include <errno.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#include "blinker.h"
#include "buzzer.h"
#include "canbus.h"
#include "ctrl.h"
#include "drive.h"
#include "errorstate.h"
#include "globaltime.h"
#include "leds.h"
#include "raft.h"
#include "relay.h"
#include "reverse.h"
#include "sense.h"

#define BRAKE_THRESHOLD 10	/* brake above 10% counts as pressed */

/* Battery and motor currents. U2 (left) is mounted the other way round from U4
 * (right), so its sign is flipped: + = current out of the L298N output for both */
static const struct sense_input sense_inputs[] = {
	{ "batt", 'V', ADC_DT_SPEC_GET_BY_NAME(DT_PATH(zephyr_user), batt), SENSE_BATT_MV_PER_V, 0, false },
	{ "right", 'A', ADC_DT_SPEC_GET_BY_NAME(DT_PATH(zephyr_user), i_right), SENSE_ACS712_MV_PER_A,
	  SENSE_ACS712_ZERO_MV, true },
	{ "left", 'A', ADC_DT_SPEC_GET_BY_NAME(DT_PATH(zephyr_user), i_left), -SENSE_ACS712_MV_PER_A,
	  SENSE_ACS712_ZERO_MV, true },
};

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

	/* First, so the drive has left the error state */
	errorstate_ctrl_ok();
	bool reverse = c.buttons & CTRL_BTN_REVERSE;
	int32_t throttle = reverse ? -c.throttle : c.throttle;

	reverse_select(reverse);

	drive_command(throttle, c.brake > BRAKE_THRESHOLD);
}

/* The error state stops the drive and the reverse beeper */
static void on_error_change(bool error)
{
	drive_set_error(error);
	reverse_set_error(error);
}

int main(void)
{
	if (drive_init() != 0 || errorstate_init(on_error_change) != 0 ||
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

	return 0;
}
