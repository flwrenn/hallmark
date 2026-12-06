/*
 * Unit tests for the HE Scan module.
 *
 * Frames are built from the layout he_scan.h documents, written out in
 * sample_at(), and never through he_scan_plan_mux(): a layout bug in the
 * module must not also move the samples the test places.
 *
 * cfg.cal zeroes in four scans so a test reaches CAL_TRACKING quickly.
 * It is a test fixture, not a tuned default.
 */

#include "he_scan.h"
#include "unity.h"

#include <stddef.h>
#include <string.h>

/* --------------------------------------------------------------------- */
/* Fixture                                                               */
/* --------------------------------------------------------------------- */

#define ZERO_SAMPLES 4
#define REST_BAND    16
#define SLOW_SHIFT   10
#define FAST_SHIFT   4

#define REST  500
#define PRESS 300

#define LEN(a) (sizeof(a) / sizeof((a)[0]))

static const enum he_scan_averaging modes[] = {HE_SCAN_AVG_BURST, HE_SCAN_AVG_SOFTWARE};

static struct he_scan_config cfg;
static struct he_scan scan;
static struct he_scan_result out;
static int16_t frame[HE_SCAN_FRAME_SAMPLES_MAX];

/* --------------------------------------------------------------------- */
/* Test helpers                                                          */
/* --------------------------------------------------------------------- */

static struct he_scan_plan plan_for(enum he_scan_averaging averaging, uint8_t samples_log2)
{
    struct he_scan_config c = cfg;

    c.averaging = averaging;
    c.samples_log2 = samples_log2;
    return he_scan_make_plan(&c);
}

static void start(enum he_scan_averaging averaging, uint8_t samples_log2)
{
    cfg.averaging = averaging;
    cfg.samples_log2 = samples_log2;
    he_scan_init(&scan, &cfg);
}

static int16_t *sample_at(int step, int conversion, int input)
{
    return &frame[(step * scan.plan.conversions + conversion) * scan.plan.inputs + input];
}

/*
 * Burst plan: each MUX has a conversion of its own, with one input.
 */
static void set_burst(int step, int mux, int16_t value)
{
    *sample_at(step, mux, 0) = value;
}

/*
 * Software plan: conversion r is round r, and input m reads MUX m.
 */
static void set_round(int step, int mux, int round, int16_t value)
{
    *sample_at(step, round, mux) = value;
}

static void set_rounds(int step, int mux, const int16_t *values)
{
    for (int round = 0; round < scan.plan.conversions; round++) {
        set_round(step, mux, round, values[round]);
    }
}

static void fill_frame(int16_t value)
{
    for (size_t i = 0; i < LEN(frame); i++) {
        frame[i] = value;
    }
}

static enum he_scan_key key_of(int step, int mux)
{
    return he_scan_key_at((uint8_t)mux, he_scan_addresses[step]);
}

static void run_scans(int count)
{
    for (int i = 0; i < count; i++) {
        he_scan_update(&scan, frame, &out);
    }
}

static int is_scanned(uint8_t channel)
{
    for (int step = 0; step < HE_SCAN_STEPS; step++) {
        if (he_scan_addresses[step] == channel) {
            return 1;
        }
    }
    return 0;
}

static void assert_plan(uint8_t conversions, uint8_t inputs, uint8_t oversample_log2,
                        struct he_scan_plan plan)
{
    TEST_ASSERT_EQUAL_UINT8(conversions, plan.conversions);
    TEST_ASSERT_EQUAL_UINT8(inputs, plan.inputs);
    TEST_ASSERT_EQUAL_UINT8(oversample_log2, plan.oversample_log2);
}

static void assert_every_depth_is_zero(void)
{
    for (int key = 0; key < HE_SCAN_KEYS; key++) {
        TEST_ASSERT_EQUAL_UINT16(0, out.depth[key]);
    }
}

void setUp(void)
{
    cfg = (struct he_scan_config){
            .averaging = HE_SCAN_AVG_BURST,
            .samples_log2 = 2,
            .acq_us = 3,
            .settle_us = 10,
            .polarity = HE_SCAN_PRESS_RAISES,
            .cal = {ZERO_SAMPLES, REST_BAND, SLOW_SHIFT, FAST_SHIFT},
    };
    memset(frame, 0, sizeof(frame));
    memset(&out, 0xFF, sizeof(out));
}

