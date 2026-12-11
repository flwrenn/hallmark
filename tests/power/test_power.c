/*
 * Unit tests for the Power Manager.  One half's scans go in, and its
 * state and scan period come out.  A VDDHDIV5 sample goes in, and
 * millivolts come out.  The time goes in, and whether a battery reading
 * is due comes out.
 *
 * The policy tests run on cfg, a fixture with short timeouts and its own
 * wake depth, so they do not move when a bench changes
 * power_default_config.  The tests of the default settings check only
 * how those settings relate to each other and to the modules around them.
 */

#include "he_scan.h"
#include "merge.h"
#include "pipeline.h"
#include "power.h"
#include "unity.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* --------------------------------------------------------------------- */
/* Fixture                                                               */
/* --------------------------------------------------------------------- */

#define WAKE             50
#define IDLE_AFTER_MS    100
#define SLEEP_AFTER_MS   1000
#define BATTERY_EVERY_MS 300

#define T0  1000
#define KEY HE_SCAN_K08

static const struct power_config cfg = {
        .wake_depth = WAKE,
        .idle_after_ms = IDLE_AFTER_MS,
        .sleep_after_ms = SLEEP_AFTER_MS,
        .period_us = {[POWER_ACTIVE] = 1000, [POWER_IDLE] = 5000, [POWER_SLEEP] = 20000},
        .battery_every_ms = BATTERY_EVERY_MS,
};

static struct power power;
static uint16_t depth[HE_SCAN_KEYS];

/* --------------------------------------------------------------------- */
/* Helpers                                                               */
/* --------------------------------------------------------------------- */

/* A scan on battery with every key at rest. */
static enum power_state quiet_at(uint32_t now_ms)
{
    memset(depth, 0, sizeof(depth));
    return power_update(&power, depth, false, now_ms);
}

/* A scan on battery with one key at key_depth and the others at rest. */
static enum power_state key_at(uint32_t now_ms, uint16_t key_depth)
{
    memset(depth, 0, sizeof(depth));
    depth[KEY] = key_depth;
    return power_update(&power, depth, false, now_ms);
}

/* A scan on USB power with every key at rest. */
static enum power_state external_at(uint32_t now_ms)
{
    memset(depth, 0, sizeof(depth));
    return power_update(&power, depth, true, now_ms);
}

void setUp(void)
{
    power_init(&power, &cfg, T0);
    memset(depth, 0, sizeof(depth));
}

void tearDown(void)
{
}

/* --------------------------------------------------------------------- */
/* Tests: activity                                                       */
/* --------------------------------------------------------------------- */

void test_starts_active(void)
{
    TEST_ASSERT_EQUAL_UINT32(1000, power_period_us(&power));
    TEST_ASSERT_EQUAL_INT(POWER_ACTIVE, quiet_at(T0));
}

void test_a_key_at_the_wake_depth_holds_active(void)
{
    for (uint32_t i = 1; i <= 30; i++) {
        TEST_ASSERT_EQUAL_INT(POWER_ACTIVE, key_at(T0 + i * IDLE_AFTER_MS, WAKE));
    }
}

void test_a_key_past_the_wake_depth_is_activity(void)
{
    TEST_ASSERT_EQUAL_INT(POWER_ACTIVE, key_at(T0 + IDLE_AFTER_MS, WAKE + 1));
    TEST_ASSERT_EQUAL_INT(POWER_ACTIVE, key_at(T0 + 2 * IDLE_AFTER_MS, UINT16_MAX));
}

void test_every_key_one_count_below_the_wake_depth_is_not_activity(void)
{
    for (int key = 0; key < HE_SCAN_KEYS; key++) {
        depth[key] = WAKE - 1;
    }

    TEST_ASSERT_EQUAL_INT(POWER_IDLE, power_update(&power, depth, false, T0 + IDLE_AFTER_MS));
}

void test_each_key_is_activity_on_its_own(void)
{
    for (int key = 0; key < HE_SCAN_KEYS; key++) {
        power_init(&power, &cfg, T0);
        memset(depth, 0, sizeof(depth));
        depth[key] = WAKE;

        TEST_ASSERT_EQUAL_INT(POWER_ACTIVE, power_update(&power, depth, false, T0 + IDLE_AFTER_MS));
    }
}

/* --------------------------------------------------------------------- */
/* Tests: timeouts                                                       */
/* --------------------------------------------------------------------- */

