/*
 * Unit tests for the pipeline: raw readings in, the reports the host
 * receives out.
 *
 * The tests drive a small layer table built for them, so they do not
 * break when the real layout changes.  Neighbouring positions rest at
 * different readings, and set_depth() moves a position that many counts
 * deeper, so every test also shows that depth is measured from the key's
 * own rest.
 * Expected output follows the HID keyboard report layout documented in
 * keymap.h.
 */

#include "keymap.h"
#include "pipeline.h"
#include "unity.h"

#include <stdbool.h>
#include <string.h>

/* HID modifier byte bits (HID Usage Tables, keyboard page 0x07). */
#define HID_MOD_LCTL 0x01
#define HID_MOD_LSFT 0x02

#define NO_KEY 0x00

/* Rest reading of the first position, and how far apart neighbours rest. */
#define REST_ADC    1000
#define REST_SPREAD 300

/* Depth of a key held down, past actuation and short of every hold threshold. */
#define DOWN (PIPELINE_ACTUATION_ADC + 10)

/* Depth of a key pushed to the bottom: 3.4mm at ~147 counts/mm. */
#define BOTTOM 500

/*
 * Positions in no keymap_combos chord of the base layer, so no press
 * waits for a combo, and the tap-hold key has no keymap_hrm_table
 * entry, so it takes the keymap's default thresholds.
 * test_positions_are_in_no_combo checks both.
 */
#define KEY_A        POS_L05
#define KEY_B        POS_L10
#define POS_HOLD     POS_R01
#define KEY_EURO     POS_L01
#define KEY_HOST     POS_L02
#define POS_LAYER    POS_LT2
#define POS_ONE_SHOT POS_R02
#define POS_LEFT     POS_L04

#define LEN(a) (sizeof(a) / sizeof((a)[0]))

static const uint16_t test_layers[KEYMAP_LAYERS][KEYMAP_KEYS] = {
        [L_BASE] =
                {
                        [KEY_A] = KC_A,
                        [KEY_B] = KC_B,
                        [POS_HOLD] = KM_HRM(KC_E, KC_LSFT),
                        [KEY_EURO] = KM_UC(0x20AC),
                        [KEY_HOST] = UC_NEXT,
                        [POS_LAYER] = KM_MO(L_SYM),
                        [POS_ONE_SHOT] = KM_OS(KC_LCTL),
                        [POS_LEFT] = KM_HRM(KC_T, KC_LGUI),
                },
        [L_SYM] = {[KEY_A] = KC_1},
};

static struct pipeline_state pl;

static uint32_t now_ms;
static uint16_t raw[KEYMAP_KEYS];

static struct keymap_held sent[64];
static size_t sent_count;

/* One report as a test writes it: modifier bits and keys, NO_KEY terminated. */
struct report_spec {
    uint8_t mods;
    uint8_t keys[5];
};

/* --------------------------------------------------------------------- */
/* Helpers                                                               */
/* --------------------------------------------------------------------- */

static uint16_t rest_of(enum keymap_pos pos)
{
    return (uint16_t)(REST_ADC + REST_SPREAD * (pos % 8));
}

static void record(const struct keymap_held *report)
{
    TEST_ASSERT_TRUE(sent_count < LEN(sent));
    sent[sent_count++] = *report;
}

static void set_depth(enum keymap_pos pos, uint16_t d)
{
    raw[pos] = (uint16_t)(rest_of(pos) + d);
}

static void scan(void)
{
    now_ms++;
    pipeline_scan(&pl, raw, now_ms, record);
}

static void scan_for_ms(uint32_t ms)
{
    for (uint32_t i = 0; i < ms; i++) {
        scan();
    }
}

/* One scan sees a go down and the next sees it go up. */
static void tap_a(void)
{
    set_depth(KEY_A, DOWN);
    scan();
    set_depth(KEY_A, 0);
    scan();
}

