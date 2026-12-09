/*
 * Handoff -- implementation.
 */

#include "handoff.h"

void handoff_init(struct handoff *handoff, enum pkt_half half)
{
    *handoff = (struct handoff){.half = half};
}

void handoff_put(struct handoff *handoff, const struct pkt_frame *frame, uint32_t now_ms)
{
    if (frame->half != handoff->half) {
        return;
    }
    handoff->frame = *frame;
    handoff->heard_ms = now_ms;
    handoff->fresh = true;
}

bool handoff_take(struct handoff *handoff, struct pkt_frame *frame, uint32_t *heard_ms)
{
    if (!handoff->fresh) {
        return false;
    }
    *frame = handoff->frame;
    *heard_ms = handoff->heard_ms;
    handoff->fresh = false;
    return true;
}