void test_active_becomes_idle_at_idle_after_ms_and_not_before(void)
{
    TEST_ASSERT_EQUAL_INT(POWER_ACTIVE, quiet_at(T0 + IDLE_AFTER_MS - 1));
    TEST_ASSERT_EQUAL_INT(POWER_IDLE, quiet_at(T0 + IDLE_AFTER_MS));
}

/* IDLE begins at pressed + IDLE_AFTER_MS.  SLEEP does not count from there. */
void test_idle_becomes_sleep_at_sleep_after_ms_from_the_last_activity(void)
{
    const uint32_t pressed = T0 + 40;

    TEST_ASSERT_EQUAL_INT(POWER_ACTIVE, key_at(pressed, WAKE));
    TEST_ASSERT_EQUAL_INT(POWER_IDLE, quiet_at(pressed + IDLE_AFTER_MS));
    TEST_ASSERT_EQUAL_INT(POWER_IDLE, quiet_at(pressed + SLEEP_AFTER_MS - 1));
    TEST_ASSERT_EQUAL_INT(POWER_SLEEP, quiet_at(pressed + SLEEP_AFTER_MS));
}

/* A loop that stalled past both timeouts has one call to catch up in. */
void test_one_call_past_both_timeouts_goes_from_active_to_sleep(void)
{
    TEST_ASSERT_EQUAL_INT(POWER_SLEEP, quiet_at(T0 + SLEEP_AFTER_MS));
}

void test_a_sleep_timeout_equal_to_the_idle_timeout_skips_idle(void)
{
    const struct power_config no_idle = {
            .wake_depth = WAKE,
            .idle_after_ms = IDLE_AFTER_MS,
            .sleep_after_ms = IDLE_AFTER_MS,
            .period_us = {1000, 5000, 20000},
    };

    power_init(&power, &no_idle, T0);

    TEST_ASSERT_EQUAL_INT(POWER_ACTIVE, quiet_at(T0 + IDLE_AFTER_MS - 1));
    TEST_ASSERT_EQUAL_INT(POWER_SLEEP, quiet_at(T0 + IDLE_AFTER_MS));
}

/* SLEEP is due at its own timeout, and does not wait for the idle timeout. */
void test_a_sleep_timeout_below_the_idle_timeout_sleeps_at_the_sleep_timeout(void)
{
    const struct power_config no_idle = {
            .wake_depth = WAKE,
            .idle_after_ms = IDLE_AFTER_MS,
            .sleep_after_ms = IDLE_AFTER_MS / 2,
            .period_us = {1000, 5000, 20000},
    };

    power_init(&power, &no_idle, T0);

    TEST_ASSERT_EQUAL_INT(POWER_ACTIVE, quiet_at(T0 + IDLE_AFTER_MS / 2 - 1));
    TEST_ASSERT_EQUAL_INT(POWER_SLEEP, quiet_at(T0 + IDLE_AFTER_MS / 2));
    TEST_ASSERT_EQUAL_INT(POWER_SLEEP, quiet_at(T0 + IDLE_AFTER_MS));
}

void test_init_restarts_in_active_with_the_quiet_time_at_now(void)
{
    const uint32_t restarted = T0 + 5 * SLEEP_AFTER_MS;

    quiet_at(T0 + IDLE_AFTER_MS);
    quiet_at(T0 + SLEEP_AFTER_MS);
    power_init(&power, &cfg, restarted);

    TEST_ASSERT_EQUAL_INT(POWER_ACTIVE, quiet_at(restarted + IDLE_AFTER_MS - 1));
    TEST_ASSERT_EQUAL_INT(POWER_IDLE, quiet_at(restarted + IDLE_AFTER_MS));
}

/* --------------------------------------------------------------------- */
/* Tests: waking                                                         */
/* --------------------------------------------------------------------- */

void test_activity_in_idle_returns_active_on_that_call_and_restarts_the_quiet_time(void)
{
    const uint32_t pressed = T0 + IDLE_AFTER_MS + 30;

    TEST_ASSERT_EQUAL_INT(POWER_IDLE, quiet_at(T0 + IDLE_AFTER_MS));
    TEST_ASSERT_EQUAL_INT(POWER_ACTIVE, key_at(pressed, WAKE));

    TEST_ASSERT_EQUAL_INT(POWER_ACTIVE, quiet_at(pressed + IDLE_AFTER_MS - 1));
    TEST_ASSERT_EQUAL_INT(POWER_IDLE, quiet_at(pressed + IDLE_AFTER_MS));
    TEST_ASSERT_EQUAL_INT(POWER_IDLE, quiet_at(pressed + SLEEP_AFTER_MS - 1));
    TEST_ASSERT_EQUAL_INT(POWER_SLEEP, quiet_at(pressed + SLEEP_AFTER_MS));
}