void tearDown(void)
{
}

/* --------------------------------------------------------------------- */
/* Tests: plan                                                           */
/* --------------------------------------------------------------------- */

void test_burst_plan_converts_one_input_per_cycle_with_oversampling(void)
{
    assert_plan(HE_SCAN_MUXES, 1, 2, plan_for(HE_SCAN_AVG_BURST, 2));
    assert_plan(HE_SCAN_MUXES, 1, 4, plan_for(HE_SCAN_AVG_BURST, 4));
}

void test_software_plan_converts_every_input_per_cycle_without_oversampling(void)
{
    assert_plan(4, HE_SCAN_MUXES, 0, plan_for(HE_SCAN_AVG_SOFTWARE, 2));
    assert_plan(16, HE_SCAN_MUXES, 0, plan_for(HE_SCAN_AVG_SOFTWARE, 4));
}

void test_samples_log2_of_zero_takes_one_sample(void)
{
    assert_plan(HE_SCAN_MUXES, 1, 0, plan_for(HE_SCAN_AVG_BURST, 0));
    assert_plan(1, HE_SCAN_MUXES, 0, plan_for(HE_SCAN_AVG_SOFTWARE, 0));
}

void test_samples_log2_above_max_behaves_as_max(void)
{
    static const uint8_t wide[] = {HE_SCAN_SAMPLES_LOG2_MAX + 1, 8, 255};

    for (size_t m = 0; m < LEN(modes); m++) {
        struct he_scan_plan max = plan_for(modes[m], HE_SCAN_SAMPLES_LOG2_MAX);

        for (size_t i = 0; i < LEN(wide); i++) {
            assert_plan(max.conversions, max.inputs, max.oversample_log2,
                        plan_for(modes[m], wide[i]));
        }
    }
}

void test_burst_plan_reads_one_mux_per_conversion(void)
{
    struct he_scan_plan plan = plan_for(HE_SCAN_AVG_BURST, 2);

    TEST_ASSERT_EQUAL_UINT8(0, he_scan_plan_mux(&plan, 0, 0));
    TEST_ASSERT_EQUAL_UINT8(1, he_scan_plan_mux(&plan, 1, 0));
    TEST_ASSERT_EQUAL_UINT8(2, he_scan_plan_mux(&plan, 2, 0));
}

void test_software_plan_reads_every_mux_in_each_conversion(void)
{
    struct he_scan_plan plan = plan_for(HE_SCAN_AVG_SOFTWARE, 2);

    for (uint8_t c = 0; c < plan.conversions; c++) {
        TEST_ASSERT_EQUAL_UINT8(0, he_scan_plan_mux(&plan, c, 0));
        TEST_ASSERT_EQUAL_UINT8(1, he_scan_plan_mux(&plan, c, 1));
        TEST_ASSERT_EQUAL_UINT8(2, he_scan_plan_mux(&plan, c, 2));
    }
}

/* --------------------------------------------------------------------- */
/* Tests: the Stage 5 rule, over every plan                              */
/* --------------------------------------------------------------------- */

/*
 * The SAADC oversamples correctly only while one channel is enabled.
 */
void test_no_plan_oversamples_with_more_than_one_input(void)
{
    for (size_t m = 0; m < LEN(modes); m++) {
        for (uint8_t n = 0; n <= HE_SCAN_SAMPLES_LOG2_MAX + 3; n++) {
            struct he_scan_plan plan = plan_for(modes[m], n);

            if (plan.oversample_log2 > 0) {
                TEST_ASSERT_EQUAL_UINT8(1, plan.inputs);
            }
        }
    }
}

void test_every_plan_samples_each_mux_two_to_the_n_times_per_step(void)
{
    for (size_t m = 0; m < LEN(modes); m++) {
        for (uint8_t n = 0; n <= HE_SCAN_SAMPLES_LOG2_MAX + 3; n++) {
            struct he_scan_plan plan = plan_for(modes[m], n);
            uint8_t capped = n < HE_SCAN_SAMPLES_LOG2_MAX ? n : HE_SCAN_SAMPLES_LOG2_MAX;
            int taken[HE_SCAN_MUXES] = {0};

            for (uint8_t c = 0; c < plan.conversions; c++) {
                for (uint8_t i = 0; i < plan.inputs; i++) {
                    uint8_t mux = he_scan_plan_mux(&plan, c, i);

                    TEST_ASSERT_LESS_THAN_UINT8(HE_SCAN_MUXES, mux);
                    taken[mux] += 1 << plan.oversample_log2;
                }
            }
            for (int mux = 0; mux < HE_SCAN_MUXES; mux++) {
                TEST_ASSERT_EQUAL_INT(1 << capped, taken[mux]);
            }
        }
    }
}