static bool in_a_combo(enum keymap_pos pos)
{
    for (size_t i = 0; i < KEYMAP_COMBOS; i++) {
        if (!(keymap_combos[i].layers & KM_LAYER_BIT(L_BASE))) {
            continue;
        }
        for (const enum keymap_pos *p = keymap_combos[i].positions; *p != POS_NONE; p++) {
            if (*p == pos) {
                return true;
            }
        }
    }
    return false;
}

static bool has_hrm_entry(enum keymap_pos pos)
{
    for (size_t i = 0; i < KEYMAP_HRM_COUNT; i++) {
        if (keymap_hrm_table[i].position == pos) {
            return true;
        }
    }
    return false;
}

static void assert_report_keys(struct keymap_held actual, uint8_t mods, const uint8_t *keys)
{
    struct keymap_held expected = {0};

    expected.mods = mods;
    for (; *keys != NO_KEY; keys++) {
        expected.keys[*keys / 8] |= (uint8_t)(1u << (*keys % 8));
    }
    TEST_ASSERT_EQUAL_HEX8(expected.mods, actual.mods);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected.keys, actual.keys, KEYMAP_USAGE_BYTES);
}

static void assert_received(const struct report_spec *expected, size_t count)
{
    TEST_ASSERT_EQUAL_size_t(count, sent_count);
    for (size_t i = 0; i < count; i++) {
        assert_report_keys(sent[i], expected[i].mods, expected[i].keys);
    }
}

static void assert_nothing_received(void)
{
    TEST_ASSERT_EQUAL_size_t(0, sent_count);
}

static void forget(void)
{
    sent_count = 0;
}

void setUp(void)
{
    pipeline_init(&pl, test_layers);
    now_ms = 0;
    sent_count = 0;
    for (int pos = 0; pos < KEYMAP_KEYS; pos++) {
        set_depth((enum keymap_pos)pos, 0);
    }
    scan_for_ms(PIPELINE_ZERO_SAMPLES);
}

void tearDown(void)
{
}

/* --------------------------------------------------------------------- */
/* One key                                                               */
/* --------------------------------------------------------------------- */

void test_keys_at_rest_report_nothing(void)
{
    scan_for_ms(1000);
    assert_nothing_received();
}

void test_press_to_actuation_reports_the_key(void)
{
    const struct report_spec expected[] = {{0, {KC_A}}};

    set_depth(KEY_A, PIPELINE_ACTUATION_ADC);
    scan();
    assert_received(expected, LEN(expected));
}

void test_press_short_of_actuation_reports_nothing(void)
{
    set_depth(KEY_A, PIPELINE_ACTUATION_ADC - 1);
    scan_for_ms(10);
    assert_nothing_received();
}

void test_key_held_down_reports_once(void)
{
    const struct report_spec expected[] = {{0, {KC_A}}};

    set_depth(KEY_A, DOWN);
    scan_for_ms(1000);
    assert_received(expected, LEN(expected));
}

void test_release_reports_the_key_up(void)
{
    const struct report_spec expected[] = {{0, {KC_A}}, {0, {NO_KEY}}};

    set_depth(KEY_A, DOWN);
    scan();
    set_depth(KEY_A, 0);
    scan();
    assert_received(expected, LEN(expected));
}

void test_key_resting_above_another_keys_press_stays_up(void)
{
    const struct report_spec expected[] = {{0, {KC_A}}};

    TEST_ASSERT_GREATER_THAN_UINT16(rest_of(KEY_A) + DOWN, rest_of(KEY_B));
    set_depth(KEY_A, DOWN);
    scan();
    assert_received(expected, LEN(expected));
}

void test_press_during_zeroing_reports_nothing(void)
{
    pipeline_init(&pl, test_layers);
    set_depth(KEY_A, DOWN);
    scan_for_ms(PIPELINE_ZERO_SAMPLES);
    assert_nothing_received();
}

void test_init_forgets_a_key_held_down(void)
{
    set_depth(KEY_A, DOWN);
    scan();
    forget();

    pipeline_init(&pl, test_layers);
    set_depth(KEY_A, 0);
    scan_for_ms(PIPELINE_ZERO_SAMPLES + 10);
    assert_nothing_received();
}