void test_activity_in_sleep_returns_active_on_that_call_and_restarts_the_quiet_time(void)
{
    const uint32_t pressed = T0 + SLEEP_AFTER_MS + 700;

    quiet_at(T0 + IDLE_AFTER_MS);
    TEST_ASSERT_EQUAL_INT(POWER_SLEEP, quiet_at(T0 + SLEEP_AFTER_MS));
    TEST_ASSERT_EQUAL_INT(POWER_ACTIVE, key_at(pressed, WAKE));

    TEST_ASSERT_EQUAL_INT(POWER_ACTIVE, quiet_at(pressed + IDLE_AFTER_MS - 1));
    TEST_ASSERT_EQUAL_INT(POWER_IDLE, quiet_at(pressed + IDLE_AFTER_MS));
    TEST_ASSERT_EQUAL_INT(POWER_IDLE, quiet_at(pressed + SLEEP_AFTER_MS - 1));
    TEST_ASSERT_EQUAL_INT(POWER_SLEEP, quiet_at(pressed + SLEEP_AFTER_MS));
}

/* --------------------------------------------------------------------- */
/* Tests: external power                                                 */
/* --------------------------------------------------------------------- */

void test_external_power_holds_active_for_any_quiet_time(void)
{
    TEST_ASSERT_EQUAL_INT(POWER_ACTIVE, external_at(T0 + IDLE_AFTER_MS));
    TEST_ASSERT_EQUAL_INT(POWER_ACTIVE, external_at(T0 + SLEEP_AFTER_MS));
    TEST_ASSERT_EQUAL_INT(POWER_ACTIVE, external_at(T0 + 100 * SLEEP_AFTER_MS));
    TEST_ASSERT_EQUAL_INT(POWER_ACTIVE, external_at(T0 + 0x80000000u));
    TEST_ASSERT_EQUAL_INT(POWER_ACTIVE, external_at(T0 + 0xFFFFFFFFu));
}

/* The quiet time counts from the last scan that still had external power. */
void test_the_quiet_time_starts_when_external_power_goes(void)
{
    const uint32_t unplugged = T0 + 7 * SLEEP_AFTER_MS;

    TEST_ASSERT_EQUAL_INT(POWER_ACTIVE, external_at(unplugged));

    TEST_ASSERT_EQUAL_INT(POWER_ACTIVE, quiet_at(unplugged + IDLE_AFTER_MS - 1));
    TEST_ASSERT_EQUAL_INT(POWER_IDLE, quiet_at(unplugged + IDLE_AFTER_MS));
    TEST_ASSERT_EQUAL_INT(POWER_IDLE, quiet_at(unplugged + SLEEP_AFTER_MS - 1));
    TEST_ASSERT_EQUAL_INT(POWER_SLEEP, quiet_at(unplugged + SLEEP_AFTER_MS));
}

void test_external_power_wakes_a_sleeping_half(void)
{
    quiet_at(T0 + IDLE_AFTER_MS);
    TEST_ASSERT_EQUAL_INT(POWER_SLEEP, quiet_at(T0 + SLEEP_AFTER_MS));

    TEST_ASSERT_EQUAL_INT(POWER_ACTIVE, external_at(T0 + SLEEP_AFTER_MS + 20));
}

/* --------------------------------------------------------------------- */
/* Tests: the clock wraps                                                */
/* --------------------------------------------------------------------- */

void test_the_timeouts_count_across_a_clock_wrap(void)
{
    const uint32_t before_wrap = UINT32_MAX - 4;

    power_init(&power, &cfg, before_wrap);

    TEST_ASSERT_EQUAL_INT(POWER_ACTIVE, quiet_at(before_wrap + IDLE_AFTER_MS - 1));
    TEST_ASSERT_EQUAL_INT(POWER_IDLE, quiet_at(before_wrap + IDLE_AFTER_MS));
    TEST_ASSERT_EQUAL_INT(POWER_IDLE, quiet_at(before_wrap + SLEEP_AFTER_MS - 1));
    TEST_ASSERT_EQUAL_INT(POWER_SLEEP, quiet_at(before_wrap + SLEEP_AFTER_MS));
}

/*
 * 2^32 ms after the last activity the clock reads what it read then, and
 * for IDLE_AFTER_MS after that the stamp looks fresh.  The steps of 2^28 ms
 * go round the clock two and a half times.
 */
