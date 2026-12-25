/*
 * Handoff -- holds the newest packet of one half until the scan takes it.
 *
 * Pure C module, no RTOS dependencies.  Runs on the central device.
 *
 * The link calls back with each packet of the other half from a context
 * that preempts the scan, and merge.h is not reentrant.  A handoff stands
 * between the two.  handoff_put() runs where the packet arrives and keeps
 * it with its arrival time.  handoff_take() runs in the scan thread, once
 * per scan, and copies the packet out for merge_put().  Only the scan
 * thread then touches the merge.
 *
 * A handoff holds one packet, not a queue of them.  The merge keeps only
 * the newest packet of each half, so a queue would hold a backlog that
 * the merge discards.  A packet that arrives before the scan took the one
 * before it replaces that one.
 *
 * A handoff listens for one half and drops a packet of any other half.
 * On the central such a packet carries the central's own half id, which
 * means both boards were built as the same half.  Given to the merge, it
 * would replace the central's own scan.
 *
 * Not reentrant.  handoff_put() and handoff_take() must not interleave,
 * and the caller makes them exclude each other.  central.c holds a
 * spinlock around each call.
 *
 * Why one packet under a lock.  docs/firmware.md, "Joining the halves",
 * has the comparison with a FIFO, a lock around the merge, and a copy
 * guarded by a change counter in place of a lock.  That last one lost
 * packets at -Os, because the compiler moved the copy out of its retry
 * loop.  Of the handoffs that take a lock and gave no wrong scan, this one
 * keeps interrupts off for the fewest instructions.
 */

#ifndef HANDOFF_H
#define HANDOFF_H

#include "packet.h"

#include <stdbool.h>
#include <stdint.h>

/* ---------------------------------------------------------------------
 * Types
 * ------------------------------------------------------------------ */

/**
 * Handoff state.  Initialise with handoff_init() before first use.
 *
 * @half      The half this handoff listens for.
 * @fresh     frame has not been taken yet.
 * @heard_ms  When frame arrived.  Meaningful while fresh.
 * @frame     The newest packet.  Meaningful while fresh.
 */
struct handoff {
    enum pkt_half half;
    bool fresh;
    uint32_t heard_ms;
    struct pkt_frame frame;
};

/* ---------------------------------------------------------------------
 * API
 * ------------------------------------------------------------------ */

/**
 * Start (or restart) with no packet waiting.
 *
 * @half  The half to listen for.
 */
void handoff_init(struct handoff *handoff, enum pkt_half half);

/**
 * Keep frame as the newest packet.  It replaces a packet that still waits.
 *
 * A frame of another half than the one handoff listens for is dropped.
 * A packet that waits is left as it was.
 *
 * @frame   A valid packet from the link.
 * @now_ms  When the frame arrived, on the clock merge_read() is given.
 */
void handoff_put(struct handoff *handoff, const struct pkt_frame *frame, uint32_t now_ms);

/**
 * Take the packet that waits.  Each packet is taken once.
 *
 * @frame     Receives the newest packet.
 * @heard_ms  Receives the time handoff_put() was given with it.
 *
 * Returns true when a packet arrived since the last take, and false with
 * nothing written when none did.
 */
bool handoff_take(struct handoff *handoff, struct pkt_frame *frame, uint32_t *heard_ms);

#endif /* HANDOFF_H */
