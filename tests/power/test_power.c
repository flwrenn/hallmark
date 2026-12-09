/*
 * Unit tests for the Power Manager.  One half's scans go in, and its
 * state and scan period come out.  A VDDHDIV5 sample goes in, and
 * millivolts come out.
 *
 * The policy tests run on cfg, a fixture with short timeouts and its own
 * wake depth, so they do not move when a bench changes
 * power_default_config.  The traces and the structural test run on
 * power_default_config.
 *
 * The traces count scans.  They are arithmetic on the placeholder
 * settings.  They say nothing about current or battery life.
 */

#include "he_scan.h"
#include "merge.h"
#include "pipeline.h"
#include "power.h"
#include "unity.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* --------------------------------------------------------------------- */
/* Fixture                                                               */
/* --------------------------------------------------------------------- */

#define WAKE           50
#define IDLE_AFTER_MS  100
#define SLEEP_AFTER_MS 1000

#define T0  1000
#define KEY HE_SCAN_K08

#define MS_US     1000ull
#define SECOND_US (1000 * MS_US)
#define MINUTE_US (60 * SECOND_US)
#define HOUR_US   (60 * MINUTE_US)

#define SEED 0x136C0FFEu

#define LEN(a) (sizeof(a) / sizeof((a)[0]))

static const struct power_config cfg = {
        .wake_depth = WAKE,
        .idle_after_ms = IDLE_AFTER_MS,
        .sleep_after_ms = SLEEP_AFTER_MS,
        .period_us = {[POWER_ACTIVE] = 1000, [POWER_IDLE] = 5000, [POWER_SLEEP] = 20000},
};

static struct power power;
static uint16_t depth[HE_SCAN_KEYS];
static uint32_t rng;

/* The key is at the wake depth from down_us up to, and not at, up_us. */
struct press {
    uint64_t down_us;
    uint64_t up_us;
};

/*
 * What one replayed trace did.
 *
 * @scans    Scans that returned each state.
 * @wakes    Scans that returned POWER_ACTIVE after one that did not.
 * @woke_us  When the last of those scans was taken.
 */
struct trace {
    uint32_t scans[POWER_STATES];
    uint32_t wakes;
    uint64_t woke_us;
};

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

static uint32_t rng_below(uint32_t n)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng % n;
}

/*
 * Fills depth with every key below WAKE.  A noisy scan then puts one key
 * within 3 counts of WAKE.  Returns whether that key is at or past WAKE.
 */
static bool random_scan(bool noisy)
{
    uint16_t near = (uint16_t)(WAKE - 3 + rng_below(7));

    for (int key = 0; key < HE_SCAN_KEYS; key++) {
        depth[key] = (uint16_t)rng_below(WAKE);
    }
    if (!noisy) {
        return false;
    }
    depth[rng_below(HE_SCAN_KEYS)] = near;
    return near >= WAKE;
}

static bool is_down(const struct press *presses, size_t count, uint64_t now_us)
{
    for (size_t i = 0; i < count; i++) {
        if (now_us >= presses[i].down_us && now_us < presses[i].up_us) {
            return true;
        }
    }
    return false;
}

/*
 * Runs the scan loop the way firmware would, on power_default_config.  It
 * takes a scan, calls power_update(), and waits power_period_us().  The
 * first scan is at 0 and the trace ends before length_us.
 */
static struct trace replay(const struct press *presses, size_t count, uint64_t length_us)
{
    struct trace trace = {0};
    enum power_state before = POWER_ACTIVE;

    power_init(&power, &power_default_config, 0);
    for (uint64_t now_us = 0; now_us < length_us; now_us += power_period_us(&power)) {
        uint16_t key_depth = is_down(presses, count, now_us) ? power_default_config.wake_depth : 0;
        enum power_state state = key_at((uint32_t)(now_us / MS_US), key_depth);

        trace.scans[state]++;
        if (state == POWER_ACTIVE && before != POWER_ACTIVE) {
            trace.wakes++;
            trace.woke_us = now_us;
        }
        before = state;
    }
    return trace;
}

static void assert_scans(uint32_t active, uint32_t idle, uint32_t sleep, const struct trace *trace)
{
    TEST_ASSERT_EQUAL_UINT32(active, trace->scans[POWER_ACTIVE]);
    TEST_ASSERT_EQUAL_UINT32(idle, trace->scans[POWER_IDLE]);
    TEST_ASSERT_EQUAL_UINT32(sleep, trace->scans[POWER_SLEEP]);
}