void test_sleep_survives_the_clock_coming_round_again(void)
{
    quiet_at(T0 + IDLE_AFTER_MS);
    TEST_ASSERT_EQUAL_INT(POWER_SLEEP, quiet_at(T0 + SLEEP_AFTER_MS));

    TEST_ASSERT_EQUAL_INT(POWER_SLEEP, quiet_at(T0 - 1));
    TEST_ASSERT_EQUAL_INT(POWER_SLEEP, quiet_at(T0));
    TEST_ASSERT_EQUAL_INT(POWER_SLEEP, quiet_at(T0 + IDLE_AFTER_MS - 1));
    TEST_ASSERT_EQUAL_INT(POWER_SLEEP, quiet_at(T0 + IDLE_AFTER_MS));
    TEST_ASSERT_EQUAL_INT(POWER_SLEEP, quiet_at(T0 + SLEEP_AFTER_MS));
    for (uint32_t i = 1; i <= 40; i++) {
        TEST_ASSERT_EQUAL_INT(POWER_SLEEP, quiet_at(T0 + i * 0x10000000u));
    }
}

/* --------------------------------------------------------------------- */
/* Tests: scan period                                                    */
/* --------------------------------------------------------------------- */

void test_the_period_is_the_one_of_the_current_state(void)
{
    TEST_ASSERT_EQUAL_INT(POWER_ACTIVE, quiet_at(T0));
    TEST_ASSERT_EQUAL_UINT32(1000, power_period_us(&power));

    TEST_ASSERT_EQUAL_INT(POWER_IDLE, quiet_at(T0 + IDLE_AFTER_MS));
    TEST_ASSERT_EQUAL_UINT32(5000, power_period_us(&power));

    TEST_ASSERT_EQUAL_INT(POWER_SLEEP, quiet_at(T0 + SLEEP_AFTER_MS));
    TEST_ASSERT_EQUAL_UINT32(20000, power_period_us(&power));

    TEST_ASSERT_EQUAL_INT(POWER_ACTIVE, key_at(T0 + SLEEP_AFTER_MS + 20, WAKE));
    TEST_ASSERT_EQUAL_UINT32(1000, power_period_us(&power));
}

/* --------------------------------------------------------------------- */
/* Tests: default settings                                               */
/* --------------------------------------------------------------------- */

void test_default_timeouts_put_sleep_after_idle(void)
{
    TEST_ASSERT_TRUE(power_default_config.sleep_after_ms > power_default_config.idle_after_ms);
}

void test_default_periods_grow_from_active_to_sleep(void)
{
    const uint32_t *period_us = power_default_config.period_us;

    TEST_ASSERT_EQUAL_UINT32(1000, period_us[POWER_ACTIVE]);
    TEST_ASSERT_TRUE(period_us[POWER_IDLE] > period_us[POWER_ACTIVE]);
    TEST_ASSERT_TRUE(period_us[POWER_SLEEP] > period_us[POWER_IDLE]);
}

/* A key the Pipeline holds down is past the release depth, so it is activity. */
void test_default_wake_depth_is_at_or_below_the_release_depth(void)
{
    TEST_ASSERT_TRUE(power_default_config.wake_depth <= PIPELINE_RELEASE_ADC);
}

/* Calibration treats a reading inside the rest band as a key at rest. */
void test_default_wake_depth_is_above_the_rest_band(void)
{
    TEST_ASSERT_TRUE(power_default_config.wake_depth > he_scan_default_config.cal.rest_band);
}

/* Merge has dropped a packet from before the quiet time when the half slows. */
void test_default_timeouts_are_above_the_merge_timeout(void)
{
    TEST_ASSERT_TRUE(power_default_config.idle_after_ms > MERGE_TIMEOUT_MS);
    TEST_ASSERT_TRUE(power_default_config.sleep_after_ms > MERGE_TIMEOUT_MS);
}

/* --------------------------------------------------------------------- */
/* Tests: battery                                                        */
/*                                                                       */
/* VDDH in mV = sample * 6000 / 4096, rounded to the nearest millivolt.  */
/* --------------------------------------------------------------------- */

void test_a_zero_sample_is_zero_millivolts(void)
{
    TEST_ASSERT_EQUAL_UINT16(0, power_battery_reading(0, false).mv);
}

