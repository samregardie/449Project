#ifndef SENSE_H
#define SENSE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <zephyr/drivers/adc.h>

#include "catalog.h"

/*
 * Analog inputs (ADC1): battery voltage and current sensors. Monitoring only:
 * nothing that keeps the car safe depends on them, so a failure only prints.
 * Each node's main.c lists its inputs, in the order of its SENSE CAN frame
 * (catalog.h). sense_start() sends that frame every 100 ms and prints once a second:
 *   [N3] SENSE batt=12.31V (3077mV) right=0.42A (2578mV) left=-0.40A (2426mV)
 * The mV is the pin voltage, to compare with a meter on the test point.
 */

/* Pin mV per V or A of each sensor (see pins.md). A negative value flips the sign. */
#define SENSE_BATT_MV_PER_V 250	  /* 3 M / 1 M divider: pin = battery / 4 */
#define SENSE_ACS712_MV_PER_A 185 /* ACS712-05B; JP5/JP6 bridged = no divider before the pin */
#define SENSE_INA181_MV_PER_A 1000 /* INA181A2: gain 50 x 20 mohm shunt (R71) */

#define SENSE_ACS712_ZERO_MV 2500 /* 0 A = half its 5 V supply */

struct sense_input {
	const char *name;
	char unit;		/* 'V' or 'A' */
	struct adc_dt_spec adc;
	int32_t mv_per_unit;
	int32_t zero_mv;	/* pin mV at 0 V / 0 A */
	bool measure_zero;	/* measure zero_mv at start instead (ACS712: it moves with the 5 V) */
};

/* At most SENSE_READINGS inputs. Sets up the channels and starts the thread;
 * call after canbus_init(). inputs must stay valid. */
int sense_start(const struct sense_input *inputs, size_t count);

#endif
