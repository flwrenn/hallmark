/*
 * Central -- one scan of every key position, from both halves.
 *
 * Zephyr module, so the host tests do not compile it.  Runs on the
 * central device, the half on USB.  It owns what joins the two halves:
 * the central's own scan (he_scan_hw.h), the merge state (merge.h), and
 * the handoff between the link (link.h) and the merge (handoff.h).
 *
 *   own keys:    he_scan_hw_run() ────────────────────────▸ merge_put()
 *                         └──▸ power_hw_scan() ──▸ the time to the next scan
 *   other half:  link ───────▸ handoff_put()                    │
 *                              handoff_take() ──▸ merge_put()   │
 *                                                          merge_read()
 *
 * link.h says which half this board is.  Its own scan goes to the merge
 * as a frame of that half.  The handoff listens for the other half and
 * drops a packet that carries the central's own half id.
 *
 * The link calls back from a context that can preempt the scan thread
 * (link.h), so each handoff call runs under one spinlock.  Over the cable
 * it is an interrupt: the nRF UARTE driver raises the callback from the
 * UARTE interrupt and, through its receive timeout, from the system timer
 * interrupt.  Over the radio it is a cooperative thread, which the lock
 * holds off as well.  Only central_scan() touches the merge.
 *
 * No board has run this module.  peripheral.h is the other end of the
 * link: the half that scans and sends.
 */

#ifndef CENTRAL_H
#define CENTRAL_H

#include "keymap_config.h"

#include <stdint.h>

/**
 * Start the central's own scan, its power state, and the link.
 *
 * Call once, before central_scan().  he_scan_hw_init() starts the
 * calibration of this half's keys, which averages their rest level over
 * the first scans.  Keep them at rest that long.
 *
 * Returns 0, or the first error of he_scan_hw_init() or link_init().
 */
int central_init(void);

/**
 * Run one scan and write the depth of every position.
 *
 * Scans the central's own keys, takes the other half's newest packet,
 * reads the merge, and takes the scan's power step.  Blocks for the
 * central's own scan, and for a battery reading when one is due, which
 * is never on USB power.  Call from one thread, after central_init()
 * returned 0.
 *
 * @now_ms  When the scan is taken, on the k_uptime_get_32() clock.  The
 *          other half's packets are stamped on that clock as they arrive.
 * @depth   Receives every position, indexed by enum keymap_pos, as
 *          merge_read() writes it.  pipeline_scan_depth() takes it.
 *
 * Returns the time from this scan to the next, in microseconds, as
 * power_hw_scan() gives it for the central's own keys.  On USB power
 * that is the ACTIVE period (power_hw.h).  The next scan is due that
 * long after this one was due, not after this call returns.
 */
uint32_t central_scan(uint32_t now_ms, uint16_t depth[KEYMAP_KEYS]);

#endif /* CENTRAL_H */