void test_no_plan_overflows_the_largest_frame(void)
{
    uint16_t largest = 0;

    for (size_t m = 0; m < LEN(modes); m++) {
        for (uint8_t n = 0; n <= HE_SCAN_SAMPLES_LOG2_MAX + 3; n++) {
            struct he_scan_plan plan = plan_for(modes[m], n);
            uint16_t samples = he_scan_plan_samples(&plan);

            TEST_ASSERT_EQUAL_UINT16(HE_SCAN_STEPS * plan.conversions * plan.inputs, samples);
            TEST_ASSERT_LESS_OR_EQUAL_UINT16(HE_SCAN_FRAME_SAMPLES_MAX, samples);
            largest = samples > largest ? samples : largest;
        }
    }

    TEST_ASSERT_EQUAL_UINT16(HE_SCAN_FRAME_SAMPLES_MAX, largest);
}

/* --------------------------------------------------------------------- */
/* Tests: tables                                                         */
/* --------------------------------------------------------------------- */

void test_addresses_are_distinct_mux_channels(void)
{
    for (int i = 0; i < HE_SCAN_STEPS; i++) {
        TEST_ASSERT_LESS_THAN_UINT8(HE_SCAN_MUX_CHANNELS, he_scan_addresses[i]);
        for (int j = 0; j < i; j++) {
            TEST_ASSERT_NOT_EQUAL_UINT8(he_scan_addresses[j], he_scan_addresses[i]);
        }
    }
}

void test_scan_reaches_every_key_exactly_once(void)
{
    int reached[HE_SCAN_KEYS] = {0};

    for (int step = 0; step < HE_SCAN_STEPS; step++) {
        for (int mux = 0; mux < HE_SCAN_MUXES; mux++) {
            enum he_scan_key key = key_of(step, mux);

            TEST_ASSERT_LESS_THAN_INT(HE_SCAN_KEYS, key);
            reached[key]++;
        }
    }
    for (int key = 0; key < HE_SCAN_KEYS; key++) {
        TEST_ASSERT_EQUAL_INT(1, reached[key]);
    }
}

void test_unscanned_channels_hold_no_key(void)
{
    int unscanned = 0;

    for (uint8_t channel = 0; channel < HE_SCAN_MUX_CHANNELS; channel++) {
        if (is_scanned(channel)) {
            continue;
        }
        unscanned++;
        for (uint8_t mux = 0; mux < HE_SCAN_MUXES; mux++) {
            TEST_ASSERT_EQUAL_INT(HE_SCAN_KEY_NONE, he_scan_key_at(mux, channel));
        }
    }

    TEST_ASSERT_EQUAL_INT(HE_SCAN_MUX_CHANNELS - HE_SCAN_STEPS, unscanned);
}

