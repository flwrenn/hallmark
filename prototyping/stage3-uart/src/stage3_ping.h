#ifndef STAGE3_PING_H
#define STAGE3_PING_H

#include "stage3_pattern.h"

/* The stream uses RIGHT. LEFT carries a nonzero sequence in place of the tick.
 * A distinct reply pattern keeps a local TX-to-RX loop from answering a ping. */
enum stage3_ping_kind {
    STAGE3_REQUEST = 0,
    STAGE3_ECHO = 1,
};

static inline void stage3_ping_make(uint32_t seq, enum stage3_ping_kind kind,
                                    struct pkt_frame *frame)
{
    stage3_frame_make(seq, kind, frame);
    frame->half = PKT_HALF_LEFT;
}

static inline bool stage3_ping_matches(const struct pkt_frame *frame, uint32_t seq,
                                       enum stage3_ping_kind kind)
{
    struct pkt_frame expected;

    stage3_ping_make(seq, kind, &expected);
    return seq != 0 && stage3_frame_matches(frame, &expected);
}

struct stage3_ping {
    uint32_t pending;
    uint32_t sent_cycle;
    uint32_t rtt_cycles;
    uint32_t mismatched;
};

static inline bool stage3_ping_receive(struct stage3_ping *ping, const struct pkt_frame *frame,
                                       uint32_t now)
{
    if (ping->pending == 0 || frame->half == STAGE3_HALF) {
        return false;
    }
    if (!stage3_ping_matches(frame, ping->pending, STAGE3_ECHO)) {
        ping->mismatched++;
        return false;
    }
    ping->rtt_cycles = now - ping->sent_cycle;
    ping->pending = 0;
    return true;
}

#endif