/* --------------------------------------------------------------------- */
/* Rapid trigger                                                         */
/* --------------------------------------------------------------------- */

void test_reversal_releases_and_presses_again_above_the_release_point(void)
{
    const struct report_spec expected[] = {{0, {KC_A}}, {0, {NO_KEY}}, {0, {KC_A}}};
    const uint16_t deep = 2 * PIPELINE_ACTUATION_ADC;

    set_depth(KEY_A, deep);
    scan();
    set_depth(KEY_A, deep - PIPELINE_RT_SENSITIVITY_ADC);
    scan();
    set_depth(KEY_A, deep);
    scan();
    assert_received(expected, LEN(expected));
}

void test_travel_short_of_the_sensitivity_changes_nothing(void)
{
    const struct report_spec expected[] = {{0, {KC_A}}};
    const uint16_t deep = 2 * PIPELINE_ACTUATION_ADC;

    set_depth(KEY_A, deep);
    scan();
    set_depth(KEY_A, deep - PIPELINE_RT_SENSITIVITY_ADC + 1);
    scan();
    set_depth(KEY_A, deep);
    scan();
    assert_received(expected, LEN(expected));
}

/* --------------------------------------------------------------------- */
/* Keys that hold a modifier or a layer                                  */
/* --------------------------------------------------------------------- */

/* The finger eases from the bottom to just past actuation, then lifts. */
void test_a_held_modifier_goes_up_at_actuation_and_not_as_the_finger_eases(void)
{
    const struct report_spec up[] = {{0, {NO_KEY}}};

    set_depth(POS_HOLD, BOTTOM);
    scan_for_ms(KEYMAP_TAP_HOLD_TIME_MS + 1);
    forget();
    set_depth(POS_HOLD, PIPELINE_ACTUATION_ADC + 1);
    scan_for_ms(10);
    set_depth(POS_HOLD, BOTTOM);
    scan_for_ms(10);
    assert_nothing_received();

    set_depth(POS_HOLD, PIPELINE_ACTUATION_ADC);
    scan();
    assert_received(up, LEN(up));
}

void test_a_held_layer_key_keeps_its_layer_as_the_finger_eases(void)
{
    const struct report_spec expected[] = {{0, {KC_1}}, {0, {NO_KEY}}, {0, {NO_KEY}}, {0, {KC_A}}};

    set_depth(POS_LAYER, BOTTOM);
    scan();
    set_depth(POS_LAYER, PIPELINE_ACTUATION_ADC + 1);
    scan();
    forget();

    tap_a();
    set_depth(POS_LAYER, PIPELINE_ACTUATION_ADC);
    scan();
    set_depth(KEY_A, DOWN);
    scan();
    assert_received(expected, LEN(expected));
}

/* Let go, a one-shot key arms, so an early release would modify the a only and not the b. */
void test_a_held_one_shot_key_stays_a_plain_modifier_as_the_finger_eases(void)
{
    set_depth(POS_ONE_SHOT, BOTTOM);
    scan();
    set_depth(POS_ONE_SHOT, PIPELINE_ACTUATION_ADC + 1);
    scan();
    tap_a();
    set_depth(KEY_B, DOWN);
    scan();
    assert_report_keys(sent[sent_count - 1], HID_MOD_LCTL, (const uint8_t[]){KC_B, NO_KEY});
}

/* The layer key goes down while the tap-hold key is undecided, so its press still waits. */
void test_a_layer_key_that_waits_stays_down_as_the_finger_eases(void)
{
    const struct report_spec expected[] = {
            {0, {KC_E}}, {0, {KC_E}}, {0, {KC_E, KC_1}}, {0, {KC_1}}};

    set_depth(POS_HOLD, DOWN);
    scan();
    set_depth(POS_LAYER, BOTTOM);
    scan();
    set_depth(POS_LAYER, PIPELINE_ACTUATION_ADC + 1);
    scan();
    set_depth(KEY_A, DOWN);
    scan();
    assert_nothing_received();

    set_depth(POS_HOLD, 0);
    scan();
    assert_received(expected, LEN(expected));
}

