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
    *tx = (struct flow_tx){.limit = FLOW_IN_FLIGHT_MAX};
}

void flow_tx_put(struct flow_tx *tx, const struct pkt_frame *frame)
{
    tx->newest = *frame;
    tx->waiting = true;
}

bool flow_tx_take(struct flow_tx *tx, struct pkt_frame *frame)
{
    if (!tx->waiting || tx->in_flight >= tx->limit) {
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

void flow_rx_init(struct flow_rx *rx)
{
    *rx = (struct flow_rx){0};
}

/*
 * While packets are taken, an old one is only late: Merge has not released
 * anything, and it still reads the scans in order.
 */
bool flow_rx_accept(struct flow_rx *rx, uint32_t now_ms)
{
    bool taking = rx->run > FLOW_RECOVERY_PACKETS;
    uint32_t longest_ms = taking ? MERGE_TIMEOUT_MS : FLOW_RECOVERY_GAP_MS;

    if (now_ms - rx->heard_ms > longest_ms) {
        rx->run = 1;
    } else if (!taking) {
        rx->run++;
    }
    rx->heard_ms = now_ms;
    return rx->run > FLOW_RECOVERY_PACKETS;
}
