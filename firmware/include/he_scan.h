/*
 * HE Scan -- one half's key scan: what to convert, and whose reading it is.
 *
 * Pure C module, no RTOS dependencies.  The driver (he_scan_hw.h) owns the
 * SAADC and the MUX address lines.  This module tells it what to convert,
 * and turns the samples it brings back into one reading and one depth per
 * key.
 *
 * One half has HE_SCAN_MUXES CD74HC4051s.  They share three address lines
 * and each drives its own SAADC input.  A scan walks he_scan_addresses: at
 * each address step every MUX presents one key, so a step reads
 * HE_SCAN_MUXES keys and a scan reads HE_SCAN_KEYS.
 *
 * Averaging.  The SAADC oversamples correctly only while one channel is
 * enabled, and the Zephyr SAADC driver refuses oversampling with more.  A
 * half has three inputs, so each reading can be averaged in two ways:
 *
 *   HE_SCAN_AVG_BURST     One input enabled at a time.  The SAADC takes
 *                         2^samples_log2 samples in a burst and stores
 *                         their average.  HE_SCAN_MUXES conversions per
 *                         address step.
 *   HE_SCAN_AVG_SOFTWARE  All inputs enabled, oversampling off.  One
 *                         conversion stores one sample per input, and
 *                         2^samples_log2 conversions per address step are
 *                         averaged here.
 *
 * he_scan_make_plan() turns that choice into a struct he_scan_plan, and the
 * driver runs the plan without knowing which one it is.
 *
 * Frame layout.  The driver stores one scan's samples in the order it
 * converts them: address steps in he_scan_addresses order, conversions in
 * order within a step, inputs in order within a conversion.  The sample of
 * step s, conversion c, input i is at
 *
 *   samples[(s * plan.conversions + c) * plan.inputs + i]
 *
 * and comes from MUX he_scan_plan_mux(&plan, c, i).
 *
 * Readings increase as the key is pressed deeper, the convention
 * calibration.h and rapid_trigger.h expect.  polarity says which way the
 * sensor output moves, and a falling output is flipped here.
 */

#ifndef HE_SCAN_H
#define HE_SCAN_H

#include "calibration.h"
#include "keymap_config.h"
#include "packet.h"

#include <stdint.h>

/* ---------------------------------------------------------------------
 * Constants
 * ------------------------------------------------------------------ */

#define HE_SCAN_MUXES        3
#define HE_SCAN_STEPS        6
#define HE_SCAN_MUX_CHANNELS 8
#define HE_SCAN_ADDRESS_BITS 3

/* Largest SAADC result at 12-bit resolution.  Readings are clamped to it. */
#define HE_SCAN_ADC_MAX 4095

/* Widest averaging: 16 samples.  A wider samples_log2 behaves as this. */
#define HE_SCAN_SAMPLES_LOG2_MAX 4

/* Samples in the largest frame any plan asks for. */
#define HE_SCAN_FRAME_SAMPLES_MAX ((HE_SCAN_STEPS * HE_SCAN_MUXES) << HE_SCAN_SAMPLES_LOG2_MAX)

/* ---------------------------------------------------------------------
 * Keys
 *
 * One half's keys, numbered as keymap_config.h numbers that half: one row
 * at a time, left to right, thumbs last.
 *
 *  K01  K02  K03  K04  K05
 *  K06  K07  K08  K09  K10
 *  K11  K12  K13  K14  K15
 *            T1   T2   T3
 *
 * HE_SCAN_KEY_NONE marks a MUX channel with no key.
 * ------------------------------------------------------------------ */

enum he_scan_key {
    HE_SCAN_K01,
    HE_SCAN_K02,
    HE_SCAN_K03,
    HE_SCAN_K04,
    HE_SCAN_K05,

    HE_SCAN_K06,
    HE_SCAN_K07,
    HE_SCAN_K08,
    HE_SCAN_K09,
    HE_SCAN_K10,

    HE_SCAN_K11,
    HE_SCAN_K12,
    HE_SCAN_K13,
    HE_SCAN_K14,
    HE_SCAN_K15,

    HE_SCAN_T1,
    HE_SCAN_T2,
    HE_SCAN_T3,

    HE_SCAN_KEYS,
    HE_SCAN_KEY_NONE = HE_SCAN_KEYS,
};

_Static_assert(HE_SCAN_KEYS == HE_SCAN_STEPS * HE_SCAN_MUXES,
               "every address step reads one key per MUX");
_Static_assert(HE_SCAN_KEYS == KEYMAP_HAND_KEYS, "one key per keymap position on a half");
_Static_assert(HE_SCAN_KEYS == PKT_KEY_COUNT, "a packet carries one depth per key");

/* ---------------------------------------------------------------------
 * Types
 * ------------------------------------------------------------------ */

