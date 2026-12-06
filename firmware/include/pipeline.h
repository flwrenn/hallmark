/*
 * Pipeline -- one scan of raw readings to the reports the host receives.
 *
 * Pure C module, no RTOS dependencies.  Runs on the central device.  Each
 * scan takes one raw reading per key position and passes it through the
 * algorithm modules:
 *
 *   raw reading  ──calibration.h──▸    depth above rest
 *   depth        ──rapid_trigger.h──▸  press or release
 *   both         ──keymap.h──▸         reports
 *
 * The keymap is fed in the order keymap.h asks for: a depth sample for
 * every position still down from an earlier scan, then this scan's
 * releases, then its presses.  Within each step positions go in
 * enum keymap_pos order.
 *
 * Readings increase as a key is pressed deeper.  The scan source flips
 * the sensor polarity and puts each reading at its key position.
 */

#ifndef PIPELINE_H
#define PIPELINE_H

#include "calibration.h"
#include "keymap.h"
#include "rapid_trigger.h"

#include <stdint.h>

/* ---------------------------------------------------------------------
 * Constants
 *
 * Shared by every key.  The depths are estimates at the ~147 counts/mm
 * keymap_config.c assumes; tuned during Stage 4.
 * ------------------------------------------------------------------ */

/* Depth of the first press from rest: 1.0mm. */
#define PIPELINE_ACTUATION_ADC 147

/* Depth below which a key is fully released: 0.3mm. */
#define PIPELINE_RELEASE_ADC 44

/* Travel against the last direction that presses or releases again: 0.15mm. */
#define PIPELINE_RT_SENSITIVITY_ADC 22

/* Readings averaged into each key's first rest baseline. */
#define PIPELINE_ZERO_SAMPLES 256

/* Counts either side of the baseline treated as rest. */
#define PIPELINE_REST_BAND_ADC 20

/* Baseline time constants, as 2^n scans: inside the rest band, and below it. */
#define PIPELINE_SLOW_SHIFT 10
#define PIPELINE_FAST_SHIFT 4

_Static_assert(PIPELINE_REST_BAND_ADC <= PIPELINE_RELEASE_ADC,
               "the baseline absorbs a press held inside the rest band (calibration.h)");
_Static_assert(PIPELINE_RELEASE_ADC < PIPELINE_ACTUATION_ADC,
               "a key must release shallower than it first presses");

/* ---------------------------------------------------------------------
 * Types
 * ------------------------------------------------------------------ */

/**
 * Called with each report, in the order the host must receive them.
 */
typedef void (*pipeline_report_cb)(const struct keymap_held *report);

/**
 * Pipeline runtime state.  Initialise with pipeline_init() before first
 * use.  Fields are private to pipeline.c.
 *
 * @cal     Rest baseline of each position.
 * @rt      Rapid trigger state of each position.
 * @keymap  What every position holds, and the events that wait.
 */
struct pipeline_state {
    struct cal_key cal[KEYMAP_KEYS];
    struct rt_key_state rt[KEYMAP_KEYS];
    struct keymap_state keymap;
};

/* ---------------------------------------------------------------------
 * API
 * ------------------------------------------------------------------ */

/**
 * Initialise (or reset) the pipeline: every key zeroing its baseline and
 * up, and the keymap as keymap_init() leaves it.
 *
 * @layers  Passed to keymap_init().  The firmware passes keymap_layers.
 */
void pipeline_init(struct pipeline_state *pl, const uint16_t (*layers)[KEYMAP_KEYS]);

/**
 * Run one scan.
 *
 * Every key reads as up for the first PIPELINE_ZERO_SAMPLES scans, while
 * its baseline is averaged.  Keep the keys at rest that long.
 *
 * @raw           One reading per position, indexed by enum keymap_pos.
 * @timestamp_ms  When the scan was taken.  Tap-hold keys are timed by it.
 * @on_report     Called once per report before the function returns.
 */
void pipeline_scan(struct pipeline_state *pl, const uint16_t raw[KEYMAP_KEYS],
                   uint32_t timestamp_ms, pipeline_report_cb on_report);

#endif /* PIPELINE_H */
