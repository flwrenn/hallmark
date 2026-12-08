/*
 * Unit tests for the merge: two halves' packets in, the scan the pipeline
 * receives out.
 *
 * The first groups read the merged depths.  The last one sends the right
 * half's packets as bytes through the packet parser, runs the merged scan
 * through the pipeline, and reads the reports the host would receive.
 */

#include "he_scan.h"
#include "keymap.h"
#include "merge.h"
#include "packet.h"
#include "pipeline.h"
#include "unity.h"

#include <stdbool.h>
#include <string.h>

#define NO_KEY 0x00

/* Depth of a key held down, past actuation and short of every hold threshold. */
#define DOWN (PIPELINE_ACTUATION_ADC + 10)

/*
 * One plain key on each half, in no keymap_combos chord of the base
 * layer, so no press waits for a combo.  test_positions_are_in_no_combo checks it.
 */
#define LEFT_POS  POS_L05
#define LEFT_KEY  HE_SCAN_K05
#define RIGHT_POS POS_R01
#define RIGHT_KEY HE_SCAN_K01

#define LEN(a) (sizeof(a) / sizeof((a)[0]))

static const uint16_t test_layers[KEYMAP_LAYERS][KEYMAP_KEYS] = {
        [L_BASE] =
                {
                        [LEFT_POS] = KC_A,
                        [RIGHT_POS] = KC_B,
                },
};

static struct merge merge;
static struct pipeline_state pl;
static struct pkt_parser parser;

static uint32_t now_ms;
static struct pkt_frame left;
static struct pkt_frame right;

static struct keymap_held sent[16];
static size_t sent_count;

/* One report as a test writes it: its keys, NO_KEY terminated. */
struct report_spec {
    uint8_t keys[3];
};

/* --------------------------------------------------------------------- */
/* Helpers                                                               */
/* --------------------------------------------------------------------- */

/* A frame whose depths differ from key to key and from half to half. */
static struct pkt_frame frame_of(enum pkt_half half, uint16_t base)
{
    struct pkt_frame frame = {.half = half};

    for (int key = 0; key < PKT_KEY_COUNT; key++) {
        frame.depth[key] = (uint16_t)(base + key);
    }
    return frame;
}

static void put(enum pkt_half half, uint16_t base, uint32_t at_ms)
{
    struct pkt_frame frame = frame_of(half, base);

    merge_put(&merge, &frame, at_ms);
}

static void assert_half_reads(const uint16_t depth[KEYMAP_KEYS], enum pkt_half half, uint16_t base)
{
    for (uint8_t key = 0; key < PKT_KEY_COUNT; key++) {
        TEST_ASSERT_EQUAL_UINT16(base + key, depth[merge_key_pos(half, key)]);
    }
}

static void assert_half_at_rest(const uint16_t depth[KEYMAP_KEYS], enum pkt_half half)
{
    for (uint8_t key = 0; key < PKT_KEY_COUNT; key++) {
        TEST_ASSERT_EQUAL_UINT16(0, depth[merge_key_pos(half, key)]);
    }
}

static void record(const struct keymap_held *report)
{
    TEST_ASSERT_TRUE(sent_count < LEN(sent));
    sent[sent_count++] = *report;
}

/* The central's own half: its scan goes straight to the merge. */
static void left_scans(void)
{
    merge_put(&merge, &left, now_ms);
}

/* The other half: its packet crosses the wire as bytes. */
static void right_sends(void)
{
    uint8_t wire[PKT_SIZE];
    struct pkt_frame received;
    int frames = 0;

    pkt_pack(&right, wire);
    for (size_t i = 0; i < sizeof(wire); i++) {
        if (pkt_parser_feed(&parser, wire[i], &received) == PKT_PARSE_FRAME) {
            merge_put(&merge, &received, now_ms);
            frames++;
        }
    }
    TEST_ASSERT_EQUAL_INT(1, frames);
}

static void central_scans(void)
{
    uint16_t depth[KEYMAP_KEYS];

    merge_read(&merge, now_ms, depth);
    pipeline_scan_depth(&pl, depth, now_ms, record);
}

/* One millisecond with both halves sending. */
static void tick(void)
{
    now_ms++;
    left_scans();
    right_sends();
    central_scans();
}

/* One millisecond with the right half's packet lost. */
static void tick_without_right(void)
{
    now_ms++;
    left_scans();
    central_scans();
}

