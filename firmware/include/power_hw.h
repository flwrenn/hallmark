/*
 * Power driver -- reads USB power and the battery for the Power Manager.
 *
 * Zephyr module, so the host tests do not compile it.  It holds no logic.
 * power.h decides, and this module reads the two inputs power.h cannot.
 *
 * The battery sample comes from the HE Scan driver (he_scan_hw.h), which
 * owns the SAADC.  USB power is the VBUS detect bit of the POWER
 * peripheral's USBREGSTATUS register.
 *
 * Nothing calls this module yet.  The scan loop it belongs to is the
 * peripheral half's, which the firmware does not have.
 */

#ifndef POWER_HW_H
#define POWER_HW_H

#include "power.h"

#include <stdbool.h>

/**
 * Whether the board has USB power.  This is the external argument of
 * power_update() and power_battery_reading().  It reads a status register
 * and nothing more.
 */
bool power_hw_external(void);

/**
 * Take one battery reading.
 *
 * USB power is read before and after the conversion, and the reading is
 * valid only when neither read saw it.  A cable plugged in and pulled
 * again between the two reads is not seen.
 *
 * Runs he_scan_hw_read_vddh(), so its rule applies: call after
 * he_scan_hw_init() returned 0, from the thread that calls
 * he_scan_hw_run(), between two scans.
 */
struct power_battery power_hw_battery(void);

#endif /* POWER_HW_H */