void test_a_negative_sample_is_zero_millivolts(void)
{
    TEST_ASSERT_EQUAL_UINT16(0, power_battery_reading(-1, false).mv);
    TEST_ASSERT_EQUAL_UINT16(0, power_battery_reading(-40, false).mv);
    TEST_ASSERT_EQUAL_UINT16(0, power_battery_reading(INT16_MIN, false).mv);
}

/* 4095 * 6000 / 4096 = 5998.54. */
void test_the_largest_sample_is_5999_millivolts(void)
{
    TEST_ASSERT_EQUAL_UINT16(5999, power_battery_reading(4095, false).mv);
}

void test_a_sample_above_the_largest_reads_as_the_largest(void)
{
    TEST_ASSERT_EQUAL_UINT16(5999, power_battery_reading(4096, false).mv);
    TEST_ASSERT_EQUAL_UINT16(5999, power_battery_reading(INT16_MAX, false).mv);
}

/* 1 * 6000 / 4096 = 1.46, 2 * 6000 / 4096 = 2.93, 3 * 6000 / 4096 = 4.39. */
void test_millivolts_round_to_the_nearest(void)
{
    TEST_ASSERT_EQUAL_UINT16(1, power_battery_reading(1, false).mv);
    TEST_ASSERT_EQUAL_UINT16(3, power_battery_reading(2, false).mv);
    TEST_ASSERT_EQUAL_UINT16(4, power_battery_reading(3, false).mv);
}

/*
 * A full cell.  4200 mV is 4200 * 4096 / 6000 = 2867.2 counts, and the
 * SAADC returns whole counts.  2867 * 6000 / 4096 = 4199.71, which is
 * within a millivolt and rounds to 4200.
 */
void test_the_sample_nearest_a_full_cell_reads_4200_millivolts(void)
{
    TEST_ASSERT_EQUAL_UINT16(4200, power_battery_reading(2867, false).mv);
}

/* VDDH follows USB on external power.  mv still holds it. */
void test_a_reading_is_valid_only_on_battery_and_keeps_its_millivolts(void)
{
    struct power_battery battery = power_battery_reading(2867, false);
    struct power_battery external = power_battery_reading(2867, true);

    TEST_ASSERT_TRUE(battery.valid);
    TEST_ASSERT_FALSE(external.valid);
    TEST_ASSERT_EQUAL_UINT16(4200, external.mv);
}

/* --------------------------------------------------------------------- */
/* Tests: when a battery reading is due                                  */
/* --------------------------------------------------------------------- */

void test_the_next_reading_is_due_battery_every_ms_after_the_last_and_not_before(void)
{
    TEST_ASSERT_TRUE(power_battery_due(&power, false, T0));

    TEST_ASSERT_FALSE(power_battery_due(&power, false, T0 + 1));
    TEST_ASSERT_FALSE(power_battery_due(&power, false, T0 + BATTERY_EVERY_MS - 1));
    TEST_ASSERT_TRUE(power_battery_due(&power, false, T0 + BATTERY_EVERY_MS));
    TEST_ASSERT_FALSE(power_battery_due(&power, false, T0 + BATTERY_EVERY_MS + 1));
}

void test_a_reading_that_comes_late_restarts_the_period_from_itself(void)
{
    TEST_ASSERT_TRUE(power_battery_due(&power, false, T0));
    TEST_ASSERT_TRUE(power_battery_due(&power, false, T0 + BATTERY_EVERY_MS + 70));

    TEST_ASSERT_FALSE(power_battery_due(&power, false, T0 + 2 * BATTERY_EVERY_MS + 69));
    TEST_ASSERT_TRUE(power_battery_due(&power, false, T0 + 2 * BATTERY_EVERY_MS + 70));
}

void test_no_reading_is_due_on_usb_power(void)
{
    TEST_ASSERT_FALSE(power_battery_due(&power, true, T0));
    TEST_ASSERT_FALSE(power_battery_due(&power, true, T0 + BATTERY_EVERY_MS));
    TEST_ASSERT_FALSE(power_battery_due(&power, true, T0 + 10 * BATTERY_EVERY_MS));
}

void test_a_reading_is_due_on_the_first_scan_after_usb_power_goes(void)
{
    TEST_ASSERT_FALSE(power_battery_due(&power, true, T0));

    TEST_ASSERT_TRUE(power_battery_due(&power, false, T0 + 1));
}

void test_usb_power_that_comes_and_goes_inside_a_period_brings_no_extra_reading(void)
{
    TEST_ASSERT_TRUE(power_battery_due(&power, false, T0));
    TEST_ASSERT_FALSE(power_battery_due(&power, true, T0 + 10));

    TEST_ASSERT_FALSE(power_battery_due(&power, false, T0 + 20));
    TEST_ASSERT_TRUE(power_battery_due(&power, false, T0 + BATTERY_EVERY_MS));
}