void test_key_map_entries_resolve_to_the_keys_the_comment_names(void)
{
    TEST_ASSERT_EQUAL_INT(HE_SCAN_K01, he_scan_key_at(0, 0));
    TEST_ASSERT_EQUAL_INT(HE_SCAN_K02, he_scan_key_at(0, 1));
    TEST_ASSERT_EQUAL_INT(HE_SCAN_K03, he_scan_key_at(0, 2));
    TEST_ASSERT_EQUAL_INT(HE_SCAN_K04, he_scan_key_at(0, 3));
    TEST_ASSERT_EQUAL_INT(HE_SCAN_K05, he_scan_key_at(0, 4));
    TEST_ASSERT_EQUAL_INT(HE_SCAN_K06, he_scan_key_at(0, 5));

    TEST_ASSERT_EQUAL_INT(HE_SCAN_K07, he_scan_key_at(1, 0));
    TEST_ASSERT_EQUAL_INT(HE_SCAN_K08, he_scan_key_at(1, 1));
    TEST_ASSERT_EQUAL_INT(HE_SCAN_K09, he_scan_key_at(1, 2));
    TEST_ASSERT_EQUAL_INT(HE_SCAN_K10, he_scan_key_at(1, 3));
    TEST_ASSERT_EQUAL_INT(HE_SCAN_K11, he_scan_key_at(1, 4));
    TEST_ASSERT_EQUAL_INT(HE_SCAN_K12, he_scan_key_at(1, 5));

    TEST_ASSERT_EQUAL_INT(HE_SCAN_K13, he_scan_key_at(2, 0));
    TEST_ASSERT_EQUAL_INT(HE_SCAN_K14, he_scan_key_at(2, 1));
    TEST_ASSERT_EQUAL_INT(HE_SCAN_K15, he_scan_key_at(2, 2));
    TEST_ASSERT_EQUAL_INT(HE_SCAN_T1, he_scan_key_at(2, 3));
    TEST_ASSERT_EQUAL_INT(HE_SCAN_T2, he_scan_key_at(2, 4));
    TEST_ASSERT_EQUAL_INT(HE_SCAN_T3, he_scan_key_at(2, 5));
}

/* --------------------------------------------------------------------- */
/* Tests: keymap positions                                               */
/* --------------------------------------------------------------------- */

void test_left_half_keys_map_to_left_positions(void)
{
    TEST_ASSERT_EQUAL_INT(POS_L01, he_scan_key_pos(PKT_HALF_LEFT, HE_SCAN_K01));
    TEST_ASSERT_EQUAL_INT(POS_L02, he_scan_key_pos(PKT_HALF_LEFT, HE_SCAN_K02));
    TEST_ASSERT_EQUAL_INT(POS_L03, he_scan_key_pos(PKT_HALF_LEFT, HE_SCAN_K03));
    TEST_ASSERT_EQUAL_INT(POS_L04, he_scan_key_pos(PKT_HALF_LEFT, HE_SCAN_K04));
    TEST_ASSERT_EQUAL_INT(POS_L05, he_scan_key_pos(PKT_HALF_LEFT, HE_SCAN_K05));

    TEST_ASSERT_EQUAL_INT(POS_L06, he_scan_key_pos(PKT_HALF_LEFT, HE_SCAN_K06));
    TEST_ASSERT_EQUAL_INT(POS_L07, he_scan_key_pos(PKT_HALF_LEFT, HE_SCAN_K07));
    TEST_ASSERT_EQUAL_INT(POS_L08, he_scan_key_pos(PKT_HALF_LEFT, HE_SCAN_K08));
    TEST_ASSERT_EQUAL_INT(POS_L09, he_scan_key_pos(PKT_HALF_LEFT, HE_SCAN_K09));
    TEST_ASSERT_EQUAL_INT(POS_L10, he_scan_key_pos(PKT_HALF_LEFT, HE_SCAN_K10));

    TEST_ASSERT_EQUAL_INT(POS_L11, he_scan_key_pos(PKT_HALF_LEFT, HE_SCAN_K11));
    TEST_ASSERT_EQUAL_INT(POS_L12, he_scan_key_pos(PKT_HALF_LEFT, HE_SCAN_K12));
    TEST_ASSERT_EQUAL_INT(POS_L13, he_scan_key_pos(PKT_HALF_LEFT, HE_SCAN_K13));
    TEST_ASSERT_EQUAL_INT(POS_L14, he_scan_key_pos(PKT_HALF_LEFT, HE_SCAN_K14));
    TEST_ASSERT_EQUAL_INT(POS_L15, he_scan_key_pos(PKT_HALF_LEFT, HE_SCAN_K15));

    TEST_ASSERT_EQUAL_INT(POS_LT1, he_scan_key_pos(PKT_HALF_LEFT, HE_SCAN_T1));
    TEST_ASSERT_EQUAL_INT(POS_LT2, he_scan_key_pos(PKT_HALF_LEFT, HE_SCAN_T2));
    TEST_ASSERT_EQUAL_INT(POS_LT3, he_scan_key_pos(PKT_HALF_LEFT, HE_SCAN_T3));
}