/* --------------------------------------------------------------------- */
/* Order within a scan                                                   */
/* --------------------------------------------------------------------- */

void test_two_presses_in_one_scan_report_in_position_order(void)
{
    const struct report_spec expected[] = {{0, {KC_A}}, {0, {KC_A, KC_B}}};

    set_depth(KEY_B, DOWN);
    set_depth(KEY_A, DOWN);
    scan();
    assert_received(expected, LEN(expected));
}

/*
 * b goes up in the scan a goes down.  a has the earlier position, so
 * feeding the scan in position order alone would show the host a and b
 * held together.
 */
void test_release_is_reported_before_a_press_of_the_same_scan(void)
{
    const struct report_spec expected[] = {{0, {NO_KEY}}, {0, {KC_A}}};

    set_depth(KEY_B, DOWN);
    scan();
    forget();

    set_depth(KEY_B, 0);
    set_depth(KEY_A, DOWN);
    scan();
    assert_received(expected, LEN(expected));
}

/*
 * With KEYMAP_QUEUE_LEN events waiting, the undecided tap-hold press
 * among them, one more event makes it a tap.  Taps of one letter fill
 * the queue, a press or a release per scan.  The tap-hold key reaches
 * its hold depth in the scan of the last event, so its depth sample has
 * to go first.
 */
void test_depth_decides_a_hold_before_an_event_of_the_same_scan(void)
{
    const uint8_t queued = KEYMAP_QUEUE_LEN - 1;

    set_depth(POS_HOLD, DOWN);
    scan();
    for (uint8_t i = 0; i < queued; i++) {
        set_depth(KEY_A, i % 2 == 0 ? DOWN : 0);
        scan();
    }
    assert_nothing_received();

    set_depth(POS_HOLD, KEYMAP_TAP_HOLD_DEPTH_ADC);
    set_depth(KEY_A, queued % 2 == 0 ? DOWN : 0);
    scan();

    TEST_ASSERT_EQUAL_size_t(1 + queued + 1, sent_count);
    assert_report_keys(sent[0], HID_MOD_LSFT, (const uint8_t[]){NO_KEY});
    for (size_t i = 0; i < sent_count; i++) {
        TEST_ASSERT_EQUAL_HEX8(HID_MOD_LSFT, sent[i].mods);
        TEST_ASSERT_BITS_LOW(1u << (KC_E % 8), sent[i].keys[KC_E / 8]);
    }
}

/* --------------------------------------------------------------------- */
/* Tap-hold                                                              */
/* --------------------------------------------------------------------- */

void test_light_tap_of_a_tap_hold_key_types_its_tap_key(void)
{
    const struct report_spec expected[] = {{0, {KC_E}}, {0, {NO_KEY}}};

    set_depth(POS_HOLD, DOWN);
    scan_for_ms(20);
    assert_nothing_received();

    set_depth(POS_HOLD, 0);
    scan();
    assert_received(expected, LEN(expected));
}

/* a is on the other hand.  Short of the depth, the same tap types both letters. */
void test_tap_hold_key_at_its_depth_becomes_a_hold_when_another_key_is_tapped(void)
{
    const struct report_spec held[] = {
            {HID_MOD_LSFT, {NO_KEY}}, {HID_MOD_LSFT, {KC_A}}, {HID_MOD_LSFT, {NO_KEY}}};

    set_depth(POS_HOLD, KEYMAP_TAP_HOLD_DEPTH_ADC - 1);
    scan();
    tap_a();
    assert_nothing_received();
    set_depth(POS_HOLD, 0);
    scan();
    assert_report_keys(sent[0], 0, (const uint8_t[]){KC_E, NO_KEY});
    forget();

    set_depth(POS_HOLD, KEYMAP_TAP_HOLD_DEPTH_ADC);
    scan();
    tap_a();
    assert_received(held, LEN(held));
}

