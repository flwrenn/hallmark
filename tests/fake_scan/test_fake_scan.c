/*
 * Tests for the fake scan: what the firmware types while it stands in
 * for the real one.
 *
 * The typing tests run the chain main.c wires, with the real layout and
 * thresholds: fake_scan_read(), pipeline_scan(), then boot_report_pack()
 * on every report, and read the result the way a host does.  A change
 * to the base layer of keymap_layers, or to a threshold that turns a tap
 * into something else, fails here.
 */

#include "boot_report.h"
#include "fake_scan.h"
#include "pipeline.h"
#include "unity.h"

#include <stdbool.h>
#include <string.h>

#define TYPED_TEXT "hallmark "

#define KEYS_OFFSET 2

#define LEN(a) (sizeof(a) / sizeof((a)[0]))

static struct pipeline_state pl;

/* The host's side: the last report it received, and what that typed so far. */
static uint8_t host_report[BOOT_REPORT_SIZE];
static char typed[64];
static size_t typed_len;
static bool modifier_seen;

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
}

static void run_for_ms(uint32_t duration_ms, uint32_t scan_interval_ms)
{
    uint16_t raw[KEYMAP_KEYS];

    for (uint32_t now_ms = 0; now_ms < duration_ms; now_ms += scan_interval_ms) {
        fake_scan_read(now_ms, raw);
        pipeline_scan(&pl, raw, now_ms, host_receive);
    }
}

static void assert_nothing_held(void)
{
    const uint8_t all_up[BOOT_REPORT_SIZE] = {0};

    TEST_ASSERT_EQUAL_HEX8_ARRAY(all_up, host_report, BOOT_REPORT_SIZE);
}

void setUp(void)
{
    pipeline_init(&pl, keymap_layers);
    memset(host_report, 0, sizeof(host_report));
    memset(typed, 0, sizeof(typed));
    typed_len = 0;
    modifier_seen = false;
}

void tearDown(void)
{
}

/* --------------------------------------------------------------------- */
/* Tests                                                                 */
/* --------------------------------------------------------------------- */

void test_nothing_is_typed_during_the_lead_in(void)
{
    run_for_ms(FAKE_SCAN_LEAD_IN_MS, 1);
    TEST_ASSERT_EQUAL_STRING("", typed);
}

void test_one_period_types_the_text_once(void)
{
    run_for_ms(FAKE_SCAN_PERIOD_MS, 1);
    TEST_ASSERT_EQUAL_STRING(TYPED_TEXT, typed);
    assert_nothing_held();
}

void test_no_tap_holds_a_modifier(void)
{
    run_for_ms(FAKE_SCAN_PERIOD_MS, 1);
    TEST_ASSERT_FALSE(modifier_seen);
}

void test_every_period_types_the_text_again(void)
{
    run_for_ms(3 * FAKE_SCAN_PERIOD_MS, 1);
    TEST_ASSERT_EQUAL_STRING(TYPED_TEXT TYPED_TEXT TYPED_TEXT, typed);
    assert_nothing_held();
}

/* The scan loop sleeps a millisecond a scan, so it runs slower than 1 kHz. */
void test_a_slower_scan_types_the_same_text(void)
{
    const uint32_t scan_interval_ms[] = {2, 3, 5};

    for (size_t i = 0; i < LEN(scan_interval_ms); i++) {
        setUp();
        run_for_ms(FAKE_SCAN_PERIOD_MS, scan_interval_ms[i]);
        TEST_ASSERT_EQUAL_STRING(TYPED_TEXT, typed);
        assert_nothing_held();
    }
}

void test_keys_rest_at_readings_of_their_own(void)
{
    uint16_t raw[KEYMAP_KEYS];

    fake_scan_read(0, raw);
    for (int pos = 1; pos < KEYMAP_KEYS; pos++) {
        TEST_ASSERT_NOT_EQUAL_UINT16(raw[pos - 1], raw[pos]);
    }
}

/* --------------------------------------------------------------------- */

int main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_nothing_is_typed_during_the_lead_in);
    RUN_TEST(test_one_period_types_the_text_once);
    RUN_TEST(test_no_tap_holds_a_modifier);
    RUN_TEST(test_every_period_types_the_text_again);
    RUN_TEST(test_a_slower_scan_types_the_same_text);
    RUN_TEST(test_keys_rest_at_readings_of_their_own);

    return UNITY_END();
}
