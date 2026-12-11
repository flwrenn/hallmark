/*
 * One half's scan, from the samples it converts to the scan the central
 * reads, through every pure module on the way:
 *
 *   sending half   he_scan_update() -> he_scan_frame() -> pkt_pack()
 *                  -> power_update() -> power_period_us()
 *   wire           the packet's bytes, one at a time
 *   central        pkt_parser_feed() -> handoff_put() -> handoff_take()
 *                  -> merge_put() -> merge_read()
 *
 * The firmware build makes these calls in the same order, from
 * he_scan_hw.c, peripheral.c, power_hw.c, transport.c, and central.c.
 * None of the five is compiled here.  The test takes no battery reading.
 *
 * The sending half is on battery, which no half of a wired keyboard is
 * (power_hw.h).  It scans at he_scan_default_config and slows at
 * power_default_config, the settings the firmware runs with.  The
 * central reads once per millisecond, as a central on USB does.
 */

#include "handoff.h"
#include "he_scan.h"
#include "keymap_config.h"
#include "merge.h"
#include "packet.h"
#include "power.h"
#include "unity.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* --------------------------------------------------------------------- */
/* Fixture                                                               */
/* --------------------------------------------------------------------- */

#define REST 1000

/* Past the calibration rest band, so the baseline holds while the key is down. */
#define PRESS 200

static struct he_scan scan;
static struct power power;
static struct pkt_parser parser;
static struct handoff handoff;
static struct merge merge;

static enum pkt_half sending;
static int16_t samples[HE_SCAN_FRAME_SAMPLES_MAX];
static uint32_t now_ms;

static uint64_t half_next_scan_us;
static bool half_scanned_this_ms;

/* --------------------------------------------------------------------- */
/* Test helpers                                                          */
/* --------------------------------------------------------------------- */

/* Every sample of key reads value.  The other keys keep theirs. */
static void set_key(enum he_scan_key key, int16_t value)
{
    const struct he_scan_plan *plan = &scan.plan;

    for (int step = 0; step < HE_SCAN_STEPS; step++) {
        for (int c = 0; c < plan->conversions; c++) {
            for (int i = 0; i < plan->inputs; i++) {
                uint8_t mux = he_scan_plan_mux(plan, (uint8_t)c, (uint8_t)i);

                if (he_scan_key_at(mux, he_scan_addresses[step]) == key) {
                    samples[(step * plan->conversions + c) * plan->inputs + i] = value;
                }
            }
        }
    }
}

static void set_every_key(int16_t value)
{
    for (int key = 0; key < HE_SCAN_KEYS; key++) {
        set_key((enum he_scan_key)key, value);
    }
}

/* The depth a test presses key to.  No two keys share one. */
static uint16_t press_of(int key)
{
    return (uint16_t)(PRESS + 10 * key);
}

/*
 * The sending half boots: it scans with every key at rest until the
 * calibration has its baselines.  The central listens for it.
 */
static void half_boots_at_rest(enum pkt_half half)
{
    struct he_scan_result result;

    sending = half;
    he_scan_init(&scan, &he_scan_default_config);
    set_every_key(REST);
    for (int i = 0; i < he_scan_default_config.cal.zero_samples; i++) {
        he_scan_update(&scan, samples, &result);
    }
    power_init(&power, &power_default_config, now_ms);
    handoff_init(&handoff, half);
    half_next_scan_us = (uint64_t)(now_ms + 1) * 1000;
}

/*
 * One scan of the sending half, in peripheral_scan()'s order: it scans,
 * sends, and takes the scan's power step.  The bytes cross the wire
 * before the call returns, and wait in the handoff.  Returns the time to the half's next scan, in
 * microseconds.
 */
static uint32_t half_scans(void)
{
    struct he_scan_result result;
    struct pkt_frame sent;
    struct pkt_frame received;
    uint8_t wire[PKT_SIZE];
    int frames = 0;

    he_scan_update(&scan, samples, &result);
    he_scan_frame(&result, sending, &sent);
    pkt_pack(&sent, wire);

    for (size_t i = 0; i < sizeof(wire); i++) {
        if (pkt_parser_feed(&parser, wire[i], &received) == PKT_PARSE_FRAME) {
            handoff_put(&handoff, &received, now_ms);
            frames++;
        }
    }
    TEST_ASSERT_EQUAL_INT(1, frames);

    (void)power_update(&power, result.depth, false, now_ms);
    return power_period_us(&power);
}

/*
 * One millisecond.  The central takes the newest packet and reads the
 * merge, and then the sending half scans if its slot has come.  The two
 * scan at the same moment here.  A packet takes PKT_SIZE byte times on
 * the wire, so the central reads it one millisecond after the half
 * scanned.
 */
static void one_ms_passes(uint16_t depth[KEYMAP_KEYS])
{
    struct pkt_frame taken;
    uint32_t heard_ms;

    now_ms++;
    if (handoff_take(&handoff, &taken, &heard_ms)) {
        merge_put(&merge, &taken, heard_ms);
    }
    merge_read(&merge, now_ms, depth);

    half_scanned_this_ms = (uint64_t)now_ms * 1000 >= half_next_scan_us;
    if (half_scanned_this_ms) {
        half_next_scan_us += half_scans();
    }
}

/*
 * Time passes with no key down until the half scans at the period of
 * state.  Returns on a millisecond in which the half scanned, so its next
 * scan is one full period away.
 */
