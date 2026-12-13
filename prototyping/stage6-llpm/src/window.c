#include "window.h"

bool stage6_receive(struct stage6_window *windows, size_t count, size_t index, uint32_t seq,
                    uint32_t dropped, int64_t now)
{
    struct stage6_window *w = &windows[index];

    if (w->done) {
        return false;
    }
    if (seq < w->next_seq) {
        w->stray++;
        return false;
    }
    w->next_seq = seq + 1;
    /* CCC writes start the streams at different times. Exclude the lead-in on
     * both links, including sender skips, until both have delivered a packet. */
    if (count == 2 && (!windows[0].primed || !windows[1].primed)) {
        w->primed = true;
        w->start_seq = seq + 1;
        w->start_dropped = dropped;
        return false;
    }

    uint32_t tick = seq - w->start_seq;
    if (tick < w->expected) {
        if (w->received > 0) {
            uint32_t gap = (uint32_t)(now - w->last_rx_us);
            uint32_t ms = (gap + 500) / 1000;

            if (gap > w->max_gap_us) {
                w->max_gap_us = gap;
            }
            w->gap_ms[ms < GAP_BUCKETS ? ms : GAP_BUCKETS - 1]++;
        } else {
            w->first_rx_us = now;
        }
        w->last_rx_us = now;
        w->received++;
    }
    /* A skipped final tick closes on the next packet, outside the count. */
    if (tick < w->expected - 1) {
        return false;
    }
    w->src_dropped = dropped - w->start_dropped;
    w->done = true;
    return count == 1 || windows[1 - index].done;
}

struct stage6_window *stage6_event(struct stage6_window *windows, size_t count, uint16_t handle,
                                   uint16_t counter, int64_t now)
{
    for (size_t i = 0; i < count; i++) {
        struct stage6_window *w = &windows[i];

        if (w->handle != handle || w->received == 0 || w->done) {
            continue;
        }
        if (w->reports > 0) {
            w->events += (uint16_t)(counter - w->last_event);
        } else {
            w->first_event_us = now;
        }
        w->last_event = counter;
        w->last_event_us = now;
        w->reports++;
        return w;
    }
    return NULL;
}
