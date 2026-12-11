/*
 * Power Manager -- one half's scan rate, and its battery voltage.
 *
 * Pure C module, no RTOS dependencies.  Runs on each half.  The driver
 * (power_hw.h) says whether the half has external power and takes the
 * battery sample.
 *
 * What sleep means here.  No key of a Hall effect board closes a switch,
 * so System OFF has no key to wake it.  A half has to keep scanning to
 * notice a key.  The deepest state is a slow scan in System ON.  This
 * module never asks for System OFF.
 *
 * A scan loop that uses the module calls power_update() once after each
 * scan, with that scan's depths (struct he_scan_result.depth), and puts
 * the next scan power_period_us() after this one.  power_hw_scan() makes
 * those calls for the loop of each half.  A half is in one of three states:
 *
 *   ACTIVE  ──idle_after_ms without activity──▸    IDLE
 *   ACTIVE  ──sleep_after_ms without activity──▸   SLEEP
 *   IDLE    ──sleep_after_ms without activity──▸   SLEEP
 *   IDLE    ──activity──▸                          ACTIVE
 *   SLEEP   ──activity──▸                          ACTIVE
 *
 * Activity is a key at or past wake_depth, or external power.  A half
 * on external power has no battery to save, so it stays ACTIVE.  A scan with
 * activity returns POWER_ACTIVE on that same call, from any state.  Both
 * timeouts count from the last scan that saw activity, so SLEEP comes
 * sleep_after_ms after that scan, not sleep_after_ms after IDLE began.
 * ACTIVE goes straight to SLEEP when the first scan past idle_after_ms is
 * also past sleep_after_ms.
 *
 * What a slow scan costs.  A scan loop that keeps the period samples a
 * key held past wake_depth within one period of the press.  A tap shorter
 * than the period can fall between two scans, and then it is missed.
 *
 * What the central reads from a slow half (merge.h).  Every scan that
 * leaves the half in IDLE or SLEEP has every key below wake_depth.  The
 * settings keep wake_depth at or below the release depth
 * (PIPELINE_RELEASE_ADC), and rapid trigger holds no key down at or below
 * it.  So the central reads every key of the half as up in two cases:
 * once the packet of such a scan has arrived, and once it has not heard
 * the half for more than MERGE_TIMEOUT_MS, when Merge reads every key at
 * rest.  Before either, Merge still holds the last packet it received, as
 * it does at any scan rate.  That packet has a key down only if it was sent
 * before the quiet time began and every packet since was lost.  The
 * settings keep both timeouts above MERGE_TIMEOUT_MS, so such a packet
 * is older than that by the time the half slows, and merge_read() returns
 * rest for it, unless the link delivered it late.
 *
 * Battery.  The SuperMini has no battery divider (prototyping/README.md,
 * Stage 5).  The battery is readable only as VDDH, through the SAADC's
 * internal VDDHDIV5 input.  The HE Scan driver converts that input single
 * ended, at the POWER_VDDH_ settings below.  The nRF52840 Product
 * Specification gives the result of a single-ended conversion as
 *
 *   RESULT = V(P) * GAIN / REFERENCE * 2^RESOLUTION
 *
 * and VDDHDIV5 is VDDH / 5, so
 *
 *   VDDH in mV = sample * (5 * 600 * 2) / 4096 = sample * 6000 / 4096
 *
 * ZMK's battery_nrf_vddh.c driver uses the same settings (ADC_GAIN_1_2,
 * ADC_REF_INTERNAL, 12 bits, times 5).  It is a second implementation
 * that agrees.  With USB connected VDDH follows USB, not the cell, so a
 * reading taken then is marked not valid.
 *
 * A reading costs one more conversion between two scans, and a cell's
 * voltage moves slowly.  power_battery_due() says when to take one: once
 * per battery_every_ms, and never on external power.
 *
 * No board has run this module.  Every value in power_default_config is
 * a placeholder.
 */

#ifndef POWER_H
#define POWER_H

#include "he_scan.h"

#include <stdbool.h>
#include <stdint.h>

/* ---------------------------------------------------------------------
 * Constants
 *
 * The SAADC settings of the VDDH conversion.  he_scan_hw_read_vddh()
 * converts at them and power_battery_reading() computes from them.  A
 * BUILD_ASSERT in he_scan_hw.c fails the build when one of these changes,
 * so that the conversion is changed with it.  It does not see a change to
 * the register settings in he_scan_hw.c.
 * ------------------------------------------------------------------ */

/* VDDHDIV5 is VDDH divided by this. */
#define POWER_VDDH_DIVIDER 5

/* The SAADC's internal reference, in millivolts. */
#define POWER_VDDH_REFERENCE_MV 600

/* One over the gain.  The gain is 1/2. */
#define POWER_VDDH_GAIN_INVERSE 2

