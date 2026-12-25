/*
 * Flow -- implementation.
 */

#include "flow.h"

#include "merge.h"

#include <string.h>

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
 * The count stops at 0.  If it wrapped, one report too many would stop the
 * half from sending until the next connection.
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

void flow_rx_init(struct flow_rx *rx, uint32_t now_ms)
{
    rx->taken = false;
    for (int i = 0; i < FLOW_IN_FLIGHT_MAX; i++) {
        rx->heard_ms[i] = now_ms;
    }
}

/*
 * While packets are taken, an old one is only late: Merge has not released
 * anything, and it still reads the scans in order.
 */
bool flow_rx_accept(struct flow_rx *rx, uint32_t now_ms)
{
    uint32_t silence_ms = now_ms - rx->heard_ms[FLOW_IN_FLIGHT_MAX - 1];
    uint32_t oldest_scan_ms = now_ms - rx->heard_ms[0];

    rx->taken = (rx->taken && silence_ms <= MERGE_TIMEOUT_MS) || oldest_scan_ms <= MERGE_TIMEOUT_MS;
    memmove(&rx->heard_ms[0], &rx->heard_ms[1], (FLOW_IN_FLIGHT_MAX - 1) * sizeof(rx->heard_ms[0]));
    rx->heard_ms[FLOW_IN_FLIGHT_MAX - 1] = now_ms;
    return rx->taken;
}
