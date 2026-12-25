/*
 * HE Scan driver -- runs a scan on the SAADC and the MUX address lines.
 *
 * Zephyr module, so the host tests do not compile it.  It owns the SAADC
 * through its registers, in polling mode, and writes the address lines
 * through the GPIO port's OUT register.  The Zephyr ADC driver must stay
 * off (CONFIG_ADC=n): the SAADC has one owner.
 *
 * The scan keeps two properties of the Stage 2 instrument
 * (prototyping/stage2-mux/), which is the reference for one MUX:
 *
 *   - All three address lines change in one write of the OUT register, so
 *     the MUXes never see an address between the old and the new one.
 *   - The settle delay is counted in CPU cycles from that write, with
 *     interrupts off for the whole address step.
 *
 * The pins come from devicetree: mux-gpios (S0, S1, S2, on one port) and
 * mux-ains (the AIN number of each MUX output) in the zephyr,user node.
 * firmware/app.overlay holds the Stage 5 assignment.
 */

#ifndef HE_SCAN_HW_H
#define HE_SCAN_HW_H

#include "he_scan.h"

#include <stdint.h>

/* Where the depths come from, for a log line. */
#ifdef CONFIG_FAKE_HALF
#define HE_SCAN_HW_NAME "Made-up keys"
#else
#define HE_SCAN_HW_NAME "Real scan"
#endif

/**
 * Configure the address lines and the SAADC for cfg, run offset
 * calibration, and start every key's calibration.
 *
 * *cfg is not copied.  It must outlive the driver.  acq_us is rounded up
 * to the next acquisition time the SAADC has (3, 5, 10, 15, 20, 40 us),
 * and above 40 behaves as 40.
 *
 * Call once.  A switch from several enabled channels to one stops the
 * nRF52840 SAADC from raising events (anomaly 212), so the plan is fixed
 * for as long as the SAADC stays powered.
 *
 * Returns 0, -EALREADY on a second call, -ENODEV when the GPIO port is
 * not ready, or the GPIO driver's error.
 */
int he_scan_hw_init(const struct he_scan_config *cfg);

/**
 * Run one scan and fill *out.  Blocks until the scan is done.
 *
 * Interrupts are off for one address step at a time.  Call from one
 * thread, once per scan period, after he_scan_hw_init() returned 0.
 *
 * Returns the time from the first conversion's start to the last result,
 * in microseconds.  It includes any interrupt served between two address
 * steps.  The arithmetic that fills *out comes after it and is not
 * counted.
 */
uint32_t he_scan_hw_run(struct he_scan_result *out);

/**
 * Run SAADC offset calibration again.  The offset drifts with
 * temperature.  Call after he_scan_hw_init() returned 0, from the thread
 * that calls he_scan_hw_run(): before that the SAADC is off and this never
 * returns.
 */
void he_scan_hw_calibrate_offset(void);

/**
 * Convert VDDHDIV5 once and return the raw sample.  The driver owns the
 * SAADC, so the battery sample goes through it.
 *
 * The conversion is single ended, at gain 1/2, the internal reference,
 * and 12 bits.  power.h names those settings, and power_battery_reading()
 * turns the sample into millivolts from them.  The acquisition time is
 * 40 us.
 *
 * The number of enabled SAADC channels does not change (anomaly 212).
 * Channel 0 reads VDDHDIV5 for one conversion.  It then gets its key
 * configuration back, and the inputs of a scan's first conversion are
 * selected.  In the burst plan the sample is the SAADC's average, like a
 * key reading.
 *
 * Call after he_scan_hw_init() returned 0, from the thread that calls
 * he_scan_hw_run(), between two scans.  Before he_scan_hw_init() the SAADC
 * is off and this never returns.
 */
int16_t he_scan_hw_read_vddh(void);

#endif /* HE_SCAN_HW_H */