void setUp(void)
{
    power_init(&power, &cfg, T0);
    memset(depth, 0, sizeof(depth));
    rng = SEED;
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
/* Tests: properties                                                     */
/* --------------------------------------------------------------------- */

/*
 * A fixed-seed run of quiet stretches and noisy ones, each scan one period
 * of the current state after the last.  Quiet stretches run up to 600
 * scans, and SLEEP is 280 quiet scans away (100 at 1 ms, then 180 at
 * 5 ms), so the run ends stretches in every state.  The clock starts
 * 500 s before it wraps.
 *
 * The counts at the end show that the run exercised the property.  It
 * slept, and a key reached the wake depth from every state.
 */
void test_no_scan_with_a_key_at_the_wake_depth_returns_idle_or_sleep(void)
{
    uint32_t scans[POWER_STATES] = {0};
    uint32_t keys_from[POWER_STATES] = {0};
    uint64_t now_us = (UINT32_MAX - 500000ull) * MS_US;
    enum power_state before = POWER_ACTIVE;
    uint32_t left = 0;
    bool noisy = false;

    power_init(&power, &cfg, (uint32_t)(now_us / MS_US));
    for (uint32_t scan = 0; scan < 200000; scan++) {
        bool at_wake_depth;
        enum power_state state;

        if (left == 0) {
            noisy = !noisy;
            left = 1 + rng_below(noisy ? 30 : 600);
        }
        left--;

        at_wake_depth = random_scan(noisy);
        state = power_update(&power, depth, false, (uint32_t)(now_us / MS_US));
        if (at_wake_depth) {
            TEST_ASSERT_EQUAL_INT(POWER_ACTIVE, state);
            keys_from[before]++;
        }
        scans[state]++;
        before = state;
        now_us += power_period_us(&power);
    }

    TEST_ASSERT_TRUE(now_us / MS_US > UINT32_MAX);
    TEST_ASSERT_TRUE(scans[POWER_IDLE] > 0);
    TEST_ASSERT_TRUE(scans[POWER_SLEEP] > 0);
    TEST_ASSERT_TRUE(keys_from[POWER_ACTIVE] > 0);
    TEST_ASSERT_TRUE(keys_from[POWER_IDLE] > 0);
    TEST_ASSERT_TRUE(keys_from[POWER_SLEEP] > 0);
}

/*
 * A key that rests on the wake depth reads one count either side of it
 * from scan to scan.  Twice sleep_after_ms of that, on the default
 * settings, at the ACTIVE period.
 */
void test_a_depth_alternating_about_the_wake_depth_never_leaves_active(void)
{
    const struct power_config *def = &power_default_config;
    const uint32_t scans = 2 * def->sleep_after_ms;
    uint64_t now_us = 0;

    power_init(&power, def, 0);
    for (uint32_t scan = 0; scan < scans; scan++) {
        uint16_t key_depth = (uint16_t)(def->wake_depth - scan % 2);

        TEST_ASSERT_EQUAL_INT(POWER_ACTIVE, key_at((uint32_t)(now_us / MS_US), key_depth));
        now_us += power_period_us(&power);
    }

    TEST_ASSERT_EQUAL_UINT64(scans * MS_US, now_us);
}

/* --------------------------------------------------------------------- */
/* Tests: replayed traces                                                */
/*                                                                       */
/* Scan counts on power_default_config, which has 30 s to IDLE, 600 s to */
/* SLEEP, and periods of 1, 10, and 100 ms.                              */
/*                                                                       */
/* Boundary convention.  A trace covers the times from 0 up to, and not  */
/* at, its length.  A scan counts under the state power_update() returns */
/* for it, and the wait after it is that state's period.  A timeout is   */
/* met when the quiet time equals it, so the scan taken idle_after_ms    */
/* after the last activity is the first IDLE scan, and the one taken     */
/* sleep_after_ms after it is the first SLEEP scan.                      */
/* --------------------------------------------------------------------- */

/*
 * One tap at 0, then nothing for the rest of the hour.
 *
 *   ACTIVE  scans at 0, 1, ..., 29999 ms                        30000
 *   IDLE    scans at 30000, 30010, ..., 599990 ms
 *           (599990 - 30000) / 10 + 1                           57000
 *   SLEEP   scans at 600000, 600100, ..., 3599900 ms
 *           (3599900 - 600000) / 100 + 1                        30000
 *
 * 117000 scans.
 */
void test_trace_one_tap_then_a_quiet_hour(void)
{
    const struct press presses[] = {{0, 1 * MS_US}};
    struct trace trace = replay(presses, LEN(presses), HOUR_US);

    assert_scans(30000, 57000, 30000, &trace);
    TEST_ASSERT_EQUAL_UINT32(0, trace.wakes);
}

/*
 * A tap at the start of each of ten minutes.  In the minute that starts
 * at m:
 *
 *   ACTIVE  scans at m, m + 1, ..., m + 29999 ms                30000
 *   IDLE    scans at m + 30000, m + 30010, ..., m + 59990 ms     3000
 *
 * and the next IDLE scan, at m + 60000 ms, lands on the next tap.  Ten
 * minutes take 300000 ACTIVE scans and 30000 IDLE scans, 330000 in all.
 * Every tap after the first wakes the half from IDLE.
 */
void test_trace_a_tap_every_minute_never_sleeps(void)
{
    struct press presses[10];
    struct trace trace;

    for (size_t i = 0; i < LEN(presses); i++) {
        presses[i] = (struct press){i * MINUTE_US, i * MINUTE_US + 1 * MS_US};
    }
    trace = replay(presses, LEN(presses), 10 * MINUTE_US);

    assert_scans(300000, 30000, 0, &trace);
    TEST_ASSERT_EQUAL_UINT32(9, trace.wakes);
}

/*
 * What the IDLE period costs.  The IDLE scans around one minute are at
 * 60000 and 60010 ms.  A key down from 60001 to 60010 ms, 9 ms, is at
 * rest at both.  The half never sees it, and the hour counts as the quiet
 * hour does.
 */
void test_trace_a_tap_between_two_idle_scans_is_missed(void)
{
    const struct press presses[] = {{0, 1 * MS_US}, {60001 * MS_US, 60010 * MS_US}};
    struct trace trace = replay(presses, LEN(presses), HOUR_US);

    assert_scans(30000, 57000, 30000, &trace);
    TEST_ASSERT_EQUAL_UINT32(0, trace.wakes);
}

/*
 * What the SLEEP period costs.  The SLEEP scans around 700 s are at
 * 700000 and 700100 ms.  A key that goes down at 700050 ms and stays down
 * is first seen at 700100 ms, 50 ms late.
 */
void test_trace_a_key_pressed_between_two_sleep_scans_is_seen_at_the_next_one(void)
{
    const struct press presses[] = {{0, 1 * MS_US}, {700050 * MS_US, 701000 * MS_US}};
    struct trace trace = replay(presses, LEN(presses), 701 * SECOND_US);

    TEST_ASSERT_EQUAL_UINT32(1, trace.wakes);
    TEST_ASSERT_EQUAL_UINT64(700100 * MS_US, trace.woke_us);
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

/*
 * 3300 mV is 3300 * 4096 / 6000 = 2252.8 counts.
 * 2253 * 6000 / 4096 = 3300.29, which is within a millivolt and rounds
 * to 3300.
 */
void test_the_sample_nearest_3300_millivolts_reads_3300_millivolts(void)
{
    TEST_ASSERT_EQUAL_UINT16(3300, power_battery_reading(2253, false).mv);
}

void test_a_reading_on_battery_is_valid(void)
{
    TEST_ASSERT_TRUE(power_battery_reading(2867, false).valid);
}

/* VDDH follows USB then.  mv still holds it. */
void test_a_reading_on_external_power_is_not_valid_and_keeps_its_millivolts(void)
{
    struct power_battery reading = power_battery_reading(2867, true);

    TEST_ASSERT_FALSE(reading.valid);
    TEST_ASSERT_EQUAL_UINT16(power_battery_reading(2867, false).mv, reading.mv);
    TEST_ASSERT_EQUAL_UINT16(4200, reading.mv);
}

/* --------------------------------------------------------------------- */
/* Runner                                                                */
/* --------------------------------------------------------------------- */

int main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_starts_active);
    RUN_TEST(test_a_key_at_the_wake_depth_holds_active);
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

    RUN_TEST(test_no_scan_with_a_key_at_the_wake_depth_returns_idle_or_sleep);
    RUN_TEST(test_a_depth_alternating_about_the_wake_depth_never_leaves_active);

    RUN_TEST(test_trace_one_tap_then_a_quiet_hour);
    RUN_TEST(test_trace_a_tap_every_minute_never_sleeps);
    RUN_TEST(test_trace_a_tap_between_two_idle_scans_is_missed);
    RUN_TEST(test_trace_a_key_pressed_between_two_sleep_scans_is_seen_at_the_next_one);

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
    RUN_TEST(test_the_sample_nearest_3300_millivolts_reads_3300_millivolts);
    RUN_TEST(test_a_reading_on_battery_is_valid);
    RUN_TEST(test_a_reading_on_external_power_is_not_valid_and_keeps_its_millivolts);

    return UNITY_END();
}