void test_the_battery_period_counts_across_a_clock_wrap(void)
{
    uint32_t before_wrap = UINT32_MAX - 99;

    power_init(&power, &cfg, before_wrap);
    TEST_ASSERT_TRUE(power_battery_due(&power, false, before_wrap));

    TEST_ASSERT_FALSE(power_battery_due(&power, false, before_wrap + BATTERY_EVERY_MS - 1));
    TEST_ASSERT_TRUE(power_battery_due(&power, false, before_wrap + BATTERY_EVERY_MS));
}

void test_init_makes_a_reading_due_again(void)
{
    TEST_ASSERT_TRUE(power_battery_due(&power, false, T0));
    TEST_ASSERT_FALSE(power_battery_due(&power, false, T0 + 1));

    power_init(&power, &cfg, T0 + 2);

    TEST_ASSERT_TRUE(power_battery_due(&power, false, T0 + 2));
}

/* --------------------------------------------------------------------- */
/* Runner                                                                */
/* --------------------------------------------------------------------- */

int main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_starts_active);
    RUN_TEST(test_a_key_at_the_wake_depth_holds_active);
    RUN_TEST(test_a_key_past_the_wake_depth_is_activity);
    RUN_TEST(test_every_key_one_count_below_the_wake_depth_is_not_activity);
    RUN_TEST(test_each_key_is_activity_on_its_own);

    RUN_TEST(test_active_becomes_idle_at_idle_after_ms_and_not_before);
    RUN_TEST(test_idle_becomes_sleep_at_sleep_after_ms_from_the_last_activity);
    RUN_TEST(test_one_call_past_both_timeouts_goes_from_active_to_sleep);
    RUN_TEST(test_a_sleep_timeout_equal_to_the_idle_timeout_skips_idle);
    RUN_TEST(test_a_sleep_timeout_below_the_idle_timeout_sleeps_at_the_sleep_timeout);
    RUN_TEST(test_init_restarts_in_active_with_the_quiet_time_at_now);

    RUN_TEST(test_activity_in_idle_returns_active_on_that_call_and_restarts_the_quiet_time);
    RUN_TEST(test_activity_in_sleep_returns_active_on_that_call_and_restarts_the_quiet_time);

    RUN_TEST(test_external_power_holds_active_for_any_quiet_time);
    RUN_TEST(test_the_quiet_time_starts_when_external_power_goes);
    RUN_TEST(test_external_power_wakes_a_sleeping_half);

    RUN_TEST(test_the_timeouts_count_across_a_clock_wrap);
    RUN_TEST(test_sleep_survives_the_clock_coming_round_again);

    RUN_TEST(test_the_period_is_the_one_of_the_current_state);

    RUN_TEST(test_default_timeouts_put_sleep_after_idle);
    RUN_TEST(test_default_periods_grow_from_active_to_sleep);
    RUN_TEST(test_default_wake_depth_is_at_or_below_the_release_depth);
    RUN_TEST(test_default_wake_depth_is_above_the_rest_band);
    RUN_TEST(test_default_timeouts_are_above_the_merge_timeout);

    RUN_TEST(test_a_zero_sample_is_zero_millivolts);
    RUN_TEST(test_a_negative_sample_is_zero_millivolts);
    RUN_TEST(test_the_largest_sample_is_5999_millivolts);
    RUN_TEST(test_a_sample_above_the_largest_reads_as_the_largest);
    RUN_TEST(test_millivolts_round_to_the_nearest);
    RUN_TEST(test_the_sample_nearest_a_full_cell_reads_4200_millivolts);
    RUN_TEST(test_a_reading_is_valid_only_on_battery_and_keeps_its_millivolts);

    RUN_TEST(test_the_next_reading_is_due_battery_every_ms_after_the_last_and_not_before);
    RUN_TEST(test_a_reading_that_comes_late_restarts_the_period_from_itself);
    RUN_TEST(test_no_reading_is_due_on_usb_power);
    RUN_TEST(test_a_reading_is_due_on_the_first_scan_after_usb_power_goes);
    RUN_TEST(test_usb_power_that_comes_and_goes_inside_a_period_brings_no_extra_reading);
    RUN_TEST(test_the_battery_period_counts_across_a_clock_wrap);
    RUN_TEST(test_init_makes_a_reading_due_again);

    return UNITY_END();
}
