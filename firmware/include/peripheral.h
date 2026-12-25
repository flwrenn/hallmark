/*
 * Peripheral -- one scan of this half's keys, sent to the central.
 *
 * Zephyr module, so the host tests do not compile it.  Runs on the
 * peripheral, the half that is not the central.  A build with
 * CONFIG_ROLE_PERIPHERAL=y compiles it in place of central.c.
 *
 *   he_scan_hw_run() ──▸ he_scan_frame() ──▸ link_send()
 *                    └──▸ power_hw_scan() ──▸ the time to the next scan
 *
 * The half calibrates its own keys, so the packet carries each key's
 * depth above rest (packet.h).  link.h says which half this board is, and
 * the packet carries that half id.  The central takes the packet through
 * its handoff and its merge (central.h).
 *
 * The link is one way.  The central sends nothing, so this module gives
 * the link no callback.
 *
 * The Power Manager (power.h) sets the scan rate, and a half sends once a
 * scan.  The cable of the UART link powers the peripheral, so the Power
 * driver holds it at the ACTIVE period (power_hw.h).  On the radio link a
 * half without USB runs from its battery and slows when its keys are
 * quiet, as power.h defines it.
 *
 * tests/halves/ runs the same calls on the host, from a scan's samples to
 * the scan the central reads, without the driver and the UART.  No board
 * has run this module.
 */

#ifndef PERIPHERAL_H
#define PERIPHERAL_H

#include <stdint.h>

/**
 * Start this half's scan, its power state, and the link.
 *
 * Call once, before peripheral_scan().  he_scan_hw_init() starts the
 * calibration of this half's keys, which averages their rest level over
 * the first scans.  Keep them at rest that long.
 *
 * Returns 0, or the first error of he_scan_hw_init() or link_init().
 */
int peripheral_init(void);

/**
 * Run one scan, send its depths, and take the scan's power step.
 *
 * Blocks for the scan.  The send only starts here, and the packet is on
 * the wire for PKT_SIZE byte times after it starts.  Call from one
 * thread, after peripheral_init() returned 0.
 *
 * A scan the link loses is not sent again.  The next scan sends newer
 * depths, and the central holds a half's last packet for
 * MERGE_TIMEOUT_MS.  The transport refuses a send while the packet before
 * it is still on the wire, and counts it as tx_busy.
 *
 * @now_ms  When the scan is taken, on the k_uptime_get_32() clock.
 *
 * Returns the time from this scan to the next, in microseconds, as
 * power_hw_scan() gives it.  The next scan is due that long after this
 * one was due, not after this call returns.
 */
uint32_t peripheral_scan(uint32_t now_ms);

#endif /* PERIPHERAL_H */
