/*
 * Power driver -- runs the Power Manager for this half's scan loop.
 *
 * Zephyr module, so the host tests do not compile it.  It holds no
 * policy.  power.h decides the state, the period, and when a battery
 * reading is due.  This module keeps the half's power state between
 * scans and reads the two inputs power.h cannot.
 *
 * The real scan of each role ends with power_hw_scan() and returns what
 * it returns, the time to the next scan: central_scan() (central.h) and
 * peripheral_scan() (peripheral.h).  The role's wiring file (main.c,
 * main_peripheral.c) adds that time to its schedule, so the scan rate
 * follows the policy.  A build with CONFIG_FAKE_SCAN=y compiles this
 * module and never calls it.
 *
 * USB power is the VBUS detect bit of the POWER peripheral's
 * USBREGSTATUS register, which follows the nRF52840's VBUS pin.  The
 * cable between the halves is not expected to reach that pin, so a
 * peripheral that takes its power from the cable would count as a half
 * on battery.  Not checked on a board.  The battery sample comes from
 * the HE Scan driver (he_scan_hw.h), which owns the SAADC.
 *
 * What the central's period follows.  The policy sees the central's own
 * keys, not the other half's.  USB power holds the policy in ACTIVE, so
 * a central on USB scans at the ACTIVE period whatever its keys do.  A
 * central without USB power would slow while only the other half's keys
 * move.  central.h takes the central to be the half on USB.
 *
 * No board has run this module.
 */

#ifndef POWER_HW_H
#define POWER_HW_H

#include "he_scan.h"

#include <stdint.h>

/**
 * Start this half's power state at power_default_config, in POWER_ACTIVE.
 *
 * Call once, before the first power_hw_scan().
 */
void power_hw_init(void);

/**
 * Take one scan into the policy, and read the battery when a reading is
 * due.
 *
 * Logs the scan period when it changes, and each valid battery reading.
 * A reading runs he_scan_hw_read_vddh(), so its rule applies: call after
 * he_scan_hw_init() returned 0, from the thread that calls
 * he_scan_hw_run(), after a scan and before the next.
 *
 * @depth   The scan's depths (struct he_scan_result.depth).
 * @now_ms  When the scan was taken, on the k_uptime_get_32() clock.
 *
 * Returns the time from this scan to the next, in microseconds.
 */
uint32_t power_hw_scan(const uint16_t depth[HE_SCAN_KEYS], uint32_t now_ms);

#endif /* POWER_HW_H */
