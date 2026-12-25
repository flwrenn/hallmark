/*
 * Tests for the fake scan: what the firmware types while it stands in
 * for the real one.
 *
 * The typing tests run the chain main.c wires, with the real layout and
 * thresholds: fake_scan_read(), pipeline_scan(), then boot_report_pack()
 * and consumer_report_pack() on every report, and read the result the
 * way a host does.  A change to the base layer of keymap_layers, to the
 * Navigation layer's Mute, or to a threshold that turns a tap into
 * something else, fails here.
 */

#include "boot_report.h"
#include "consumer_report.h"
#include "fake_scan.h"
#include "he_scan.h"
#include "merge.h"
#include "packet.h"
#include "pipeline.h"
#include "unity.h"

#include <stdbool.h>
#include <string.h>

#define TYPED_TEXT "hallmark "

/* Mute (HID Usage Tables, consumer page 0x0C). */
#define HID_CONSUMER_MUTE 0x00E2

/* What a host sees of the mute check in one period: Mute down and up, twice. */
#define MUTE_CHANGES HID_CONSUMER_MUTE, 0, HID_CONSUMER_MUTE, 0

/* From one Mute press to the next. */
#define MUTE_GAP_MS 500

#define KEYS_OFFSET 2

#define LEN(a) (sizeof(a) / sizeof((a)[0]))

static struct pipeline_state pl;

/* The host's side: the last report it received, and what that typed so far. */
static uint8_t host_report[BOOT_REPORT_SIZE];
static char typed[64];
static size_t typed_len;
static bool modifier_seen;

/*
 * The host's side of the consumer control: the usage it last received,
 * each change of it in order, and when the scan that changed it ran.
 */
static uint16_t host_consumer;
static uint16_t consumer_changes[16];
static uint32_t consumer_change_ms[16];
static size_t consumer_changes_len;
static uint32_t scan_ms;

/* --------------------------------------------------------------------- */
/* Helpers                                                               */
/* --------------------------------------------------------------------- */

static char char_of(uint8_t usage)
{
    if (usage >= KC_A && usage <= KC_Z) {
        return (char)('a' + (usage - KC_A));
    }
    return usage == KC_SPC ? ' ' : '?';
}

static bool has_key(const uint8_t report[BOOT_REPORT_SIZE], uint8_t usage)
{
    return memchr(&report[KEYS_OFFSET], usage, BOOT_REPORT_KEYS) != NULL;
}

static void host_receive_consumer(const struct keymap_held *held)
{
    uint8_t report[CONSUMER_REPORT_SIZE];

    consumer_report_pack(held, report);

    uint16_t usage = (uint16_t)(report[0] | (report[1] << 8));

    if (usage == host_consumer) {
        return;
    }
    TEST_ASSERT_TRUE(consumer_changes_len < LEN(consumer_changes));
    consumer_changes[consumer_changes_len] = usage;
    consumer_change_ms[consumer_changes_len] = scan_ms;
    consumer_changes_len++;
    host_consumer = usage;
}

/* A host types a key when a report holds a usage the report before did not. */
static void host_receive(const struct keymap_held *held)
{
    uint8_t report[BOOT_REPORT_SIZE];

    boot_report_pack(held, report);
    modifier_seen = modifier_seen || report[0] != 0;
    for (int i = KEYS_OFFSET; i < BOOT_REPORT_SIZE; i++) {
        if (report[i] != 0 && !has_key(host_report, report[i])) {
            TEST_ASSERT_TRUE(typed_len < LEN(typed) - 1);
            typed[typed_len++] = char_of(report[i]);
        }
    }
    memcpy(host_report, report, BOOT_REPORT_SIZE);
    host_receive_consumer(held);
}

static void run_for_ms(enum fake_scan_script script, uint32_t duration_ms,
                       uint32_t scan_interval_ms)
{
    uint16_t raw[KEYMAP_KEYS];

    for (scan_ms = 0; scan_ms < duration_ms; scan_ms += scan_interval_ms) {
        fake_scan_read(script, scan_ms, raw);
        pipeline_scan(&pl, raw, scan_ms, host_receive);
    }
}

/*
 * Two bare boards: the half plays script, the central's own half rests,
 * and the merge joins their frames as central_scan() does.
 */