/* A finger that settles before a is tapped must not type the tap key. */
void test_tap_hold_key_past_its_depth_stays_undecided_as_the_finger_eases(void)
{
    const struct report_spec held[] = {
            {HID_MOD_LSFT, {NO_KEY}}, {HID_MOD_LSFT, {KC_A}}, {HID_MOD_LSFT, {NO_KEY}}};

    set_depth(POS_HOLD, BOTTOM);
    scan();
    set_depth(POS_HOLD, PIPELINE_ACTUATION_ADC + 1);
    tap_a();
    assert_received(held, LEN(held));
}

/*
 * "etb" with all three keys down.  b makes t a letter after t's finger
 * eased.  t is still down, so it was not tapped inside e, and e is no
 * modifier.
 */
void test_an_eased_key_that_becomes_a_tap_is_not_up(void)
{
    const struct report_spec expected[] = {
            {0, {KC_E}}, {0, {KC_E, KC_T}}, {0, {KC_E, KC_T, KC_B}}, {0, {KC_T, KC_B}}};

    set_depth(POS_HOLD, BOTTOM);
    scan();
    set_depth(POS_LEFT, BOTTOM);
    scan();
    set_depth(POS_LEFT, PIPELINE_ACTUATION_ADC + PIPELINE_RT_SENSITIVITY_ADC + 5);
    scan();
    set_depth(POS_LEFT, PIPELINE_ACTUATION_ADC + 1);
    scan();
    set_depth(KEY_B, DOWN);
    scan_for_ms(5);
    assert_nothing_received();

    set_depth(POS_HOLD, 0);
    scan_for_ms(5);
    assert_received(expected, LEN(expected));
}

/*
 * "ea" rolled, both keys up in one scan.  a has the earlier position, but
 * it went down last, so it was not tapped inside e.
 */
void test_two_keys_of_a_roll_released_in_one_scan_type_letters(void)
{
    const struct report_spec expected[] = {
            {0, {KC_E}}, {0, {KC_E, KC_A}}, {0, {KC_A}}, {0, {NO_KEY}}};

    set_depth(POS_HOLD, BOTTOM);
    scan();
    set_depth(KEY_A, BOTTOM);
    scan();
    set_depth(POS_HOLD, 0);
    set_depth(KEY_A, 0);
    scan();
    assert_received(expected, LEN(expected));
}

/* Short of its hold depth a key is a letter so far, so a reversal ends it: a light "ee". */
void test_tap_hold_key_short_of_its_depth_taps_at_each_reversal(void)
{
    const struct report_spec expected[] = {{0, {KC_E}}, {0, {NO_KEY}}, {0, {KC_E}}, {0, {NO_KEY}}};
    const uint16_t light = KEYMAP_TAP_HOLD_DEPTH_ADC - 1;

    set_depth(POS_HOLD, light);
    scan();
    set_depth(POS_HOLD, light - PIPELINE_RT_SENSITIVITY_ADC);
    scan();
    set_depth(POS_HOLD, light);
    scan();
    set_depth(POS_HOLD, 0);
    scan();
    assert_received(expected, LEN(expected));
}

/*
 * "ea" rolled.  e reaches its hold depth in the very scan a's finger
 * eases.  a is still down, so e is no modifier.
 */
void test_a_second_key_easing_as_the_first_reaches_its_depth_was_not_tapped(void)
{
    const struct report_spec expected[] = {{0, {KC_E}}, {0, {KC_E, KC_A}}, {0, {KC_A}}};

    set_depth(POS_HOLD, KEYMAP_TAP_HOLD_DEPTH_ADC - 1);
    scan();
    set_depth(KEY_A, BOTTOM);
    scan();
    set_depth(POS_HOLD, KEYMAP_TAP_HOLD_DEPTH_ADC);
    set_depth(KEY_A, BOTTOM - PIPELINE_RT_SENSITIVITY_ADC);
    scan();
    set_depth(POS_HOLD, 0);
    scan();
    assert_received(expected, LEN(expected));
}

