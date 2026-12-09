/*
 * Central -- one scan of every key position, from both halves.
 *
 * Zephyr module, so the host tests do not compile it.  Runs on the
 * central device, the half on USB.  It owns what joins the two halves:
 * the central's own scan (he_scan_hw.h), the link UART (transport.h),
 * the merge state (merge.h), and the handoff between them (handoff.h).
 *
 *   own keys:    he_scan_hw_run() ────────────────────────▸ merge_put()
 *   other half:  transport ──▸ handoff_put()                    │
 *                              handoff_take() ──▸ merge_put()   │
 *                                                          merge_read()
 *
 * CONFIG_CENTRAL_HALF_LEFT or CONFIG_CENTRAL_HALF_RIGHT says which half
 * the central is.  Its own scan goes to the merge as a frame of that
 * half.  The handoff listens for the other half and drops a packet that
 * carries the central's own half id.
 *
 * The transport calls back from an interrupt.  The nRF UARTE driver
 * raises that callback from the UARTE interrupt and, through its receive
 * timeout, from the system timer interrupt.  Both can preempt the scan
 * thread, so each handoff call runs under one spinlock.  Only
 * central_scan() touches the merge.
 *
 * The link is UART0, as in the Stage 3 instrument
 * (prototyping/stage3-uart/).  A board whose console is UART0 cannot run
 * this module, and central.c fails its build unless CONFIG_FAKE_SCAN is
 * set, which keeps main.c from calling central_init().  The UF2 variant
 * logs over USB CDC ACM and leaves UART0 to the link.
 *
 * No board has run this module.  The firmware of the other half, which
 * scans and sends, is not built.
 */

#ifndef CENTRAL_H
#define CENTRAL_H

#include "keymap_config.h"

#include <stdint.h>

/**
 * Start the central's own scan and the link.
 *
 * Call once, before central_scan().  he_scan_hw_init() starts the
 * calibration of this half's keys, which averages their rest level over
 * the first scans.  Keep them at rest that long.
 *
 * Returns 0, or the first error of he_scan_hw_init() or transport_init().
 */
int central_init(void);

/**
 * Run one scan and write the depth of every position.
 *
 * Scans the central's own keys, takes the other half's newest packet,
 * and reads the merge.  Blocks for the central's own scan.  Call from one
 * thread, once per scan period, after central_init() returned 0.
 *
 * @now_ms  When the scan is taken, on the k_uptime_get_32() clock.  The
 *          other half's packets are stamped on that clock as they arrive.
 * @depth   Receives every position, indexed by enum keymap_pos, as
 *          merge_read() writes it.  pipeline_scan_depth() takes it.
 */
void central_scan(uint32_t now_ms, uint16_t depth[KEYMAP_KEYS]);

#endif /* CENTRAL_H */
