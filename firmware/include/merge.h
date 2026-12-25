/*
 * Merge -- joins the two halves into one scan of every key position.
 *
 * Pure C module, no RTOS dependencies.  Runs on the central device.
 *
 * Each half calibrates its own keys and sends their depths above rest in
 * a packet (packet.h), in its own key order.  merge_put() keeps the
 * newest packet of each half.  merge_read() writes one depth per
 * enum keymap_pos, the scan pipeline_scan_depth() takes.  The half the
 * central sits on has no link to cross: its scan goes to merge_put() as
 * a frame too, so both halves take one path.
 *
 * The central scans on its own clock, so a read takes whatever each half
 * sent last.  A half is in one of two states:
 *
 *   SILENT  ──merge_put()──▸                             LIVE
 *   LIVE    ──read more than MERGE_TIMEOUT_MS after──▸   SILENT
 *             its newest packet
 *
 * A live half reads as its newest packet, so a lost or late packet
 * repeats the depths before it.  A silent half reads as every key at
 * rest, depth 0, from the first read more than MERGE_TIMEOUT_MS after
 * its newest packet.  Rapid trigger turns that into a release, which the
 * keymap reports in its usual order, so a key last seen down does not
 * stay held.  When the half returns, each of its keys starts from rest:
 * one still at the actuation depth goes down again, and a shallower one
 * stays up.  A half that has sent nothing yet is silent.
 *
 * Depth, not a raw reading, is what makes this rule possible: 0 means
 * rest for every key, and no raw reading does.
 *
 * Not reentrant.  The link delivers packets in a context that preempts the
 * scan thread, so central.c hands each one to that thread through
 * handoff.h, and only that thread calls this module.
 */

#ifndef MERGE_H
#define MERGE_H

#include "keymap_config.h"
#include "packet.h"

#include <stdint.h>

/* ---------------------------------------------------------------------
 * Constants
 * ------------------------------------------------------------------ */

/*
 * Age of a half's newest packet above which the half is silent.
 *
 * A half with a key down sends a packet every ACTIVE period, 1 ms in
 * power_default_config (power.h), so this holds a key through 20 lost
 * packets in a row and releases it on the scan after them.  It is far below what a stuck key could
 * disturb: the 200 ms tap-hold time and a host's key repeat delay.  Not measured. Stage 3's
 * max_gap_us on a healthy link is the number to hold it against.
 */
#define MERGE_TIMEOUT_MS 20

/* ---------------------------------------------------------------------
 * Types
 * ------------------------------------------------------------------ */

enum merge_link {
    MERGE_SILENT,
    MERGE_LIVE,
};

/**
 * One half as the central last heard it.
 *
 * @link      Whether depth is fresh enough to read.
 * @heard_ms  When the newest packet arrived.  Meaningful while live.
 * @depth     The newest packet's depths, in the half's own key order.
 */
struct merge_half {
    enum merge_link link;
    uint32_t heard_ms;
    uint16_t depth[PKT_KEY_COUNT];
};

/**
 * Merge state.  Initialise with merge_init() before first use.
 */
struct merge {
    struct merge_half half[PKT_HALVES];
};

/* ---------------------------------------------------------------------
 * Tables (defined in merge.c)
 * ------------------------------------------------------------------ */

/*
 * Keymap position of each key of each half, a half's keys in the order
 * its packet carries them.  PKT_HALVES * PKT_KEY_COUNT entries, read
 * through merge_key_pos().
 */
extern const enum keymap_pos merge_positions[];

/* ---------------------------------------------------------------------
 * API
 * ------------------------------------------------------------------ */

/**
 * Keymap position of key number key of half.  key is below PKT_KEY_COUNT.
 */
enum keymap_pos merge_key_pos(enum pkt_half half, uint8_t key);

/**
 * Start (or restart) with both halves silent.
 */
void merge_init(struct merge *merge);

/**
 * Take a half's newest depths.
 *
 * @frame   The half and its depths: a packet from the link, or the
 *          central's own scan.
 * @now_ms  When the frame arrived, on the clock merge_read() is given.
 */
void merge_put(struct merge *merge, const struct pkt_frame *frame, uint32_t now_ms);

/**
 * Write one scan: the depth of every position, indexed by enum keymap_pos.
 *
 * A frame stamped later than now_ms is fresh.  The clock may wrap.
 *
 * @now_ms  When the scan is taken.
 * @depth   Receives every position: a live half's newest depths, and 0
 *          for each key of a silent half.
 */
void merge_read(struct merge *merge, uint32_t now_ms, uint16_t depth[KEYMAP_KEYS]);

#endif /* MERGE_H */
