/*
 * Power Manager -- implementation.
 */

#include "power.h"

/* mv = counts * POWER_VDDH_FULL_SCALE_MV / POWER_VDDH_COUNTS. */
#define POWER_VDDH_FULL_SCALE_MV                                                                   \
    (POWER_VDDH_DIVIDER * POWER_VDDH_REFERENCE_MV * POWER_VDDH_GAIN_INVERSE)
#define POWER_VDDH_COUNTS (1 << POWER_VDDH_RESOLUTION_BITS)

_Static_assert(POWER_VDDH_FULL_SCALE_MV <= UINT16_MAX,
               "struct power_battery.mv holds every reading");

/* ---------------------------------------------------------------------
 * Tables
 * ------------------------------------------------------------------ */

/*
 * Every value is a placeholder until a bench sets it.  None is measured.
 *
 *   wake_depth
 *       44 counts, which is 0.3 mm at the ~147 counts per mm that
 *       keymap_config.c assumes.  It equals PIPELINE_RELEASE_ADC, so a key
 *       the Pipeline still holds down is always activity.  It is above the
 *       calibration rest band, so noise at rest is not.  A lower value
 *       wakes on a lighter touch and on more noise.  A higher value lets a
 *       key the Pipeline holds down pass as quiet.
 *   idle_after_ms
 *       30 s.  A shorter time leaves the ACTIVE period sooner, and the
 *       first key after a short pause is late more often.
 *   sleep_after_ms
 *       10 min.  A shorter time reaches the SLEEP period sooner, and the
 *       first key after a break is later more often.
 *   period_us
 *       ACTIVE 1 ms, the period the inter-half link and MERGE_TIMEOUT_MS
 *       are built on.  IDLE 10 ms and SLEEP 100 ms.  A longer period scans
 *       less often.  It delays the first key by up to one period, and it
 *       misses a tap shorter than the period that falls between two scans.
 *   battery_every_ms
 *       1 min.  A shorter time takes the extra conversion more often.  A
 *       longer one reports a falling cell later.
 */
const struct power_config power_default_config = {
        .wake_depth = 44,
        .idle_after_ms = 30000,
        .sleep_after_ms = 600000,
        .period_us = {[POWER_ACTIVE] = 1000, [POWER_IDLE] = 10000, [POWER_SLEEP] = 100000},
        .battery_every_ms = 60000,
};

/* ---------------------------------------------------------------------
 * Policy
 * ------------------------------------------------------------------ */

static bool any_key_at(const uint16_t depth[HE_SCAN_KEYS], uint16_t wake_depth)
{
    for (int key = 0; key < HE_SCAN_KEYS; key++) {
        if (depth[key] >= wake_depth) {
            return true;
        }
    }
    return false;
}

/*
 * The state after a scan without activity.  Each timeout is compared with
 * the same quiet time, so SLEEP is due sleep_after_ms after the last
 * activity whether or not the half was IDLE first.  The quiet time is an
 * unsigned difference, so it counts across a wrap of the clock.  IDLE and
 * SLEEP are kept as states and are not worked out from the stamp each time.
 * 2^32 ms after its last activity a half's stamp would read as fresh again.
 */
static enum power_state quiet_state(const struct power *power, uint32_t now_ms)
{
    uint32_t quiet_ms = now_ms - power->quiet_since_ms;

    if (power->state == POWER_SLEEP || quiet_ms >= power->cfg->sleep_after_ms) {
        return POWER_SLEEP;
    }
    if (power->state == POWER_IDLE || quiet_ms >= power->cfg->idle_after_ms) {
        return POWER_IDLE;
    }
    return POWER_ACTIVE;
}

void power_init(struct power *power, const struct power_config *cfg, uint32_t now_ms)
{
    power->cfg = cfg;
    power->state = POWER_ACTIVE;
    power->quiet_since_ms = now_ms;
    power->battery_due_ms = now_ms - cfg->battery_every_ms;
}

enum power_state power_update(struct power *power, const uint16_t depth[HE_SCAN_KEYS],
                              bool external, uint32_t now_ms)
{
    if (external || any_key_at(depth, power->cfg->wake_depth)) {
        power->state = POWER_ACTIVE;
        power->quiet_since_ms = now_ms;
    } else {
        power->state = quiet_state(power, now_ms);
    }
    return power->state;
}

uint32_t power_period_us(const struct power *power)
{
    return power->cfg->period_us[power->state];
}

/* ---------------------------------------------------------------------
 * Battery
 * ------------------------------------------------------------------ */

static uint32_t sample_counts(int16_t sample)
{
    if (sample < 0) {
        return 0;
    }
    return sample < POWER_VDDH_COUNTS ? (uint32_t)sample : POWER_VDDH_COUNTS - 1;
}

struct power_battery power_battery_reading(int16_t sample, bool external)
{
    uint32_t mv = (sample_counts(sample) * POWER_VDDH_FULL_SCALE_MV + POWER_VDDH_COUNTS / 2) /
                  POWER_VDDH_COUNTS;

    return (struct power_battery){.mv = (uint16_t)mv, .valid = !external};
}

bool power_battery_due(struct power *power, bool external, uint32_t now_ms)
{
    if (external) {
        return false;
    }
    if (now_ms - power->battery_due_ms < power->cfg->battery_every_ms) {
        return false;
    }
    power->battery_due_ms = now_ms;
    return true;
}