void test_right_half_keys_map_to_right_positions(void)
{
    TEST_ASSERT_EQUAL_INT(POS_R01, he_scan_key_pos(PKT_HALF_RIGHT, HE_SCAN_K01));
    TEST_ASSERT_EQUAL_INT(POS_R02, he_scan_key_pos(PKT_HALF_RIGHT, HE_SCAN_K02));
    TEST_ASSERT_EQUAL_INT(POS_R03, he_scan_key_pos(PKT_HALF_RIGHT, HE_SCAN_K03));
    TEST_ASSERT_EQUAL_INT(POS_R04, he_scan_key_pos(PKT_HALF_RIGHT, HE_SCAN_K04));
    TEST_ASSERT_EQUAL_INT(POS_R05, he_scan_key_pos(PKT_HALF_RIGHT, HE_SCAN_K05));

    TEST_ASSERT_EQUAL_INT(POS_R06, he_scan_key_pos(PKT_HALF_RIGHT, HE_SCAN_K06));
    TEST_ASSERT_EQUAL_INT(POS_R07, he_scan_key_pos(PKT_HALF_RIGHT, HE_SCAN_K07));
    TEST_ASSERT_EQUAL_INT(POS_R08, he_scan_key_pos(PKT_HALF_RIGHT, HE_SCAN_K08));
    TEST_ASSERT_EQUAL_INT(POS_R09, he_scan_key_pos(PKT_HALF_RIGHT, HE_SCAN_K09));
    TEST_ASSERT_EQUAL_INT(POS_R10, he_scan_key_pos(PKT_HALF_RIGHT, HE_SCAN_K10));

    TEST_ASSERT_EQUAL_INT(POS_R11, he_scan_key_pos(PKT_HALF_RIGHT, HE_SCAN_K11));
    TEST_ASSERT_EQUAL_INT(POS_R12, he_scan_key_pos(PKT_HALF_RIGHT, HE_SCAN_K12));
    TEST_ASSERT_EQUAL_INT(POS_R13, he_scan_key_pos(PKT_HALF_RIGHT, HE_SCAN_K13));
    TEST_ASSERT_EQUAL_INT(POS_R14, he_scan_key_pos(PKT_HALF_RIGHT, HE_SCAN_K14));
    TEST_ASSERT_EQUAL_INT(POS_R15, he_scan_key_pos(PKT_HALF_RIGHT, HE_SCAN_K15));

    TEST_ASSERT_EQUAL_INT(POS_RT1, he_scan_key_pos(PKT_HALF_RIGHT, HE_SCAN_T1));
    TEST_ASSERT_EQUAL_INT(POS_RT2, he_scan_key_pos(PKT_HALF_RIGHT, HE_SCAN_T2));
    TEST_ASSERT_EQUAL_INT(POS_RT3, he_scan_key_pos(PKT_HALF_RIGHT, HE_SCAN_T3));
}

/* --------------------------------------------------------------------- */
/* Tests: readings, burst                                                */
/* --------------------------------------------------------------------- */

void test_burst_frame_puts_each_sample_on_its_own_key(void)
{
    uint16_t expected[HE_SCAN_KEYS] = {0};

    start(HE_SCAN_AVG_BURST, 2);
    for (int step = 0; step < HE_SCAN_STEPS; step++) {
        for (int mux = 0; mux < HE_SCAN_MUXES; mux++) {
            int16_t value = (int16_t)(1000 + 100 * step + 10 * mux);

            set_burst(step, mux, value);
            expected[key_of(step, mux)] = (uint16_t)value;
        }
    }
    he_scan_update(&scan, frame, &out);

    TEST_ASSERT_EQUAL_UINT16_ARRAY(expected, out.reading, HE_SCAN_KEYS);
}

/*
 * Sample 7 of a burst frame is step 2, conversion 1: address 2 of MUX 1,
 * which the placeholder wiring gives to K09.
 */
void test_burst_frame_sample_seven_is_step_two_of_mux_one(void)
{
    start(HE_SCAN_AVG_BURST, 2);
    fill_frame(100);
    frame[7] = 900;
    he_scan_update(&scan, frame, &out);

    for (int key = 0; key < HE_SCAN_KEYS; key++) {
        TEST_ASSERT_EQUAL_UINT16(key == HE_SCAN_K09 ? 900 : 100, out.reading[key]);
    }
}

