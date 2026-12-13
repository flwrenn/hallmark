#ifndef STAGE6_WINDOW_H
#define STAGE6_WINDOW_H

#include "channels.h"
#include <stddef.h>

#define GAP_BUCKETS 10
#define MISS_LOG    48

struct stage6_window {
    uint16_t handle;
    uint32_t expected;
    bool primed;
    uint32_t start_seq;
    uint32_t start_dropped;
    uint32_t received;
    uint32_t stray;
    uint32_t src_dropped;
    uint32_t next_seq;
    int64_t first_rx_us;
    int64_t last_rx_us;
    uint32_t max_gap_us;
    uint32_t gap_ms[GAP_BUCKETS];
    uint32_t reports;
    uint32_t events;
    uint16_t last_event;
    int64_t first_event_us;
    int64_t last_event_us;
    uint32_t crc_ok;
    uint32_t crc_err;
    uint32_t nak;
    uint32_t rx_timeout;
    uint32_t channel_events[STAGE6_CHANNELS];
    uint32_t channel_missed[STAGE6_CHANNELS];
    uint32_t missed;
    uint32_t miss_at[MISS_LOG];
    bool done;
};

/* Returns true once, when the last stream reaches the end of its window. */
bool stage6_receive(struct stage6_window *windows, size_t count, size_t index, uint32_t seq,
                    uint32_t dropped, int64_t now);

/* Only reports between a link's first and last notifications count. */
struct stage6_window *stage6_event(struct stage6_window *windows, size_t count, uint16_t handle,
                                   uint16_t counter, int64_t now);

#endif