/*
 * The one-shot key goes down lightly while the euro sign is typed on
 * Linux, and its finger eases before the sequence ends.  Released, it would arm and
 * modify the a only.
 */
void test_a_one_shot_key_waiting_for_a_unicode_sequence_stays_down_as_the_finger_eases(void)
{
    set_depth(KEY_HOST, DOWN);
    scan();
    set_depth(KEY_HOST, 0);
    scan();
    set_depth(KEY_EURO, DOWN);
    scan();
    set_depth(POS_ONE_SHOT, KEYMAP_TAP_HOLD_DEPTH_ADC - 1);
    scan();
    set_depth(POS_ONE_SHOT, PIPELINE_ACTUATION_ADC + 1);
    scan_for_ms(6 * KEYMAP_UC_TAP_MS);
    tap_a();
    set_depth(KEY_B, DOWN);
    scan();
    assert_report_keys(sent[sent_count - 1], HID_MOD_LCTL, (const uint8_t[]){KC_B, NO_KEY});
}

/* a+b holds Shift from the combo's slot.  One finger easing must not let go of it. */
void test_a_modifier_held_by_a_combo_stays_as_a_finger_eases(void)
{
    static const struct keymap_combo shift[] = {
            {{KEY_A, KEY_B, POS_NONE}, KC_LSFT, KM_ALL_LAYERS},
    };
    const struct report_spec up[] = {{0, {NO_KEY}}};

    keymap_set_combos(&pl.keymap, shift, LEN(shift));
    set_depth(KEY_A, BOTTOM);
    set_depth(KEY_B, BOTTOM);
    scan();
    forget();
    set_depth(KEY_A, PIPELINE_ACTUATION_ADC + 1);
    scan();
    assert_nothing_received();
    set_depth(KEY_A, PIPELINE_ACTUATION_ADC);
    scan();
    assert_received(up, LEN(up));
}

/* e+a is Tab.  e waits lightly for a, and its finger eases before a goes down. */
void test_a_light_tap_hold_key_stays_down_while_its_combo_waits(void)
{
    static const struct keymap_combo tab[] = {
            {{POS_HOLD, KEY_A, POS_NONE}, KC_TAB, KM_ALL_LAYERS},
    };
    const struct report_spec expected[] = {{0, {KC_TAB}}};
    const uint16_t light = KEYMAP_TAP_HOLD_DEPTH_ADC - 1;

    keymap_set_combos(&pl.keymap, tab, LEN(tab));
    set_depth(POS_HOLD, light);
    scan();
    set_depth(POS_HOLD, light - PIPELINE_RT_SENSITIVITY_ADC);
    scan();
    set_depth(KEY_A, DOWN);
    scan();
    assert_received(expected, LEN(expected));
}

/* From the first scan past the combo's time, a small lift ends a light e as it does without one. */
void test_a_light_tap_hold_key_taps_at_a_reversal_once_its_combo_is_too_late(void)
{
    static const struct keymap_combo tab[] = {
            {{POS_HOLD, KEY_A, POS_NONE}, KC_TAB, KM_ALL_LAYERS},
    };
    const struct report_spec expected[] = {{0, {KC_E}}, {0, {NO_KEY}}};
    const uint16_t light = KEYMAP_TAP_HOLD_DEPTH_ADC - 1;

    keymap_set_combos(&pl.keymap, tab, LEN(tab));
    set_depth(POS_HOLD, light);
    scan();
    scan_for_ms(KEYMAP_COMBO_TIMEOUT_MS);
    assert_nothing_received();
    set_depth(POS_HOLD, light - PIPELINE_RT_SENSITIVITY_ADC);
    scan();
    assert_received(expected, LEN(expected));
}

/*
 * "ea" rolled.  a's finger settles while e is still down, then e goes up
 * first.  a was not tapped inside e, so e is no modifier.
 */
