/*
 * Wiring only, for a build with CONFIG_ROLE_PERIPHERAL=y.  main.c is the
 * central's wiring, and firmware/CMakeLists.txt compiles one of the two.
 *
 * Each scan reads this half's keys and sends their depths to the central
 * over the link.  The peripheral has no pipeline, no keymap, and no USB
 * keyboard.  Its USB device is the board's console alone.
 */

#include "he_scan_hw.h"
#include "link.h"
#include "peripheral.h"

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(hallmark, LOG_LEVEL_INF);

/*
 * Each scan returns the time to the next one, which the Power Manager
 * sets.  The scans keep the absolute schedule main.c describes: the scan
 * time is part of the period, and a scan that overruns its slot delays
 * the next one without skipping a slot.  The central scans on a clock of
 * its own, so it reads whatever this half sent last.
 */
int main(void)
{
    int64_t slot_us;
    int err;

    LOG_INF("Hallmark firmware v0.0.1");
    LOG_INF("Board: SuperMini nRF52840");
    err = peripheral_init();
    if (err != 0) {
        LOG_ERR("Peripheral failed to start: %d", err);
        return err;
    }
    LOG_INF(HE_SCAN_HW_NAME ": the %s half is the peripheral, and sends its keys on " LINK_NAME,
            IS_ENABLED(CONFIG_HALF_RIGHT) ? "right" : "left");

    slot_us = k_ticks_to_us_floor64(k_uptime_ticks());
    while (1) {
        k_sleep(K_TIMEOUT_ABS_US(slot_us));
        slot_us += peripheral_scan(k_uptime_get_32());
    }

    return 0;
}
