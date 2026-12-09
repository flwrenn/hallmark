/*
 * Power driver -- implementation.
 */

#include "power_hw.h"

#include "he_scan_hw.h"
#include "power.h"

#include <hal/nrf_power.h>
#include <stdbool.h>
#include <stdint.h>

bool power_hw_external(void)
{
    return nrf_power_usbregstatus_vbusdet_get(NRF_POWER);
}

struct power_battery power_hw_battery(void)
{
    bool external_before = power_hw_external();
    int16_t sample = he_scan_hw_read_vddh();
    bool external_after = power_hw_external();

    return power_battery_reading(sample, external_before || external_after);
}