/* --------------------------------------------------------------------- */
/* Tests: readings, software averaging                                   */
/* --------------------------------------------------------------------- */

/*
 * Every round of every key differs, so a reading built from another
 * key's samples cannot match.  Rounds of v, v + 4, v + 8, v + 12 have a
 * mean of v + 6.
 */
void test_software_frame_averages_the_interleaved_rounds_of_each_key(void)
{
    uint16_t expected[HE_SCAN_KEYS] = {0};

    start(HE_SCAN_AVG_SOFTWARE, 2);
    for (int step = 0; step < HE_SCAN_STEPS; step++) {
        for (int mux = 0; mux < HE_SCAN_MUXES; mux++) {
            int16_t value = (int16_t)(1000 + 100 * step + 20 * mux);

            for (int round = 0; round < 4; round++) {
                set_round(step, mux, round, (int16_t)(value + 4 * round));
            }
            expected[key_of(step, mux)] = (uint16_t)(value + 6);
        }
    }
    he_scan_update(&scan, frame, &out);

    TEST_ASSERT_EQUAL_UINT16_ARRAY(expected, out.reading, HE_SCAN_KEYS);
}

/*
 * With two rounds of three inputs, samples 13 and 16 are step 2, input 1
 * of conversions 0 and 1: both rounds of address 2 of MUX 1, which the
 * placeholder wiring gives to K09.
 */
void test_software_frame_samples_thirteen_and_sixteen_are_one_key(void)
{
    start(HE_SCAN_AVG_SOFTWARE, 1);
    fill_frame(100);
    frame[13] = 800;
    frame[16] = 1000;
    he_scan_update(&scan, frame, &out);

    for (int key = 0; key < HE_SCAN_KEYS; key++) {
        TEST_ASSERT_EQUAL_UINT16(key == HE_SCAN_K09 ? 900 : 100, out.reading[key]);
    }
}

void test_software_mean_rounds_to_nearest_count(void)
{
    static const int16_t quarter[] = {100, 100, 100, 101};
    static const int16_t half[] = {100, 101, 100, 101};
    static const int16_t three_quarters[] = {101, 101, 100, 101};

    start(HE_SCAN_AVG_SOFTWARE, 2);
    set_rounds(0, 0, quarter);
    set_rounds(0, 1, half);
    set_rounds(0, 2, three_quarters);
    he_scan_update(&scan, frame, &out);

    TEST_ASSERT_EQUAL_UINT16(100, out.reading[key_of(0, 0)]);
    TEST_ASSERT_EQUAL_UINT16(101, out.reading[key_of(0, 1)]);
    TEST_ASSERT_EQUAL_UINT16(101, out.reading[key_of(0, 2)]);
}

void test_software_single_round_is_the_sample(void)
{
    start(HE_SCAN_AVG_SOFTWARE, 0);
    fill_frame(100);
    set_round(4, 2, 0, 1234);
    he_scan_update(&scan, frame, &out);

    for (int key = 0; key < HE_SCAN_KEYS; key++) {
        TEST_ASSERT_EQUAL_UINT16(key == (int)key_of(4, 2) ? 1234 : 100, out.reading[key]);
    }
}

/* --------------------------------------------------------------------- */
/* Tests: clamping                                                       */
/* --------------------------------------------------------------------- */

void test_negative_sample_reads_zero(void)
{
    start(HE_SCAN_AVG_BURST, 2);
    fill_frame(100);
    set_burst(1, 0, -5);
    set_burst(1, 1, -2048);
    he_scan_update(&scan, frame, &out);

    TEST_ASSERT_EQUAL_UINT16(0, out.reading[key_of(1, 0)]);
    TEST_ASSERT_EQUAL_UINT16(0, out.reading[key_of(1, 1)]);
    TEST_ASSERT_EQUAL_UINT16(100, out.reading[key_of(1, 2)]);
}

void test_over_range_sample_reads_adc_max(void)
{
    start(HE_SCAN_AVG_BURST, 2);
    fill_frame(100);
    set_burst(1, 0, HE_SCAN_ADC_MAX);
    set_burst(1, 1, HE_SCAN_ADC_MAX + 1);
    set_burst(1, 2, INT16_MAX);
    he_scan_update(&scan, frame, &out);

    TEST_ASSERT_EQUAL_UINT16(HE_SCAN_ADC_MAX, out.reading[key_of(1, 0)]);
    TEST_ASSERT_EQUAL_UINT16(HE_SCAN_ADC_MAX, out.reading[key_of(1, 1)]);
    TEST_ASSERT_EQUAL_UINT16(HE_SCAN_ADC_MAX, out.reading[key_of(1, 2)]);
}

