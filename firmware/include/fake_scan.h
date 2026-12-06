/*
 * Fake Scan -- stands in for the HE Scan module until main.c wires it.
 *
 * Pure C with no RTOS dependencies, but not an algorithm module.  It
 * makes up the readings a scan of real keys would return, so the rest of
 * the firmware runs before a sensor is wired.  main.c calls
 * fake_scan_read() where the real scan goes.
 *
 * Every FAKE_SCAN_PERIOD_MS it taps, one key at a time, the positions
 * that spell "hallmark " on the base layer of keymap_layers.  Each period
 * starts with FAKE_SCAN_LEAD_IN_MS of every key at rest, which leaves
 * time for the baselines to zero and for the host to enumerate the
 * keyboard.
 *
 * Each key rests at a reading of its own, as real sensors do.  A tap
 * moves it FAKE_SCAN_TAP_DEPTH_ADC deeper, which is past actuation and
 * short of the depth that turns a home row key into a modifier.
 */

#ifndef FAKE_SCAN_H
#define FAKE_SCAN_H

#include "keymap_config.h"

#include <stdint.h>

#define FAKE_SCAN_PERIOD_MS  5000
#define FAKE_SCAN_LEAD_IN_MS 3000

/* Each tap holds its key down for FAKE_SCAN_TAP_MS at the start of its slot. */
#define FAKE_SCAN_SLOT_MS 100
#define FAKE_SCAN_TAP_MS  40

/* 1.1mm at the ~147 counts/mm keymap_config.c assumes. */
#define FAKE_SCAN_TAP_DEPTH_ADC 160

/* Rest reading of the first position, and the step to each next one. */
#define FAKE_SCAN_REST_ADC      1000
#define FAKE_SCAN_REST_STEP_ADC 10

/**
 * Write the readings of the scan taken at timestamp_ms into raw, one per
 * position, indexed by enum keymap_pos.  Readings increase as a key is
 * pressed deeper.
 */
void fake_scan_read(uint32_t timestamp_ms, uint16_t raw[KEYMAP_KEYS]);

#endif /* FAKE_SCAN_H */
