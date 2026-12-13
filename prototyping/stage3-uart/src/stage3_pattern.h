/*
 * The test pattern the Stage 3 peripheral sends in each inter-half packet.
 * Plain C with no Zephyr headers, so the host tests compile it.
 *
 * Each packet is a real struct pkt_frame from firmware/include/packet.h.
 * Its 18 depths, 12 bits each, carry a test pattern instead of key depths:
 *
 *   depth[0..2]   tick number, 12 bits at a time from the low end
 *   depth[3..4]   ticks skipped before this one (16 bits), low 12 bits first
 *   depth[5..17]  check words: each is the word five places before it,
 *                 XORed with STAGE3_CHECK_ODD or STAGE3_CHECK_EVEN
 *
 * The check words let the central catch a corrupt packet whose CRC
 * still passed.  About 4% of packets carry a PKT_SYNC byte inside them,
 * which the parser resyncs from when it rejects a candidate.
 */

#ifndef STAGE3_PATTERN_H
#define STAGE3_PATTERN_H

#include "packet.h"

#include <stdbool.h>
#include <stdint.h>

#define STAGE3_HALF PKT_HALF_RIGHT

#define STAGE3_WORD_BITS   12
#define STAGE3_WORD_MASK   0x0FFFu
#define STAGE3_DATA_WORDS  5
#define STAGE3_CHECK_ODD   0x0C3Cu
#define STAGE3_CHECK_EVEN  0x03C3u
#define STAGE3_SKIP_INDEX  3
#define STAGE3_SKIP_INDEX2 4

_Static_assert(STAGE3_WORD_MASK == PKT_DEPTH_MAX, "a pattern word fills one packet depth");

static inline void stage3_frame_make(uint32_t tick, uint16_t skipped, struct pkt_frame *frame)
{
    frame->half = STAGE3_HALF;
    frame->depth[0] = (uint16_t)(tick & STAGE3_WORD_MASK);
    frame->depth[1] = (uint16_t)((tick >> STAGE3_WORD_BITS) & STAGE3_WORD_MASK);
    frame->depth[2] = (uint16_t)(tick >> (2 * STAGE3_WORD_BITS));
    frame->depth[STAGE3_SKIP_INDEX] = (uint16_t)(skipped & STAGE3_WORD_MASK);
    frame->depth[STAGE3_SKIP_INDEX2] = (uint16_t)(skipped >> STAGE3_WORD_BITS);
    for (int k = STAGE3_DATA_WORDS; k < PKT_KEY_COUNT; k++) {
        frame->depth[k] = (uint16_t)(frame->depth[k - STAGE3_DATA_WORDS] ^
                                     (k % 2 != 0 ? STAGE3_CHECK_ODD : STAGE3_CHECK_EVEN));
    }
}

static inline uint32_t stage3_frame_tick(const struct pkt_frame *frame)
{
    return frame->depth[0] | ((uint32_t)frame->depth[1] << STAGE3_WORD_BITS) |
           ((uint32_t)frame->depth[2] << (2 * STAGE3_WORD_BITS));
}

static inline uint16_t stage3_frame_skipped(const struct pkt_frame *frame)
{
    return (uint16_t)(frame->depth[STAGE3_SKIP_INDEX] |
                      (frame->depth[STAGE3_SKIP_INDEX2] << STAGE3_WORD_BITS));
}

static inline bool stage3_frame_matches(const struct pkt_frame *frame,
                                        const struct pkt_frame *expected)
{
    if (frame->half != expected->half) {
        return false;
    }
    for (int k = 0; k < PKT_KEY_COUNT; k++) {
        if (frame->depth[k] != expected->depth[k]) {
            return false;
        }
    }
    return true;
}

/* True when frame is exactly what stage3_frame_make() builds for its own tick and skip count. */
static inline bool stage3_frame_intact(const struct pkt_frame *frame)
{
    struct pkt_frame expected;

    stage3_frame_make(stage3_frame_tick(frame), stage3_frame_skipped(frame), &expected);
    return stage3_frame_matches(frame, &expected);
}

#endif
