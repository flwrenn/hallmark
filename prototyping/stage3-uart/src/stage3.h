/*
 * Shared by both roles of the Stage 3 UART instrument: the test pattern
 * the peripheral sends in each inter-half packet, and what each role
 * file gives main.c.
 *
 * Each packet is a real struct pkt_frame from firmware/include/packet.h.
 * Its six positions carry a test pattern instead of key readings:
 *
 *   pos[0], pos[1]  tick number, low and high half
 *   pos[2]          ticks skipped before this one, low 16 bits
 *   pos[3..5]       check words derived from the tick number
 *
 * The check words let the central catch a corrupt packet whose CRC
 * still passed.  About 3% of packets carry a PKT_SYNC byte inside them,
 * which the parser resyncs from when it rejects a candidate.
 */

#ifndef STAGE3_H
#define STAGE3_H

#include "packet.h"

#include <zephyr/device.h>
#include <zephyr/sys/util.h>
#include <stdbool.h>
#include <stdint.h>

#define STAGE3_RATE_HZ   1000
#define STAGE3_PERIOD_US (USEC_PER_SEC / STAGE3_RATE_HZ)
#define STAGE3_HALF      PKT_HALF_RIGHT

static inline void stage3_frame_make(uint32_t tick, uint16_t skipped, struct pkt_frame *frame)
{
    uint16_t lo = (uint16_t)tick;
    uint16_t hi = (uint16_t)(tick >> 16);

    frame->half = STAGE3_HALF;
    frame->pos[0] = lo;
    frame->pos[1] = hi;
    frame->pos[2] = skipped;
    frame->pos[3] = (uint16_t)~lo;
    frame->pos[4] = lo ^ 0xA5A5;
    frame->pos[5] = hi ^ 0x5A5A;
}

static inline uint32_t stage3_frame_tick(const struct pkt_frame *frame)
{
    return frame->pos[0] | ((uint32_t)frame->pos[1] << 16);
}

static inline uint16_t stage3_frame_skipped(const struct pkt_frame *frame)
{
    return frame->pos[2];
}

/* True when frame is exactly what stage3_frame_make() builds for its own tick and skip count. */
static inline bool stage3_frame_intact(const struct pkt_frame *frame)
{
    struct pkt_frame expected;

    stage3_frame_make(stage3_frame_tick(frame), stage3_frame_skipped(frame), &expected);
    if (frame->half != expected.half) {
        return false;
    }
    for (int k = 0; k < PKT_KEY_COUNT; k++) {
        if (frame->pos[k] != expected.pos[k]) {
            return false;
        }
    }
    return true;
}

extern const char stage3_role_name[];

/* Starts the transport on uart and then the role. Returns transport_init()'s result. */
int stage3_role_start(const struct device *uart);

/* Runs the role's command name with arg. Returns false when the role has no such command. */
bool stage3_role_command(const char *name, const char *arg);

/* Prints the role's ",key=value" fields of the INFO line, without a newline. */
void stage3_role_info(void);

/* Whether the LED should be lit now. */
bool stage3_role_led(void);

#endif