static void assert_received(const struct report_spec *expected, size_t count)
{
    TEST_ASSERT_EQUAL_size_t(count, sent_count);
    for (size_t i = 0; i < count; i++) {
        struct keymap_held report = {0};

        for (const uint8_t *key = expected[i].keys; *key != NO_KEY; key++) {
            report.keys[*key / 8] |= (uint8_t)(1u << (*key % 8));
        }
        TEST_ASSERT_EQUAL_HEX8(0, sent[i].mods);
        TEST_ASSERT_EQUAL_HEX8_ARRAY(report.keys, sent[i].keys, KEYMAP_USAGE_BYTES);
    }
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

void setUp(void)
{
    merge_init(&merge);
    pipeline_init(&pl, test_layers);
    pkt_parser_init(&parser);
    now_ms = 1000;
    left = (struct pkt_frame){.half = PKT_HALF_LEFT};
    right = (struct pkt_frame){.half = PKT_HALF_RIGHT};
    sent_count = 0;
}

void tearDown(void)
{
}

/* --------------------------------------------------------------------- */
/* Tests: key positions                                                  */
/* --------------------------------------------------------------------- */

void test_left_half_keys_map_to_left_positions(void)
{
    TEST_ASSERT_EQUAL_INT(POS_L01, merge_key_pos(PKT_HALF_LEFT, HE_SCAN_K01));
    TEST_ASSERT_EQUAL_INT(POS_L02, merge_key_pos(PKT_HALF_LEFT, HE_SCAN_K02));
    TEST_ASSERT_EQUAL_INT(POS_L03, merge_key_pos(PKT_HALF_LEFT, HE_SCAN_K03));
    TEST_ASSERT_EQUAL_INT(POS_L04, merge_key_pos(PKT_HALF_LEFT, HE_SCAN_K04));
    TEST_ASSERT_EQUAL_INT(POS_L05, merge_key_pos(PKT_HALF_LEFT, HE_SCAN_K05));

    TEST_ASSERT_EQUAL_INT(POS_L06, merge_key_pos(PKT_HALF_LEFT, HE_SCAN_K06));
    TEST_ASSERT_EQUAL_INT(POS_L07, merge_key_pos(PKT_HALF_LEFT, HE_SCAN_K07));
    TEST_ASSERT_EQUAL_INT(POS_L08, merge_key_pos(PKT_HALF_LEFT, HE_SCAN_K08));
    TEST_ASSERT_EQUAL_INT(POS_L09, merge_key_pos(PKT_HALF_LEFT, HE_SCAN_K09));
    TEST_ASSERT_EQUAL_INT(POS_L10, merge_key_pos(PKT_HALF_LEFT, HE_SCAN_K10));

    TEST_ASSERT_EQUAL_INT(POS_L11, merge_key_pos(PKT_HALF_LEFT, HE_SCAN_K11));
    TEST_ASSERT_EQUAL_INT(POS_L12, merge_key_pos(PKT_HALF_LEFT, HE_SCAN_K12));
    TEST_ASSERT_EQUAL_INT(POS_L13, merge_key_pos(PKT_HALF_LEFT, HE_SCAN_K13));
    TEST_ASSERT_EQUAL_INT(POS_L14, merge_key_pos(PKT_HALF_LEFT, HE_SCAN_K14));
    TEST_ASSERT_EQUAL_INT(POS_L15, merge_key_pos(PKT_HALF_LEFT, HE_SCAN_K15));

    TEST_ASSERT_EQUAL_INT(POS_LT1, merge_key_pos(PKT_HALF_LEFT, HE_SCAN_T1));
    TEST_ASSERT_EQUAL_INT(POS_LT2, merge_key_pos(PKT_HALF_LEFT, HE_SCAN_T2));
    TEST_ASSERT_EQUAL_INT(POS_LT3, merge_key_pos(PKT_HALF_LEFT, HE_SCAN_T3));
}

void test_right_half_keys_map_to_right_positions(void)
{
    TEST_ASSERT_EQUAL_INT(POS_R01, merge_key_pos(PKT_HALF_RIGHT, HE_SCAN_K01));
    TEST_ASSERT_EQUAL_INT(POS_R02, merge_key_pos(PKT_HALF_RIGHT, HE_SCAN_K02));
    TEST_ASSERT_EQUAL_INT(POS_R03, merge_key_pos(PKT_HALF_RIGHT, HE_SCAN_K03));
    TEST_ASSERT_EQUAL_INT(POS_R04, merge_key_pos(PKT_HALF_RIGHT, HE_SCAN_K04));
    TEST_ASSERT_EQUAL_INT(POS_R05, merge_key_pos(PKT_HALF_RIGHT, HE_SCAN_K05));

    TEST_ASSERT_EQUAL_INT(POS_R06, merge_key_pos(PKT_HALF_RIGHT, HE_SCAN_K06));
    TEST_ASSERT_EQUAL_INT(POS_R07, merge_key_pos(PKT_HALF_RIGHT, HE_SCAN_K07));
    TEST_ASSERT_EQUAL_INT(POS_R08, merge_key_pos(PKT_HALF_RIGHT, HE_SCAN_K08));
    TEST_ASSERT_EQUAL_INT(POS_R09, merge_key_pos(PKT_HALF_RIGHT, HE_SCAN_K09));
    TEST_ASSERT_EQUAL_INT(POS_R10, merge_key_pos(PKT_HALF_RIGHT, HE_SCAN_K10));

    TEST_ASSERT_EQUAL_INT(POS_R11, merge_key_pos(PKT_HALF_RIGHT, HE_SCAN_K11));
    TEST_ASSERT_EQUAL_INT(POS_R12, merge_key_pos(PKT_HALF_RIGHT, HE_SCAN_K12));
    TEST_ASSERT_EQUAL_INT(POS_R13, merge_key_pos(PKT_HALF_RIGHT, HE_SCAN_K13));
    TEST_ASSERT_EQUAL_INT(POS_R14, merge_key_pos(PKT_HALF_RIGHT, HE_SCAN_K14));
    TEST_ASSERT_EQUAL_INT(POS_R15, merge_key_pos(PKT_HALF_RIGHT, HE_SCAN_K15));

    TEST_ASSERT_EQUAL_INT(POS_RT1, merge_key_pos(PKT_HALF_RIGHT, HE_SCAN_T1));
    TEST_ASSERT_EQUAL_INT(POS_RT2, merge_key_pos(PKT_HALF_RIGHT, HE_SCAN_T2));
    TEST_ASSERT_EQUAL_INT(POS_RT3, merge_key_pos(PKT_HALF_RIGHT, HE_SCAN_T3));
}

/* merge_read() leaves a position no key maps to unwritten. */
void test_every_position_belongs_to_exactly_one_key(void)
{
    uint8_t keys[KEYMAP_KEYS] = {0};

    for (int half = 0; half < PKT_HALVES; half++) {
        for (uint8_t key = 0; key < PKT_KEY_COUNT; key++) {
            enum keymap_pos pos = merge_key_pos((enum pkt_half)half, key);

            TEST_ASSERT_TRUE(pos < KEYMAP_KEYS);
            keys[pos]++;
        }
    }
    for (int pos = 0; pos < KEYMAP_KEYS; pos++) {
        TEST_ASSERT_EQUAL_UINT8(1, keys[pos]);
    }
}

/* --------------------------------------------------------------------- */
/* Tests: one scan from two halves                                       */
/* --------------------------------------------------------------------- */

void test_before_any_packet_every_key_is_at_rest(void)
{
    uint16_t depth[KEYMAP_KEYS];

    memset(depth, 0xFF, sizeof(depth));
    merge_read(&merge, now_ms, depth);

    assert_half_at_rest(depth, PKT_HALF_LEFT);
    assert_half_at_rest(depth, PKT_HALF_RIGHT);
}

void test_each_half_lands_on_its_own_positions(void)
{
    uint16_t depth[KEYMAP_KEYS];

    put(PKT_HALF_LEFT, 100, now_ms);
    put(PKT_HALF_RIGHT, 200, now_ms);
    merge_read(&merge, now_ms, depth);

    TEST_ASSERT_EQUAL_UINT16(100, depth[POS_L01]);
    TEST_ASSERT_EQUAL_UINT16(105, depth[POS_L06]);
    TEST_ASSERT_EQUAL_UINT16(117, depth[POS_LT3]);
    TEST_ASSERT_EQUAL_UINT16(200, depth[POS_R01]);
    TEST_ASSERT_EQUAL_UINT16(204, depth[POS_R05]);
    TEST_ASSERT_EQUAL_UINT16(217, depth[POS_RT3]);
    assert_half_reads(depth, PKT_HALF_LEFT, 100);
    assert_half_reads(depth, PKT_HALF_RIGHT, 200);
}

void test_a_newer_packet_replaces_the_older_one_of_its_half_only(void)
{
    uint16_t depth[KEYMAP_KEYS];

    put(PKT_HALF_LEFT, 100, now_ms);
    put(PKT_HALF_RIGHT, 200, now_ms);
    put(PKT_HALF_RIGHT, 300, now_ms + 1);
    merge_read(&merge, now_ms + 1, depth);

    assert_half_reads(depth, PKT_HALF_LEFT, 100);
    assert_half_reads(depth, PKT_HALF_RIGHT, 300);
}

void test_init_forgets_what_each_half_sent(void)
{
    uint16_t depth[KEYMAP_KEYS];

    put(PKT_HALF_LEFT, 100, now_ms);
    put(PKT_HALF_RIGHT, 200, now_ms);
    merge_init(&merge);
    merge_read(&merge, now_ms, depth);

    assert_half_at_rest(depth, PKT_HALF_LEFT);
    assert_half_at_rest(depth, PKT_HALF_RIGHT);
}

/* --------------------------------------------------------------------- */
/* Tests: a half that stops sending                                      */
/* --------------------------------------------------------------------- */

void test_a_half_keeps_its_last_depths_up_to_the_timeout(void)
{
    uint16_t depth[KEYMAP_KEYS];

    put(PKT_HALF_RIGHT, 200, now_ms);
    merge_read(&merge, now_ms + MERGE_TIMEOUT_MS, depth);

    assert_half_reads(depth, PKT_HALF_RIGHT, 200);
}

void test_a_half_silent_past_the_timeout_reads_at_rest(void)
{
    uint16_t depth[KEYMAP_KEYS];

    put(PKT_HALF_LEFT, 100, now_ms);
    put(PKT_HALF_RIGHT, 200, now_ms);
    put(PKT_HALF_LEFT, 100, now_ms + MERGE_TIMEOUT_MS + 1);
    merge_read(&merge, now_ms + MERGE_TIMEOUT_MS + 1, depth);

    assert_half_reads(depth, PKT_HALF_LEFT, 100);
    assert_half_at_rest(depth, PKT_HALF_RIGHT);
}

void test_a_silent_half_returns_with_its_next_packet(void)
{
    uint16_t depth[KEYMAP_KEYS];

    put(PKT_HALF_RIGHT, 200, now_ms);
    merge_read(&merge, now_ms + 500, depth);
    put(PKT_HALF_RIGHT, 300, now_ms + 501);
    merge_read(&merge, now_ms + 501, depth);

    assert_half_reads(depth, PKT_HALF_RIGHT, 300);
}

void test_the_timeout_counts_across_a_clock_wrap(void)
{
    const uint32_t before_wrap = UINT32_MAX - 4;
    uint16_t depth[KEYMAP_KEYS];

    put(PKT_HALF_RIGHT, 200, before_wrap);
    merge_read(&merge, before_wrap + MERGE_TIMEOUT_MS, depth);
    assert_half_reads(depth, PKT_HALF_RIGHT, 200);

    merge_read(&merge, before_wrap + MERGE_TIMEOUT_MS + 1, depth);
    assert_half_at_rest(depth, PKT_HALF_RIGHT);
}

/* 2^32 ms later the clock reads what it read when the last packet came. */
void test_a_silent_half_stays_silent_when_the_clock_comes_round_again(void)
{
    uint16_t depth[KEYMAP_KEYS];

    put(PKT_HALF_RIGHT, 200, now_ms);
    merge_read(&merge, now_ms + MERGE_TIMEOUT_MS + 1, depth);
    merge_read(&merge, now_ms, depth);

    assert_half_at_rest(depth, PKT_HALF_RIGHT);
}

/* The UART interrupt can stamp a packet after the scan took its time. */
void test_a_packet_stamped_after_the_scan_is_fresh(void)
{
    uint16_t depth[KEYMAP_KEYS];

    put(PKT_HALF_RIGHT, 200, now_ms + 1);
    merge_read(&merge, now_ms, depth);

    assert_half_reads(depth, PKT_HALF_RIGHT, 200);
}

/* --------------------------------------------------------------------- */
/* Tests: packets in, host reports out                                   */
/* --------------------------------------------------------------------- */

void test_keys_of_both_halves_share_one_report(void)
{
    const struct report_spec expected[] = {{{KC_B}}, {{KC_A, KC_B}}, {{KC_A}}, {{NO_KEY}}};

    right.depth[RIGHT_KEY] = DOWN;
    tick();
    left.depth[LEFT_KEY] = DOWN;
    tick();
    right.depth[RIGHT_KEY] = 0;
    tick();
    left.depth[LEFT_KEY] = 0;
    tick();

    assert_received(expected, LEN(expected));
}

void test_lost_packets_short_of_the_timeout_change_nothing(void)
{
    const struct report_spec expected[] = {{{KC_B}}};

    right.depth[RIGHT_KEY] = DOWN;
    tick();
    for (int ms = 0; ms < MERGE_TIMEOUT_MS; ms++) {
        tick_without_right();
    }
    tick();

    assert_received(expected, LEN(expected));
}

void test_a_key_held_on_a_half_that_goes_silent_comes_up(void)
{
    const struct report_spec held[] = {{{KC_A}}, {{KC_A, KC_B}}};
    const struct report_spec expected[] = {{{KC_A}}, {{KC_A, KC_B}}, {{KC_A}}};

    left.depth[LEFT_KEY] = DOWN;
    right.depth[RIGHT_KEY] = DOWN;
    tick();
    for (int ms = 0; ms < MERGE_TIMEOUT_MS; ms++) {
        tick_without_right();
    }
    assert_received(held, LEN(held));

    tick_without_right();
    assert_received(expected, LEN(expected));

    for (int ms = 0; ms < 1000; ms++) {
        tick_without_right();
    }
    assert_received(expected, LEN(expected));
}

void test_a_key_still_down_when_its_half_returns_goes_down_again(void)
{
    const struct report_spec expected[] = {{{KC_B}}, {{NO_KEY}}, {{KC_B}}};

    right.depth[RIGHT_KEY] = DOWN;
    tick();
    for (int ms = 0; ms <= MERGE_TIMEOUT_MS; ms++) {
        tick_without_right();
    }
    tick();

    assert_received(expected, LEN(expected));
}

/* --------------------------------------------------------------------- */
/* Tests: the fixture                                                    */
/* --------------------------------------------------------------------- */

/* The report tests would drive combos instead of what they name. */
void test_positions_are_in_no_combo(void)
{
    TEST_ASSERT_FALSE(in_a_combo(LEFT_POS));
    TEST_ASSERT_FALSE(in_a_combo(RIGHT_POS));
    TEST_ASSERT_EQUAL_INT(LEFT_POS, merge_key_pos(PKT_HALF_LEFT, LEFT_KEY));
    TEST_ASSERT_EQUAL_INT(RIGHT_POS, merge_key_pos(PKT_HALF_RIGHT, RIGHT_KEY));
}

/* --------------------------------------------------------------------- */
/* Runner                                                                */
/* --------------------------------------------------------------------- */

int main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_left_half_keys_map_to_left_positions);
    RUN_TEST(test_right_half_keys_map_to_right_positions);
    RUN_TEST(test_every_position_belongs_to_exactly_one_key);

    RUN_TEST(test_before_any_packet_every_key_is_at_rest);
    RUN_TEST(test_each_half_lands_on_its_own_positions);
    RUN_TEST(test_a_newer_packet_replaces_the_older_one_of_its_half_only);
    RUN_TEST(test_init_forgets_what_each_half_sent);

    RUN_TEST(test_a_half_keeps_its_last_depths_up_to_the_timeout);
    RUN_TEST(test_a_half_silent_past_the_timeout_reads_at_rest);
    RUN_TEST(test_a_silent_half_returns_with_its_next_packet);
    RUN_TEST(test_the_timeout_counts_across_a_clock_wrap);
    RUN_TEST(test_a_silent_half_stays_silent_when_the_clock_comes_round_again);
    RUN_TEST(test_a_packet_stamped_after_the_scan_is_fresh);

    RUN_TEST(test_keys_of_both_halves_share_one_report);
    RUN_TEST(test_lost_packets_short_of_the_timeout_change_nothing);
    RUN_TEST(test_a_key_held_on_a_half_that_goes_silent_comes_up);
    RUN_TEST(test_a_key_still_down_when_its_half_returns_goes_down_again);

    RUN_TEST(test_positions_are_in_no_combo);

    return UNITY_END();
}
