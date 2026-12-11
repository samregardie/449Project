/*
 * Cloud mirror (Lab 5 extra credit): publishes committed log entries and a
 * heartbeat (status and driver inputs, every PUB_STATUS_MS) to Redis on the cloud VM, best effort.
 *
 * The real-time threads only copy into memory here (publisher_commit,
 * publisher_status). One normal-priority thread does all the network I/O,
 * so a slow or dead uplink never delays REF, APPEND or CTRL.
 */
#ifndef PUBLISHER_H
#define PUBLISHER_H

#include <stdbool.h>
#include <stdint.h>

#include "catalog.h" // SENSE_READINGS

// Start the publisher thread. Call before main() switches to SCHED_FIFO so
// this thread keeps normal priority. Does nothing if REDIS_PASSWORD is unset.
void publisher_start(void);

// One committed entry, from print_commits()
void publisher_commit(uint16_t index, uint8_t term, uint8_t entry, bool replayed,
                      int64_t global_us);

// How often tick() hands over a status and the publisher sends it
#define PUB_STATUS_MS 100

// What the next heartbeat reports
struct pub_status {
  int64_t global_us;
  int leader;              // also the time master
  char network[96];        // "N1=up(A,B) N2=down ..."
  char errors[96];         // why we are in the error state ("" = not in error)

  // Driver inputs, from the last wheel/phone packet
  const char *source;      // "wheel", "phone" or "none" (no packet within UDP_TIMEOUT_MS)
  int steer;               // -100..100
  int throttle, brake;     // 0..100
  bool reverse;            // A held
  const char *blink;       // "off", "left", "right", "hazard": what we send in BLINK

  // Raft
  int term, commit_index, log_length, log_size;

  // SENSE_N2/N3 readings ([N2, N3][reading], catalog.h) as decimal text, in mV
  // or mA; "" when missing (no recent frame, or the STM32 couldn't read it)
  char sense[2][SENSE_READINGS][8];
};

// From tick() every PUB_STATUS_MS: copied, the publisher thread sends it
void publisher_status(const struct pub_status *s);

#endif