void test_a_second_key_whose_finger_eases_was_not_tapped(void)
{
    const struct report_spec expected[] = {{0, {KC_E}}, {0, {KC_E, KC_A}}, {0, {KC_A}}};

    set_depth(POS_HOLD, BOTTOM);
    scan();
    set_depth(KEY_A, BOTTOM);
    scan();
    set_depth(KEY_A, BOTTOM - 3 * PIPELINE_RT_SENSITIVITY_ADC);
    scan();
    assert_nothing_received();

    set_depth(POS_HOLD, 0);
    scan();
    scan_for_ms(5);
    assert_received(expected, LEN(expected));
}

void test_tap_hold_key_becomes_a_hold_after_its_time_threshold(void)
{
    const struct report_spec expected[] = {{HID_MOD_LSFT, {NO_KEY}}};
    const uint32_t threshold_ms = KEYMAP_TAP_HOLD_TIME_MS;

    set_depth(POS_HOLD, DOWN);
    scan();
    scan_for_ms(threshold_ms - 1);
    assert_nothing_received();

    scan();
    assert_received(expected, LEN(expected));
}

/* --------------------------------------------------------------------- */
/* Unicode                                                               */
/* --------------------------------------------------------------------- */

/* On Linux, € is six taps: only scans that pass the time type the five after the first. */
void test_a_unicode_sequence_types_on_in_later_scans(void)
{
    const struct report_spec last_taps[] = {{0, {KC_SPC}}, {0, {NO_KEY}}};

    set_depth(KEY_HOST, DOWN);
    scan();
    set_depth(KEY_HOST, 0);
    scan();
    set_depth(KEY_EURO, DOWN);
    scan();
    set_depth(KEY_EURO, 0);
    scan();
    forget();

    scan_for_ms(5 * KEYMAP_UC_TAP_MS);
    TEST_ASSERT_EQUAL_size_t(5 * 2 + 1, sent_count);
    assert_report_keys(sent[sent_count - 3], last_taps[0].mods, last_taps[0].keys);
    assert_report_keys(sent[sent_count - 2], last_taps[1].mods, last_taps[1].keys);
}

/* --------------------------------------------------------------------- */
/* Depths that are already calibrated                                    */
/* --------------------------------------------------------------------- */

/*
 * Through pipeline_scan() this key would never go down: the reading it
 * holds from the first scan on would become its rest baseline.
 */
void test_a_depth_scan_reports_a_key_down_from_the_first_scan(void)
{
    const struct report_spec expected[] = {{0, {KC_A}}};
    uint16_t depth[KEYMAP_KEYS] = {[KEY_A] = PIPELINE_ACTUATION_ADC};

    pipeline_init(&pl, test_layers);
    pipeline_scan_depth(&pl, depth, 1, record);
    assert_received(expected, LEN(expected));
}

void test_a_depth_scan_releases_a_key_whose_depth_returns_to_zero(void)
{
    const struct report_spec expected[] = {{0, {KC_A}}, {0, {NO_KEY}}};
    uint16_t depth[KEYMAP_KEYS] = {[KEY_A] = DOWN};

    pipeline_init(&pl, test_layers);
    pipeline_scan_depth(&pl, depth, 1, record);
    depth[KEY_A] = 0;
    pipeline_scan_depth(&pl, depth, 2, record);
    assert_received(expected, LEN(expected));
}

/* --------------------------------------------------------------------- */
/* Thresholds                                                            */
/* --------------------------------------------------------------------- */

/* These tests would drive combos and the keymap_hrm_table instead of what they name. */
void test_positions_are_in_no_combo(void)
{
    TEST_ASSERT_FALSE(in_a_combo(KEY_A));
    TEST_ASSERT_FALSE(in_a_combo(KEY_B));
    TEST_ASSERT_FALSE(in_a_combo(POS_HOLD));
    TEST_ASSERT_FALSE(in_a_combo(KEY_EURO));
    TEST_ASSERT_FALSE(in_a_combo(KEY_HOST));
    TEST_ASSERT_FALSE(in_a_combo(POS_LAYER));
    TEST_ASSERT_FALSE(in_a_combo(POS_ONE_SHOT));
    TEST_ASSERT_FALSE(in_a_combo(POS_LEFT));
    TEST_ASSERT_FALSE(has_hrm_entry(POS_HOLD));
    TEST_ASSERT_FALSE(has_hrm_entry(POS_LEFT));
}