enum he_scan_averaging {
    HE_SCAN_AVG_BURST,
    HE_SCAN_AVG_SOFTWARE,
};

enum he_scan_polarity {
    HE_SCAN_PRESS_RAISES,
    HE_SCAN_PRESS_LOWERS,
};

/**
 * Scan settings.  The first four are the ones Stage 2's bench result sets.
 *
 * @averaging     How 2^samples_log2 samples become one reading.
 * @samples_log2  Samples per reading, as a power of two.  Above
 *                HE_SCAN_SAMPLES_LOG2_MAX behaves as the maximum.
 * @acq_us        SAADC acquisition time.  Read by the driver only.
 * @settle_us     Wait from an address change to the first sample at that
 *                address.  Read by the driver only.
 * @polarity      Which way the sensor output moves on a press.
 * @cal           Calibration settings shared by every key.
 */
struct he_scan_config {
    enum he_scan_averaging averaging;
    uint8_t samples_log2;
    uint8_t acq_us;
    uint16_t settle_us;
    enum he_scan_polarity polarity;
    struct cal_config cal;
};

/**
 * What the driver does at each address step.
 *
 * @conversions      START, SAMPLE, END cycles per address step.
 * @inputs           SAADC channels enabled during one cycle, which is also
 *                   the samples one cycle stores: 1 or HE_SCAN_MUXES.
 * @oversample_log2  SAADC oversampling.  0 whenever inputs is above 1.
 */
struct he_scan_plan {
    uint8_t conversions;
    uint8_t inputs;
    uint8_t oversample_log2;
};

/**
 * One scan's output, indexed by enum he_scan_key.
 *
 * @reading  Averaged counts, 0 to HE_SCAN_ADC_MAX, rising with the press.
 * @depth    Counts above the key's rest baseline, from cal_update().
 */
struct he_scan_result {
    uint16_t reading[HE_SCAN_KEYS];
    uint16_t depth[HE_SCAN_KEYS];
};

/**
 * Scan state for one half.  Initialise with he_scan_init() before use.
 */
struct he_scan {
    const struct he_scan_config *cfg;
    struct he_scan_plan plan;
    struct cal_key keys[HE_SCAN_KEYS];
};

/* ---------------------------------------------------------------------
 * Tables (defined in he_scan.c)
 * ------------------------------------------------------------------ */

/* MUX channel selected at each address step.  HE_SCAN_STEPS entries. */
extern const uint8_t he_scan_addresses[];

/*
 * Key on each MUX channel, as enum he_scan_key.  HE_SCAN_MUXES *
 * HE_SCAN_MUX_CHANNELS entries, read through he_scan_key_at().
 */
extern const uint8_t he_scan_key_map[];

/* Settings used until the bench sets them.  See he_scan.c for each one. */
extern const struct he_scan_config he_scan_default_config;

/* ---------------------------------------------------------------------
 * API
 * ------------------------------------------------------------------ */

/**
 * The plan that cfg's averaging and samples_log2 ask for.
 */
struct he_scan_plan he_scan_make_plan(const struct he_scan_config *cfg);

/**
 * MUX whose output SAADC channel input reads during cycle conversion.
 *
 * conversion is below plan->conversions and input is below plan->inputs.
 */
uint8_t he_scan_plan_mux(const struct he_scan_plan *plan, uint8_t conversion, uint8_t input);

/**
 * Samples in one frame of plan.  At most HE_SCAN_FRAME_SAMPLES_MAX.
 */
uint16_t he_scan_plan_samples(const struct he_scan_plan *plan);

/**
 * Key wired to channel of MUX mux, or HE_SCAN_KEY_NONE.
 */
enum he_scan_key he_scan_key_at(uint8_t mux, uint8_t channel);

/**
 * Start (or restart) every key in CAL_ZEROING.
 *
 * *cfg is not copied.  It must outlive scan.
 */
void he_scan_init(struct he_scan *scan, const struct he_scan_config *cfg);

/**
 * Turn one frame of samples into a reading and a depth for every key.
 *
 * samples holds he_scan_plan_samples(&scan->plan) values in the frame
 * layout above.  Call once per scan: each call feeds every key's
 * calibration once.
 */
void he_scan_update(struct he_scan *scan, const int16_t *samples, struct he_scan_result *out);

/**
 * Write the frame a half sends for one scan: its half id and every key's
 * depth, in the half's own key order.
 *
 * @result  The scan, from he_scan_update().
 * @half    The half that scanned.
 * @frame   Receives the frame that pkt_pack() and merge_put() take.
 */
void he_scan_frame(const struct he_scan_result *result, enum pkt_half half,
                   struct pkt_frame *frame);

#endif /* HE_SCAN_H */