static void run_two_halves_for_ms(enum fake_scan_script script, enum pkt_half half,
                                  enum he_scan_averaging averaging, uint32_t duration_ms)
{
    const enum pkt_half central = half == PKT_HALF_LEFT ? PKT_HALF_RIGHT : PKT_HALF_LEFT;
    struct he_scan_config cfg = he_scan_default_config;
    int16_t samples[HE_SCAN_FRAME_SAMPLES_MAX];
    uint16_t depth[KEYMAP_KEYS];
    struct he_scan scans[PKT_HALVES];
    struct he_scan_result result;
    struct pkt_frame frame;
    struct merge merge;

    cfg.averaging = averaging;
    merge_init(&merge);
    he_scan_init(&scans[half], &cfg);
    he_scan_init(&scans[central], &cfg);
    for (scan_ms = 0; scan_ms < duration_ms; scan_ms++) {
        fake_scan_samples(script, scan_ms, half, &scans[half].plan, samples);
        he_scan_update(&scans[half], samples, &result);
        he_scan_frame(&result, half, &frame);
        merge_put(&merge, &frame, scan_ms);
        fake_scan_samples(FAKE_SCAN_AT_REST, scan_ms, central, &scans[central].plan, samples);
        he_scan_update(&scans[central], samples, &result);
        he_scan_frame(&result, central, &frame);
        merge_put(&merge, &frame, scan_ms);
        merge_read(&merge, scan_ms, depth);
        pipeline_scan_depth(&pl, depth, scan_ms, host_receive);
    }
}

static void assert_nothing_held(void)
{
    const uint8_t all_up[BOOT_REPORT_SIZE] = {0};

    TEST_ASSERT_EQUAL_HEX8_ARRAY(all_up, host_report, BOOT_REPORT_SIZE);
    TEST_ASSERT_EQUAL_HEX16(0, host_consumer);
}

static void assert_consumer_changes(const uint16_t *expected, size_t expected_len)
{
    TEST_ASSERT_EQUAL_size_t(expected_len, consumer_changes_len);
    TEST_ASSERT_EQUAL_HEX16_ARRAY(expected, consumer_changes, expected_len);
}

void setUp(void)
{
    pipeline_init(&pl, keymap_layers);
    memset(host_report, 0, sizeof(host_report));
    memset(typed, 0, sizeof(typed));
    typed_len = 0;
    modifier_seen = false;
    host_consumer = 0;
    memset(consumer_changes, 0, sizeof(consumer_changes));
    consumer_changes_len = 0;
}

void tearDown(void)
{
}

/* --------------------------------------------------------------------- */
/* Tests                                                                 */
/* --------------------------------------------------------------------- */

void test_nothing_is_typed_during_the_lead_in(void)
{
    run_for_ms(FAKE_SCAN_TYPING, FAKE_SCAN_LEAD_IN_MS, 1);
    TEST_ASSERT_EQUAL_STRING("", typed);
}

void test_one_period_types_the_text_once(void)
{
    run_for_ms(FAKE_SCAN_TYPING, FAKE_SCAN_PERIOD_MS, 1);
    TEST_ASSERT_EQUAL_STRING(TYPED_TEXT, typed);
    assert_nothing_held();
}

void test_no_tap_holds_a_modifier(void)
{
    run_for_ms(FAKE_SCAN_TYPING, FAKE_SCAN_PERIOD_MS, 1);
    TEST_ASSERT_FALSE(modifier_seen);
}

void test_every_period_types_the_text_again(void)
{
    run_for_ms(FAKE_SCAN_TYPING, 3 * FAKE_SCAN_PERIOD_MS, 1);
    TEST_ASSERT_EQUAL_STRING(TYPED_TEXT TYPED_TEXT TYPED_TEXT, typed);
    assert_nothing_held();
}

/* The scan loop sleeps a millisecond a scan, so it runs slower than 1 kHz. */
void test_a_slower_scan_types_the_same_text(void)
{
    const uint32_t scan_interval_ms[] = {2, 3, 5};

    for (size_t i = 0; i < LEN(scan_interval_ms); i++) {
        setUp();
        run_for_ms(FAKE_SCAN_TYPING, FAKE_SCAN_PERIOD_MS, scan_interval_ms[i]);
        TEST_ASSERT_EQUAL_STRING(TYPED_TEXT, typed);
        assert_nothing_held();
    }
}

void test_typing_alone_sends_no_consumer_usage(void)
{
    run_for_ms(FAKE_SCAN_TYPING, 3 * FAKE_SCAN_PERIOD_MS, 1);
    TEST_ASSERT_EQUAL_size_t(0, consumer_changes_len);
}

