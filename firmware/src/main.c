/*
 * Wiring only.  Each scan's readings go through the pipeline
 * (calibration, rapid trigger, keymap), and its reports go to the HID
 * keyboard and consumer control.
 *
 * No sensor is scanned yet.  fake_scan_read() stands where the HE Scan
 * module's reading goes.  CONFIG_FAKE_SCAN_MUTE_CHECK picks the script
 * that also taps Mute.
 */

#include "fake_scan.h"
#include "hid.h"
#include "keymap_config.h"
#include "pipeline.h"

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(hallmark, LOG_LEVEL_INF);

#define SCAN_INTERVAL_MS 1

static struct pipeline_state pipeline;

int main(void)
{
    const enum fake_scan_script script =
            IS_ENABLED(CONFIG_FAKE_SCAN_MUTE_CHECK) ? FAKE_SCAN_TYPING_AND_MUTE : FAKE_SCAN_TYPING;
    uint16_t raw[KEYMAP_KEYS];
    int err = hid_init();

    if (err != 0) {
        LOG_ERR("USB HID keyboard failed to start: %d", err);
        return err;
    }
    pipeline_init(&pipeline, keymap_layers);

    LOG_INF("Hallmark firmware v0.0.1");
    LOG_INF("Board: SuperMini nRF52840");
    LOG_INF("Fake scan: types \"hallmark \"%s every %d ms",
            IS_ENABLED(CONFIG_FAKE_SCAN_MUTE_CHECK) ? " then taps Mute twice" : "",
            FAKE_SCAN_PERIOD_MS);

    while (1) {
        uint32_t now_ms = k_uptime_get_32();

        fake_scan_read(script, now_ms, raw);
        pipeline_scan(&pipeline, raw, now_ms, hid_send);
        k_msleep(SCAN_INTERVAL_MS);
    }

    return 0;
}