void test_software_mean_is_clamped_after_averaging(void)
{
    static const int16_t below[] = {-8, -8, -8, 4};
    static const int16_t above[] = {4000, 4200, 4200, 4200};
    static const int16_t mixed[] = {-100, 300, 100, 100};

    start(HE_SCAN_AVG_SOFTWARE, 2);
    set_rounds(3, 0, below);
    set_rounds(3, 1, above);
    set_rounds(3, 2, mixed);
    he_scan_update(&scan, frame, &out);

    TEST_ASSERT_EQUAL_UINT16(0, out.reading[key_of(3, 0)]);
    TEST_ASSERT_EQUAL_UINT16(HE_SCAN_ADC_MAX, out.reading[key_of(3, 1)]);
    TEST_ASSERT_EQUAL_UINT16(100, out.reading[key_of(3, 2)]);
}

/* --------------------------------------------------------------------- */
/* Tests: polarity                                                       */
/* --------------------------------------------------------------------- */

void test_press_lowers_flips_the_reading(void)
{
    cfg.polarity = HE_SCAN_PRESS_LOWERS;
    start(HE_SCAN_AVG_BURST, 2);
    fill_frame(1000);
    set_burst(2, 0, 0);
    set_burst(2, 1, HE_SCAN_ADC_MAX);
    set_burst(2, 2, -7);
    set_burst(3, 0, HE_SCAN_ADC_MAX + 100);
    he_scan_update(&scan, frame, &out);

    TEST_ASSERT_EQUAL_UINT16(HE_SCAN_ADC_MAX - 1000, out.reading[key_of(0, 0)]);
    TEST_ASSERT_EQUAL_UINT16(HE_SCAN_ADC_MAX, out.reading[key_of(2, 0)]);
    TEST_ASSERT_EQUAL_UINT16(0, out.reading[key_of(2, 1)]);
    TEST_ASSERT_EQUAL_UINT16(HE_SCAN_ADC_MAX, out.reading[key_of(2, 2)]);
    TEST_ASSERT_EQUAL_UINT16(0, out.reading[key_of(3, 0)]);
}

void test_press_that_lowers_the_sample_raises_depth(void)
{
    cfg.polarity = HE_SCAN_PRESS_LOWERS;
    start(HE_SCAN_AVG_BURST, 2);
    fill_frame(3000);
    run_scans(ZERO_SAMPLES);

    set_burst(1, 0, 3000 - PRESS);
    he_scan_update(&scan, frame, &out);

    TEST_ASSERT_EQUAL_UINT16(PRESS, out.depth[key_of(1, 0)]);
    TEST_ASSERT_EQUAL_UINT16(0, out.depth[key_of(1, 1)]);
}

/* --------------------------------------------------------------------- */
/* Tests: depth                                                          */
/* --------------------------------------------------------------------- */

void test_depth_is_zero_while_zeroing(void)
{
    start(HE_SCAN_AVG_BURST, 2);
    fill_frame(REST);
    set_burst(3, 2, REST + PRESS);

    for (int i = 0; i < ZERO_SAMPLES; i++) {
        he_scan_update(&scan, frame, &out);
        assert_every_depth_is_zero();
    }
}

/*
 * Every key rests at a level of its own, so a depth taken against
 * another key's baseline cannot come out right.
 */
void test_pressed_key_reports_reading_minus_its_rest_level(void)
{
    enum he_scan_key pressed = key_of(3, 2);

    start(HE_SCAN_AVG_BURST, 2);
    for (int step = 0; step < HE_SCAN_STEPS; step++) {
        for (int mux = 0; mux < HE_SCAN_MUXES; mux++) {
            set_burst(step, mux, (int16_t)(REST + 100 * step + 30 * mux));
        }
    }
    run_scans(ZERO_SAMPLES);
    he_scan_update(&scan, frame, &out);
    assert_every_depth_is_zero();

    set_burst(3, 2, (int16_t)(REST + 100 * 3 + 30 * 2 + PRESS));
    he_scan_update(&scan, frame, &out);

    for (int key = 0; key < HE_SCAN_KEYS; key++) {
        TEST_ASSERT_EQUAL_UINT16(key == (int)pressed ? PRESS : 0, out.depth[key]);
    }
    TEST_ASSERT_EQUAL_UINT16(REST + 100 * 3 + 30 * 2 + PRESS, out.reading[pressed]);
}

