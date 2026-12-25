/*
 * Flow -- implementation.
 */

#include "flow.h"

#include "merge.h"

/* ---------------------------------------------------------------------
 * Sender
 * ------------------------------------------------------------------ */

void flow_tx_init(struct flow_tx *tx)
{
    *tx = (struct flow_tx){0};
}

void flow_tx_put(struct flow_tx *tx, const struct pkt_frame *frame)
{
    tx->newest = *frame;
    tx->waiting = true;
}

bool flow_tx_take(struct flow_tx *tx, struct pkt_frame *frame)
{
    if (!tx->waiting || tx->in_flight >= FLOW_IN_FLIGHT_MAX) {
        return false;
    }
    *frame = tx->newest;
    tx->waiting = false;
    tx->in_flight++;
    return true;
}

/*
 * A frame of the connection before this one can be reported after
 * flow_tx_init(), so the count stops at 0.
 */
void flow_tx_done(struct flow_tx *tx)
{
    if (tx->in_flight > 0) {
        tx->in_flight--;
    }
}

/* ---------------------------------------------------------------------
 * Central
 * ------------------------------------------------------------------ */

void flow_rx_init(struct flow_rx *rx)
{
    *rx = (struct flow_rx){0};
}

/* A second silence while packets are still suspect starts the count again. */
bool flow_rx_accept(struct flow_rx *rx, uint32_t now_ms)
{
    if (rx->heard && now_ms - rx->heard_ms > MERGE_TIMEOUT_MS) {
        rx->suspect = FLOW_IN_FLIGHT_MAX;
    }
    rx->heard = true;
    rx->heard_ms = now_ms;
    if (rx->suspect > 0) {
        rx->suspect--;
        return false;
    }
    return true;
}
