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

#define BRAKE_THRESHOLD 10	/* brake above 10% counts as pressed */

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
	int32_t throttle = (c.buttons & CTRL_BTN_REVERSE) ? -c.throttle : c.throttle;

	drive_command(throttle, c.brake > BRAKE_THRESHOLD);
}

int main(void)
{
	if (drive_init() != 0 || errorstate_init(drive_set_error) != 0 ||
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
	if (leds_init() != 0) {
		printk("LED init failed\n");
	}

	return 0;
}
