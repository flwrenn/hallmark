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
 * others: one event with two in flight, two with three.
 *
 * The central drops a packet that can hold an old scan, once the half has
 * been silent for longer than MERGE_TIMEOUT_MS.  From then on Merge reads
 * the half at rest (merge.h), which releases its keys.  The packets that
 * were in the radio when the link faded still arrive when it recovers.
 * Without this rule a key that went up during the silence would go down
 * again, and type a second time.
 *
 * The limit in flight tells the central how old a packet can be.  The
 * sender hands a packet over only once the one FLOW_IN_FLIGHT_MAX before
 * it is acknowledged, so after that one arrived:
 *
 *   arrivals   A ──── B ──── C        C was handed over after A arrived
 *              ╰── C's age ──╯
 *
 * After a silence the central drops packets until that age is
 * MERGE_TIMEOUT_MS or less, and then takes every one until the next
 * silence.  The scan in a packet can be one scan period older than that,
 * because it may have waited here for the acknowledgement.  A new
 * connection changes nothing: its packets are all handed over after the
 * last one of the connection before it arrived.
 *
 * What a keyboard shows of this:
 *   - A key that went up before Merge released it does not go down again.
 *   - A key held for longer goes down again when the half returns, as
 *     merge.h says.  It can have gone up in the last MERGE_TIMEOUT_MS, and
 *     then a later packet releases it.
 *   - A half in SLEEP (power.h) sends every 100 ms, so the central drops
 *     each of its packets.  Merge already reads such a half at rest, and
 *     every key of it is.  The first key pressed reaches the central
 *     FLOW_IN_FLIGHT_MAX scans later than it would without the rule, and a
 *     press that lasts no longer than that is lost.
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
 * The central's side.  Initialise with flow_rx_init() once, not for each
 * connection.
 *
 * @taken     The last packet went to the merge.
 * @heard_ms  When each of the last packets arrived, the oldest first.
 */
struct flow_rx {
    bool taken;
    uint32_t heard_ms[FLOW_IN_FLIGHT_MAX];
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
 *
 * Call it only for a frame taken since the last flow_tx_init().  A report
 * from an earlier connection would let the radio hold one frame more than
 * the central counts on.
 */
void flow_tx_done(struct flow_tx *tx);

/**
 * Start with the half silent.  Call before the half can send.
 *
 * @now_ms  The time, on the clock flow_rx_accept() is given.
 */
void flow_rx_init(struct flow_rx *rx, uint32_t now_ms);

/**
 * Whether a packet that arrives at now_ms may go to the merge.  Call once
 * for each packet, in the order they arrive.  The clock may wrap, and a
 * silence of one whole turn of it, 49.7 days, reads as none.
 *
 * @now_ms  When it arrived, on the clock merge_put() is given.
 */
bool flow_rx_accept(struct flow_rx *rx, uint32_t now_ms);

#endif /* FLOW_H */