void test_the_mute_check_types_the_same_text(void)
{
    run_for_ms(FAKE_SCAN_TYPING_AND_MUTE, 3 * FAKE_SCAN_PERIOD_MS, 1);
    TEST_ASSERT_EQUAL_STRING(TYPED_TEXT TYPED_TEXT TYPED_TEXT, typed);
    TEST_ASSERT_FALSE(modifier_seen);
    assert_nothing_held();
}

void test_the_mute_check_taps_mute_twice_every_period(void)
{
    const uint16_t expected[] = {MUTE_CHANGES, MUTE_CHANGES, MUTE_CHANGES};

    run_for_ms(FAKE_SCAN_TYPING_AND_MUTE, 3 * FAKE_SCAN_PERIOD_MS, 1);
    assert_consumer_changes(expected, LEN(expected));
}

/* Long enough apart to see the host's mute indicator go on and off. */
void test_the_two_mute_presses_are_half_a_second_apart(void)
{
    run_for_ms(FAKE_SCAN_TYPING_AND_MUTE, FAKE_SCAN_PERIOD_MS, 1);
    TEST_ASSERT_EQUAL_size_t(4, consumer_changes_len);
    TEST_ASSERT_EQUAL_UINT32(MUTE_GAP_MS, consumer_change_ms[2] - consumer_change_ms[0]);
}

void test_a_slower_scan_runs_the_same_mute_check(void)
{
    const uint32_t scan_interval_ms[] = {2, 3, 5};
    const uint16_t expected[] = {MUTE_CHANGES};

    for (size_t i = 0; i < LEN(scan_interval_ms); i++) {
        setUp();
        run_for_ms(FAKE_SCAN_TYPING_AND_MUTE, FAKE_SCAN_PERIOD_MS, scan_interval_ms[i]);
        TEST_ASSERT_EQUAL_STRING(TYPED_TEXT, typed);
        TEST_ASSERT_FALSE(modifier_seen);
        assert_nothing_held();
        assert_consumer_changes(expected, LEN(expected));
    }
}

void test_keys_rest_at_readings_of_their_own(void)
{
    uint16_t raw[KEYMAP_KEYS];

    fake_scan_read(FAKE_SCAN_TYPING, 0, raw);
    for (int pos = 1; pos < KEYMAP_KEYS; pos++) {
        TEST_ASSERT_NOT_EQUAL_UINT16(raw[pos - 1], raw[pos]);
    }
}

/* --------------------------------------------------------------------- */

void test_the_right_half_alone_types_hello(void)
{
    run_two_halves_for_ms(FAKE_SCAN_TYPING_RIGHT, PKT_HALF_RIGHT, HE_SCAN_AVG_BURST,
                          2 * FAKE_SCAN_PERIOD_MS);

    TEST_ASSERT_EQUAL_STRING("hellohello", typed);
    TEST_ASSERT_FALSE(modifier_seen);
    assert_nothing_held();
}

void test_the_left_half_alone_types_draft(void)
{
    run_two_halves_for_ms(FAKE_SCAN_TYPING_LEFT, PKT_HALF_LEFT, HE_SCAN_AVG_SOFTWARE,
                          2 * FAKE_SCAN_PERIOD_MS);

    TEST_ASSERT_EQUAL_STRING("draftdraft", typed);
    TEST_ASSERT_FALSE(modifier_seen);
    assert_nothing_held();
}

int main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_nothing_is_typed_during_the_lead_in);
    RUN_TEST(test_one_period_types_the_text_once);
    RUN_TEST(test_no_tap_holds_a_modifier);
    RUN_TEST(test_every_period_types_the_text_again);
    RUN_TEST(test_a_slower_scan_types_the_same_text);

    RUN_TEST(test_typing_alone_sends_no_consumer_usage);
    RUN_TEST(test_the_mute_check_types_the_same_text);
    RUN_TEST(test_the_mute_check_taps_mute_twice_every_period);
    RUN_TEST(test_the_two_mute_presses_are_half_a_second_apart);
    RUN_TEST(test_a_slower_scan_runs_the_same_mute_check);

    RUN_TEST(test_keys_rest_at_readings_of_their_own);
    RUN_TEST(test_the_right_half_alone_types_hello);
    RUN_TEST(test_the_left_half_alone_types_draft);

    return UNITY_END();
}
