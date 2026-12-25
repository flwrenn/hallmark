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
 * flight every second event would carry nothing.  A third would wait one
 * event longer, and after a lost packet every later scan would be that
 * much older.
 *
 * The central drops the first FLOW_IN_FLIGHT_MAX packets after a silence
 * longer than MERGE_TIMEOUT_MS.  By then Merge has released the half's
 * keys (merge.h).  The packets that were in the radio when the link faded
 * still arrive when it recovers, with the depths of a moment long past.
 * Without this rule a key that went up during the silence would go down
 * again, and type a second time.  At most FLOW_IN_FLIGHT_MAX packets can
 * be that old.  The sender hands over the one after them once the first of
 * them is acknowledged, which is after the silence.
 *
 * A half in SLEEP (power.h) sends every 100 ms, so the central drops each
 * of its packets.  Merge already reads such a half at rest, and every key
 * of it is.  The first key pressed reaches the central
 * FLOW_IN_FLIGHT_MAX scans later than it would without the rule.
 *
 * Not reentrant.  The caller makes the calls on one flow_tx, or on one
 * flow_rx, exclude each other.
 */

#ifndef FLOW_H
#define FLOW_H

#include "packet.h"

#include <stdbool.h>
#include <stdint.h>

/* Frames handed to the radio and not acknowledged.  Both halves count on it. */
#define FLOW_IN_FLIGHT_MAX 2

/* ---------------------------------------------------------------------
 * Types
 * ------------------------------------------------------------------ */

/**
 * The sender's side.  Initialise with flow_tx_init() for each connection.
 *
 * @in_flight  Frames the radio holds.
 * @waiting    newest has not been handed to the radio.
 * @newest     The newest frame.  Meaningful while waiting.
 */
struct flow_tx {
    uint8_t in_flight;
    bool waiting;
    struct pkt_frame newest;
};

/**
 * The central's side.  Initialise with flow_rx_init() for each connection.
 *
 * @heard     A packet has arrived on this connection.
 * @heard_ms  When the last one did.  Meaningful once heard.
 * @suspect   Packets still to drop.
 */
struct flow_rx {
    bool heard;
    uint32_t heard_ms;
    uint8_t suspect;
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
 * waits or FLOW_IN_FLIGHT_MAX are in flight.
 */
bool flow_tx_take(struct flow_tx *tx, struct pkt_frame *frame);

/**
 * One frame has left the radio: acknowledged, or refused when handed over.
 */
void flow_tx_done(struct flow_tx *tx);

/**
 * Start a connection.  A new connection holds no old packet, so its first
 * packet is taken.
 */
void flow_rx_init(struct flow_rx *rx);

/**
 * Whether a packet that arrives at now_ms may go to the merge.  Call once
 * for each packet, in the order they arrive.
 *
 * @now_ms  When it arrived, on the clock merge_put() is given.
 */
bool flow_rx_accept(struct flow_rx *rx, uint32_t now_ms);

#endif /* FLOW_H */
