/*
 * Handoff -- holds the newest packet of one half until the scan takes it.
 *
 * Pure C module, no RTOS dependencies.  Runs on the central device.
 *
 * The transport calls back with each packet of the other half from an
 * interrupt, and merge.h is not reentrant.  A handoff stands between the
 * two.  handoff_put() runs where the packet arrives and keeps it with its
 * arrival time.  handoff_take() runs in the scan thread, once per scan,
 * and copies the packet out for merge_put().  Only the scan thread then
 * touches the merge.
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
 * Why this handoff.  A prototype compiled five handoffs for the Cortex-M4
 * with the firmware's flags, ran the machine code in an emulator, and
 * fired the interrupt before every instruction of one scan.  The packet
 * copied out under a lock gave no wrong scan in 976 interrupt points.  It
 * ran 11 instructions with interrupts off, and its state took 48 bytes.
 * struct handoff adds the half it listens for and the stray count to that
 * state.  The others:
 *
 *   - A FIFO of stamped packets was correct too.  It ran 27 instructions
 *     with interrupts off, took 176 bytes for 4 entries, and copied each
 *     packet once more.
 *   - A lock around the merge itself, with merge_put() called from the
 *     interrupt, was correct too.  It ran about 417 instructions per scan
 *     with interrupts off, and two contexts shared the merge.
 *   - The same packet without a lock, guarded by a change counter, gave
 *     11 wrong scans in 982 at -Os, because the compiler moved the copy
 *     out of the retry loop.  With the whole packet volatile it was
 *     correct and ran 119 instructions in the interrupt, against 46.
 *   - merge_put() called from the interrupt with no guard gave 156 wrong
 *     scans in 836.
 *
 * These are instruction counts from an emulator, not times from a board.
 * They are the prototype's counts, not this module's.  In the firmware
 * the locked region is the whole handoff_take() call, copy loop included,
 * and runs more instructions than the prototype counted.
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
 * @frame   A valid packet from the transport.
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