void test_software_averaged_press_reports_depth(void)
{
    static const int16_t pressed[] = {REST + PRESS - 2, REST + PRESS + 2, REST + PRESS,
                                      REST + PRESS};

    start(HE_SCAN_AVG_SOFTWARE, 2);
    fill_frame(REST);
    run_scans(ZERO_SAMPLES);

    set_rounds(5, 1, pressed);
    he_scan_update(&scan, frame, &out);

    for (int key = 0; key < HE_SCAN_KEYS; key++) {
        TEST_ASSERT_EQUAL_UINT16(key == (int)key_of(5, 1) ? PRESS : 0, out.depth[key]);
    }
}

void test_init_restarts_zeroing(void)
{
    start(HE_SCAN_AVG_BURST, 2);
    fill_frame(REST + PRESS);
    run_scans(ZERO_SAMPLES);

    start(HE_SCAN_AVG_BURST, 2);
    fill_frame(REST);
    for (int i = 0; i < ZERO_SAMPLES; i++) {
        he_scan_update(&scan, frame, &out);
        assert_every_depth_is_zero();
    }

    fill_frame(REST + PRESS);
    he_scan_update(&scan, frame, &out);

    for (int key = 0; key < HE_SCAN_KEYS; key++) {
        TEST_ASSERT_EQUAL_UINT16(PRESS, out.depth[key]);
    }
}

/* --------------------------------------------------------------------- */
/* Runner                                                                */
/* --------------------------------------------------------------------- */

int main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_burst_plan_converts_one_input_per_cycle_with_oversampling);
    RUN_TEST(test_software_plan_converts_every_input_per_cycle_without_oversampling);
    RUN_TEST(test_samples_log2_of_zero_takes_one_sample);
    RUN_TEST(test_samples_log2_above_max_behaves_as_max);
    RUN_TEST(test_burst_plan_reads_one_mux_per_conversion);
    RUN_TEST(test_software_plan_reads_every_mux_in_each_conversion);

    RUN_TEST(test_no_plan_oversamples_with_more_than_one_input);
    RUN_TEST(test_every_plan_samples_each_mux_two_to_the_n_times_per_step);
    RUN_TEST(test_no_plan_overflows_the_largest_frame);

    RUN_TEST(test_addresses_are_distinct_mux_channels);
    RUN_TEST(test_scan_reaches_every_key_exactly_once);
    RUN_TEST(test_unscanned_channels_hold_no_key);
    RUN_TEST(test_key_map_entries_resolve_to_the_keys_the_comment_names);

    RUN_TEST(test_left_half_keys_map_to_left_positions);
    RUN_TEST(test_right_half_keys_map_to_right_positions);

    RUN_TEST(test_burst_frame_puts_each_sample_on_its_own_key);
    RUN_TEST(test_burst_frame_sample_seven_is_step_two_of_mux_one);

    RUN_TEST(test_software_frame_averages_the_interleaved_rounds_of_each_key);
    RUN_TEST(test_software_frame_samples_thirteen_and_sixteen_are_one_key);
    RUN_TEST(test_software_mean_rounds_to_nearest_count);
    RUN_TEST(test_software_single_round_is_the_sample);

    RUN_TEST(test_negative_sample_reads_zero);
    RUN_TEST(test_over_range_sample_reads_adc_max);
    RUN_TEST(test_software_mean_is_clamped_after_averaging);

    RUN_TEST(test_press_lowers_flips_the_reading);
    RUN_TEST(test_press_that_lowers_the_sample_raises_depth);

    RUN_TEST(test_depth_is_zero_while_zeroing);
    RUN_TEST(test_pressed_key_reports_reading_minus_its_rest_level);
    RUN_TEST(test_software_averaged_press_reports_depth);
    RUN_TEST(test_init_restarts_zeroing);

    return UNITY_END();
}
