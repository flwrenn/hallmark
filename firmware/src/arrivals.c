/*
 * Arrivals -- implementation.
 */

#include "arrivals.h"

/* The gap is signed, so a packet stamped after now_ms leaves none, not one of 2^32 ms. */
static void close_gap(struct arrivals *arrivals, uint32_t now_ms)
{
    int32_t gap_ms = (int32_t)(now_ms - arrivals->last_ms);

    if (arrivals->heard && gap_ms > (int32_t)arrivals->longest_gap_ms) {
        arrivals->longest_gap_ms = (uint32_t)gap_ms;
    }
}

void arrivals_note(struct arrivals *arrivals, uint32_t now_ms)
{
    close_gap(arrivals, now_ms);
    arrivals->packets++;
    arrivals->last_ms = now_ms;
    arrivals->heard = true;
}

struct arrivals arrivals_take(struct arrivals *arrivals, uint32_t now_ms)
{
    struct arrivals taken;

    close_gap(arrivals, now_ms);
    taken = *arrivals;
    arrivals->packets = 0;
    arrivals->longest_gap_ms = 0;
    return taken;
}
