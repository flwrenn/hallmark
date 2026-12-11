/*
 * One half's scan, from the samples it converts to the scan the central
 * reads, through every pure module on the way:
 *
 *   sending half   he_scan_update() -> he_scan_frame() -> pkt_pack()
 *   wire           the packet's bytes, one at a time
 *   central        pkt_parser_feed() -> handoff_put() -> handoff_take()
 *                  -> merge_put() -> merge_read()
 *
 * The firmware makes these calls in the same order on a board, from
 * he_scan_hw.c, peripheral.c, transport.c, and central.c.  None of the
 * four is compiled here.
 *
 * The scan runs at he_scan_default_config, the settings the firmware
 * scans with.
 */

#include "handoff.h"
#include "he_scan.h"
#include "keymap_config.h"
#include "merge.h"
#include "packet.h"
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
static struct pkt_parser parser;
static struct handoff handoff;
static struct merge merge;

static int16_t samples[HE_SCAN_FRAME_SAMPLES_MAX];
static uint32_t now_ms;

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

/* Scans with every key at rest until the calibration has its baselines. */
static void half_boots_at_rest(void)
{
    struct he_scan_result result;

    he_scan_init(&scan, &he_scan_default_config);
    set_every_key(REST);
    for (int i = 0; i < he_scan_default_config.cal.zero_samples; i++) {
        he_scan_update(&scan, samples, &result);
    }
}

/*
 * One scan period of the sending half and the central's read after it:
 * the half scans and sends, the bytes cross the wire, and the central,
 * which listens for that half, takes the packet and reads the merge.
 */
static void half_scans_and_central_reads(enum pkt_half half, uint16_t depth[KEYMAP_KEYS])
{
    struct he_scan_result result;
    struct pkt_frame sent;
    struct pkt_frame received;
    struct pkt_frame taken;
    uint8_t wire[PKT_SIZE];
    uint32_t heard_ms;
    int frames = 0;

    handoff_init(&handoff, half);
    now_ms++;
    he_scan_update(&scan, samples, &result);
    he_scan_frame(&result, half, &sent);
    pkt_pack(&sent, wire);

    for (size_t i = 0; i < sizeof(wire); i++) {
        if (pkt_parser_feed(&parser, wire[i], &received) == PKT_PARSE_FRAME) {
            handoff_put(&handoff, &received, now_ms);
            frames++;
        }
    }
    TEST_ASSERT_EQUAL_INT(1, frames);

    if (handoff_take(&handoff, &taken, &heard_ms)) {
        merge_put(&merge, &taken, heard_ms);
    }
    merge_read(&merge, now_ms, depth);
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

    half_boots_at_rest();
    for (int key = 0; key < HE_SCAN_KEYS; key++) {
        set_key((enum he_scan_key)key, (int16_t)(REST + press_of(key)));
    }

    half_scans_and_central_reads(PKT_HALF_RIGHT, depth);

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

    half_boots_at_rest();
    for (int key = 0; key < HE_SCAN_KEYS; key++) {
        set_key((enum he_scan_key)key, (int16_t)(REST + press_of(key)));
    }

    half_scans_and_central_reads(PKT_HALF_LEFT, depth);

    for (uint8_t key = 0; key < HE_SCAN_KEYS; key++) {
        TEST_ASSERT_EQUAL_UINT16(press_of(key), depth[merge_key_pos(PKT_HALF_LEFT, key)]);
    }
    TEST_ASSERT_EQUAL_UINT16(press_of(HE_SCAN_K01), depth[POS_L01]);
    TEST_ASSERT_EQUAL_UINT16(press_of(HE_SCAN_K10), depth[POS_L10]);
    TEST_ASSERT_EQUAL_UINT16(press_of(HE_SCAN_T3), depth[POS_LT3]);
    assert_half_at_rest(depth, PKT_HALF_RIGHT);
}

int main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_a_right_half_scan_reaches_the_right_positions_of_a_left_central);
    RUN_TEST(test_a_left_half_scan_reaches_the_left_positions_of_a_right_central);

    return UNITY_END();
}