static void half_is_left_until_it_scans_at(enum power_state state)
{
    uint32_t period_us = power_default_config.period_us[state];
    uint32_t limit_ms = now_ms + 2 * power_default_config.sleep_after_ms;
    uint16_t depth[KEYMAP_KEYS];

    do {
        TEST_ASSERT_TRUE_MESSAGE(now_ms < limit_ms, "the half never scanned at that period");
        one_ms_passes(depth);
    } while (!half_scanned_this_ms || power_period_us(&power) != period_us);
}

/*
 * A key goes down just after a scan of a half that scans at the period
 * of state, the worst moment.  The half's next scan, one period later,
 * sends it, and the central reads it down on its read after that.  From
 * then on the half scans fast enough that no read of the central finds
 * it silent, and a read that did would release the key.
 */
static void assert_a_press_reaches_the_central_from(enum power_state state)
{
    uint32_t period_ms = power_default_config.period_us[state] / 1000;
    uint8_t pos = merge_key_pos(PKT_HALF_RIGHT, HE_SCAN_K01);
    uint16_t depth[KEYMAP_KEYS];
    uint32_t waited_ms = 0;

    half_boots_at_rest(PKT_HALF_RIGHT);
    half_is_left_until_it_scans_at(state);

    set_key(HE_SCAN_K01, REST + PRESS);
    do {
        one_ms_passes(depth);
        waited_ms++;
    } while (depth[pos] != PRESS && waited_ms < period_ms + 1);
    TEST_ASSERT_EQUAL_UINT16(PRESS, depth[pos]);

    for (uint32_t ms = 0; ms < 10 * period_ms; ms++) {
        one_ms_passes(depth);
        TEST_ASSERT_EQUAL_UINT16(PRESS, depth[pos]);
    }
}

static void assert_half_at_rest(const uint16_t depth[KEYMAP_KEYS], enum pkt_half half)
{
    for (uint8_t key = 0; key < PKT_KEY_COUNT; key++) {
        TEST_ASSERT_EQUAL_UINT16(0, depth[merge_key_pos(half, key)]);
    }
}

void setUp(void)
{
    memset(samples, 0, sizeof(samples));
    pkt_parser_init(&parser);
    merge_init(&merge);
    now_ms = 1000;
}

void tearDown(void)
{
}

/* --------------------------------------------------------------------- */
/* Tests                                                                 */
/* --------------------------------------------------------------------- */

void test_a_right_half_scan_reaches_the_right_positions_of_a_left_central(void)
{
    uint16_t depth[KEYMAP_KEYS];

    half_boots_at_rest(PKT_HALF_RIGHT);
    for (int key = 0; key < HE_SCAN_KEYS; key++) {
        set_key((enum he_scan_key)key, (int16_t)(REST + press_of(key)));
    }

    one_ms_passes(depth);
    one_ms_passes(depth);

    for (uint8_t key = 0; key < HE_SCAN_KEYS; key++) {
        TEST_ASSERT_EQUAL_UINT16(press_of(key), depth[merge_key_pos(PKT_HALF_RIGHT, key)]);
    }
    TEST_ASSERT_EQUAL_UINT16(press_of(HE_SCAN_K01), depth[POS_R01]);
    TEST_ASSERT_EQUAL_UINT16(press_of(HE_SCAN_K10), depth[POS_R10]);
    TEST_ASSERT_EQUAL_UINT16(press_of(HE_SCAN_T3), depth[POS_RT3]);
    assert_half_at_rest(depth, PKT_HALF_LEFT);
}

void test_a_left_half_scan_reaches_the_left_positions_of_a_right_central(void)
{
    uint16_t depth[KEYMAP_KEYS];

    half_boots_at_rest(PKT_HALF_LEFT);
    for (int key = 0; key < HE_SCAN_KEYS; key++) {
        set_key((enum he_scan_key)key, (int16_t)(REST + press_of(key)));
    }

    one_ms_passes(depth);
    one_ms_passes(depth);

    for (uint8_t key = 0; key < HE_SCAN_KEYS; key++) {
        TEST_ASSERT_EQUAL_UINT16(press_of(key), depth[merge_key_pos(PKT_HALF_LEFT, key)]);
    }
    TEST_ASSERT_EQUAL_UINT16(press_of(HE_SCAN_K01), depth[POS_L01]);
    TEST_ASSERT_EQUAL_UINT16(press_of(HE_SCAN_K10), depth[POS_L10]);
    TEST_ASSERT_EQUAL_UINT16(press_of(HE_SCAN_T3), depth[POS_LT3]);
    assert_half_at_rest(depth, PKT_HALF_RIGHT);
}

void test_a_key_pressed_on_an_idle_half_reaches_the_central_one_read_after_one_idle_period(void)
{
    assert_a_press_reaches_the_central_from(POWER_IDLE);
}

void test_a_key_pressed_on_a_sleeping_half_reaches_the_central_one_read_after_one_sleep_period(void)
{
    assert_a_press_reaches_the_central_from(POWER_SLEEP);
}

int main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_a_right_half_scan_reaches_the_right_positions_of_a_left_central);
    RUN_TEST(test_a_left_half_scan_reaches_the_left_positions_of_a_right_central);
    RUN_TEST(test_a_key_pressed_on_an_idle_half_reaches_the_central_one_read_after_one_idle_period);
    RUN_TEST(
            test_a_key_pressed_on_a_sleeping_half_reaches_the_central_one_read_after_one_sleep_period);

    return UNITY_END();
}
