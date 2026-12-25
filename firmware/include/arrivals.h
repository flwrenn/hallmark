/*
 * Arrivals -- counts the packets of the other half and the longest gap
 * between two of them.
 *
 * Pure C module, no RTOS dependencies.  Runs on the central, in a build
 * with CONFIG_FAKE_HALF=y, which tests the link on bare boards.  A half
 * that scans every 1 ms sends 1000 packets a second, so the count is the
 * share the link delivered.  The longest gap is the number to hold against
 * MERGE_TIMEOUT_MS.  Over the radio, packets that flow.h drops never reach
 * central.c, so they are missing from the count and lengthen the gap.
 *
 * Not reentrant.  central.c calls both functions under the lock of its
 * handoff.
 */

#ifndef ARRIVALS_H
#define ARRIVALS_H

#include <stdbool.h>
#include <stdint.h>

/**
 * Packets since the last arrivals_take().  Zero-initialised is empty.
 *
 * @packets         How many arrived.
 * @longest_gap_ms  The longest time between two of them, or between the
 *                  last one before arrivals_take() and the first one after.
 * @last_ms         When the newest one arrived.  Meaningful once heard.
 * @heard           A packet has arrived.
 */
struct arrivals {
    uint32_t packets;
    uint32_t longest_gap_ms;
    uint32_t last_ms;
    bool heard;
};

/**
 * Count one packet that arrived at now_ms.
 */
void arrivals_note(struct arrivals *arrivals, uint32_t now_ms);

/**
 * Return the counts and start again from 0.  The gap that is open at
 * now_ms counts here as far as it has grown, and in full once it closes.
 * The newest packet can be stamped later than now_ms.  A silence of more
 * than 24 days is not counted.
 */
struct arrivals arrivals_take(struct arrivals *arrivals, uint32_t now_ms);

#endif /* ARRIVALS_H */