/* A key that actuated at its hold depth would be past it on every press. */
void test_actuation_is_shallower_than_every_tap_hold_depth(void)
{
    TEST_ASSERT_LESS_THAN_UINT16(KEYMAP_TAP_HOLD_DEPTH_ADC, PIPELINE_ACTUATION_ADC);
    for (size_t i = 0; i < KEYMAP_HRM_COUNT; i++) {
        TEST_ASSERT_LESS_THAN_UINT16(keymap_hrm_table[i].depth_threshold_adc,
                                     PIPELINE_ACTUATION_ADC);
    }
}

/* --------------------------------------------------------------------- */

int main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_keys_at_rest_report_nothing);
    RUN_TEST(test_press_to_actuation_reports_the_key);
    RUN_TEST(test_press_short_of_actuation_reports_nothing);
    RUN_TEST(test_key_held_down_reports_once);
    RUN_TEST(test_release_reports_the_key_up);
    RUN_TEST(test_key_resting_above_another_keys_press_stays_up);
    RUN_TEST(test_press_during_zeroing_reports_nothing);
    RUN_TEST(test_init_forgets_a_key_held_down);

    RUN_TEST(test_reversal_releases_and_presses_again_above_the_release_point);
    RUN_TEST(test_travel_short_of_the_sensitivity_changes_nothing);

    RUN_TEST(test_a_held_modifier_goes_up_at_actuation_and_not_as_the_finger_eases);
    RUN_TEST(test_a_held_layer_key_keeps_its_layer_as_the_finger_eases);
    RUN_TEST(test_a_held_one_shot_key_stays_a_plain_modifier_as_the_finger_eases);
    RUN_TEST(test_a_layer_key_that_waits_stays_down_as_the_finger_eases);

    RUN_TEST(test_two_presses_in_one_scan_report_in_position_order);
    RUN_TEST(test_release_is_reported_before_a_press_of_the_same_scan);
    RUN_TEST(test_depth_decides_a_hold_before_an_event_of_the_same_scan);

    RUN_TEST(test_light_tap_of_a_tap_hold_key_types_its_tap_key);
    RUN_TEST(test_tap_hold_key_at_its_depth_becomes_a_hold_when_another_key_is_tapped);
    RUN_TEST(test_tap_hold_key_past_its_depth_stays_undecided_as_the_finger_eases);
    RUN_TEST(test_an_eased_key_that_becomes_a_tap_is_not_up);
    RUN_TEST(test_two_keys_of_a_roll_released_in_one_scan_type_letters);
    RUN_TEST(test_tap_hold_key_short_of_its_depth_taps_at_each_reversal);
    RUN_TEST(test_a_second_key_easing_as_the_first_reaches_its_depth_was_not_tapped);
    RUN_TEST(test_a_one_shot_key_waiting_for_a_unicode_sequence_stays_down_as_the_finger_eases);
    RUN_TEST(test_a_modifier_held_by_a_combo_stays_as_a_finger_eases);
    RUN_TEST(test_a_light_tap_hold_key_stays_down_while_its_combo_waits);
    RUN_TEST(test_a_light_tap_hold_key_taps_at_a_reversal_once_its_combo_is_too_late);
    RUN_TEST(test_a_second_key_whose_finger_eases_was_not_tapped);
    RUN_TEST(test_tap_hold_key_becomes_a_hold_after_its_time_threshold);

    RUN_TEST(test_a_unicode_sequence_types_on_in_later_scans);

    RUN_TEST(test_a_depth_scan_reports_a_key_down_from_the_first_scan);
    RUN_TEST(test_a_depth_scan_releases_a_key_whose_depth_returns_to_zero);

    RUN_TEST(test_positions_are_in_no_combo);
    RUN_TEST(test_actuation_is_shallower_than_every_tap_hold_depth);

    return UNITY_END();
}
