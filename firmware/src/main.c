/*
 * Wiring only.  Each scan gives one value per key position.  The values
 * go through the pipeline (rapid trigger, keymap), and its reports go to
 * the HID keyboard and consumer control.
 *
 * The build picks where a scan comes from:
 *
 *   Default             central_scan() scans this half's keys and joins
 *                       them with the other half's packets from the link.
 *                       The depths enter at pipeline_scan_depth().
 *   CONFIG_FAKE_SCAN=y  fake_scan_read() makes up the readings of both
 *                       halves, for a board with nothing wired to it.
 *                       They enter at pipeline_scan(), which calibrates
 *                       them.  central_init() is not called, so the
 *                       build reads no sensor, drives no MUX, and starts
 *                       no transport on the link.
 *                       CONFIG_FAKE_SCAN_MUTE_CHECK picks the script that
 *                       also taps Mute.
 *
 * Both sources compile in every build of the central.  A build with
 * CONFIG_ROLE_PERIPHERAL=y compiles main_peripheral.c in place of this
 * file.
 */

#include "central.h"
#include "fake_scan.h"
#include "he_scan_hw.h"
#include "hid.h"
#include "keymap_config.h"
#include "link.h"
#include "pipeline.h"

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(hallmark, LOG_LEVEL_INF);

/* The real scan's period comes from the Power Manager. */
#define FAKE_SCAN_EVERY_US 1000

static struct pipeline_state pipeline;

/*
 * One scan of real keys: the depths of both halves.  Returns the time to
 * the next scan, in microseconds.
 */
static uint32_t scan_central(uint32_t now_ms)
{
    uint16_t depth[KEYMAP_KEYS];
    uint32_t period_us = central_scan(now_ms, depth);

    pipeline_scan_depth(&pipeline, depth, now_ms, hid_send);
    return period_us;
}

/*
 * One scan of made-up raw readings.  Returns the time to the next scan,
 * in microseconds.
 */
static uint32_t scan_fake(uint32_t now_ms)
{
    const enum fake_scan_script script =
            IS_ENABLED(CONFIG_FAKE_SCAN_MUTE_CHECK) ? FAKE_SCAN_TYPING_AND_MUTE : FAKE_SCAN_TYPING;
    uint16_t raw[KEYMAP_KEYS];

    fake_scan_read(script, now_ms, raw);
    pipeline_scan(&pipeline, raw, now_ms, hid_send);
    return FAKE_SCAN_EVERY_US;
}

/*
 * Starts the scan source the build picked and logs which one runs.  The
 * fake scan has nothing to start.
 */
static int scan_source_start(void)
{
    int err;

    if (IS_ENABLED(CONFIG_FAKE_SCAN)) {
        LOG_INF("Fake scan: types \"hallmark \"%s every %d ms",
                IS_ENABLED(CONFIG_FAKE_SCAN_MUTE_CHECK) ? " then taps Mute twice" : "",
                FAKE_SCAN_PERIOD_MS);
        return 0;
    }
    err = central_init();
    if (err != 0) {
        LOG_ERR("Central failed to start: %d", err);
        return err;
    }
    LOG_INF(HE_SCAN_HW_NAME ": the %s half is the central, the other half is on " LINK_NAME,
            IS_ENABLED(CONFIG_HALF_RIGHT) ? "right" : "left");
    return 0;
}

/*
 * Each scan returns the time to the next one, and the scans keep an
 * absolute schedule from the first scan.  The scan time is part of the
 * period, not added to it, and a late wake-up delays one scan instead of
 * shifting every later one.
 *
 * A scan that overruns its slot leaves the next deadline in the past.
 * k_sleep() then still blocks until the system timer next fires, so
 * lower-priority threads run before the overdue scan.  No slot is
 * skipped.  After a delay of several periods the scans follow each other
 * that closely until the schedule has caught up.
 */
int main(void)
{
    int64_t slot_us;
    int err = hid_init();

    if (err != 0) {
        LOG_ERR("USB HID failed to start: %d", err);
        return err;
    }
    pipeline_init(&pipeline, keymap_layers);

    LOG_INF("Hallmark firmware v0.0.1");
    LOG_INF("Board: SuperMini nRF52840");
    err = scan_source_start();
    if (err != 0) {
        return err;
    }

    slot_us = k_ticks_to_us_floor64(k_uptime_ticks());
    while (1) {
        k_sleep(K_TIMEOUT_ABS_US(slot_us));
        if (IS_ENABLED(CONFIG_FAKE_SCAN)) {
            slot_us += scan_fake(k_uptime_get_32());
        } else {
            slot_us += scan_central(k_uptime_get_32());
        }
    }

    return 0;
}