/* Bits in one result. */
#define POWER_VDDH_RESOLUTION_BITS 12

/* ---------------------------------------------------------------------
 * Types
 * ------------------------------------------------------------------ */

enum power_state {
    POWER_ACTIVE,
    POWER_IDLE,
    POWER_SLEEP,
    POWER_STATES,
};

/**
 * Policy settings.
 *
 * @wake_depth      A key at or past this depth is activity.  Keep it at or
 *                  below the release depth, so a key the central holds
 *                  down is always activity.  Keep it above the calibration
 *                  rest band, so noise at rest is not.  0 makes every scan
 *                  activity.
 * @idle_after_ms   Time without activity that takes ACTIVE to IDLE.
 * @sleep_after_ms  Time without activity, counted from the same scan, that
 *                  takes the half to SLEEP.  At or below idle_after_ms the
 *                  half goes from ACTIVE to SLEEP and is never IDLE.
 * @period_us       Scan period in each state, indexed by enum power_state.
 * @battery_every_ms  Time from one battery reading to the next.  0 makes a
 *                  reading due on every scan on battery.
 */
struct power_config {
    uint16_t wake_depth;
    uint32_t idle_after_ms;
    uint32_t sleep_after_ms;
    uint32_t period_us[POWER_STATES];
    uint32_t battery_every_ms;
};

/**
 * Policy state for one half.  Initialise with power_init() before use.
 *
 * @cfg              Settings.  Not copied.
 * @state            State after the last power_update().
 * @quiet_since_ms   When activity was last seen.
 * @battery_due_ms   When a battery reading was last due.  power_init()
 *                   sets it one battery_every_ms back, so the first
 *                   call on battery finds a reading due.
 */
struct power {
    const struct power_config *cfg;
    enum power_state state;
    uint32_t quiet_since_ms;
    uint32_t battery_due_ms;
};

/**
 * One battery reading.
 *
 * @mv     VDDH in millivolts.
 * @valid  False while VDDH is not the battery, which is while the board
 *         has USB power.
 */
struct power_battery {
    uint16_t mv;
    bool valid;
};

/* ---------------------------------------------------------------------
 * Tables (defined in power.c)
 * ------------------------------------------------------------------ */

/* Settings used until a bench sets them.  See power.c for each one. */
extern const struct power_config power_default_config;

/* ---------------------------------------------------------------------
 * API
 * ------------------------------------------------------------------ */

/**
 * Start (or restart) in POWER_ACTIVE, with now_ms as the last activity
 * and no battery reading taken.
 *
 * *cfg is not copied.  It must outlive power.
 */
void power_init(struct power *power, const struct power_config *cfg, uint32_t now_ms);

/**
 * Take one scan and return the state the half is in after it.
 *
 * Call once after each scan of the half.  The clock may wrap, and it must
 * not run backwards.  The quiet time is a 32-bit count of milliseconds.  A
 * timeout takes effect on the first scan at or past it, and that scan must
 * come before the quiet time wraps at 2^32 ms, so a timeout within one
 * scan period of 2^32 ms can be skipped.
 *
 * @depth     The scan's depths (struct he_scan_result.depth).
 * @external  Whether the half has external power: USB power, or the
 *            power of a cable between the halves (power_hw.h).
 * @now_ms    When the scan was taken, on the clock power_init() was given.
 */
enum power_state power_update(struct power *power, const uint16_t depth[HE_SCAN_KEYS],
                              bool external, uint32_t now_ms);

/**
 * Time from one scan to the next in the current state, in microseconds.
 */
uint32_t power_period_us(const struct power *power);

/**
 * Turn one VDDHDIV5 sample into a battery reading.
 *
 * The result is rounded to the nearest millivolt.  A negative sample
 * reads as 0 mV, because the SAADC can return a small negative value
 * near 0 V.  A sample above the largest 12-bit result reads as that
 * result.  mv holds VDDH whether or not it is the battery.
 *
 * @sample    The raw sample, from he_scan_hw_read_vddh().
 * @external  Whether the board has USB power.
 */
struct power_battery power_battery_reading(int16_t sample, bool external);

/**
 * Whether to take a battery reading now.
 *
 * True on the first call on battery, and then on the first call at least
 * battery_every_ms after the call that last returned true.  A call that
 * returns true starts the next period, so take the reading when it does.
 * Never true on external power, when the half has no battery to read.
 * The clock may wrap.  After 2^32 ms less one period on external power,
 * the first reading on battery can come up to one period late.
 *
 * @external  Whether the half has external power, as for power_update().
 * @now_ms    The time, on the clock power_init() was given.
 */
bool power_battery_due(struct power *power, bool external, uint32_t now_ms);

#endif /* POWER_H */
