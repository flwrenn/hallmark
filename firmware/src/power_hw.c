/*
 * Power driver -- implementation.
 */

#include "power_hw.h"

#include "he_scan.h"
#include "he_scan_hw.h"
#include "power.h"

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <hal/nrf_power.h>
#include <stdbool.h>
#include <stdint.h>

LOG_MODULE_REGISTER(power_hw, LOG_LEVEL_INF);

static struct power power;

void power_hw_init(void)
{
    power_init(&power, &power_default_config, k_uptime_get_32());
}

static bool usb_power(void)
{
    return nrf_power_usbregstatus_vbusdet_get(NRF_POWER);
}

/*
 * Whether this half has power that is not a battery, which holds the
 * policy in ACTIVE.
 *
 * The VBUS bit answers for a half that gets its power from its own USB
 * connector or its battery: the central, and a peripheral on the radio
 * link.  The cable of the UART link powers the peripheral, so that one has
 * no battery to save and scans as fast as the central.  The bit does not
 * see the cable, so the build says so in its place.
 */
static bool external_power(void)
{
    const bool powered_by_the_link =
            IS_ENABLED(CONFIG_LINK_UART) && IS_ENABLED(CONFIG_ROLE_PERIPHERAL);

    return powered_by_the_link || usb_power();
}

/*
 * USB power is read before and after the conversion, and the reading is
 * valid only when neither read saw it.  A cable plugged in and pulled
 * again between the two reads is not seen.
 *
 * A reading that is not valid is dropped.  The next one is due a period
 * later, as after any reading.
 */
static void log_battery_reading(void)
{
    bool external_before = usb_power();
    int16_t sample = he_scan_hw_read_vddh();
    bool external_after = usb_power();
    struct power_battery battery = power_battery_reading(sample, external_before || external_after);

    if (battery.valid) {
        LOG_INF("Battery: %u mV", battery.mv);
    }
}

uint32_t power_hw_scan(const uint16_t depth[HE_SCAN_KEYS], uint32_t now_ms)
{
    bool external = external_power();
    uint32_t period_before_us = power_period_us(&power);
    uint32_t period_us;

    (void)power_update(&power, depth, external, now_ms);
    period_us = power_period_us(&power);
    if (period_us != period_before_us) {
        LOG_INF("Scan period: %u us", period_us);
    }
    if (power_battery_due(&power, external, now_ms)) {
        log_battery_reading();
    }
    return period_us;
}
