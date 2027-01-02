/*
 * Flow -- keeps a radio link on the newest scan.
 *
 * Pure C module, no RTOS dependencies.  Runs on both halves: flow_tx on
 * the half that sends its keys, flow_rx on the central.
 *
 * A radio sends a packet again until the other half acknowledges it, in
 * order.  Nothing that was handed to the radio can be taken back, so a
 * packet that waits there grows old.  Two rules follow.
 *
 * The sender hands over at most FLOW_IN_FLIGHT_MAX frames that are not
 * acknowledged.  A scan that finds that many keeps its frame here, and a
 * later scan replaces it.  The next acknowledgement sends the newest one.
 *
 *   scan ──▸ flow_tx_put() ──▸ flow_tx_take() ──▸ radio
 *                                  ▴               │
 *                                  └─ flow_tx_done() ◂─ acknowledged
 *
 * Two in flight is what a link with one packet per connection event
 * needs.  The acknowledgement of a packet comes with the next event, so
 * the packet of that event has to be in the radio before it.  With one in
 * flight every second event would carry nothing.  Lost packets fill the
 * radio, and it stays full, so every scan after them waits behind the
 * others: one event with two in flight, two with three.  On two boards
 * three delivered no more scans, and made them 0.9 to 1.0 ms older.
 *
 * The central drops a packet that can hold an old scan, once the half has
 * been silent for longer than MERGE_TIMEOUT_MS.  From then on Merge reads
 * the half at rest (merge.h), which releases its keys.  The packets that
 * were in the radio when the link faded still arrive when it recovers.
 * Without this rule a key that went up during the silence would go down
 * again, and type a second time.
 *
 * The limit in flight tells the central how old a scan can be.  Take four
 * packets that arrive one after the other:
 *
 *   A ──── B ──── C ──── D        D was scanned after A arrived
 *
 * C was handed over once A was acknowledged, so after A arrived.  D was
 * scanned after that: either it went to the radio at once, or it waited
 * here behind B and C.  So the central drops FLOW_RECOVERY_PACKETS packets
 * after a silence, and the scan in the next one is from after the silence.
 * It starts again when two of them arrive more than FLOW_RECOVERY_GAP_MS
 * apart, so that the scan is recent too.  From then on it takes every
 * packet until the next silence.  A new connection changes nothing: its
 * scans are all from after the last packet of the one before it.
 *
 * What a keyboard shows of this:
 *   - A key the half scans up in the first MERGE_TIMEOUT_MS of a silence
 *     does not go down again.
 *   - A key still down when the half returns goes down again, as merge.h
 *     says.  The scan that says so is at most FLOW_RECOVERY_PACKETS gaps
 *     old.  If the key went up since, a later packet releases it.
 *   - A half in SLEEP (power.h) sends every 100 ms, and the central drops
 *     packets that arrive that far apart.  Merge already reads such a half
 *     at rest, and every key of it is.  The first key pressed then reaches
 *     the central FLOW_RECOVERY_PACKETS packets later than it would
 *     without the rule, and a press that lasts no longer than that is lost.
 *
 * Not reentrant.  The caller makes the calls on one flow_tx, or on one
 * flow_rx, exclude each other, and hands frames to the radio in the order
 * it took them.
 */

#ifndef FLOW_H
#define FLOW_H

#include "packet.h"

#include <stdbool.h>
#include <stdint.h>

/* Frames handed to the radio and not acknowledged.  Both halves count on it. */
#define FLOW_IN_FLIGHT_MAX 2

/* Packets the central drops after a silence: those in flight, and one that waited to be. */
#define FLOW_RECOVERY_PACKETS (FLOW_IN_FLIGHT_MAX + 1)

/*
 * Longest time between two of them, and between the last and the one that
 * is taken.  A half in IDLE sends every 10 ms, and a link that has no 1 ms
 * interval yet carries a packet as often, so it is above that.  Not
 * measured.
 */
#define FLOW_RECOVERY_GAP_MS 12

/* ---------------------------------------------------------------------
 * Types
 * ------------------------------------------------------------------ */

/**
 * The sender's side.  Initialise with flow_tx_init() for each connection.
 *
 * @limit      Frames the radio may hold, FLOW_IN_FLIGHT_MAX.  Only a test of
 *             the link sets another one (link_test.h).
 * @in_flight  Frames the radio holds.
 * @waiting    newest has not been handed to the radio.
 * @newest     The newest frame.  Meaningful while waiting.
 */
struct flow_tx {
    uint8_t limit;
    uint8_t in_flight;
    bool waiting;
    struct pkt_frame newest;
};

/**
 * The central's side.  Initialise with flow_rx_init() once, not for each
 * connection.
 *
 * @run       Packets since the last gap.  It stops above
 *            FLOW_RECOVERY_PACKETS, where packets are taken.
 * @heard_ms  When the last one arrived.  Meaningful while run is above 0.
 */
struct flow_rx {
    uint8_t run;
    uint32_t heard_ms;
};

/* ---------------------------------------------------------------------
 * API
 * ------------------------------------------------------------------ */

/**
 * Start a connection with nothing in flight and no frame waiting.
 */
void flow_tx_init(struct flow_tx *tx);

/**
 * Keep frame as the newest.  It replaces one that still waits.
 */
void flow_tx_put(struct flow_tx *tx, const struct pkt_frame *frame);

/**
 * Take the waiting frame if the radio may have another.
 *
 * Returns true and writes *frame, which then counts as in flight until
 * flow_tx_done().  Returns false and leaves *frame as it was when no frame
 * waits or the limit is in flight.
 */
bool flow_tx_take(struct flow_tx *tx, struct pkt_frame *frame);

/**
 * One frame has left the radio: acknowledged, or refused when handed over.
 *
 * Call it only for a frame taken since the last flow_tx_init().  A report
 * from an earlier connection would let the radio hold one frame more than
 * the central counts on.
 */
void flow_tx_done(struct flow_tx *tx);

/**
 * Start with the half silent.  Call before the first packet can arrive.
 */
void flow_rx_init(struct flow_rx *rx);

/**
 * Whether a packet that arrives at now_ms may go to the merge.  Call once
 * for each packet, in the order they arrive.  The clock may wrap, and a
 * silence of one whole turn of it, 49.7 days, reads as none.
 *
 * @now_ms  When it arrived, on the clock merge_put() is given.  A stamp
 *          later than the next connection event can let an old scan through.
 */
bool flow_rx_accept(struct flow_rx *rx, uint32_t now_ms);

#endif /* FLOW_H */
