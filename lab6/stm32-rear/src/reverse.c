#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>

#include "buzzer.h"
#include "leds.h"
#include "reverse.h"

/* Settings: change these to tune the reverse lights and beeper */
#define BEEP_ON_MS 400
#define BEEP_OFF_MS 600
#define BEEP_HZ BUZZER_LOUDEST_HZ
#define BEEP_VOLUME_PCT 100
#define REVERSE_COLOR ((struct led_rgb){ .r = 128, .g = 128, .b = 128 })	/* white */

#define TICK_MS 20	/* how often the thread checks; beep timing is within this */

static atomic_t selected;
static atomic_t error = ATOMIC_INIT(true);	/* power-up is the error state */

void reverse_select(bool on)
{
	atomic_set(&selected, on);
}

void reverse_set_error(bool on)
{
	atomic_set(&error, on);
}

/* Low priority: lights and sound only, never ahead of the drive or CAN */
static void reverse_loop(void *p1, void *p2, void *p3)
{
	bool was_reversing = false;
	bool was_beeping = false;
	int64_t start_ms = 0;

	while (1) {
		bool reversing = atomic_get(&selected) && !atomic_get(&error);
		int64_t now_ms = k_uptime_get();

		if (reversing != was_reversing) {
			leds_fill(reversing ? REVERSE_COLOR : LEDS_NORMAL);
			start_ms = now_ms;	/* so the first beep starts right away */
			was_reversing = reversing;
		}

		bool beeping = reversing &&
			       (now_ms - start_ms) % (BEEP_ON_MS + BEEP_OFF_MS) < BEEP_ON_MS;

		if (beeping != was_beeping) {
			if (beeping) {
				buzzer_on(BEEP_HZ, BEEP_VOLUME_PCT);
			} else {
				buzzer_off();
			}
			was_beeping = beeping;
		}

		k_msleep(TICK_MS);
	}
}

K_THREAD_DEFINE(reverse_thread, 1024, reverse_loop, NULL, NULL, NULL, 8, 0, 0);
