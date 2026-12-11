#include <errno.h>
#include <stdlib.h>

#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/printk.h>

#include "canbus.h"
#include "sense.h"

#define SENSE_PRIO 11	/* below every other thread, main (10) included */
#define SEND_MS 100	/* SENSE frame */
#define PRINT_EVERY 10	/* frames: a console line once a second */

/* Before measuring zero: the 5 V / 7 V regulators are on by then, and every
 * node boots in the error state, so the motors are stopped */
#define SETTLE_MS 200

/* Back to back, ~0.8 ms: averages over many 50 us motor PWM periods */
#define SAMPLES 32

/* A measured zero further than this from nominal means current was flowing or
 * the sensor is unpowered: keep the nominal zero instead (150 mV = 0.8 A) */
#define ZERO_TOLERANCE_MV 150

/* At the top of the ADC range (3.3 V): the real value may be higher */
#define CLIP_MV 3250

static const struct sense_input *inputs;
static size_t count;
static int32_t zero_mv[SENSE_READINGS];

/*
 * Average pin voltage of one input. Its samples are back to back, so after the
 * first one the ADC's sampling capacitor is already at this pin's voltage and
 * barely loads the battery divider (750 kohm).
 */
static int read_mv(const struct sense_input *in, int32_t *mv)
{
	int32_t sum = 0;

	for (int k = 0; k < SAMPLES; k++) {
		uint16_t raw;
		struct adc_sequence seq = { .buffer = &raw, .buffer_size = sizeof(raw) };

		adc_sequence_init_dt(&in->adc, &seq);
		int err = adc_read_dt(&in->adc, &seq);

		if (err != 0) {
			return err;
		}

		int32_t sample = raw;

		adc_raw_to_millivolts_dt(&in->adc, &sample);
		sum += sample;
	}

	*mv = sum / SAMPLES;
	return 0;
}

static void measure_zeros(void)
{
	for (size_t i = 0; i < count; i++) {
		const struct sense_input *in = &inputs[i];
		int32_t mv;

		zero_mv[i] = in->zero_mv;
		if (!in->measure_zero || read_mv(in, &mv) != 0) {
			continue;
		}

		if (abs(mv - in->zero_mv) <= ZERO_TOLERANCE_MV) {
			zero_mv[i] = mv;
			printk("[N%d] SENSE %s zero=%dmV\n", NODE_ID, in->name, mv);
		} else {
			printk("[N%d] SENSE %s zero=%dmV too far from %dmV, using %dmV\n", NODE_ID,
			       in->name, mv, in->zero_mv, in->zero_mv);
		}
	}
}

static void sense_loop(void *p1, void *p2, void *p3)
{
	k_msleep(SETTLE_MS);
	measure_zeros();

	for (int n = 0;; n++) {
		uint8_t data[8] = { 0 };
		/* One printk per line, so other threads' prints can't land inside it */
		char line[192];
		int len = snprintk(line, sizeof(line), "[N%d] SENSE", NODE_ID);

		for (size_t i = 0; i < count && len < sizeof(line); i++) {
			const struct sense_input *in = &inputs[i];
			int32_t mv;

			if (read_mv(in, &mv) != 0) {
				len += snprintk(line + len, sizeof(line) - len, " %s=read-error", in->name);
				continue;
			}

			/* V or A, in thousandths */
			int32_t milli = (mv - zero_mv[i]) * 1000 / in->mv_per_unit;
			bool clipped = mv >= CLIP_MV;

			sys_put_le16((uint16_t)CLAMP(milli, INT16_MIN, INT16_MAX), &data[1 + 2 * i]);
			data[7] |= SENSE_VALID(i) | (clipped ? SENSE_CLIPPED(i) : 0);

			len += snprintk(line + len, sizeof(line) - len, " %s=%s%d.%02d%c (%dmV%s)",
					in->name, milli < 0 ? "-" : "", abs(milli) / 1000,
					abs(milli) % 1000 / 10, in->unit, mv, clipped ? " clipped" : "");
		}

		canbus_send(CAN_ID_SENSE(NODE_ID), data);
		if (n % PRINT_EVERY == 0) {
			printk("%s\n", line);
		}

		k_msleep(SEND_MS);
	}
}

K_THREAD_DEFINE(sense_thread, 1024, sense_loop, NULL, NULL, NULL, SENSE_PRIO, 0, SYS_FOREVER_MS);

int sense_start(const struct sense_input *list, size_t n)
{
	if (n > SENSE_READINGS) {
		return -EINVAL;
	}

	for (size_t i = 0; i < n; i++) {
		if (!adc_is_ready_dt(&list[i].adc)) {
			return -ENODEV;
		}

		int err = adc_channel_setup_dt(&list[i].adc);

		if (err != 0) {
			return err;
		}
	}

	inputs = list;
	count = n;
	k_thread_start(sense_thread);
	return 0;
}
