/*
 * Peripheral -- implementation.
 */

#include "peripheral.h"

#include "he_scan.h"
#include "he_scan_hw.h"
#include "link.h"
#include "link_test.h"
#include "packet.h"
#include "power_hw.h"

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>
#include <stdint.h>

int peripheral_init(void)
{
    int err = he_scan_hw_init(&he_scan_default_config);

    if (err != 0) {
        return err;
    }
    power_hw_init();
    return link_init(NULL);
}

/*
 * The send starts before the power step, so the step does not delay the
 * packet.  A test of the link sends the number of the scan in place of its
 * depths, and everything else a scan does stays as it is.
 */
uint32_t peripheral_scan(uint32_t now_ms)
{
    static uint32_t scan;
    struct he_scan_result scanned;
    struct pkt_frame frame;
    uint32_t period_us;

    (void)he_scan_hw_run(&scanned);
    he_scan_frame(&scanned, LINK_HALF_OWN, &frame);
    if (IS_ENABLED(CONFIG_LINK_TEST)) {
        link_test_number(scan, (uint32_t)k_ticks_to_us_floor64(k_uptime_ticks()), &frame);
    }
    link_send(&frame);
    period_us = power_hw_scan(scanned.depth, now_ms);
    return IS_ENABLED(CONFIG_LINK_TEST) ? link_test_period_us(scan++, period_us) : period_us;
}
