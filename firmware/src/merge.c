/*
 * Merge -- implementation.
 */

#include "merge.h"

#include <string.h>

#define MERGE_LEN(a) (sizeof(a) / sizeof((a)[0]))

/* ---------------------------------------------------------------------
 * Tables
 * ------------------------------------------------------------------ */

/*
 * A half numbers its keys one row at a time, left to right, thumbs last
 * (enum he_scan_key), and a packet carries them in that order.
 */
const enum keymap_pos merge_positions[] = {
        /* PKT_HALF_LEFT */
        POS_L01,
        POS_L02,
        POS_L03,
        POS_L04,
        POS_L05,

        POS_L06,
        POS_L07,
        POS_L08,
        POS_L09,
        POS_L10,

        POS_L11,
        POS_L12,
        POS_L13,
        POS_L14,
        POS_L15,

        POS_LT1,
        POS_LT2,
        POS_LT3,

        /* PKT_HALF_RIGHT */
        POS_R01,
        POS_R02,
        POS_R03,
        POS_R04,
        POS_R05,

        POS_R06,
        POS_R07,
        POS_R08,
        POS_R09,
        POS_R10,

        POS_R11,
        POS_R12,
        POS_R13,
        POS_R14,
        POS_R15,

        POS_RT1,
        POS_RT2,
        POS_RT3,
};

_Static_assert(MERGE_LEN(merge_positions) == PKT_HALVES * PKT_KEY_COUNT,
               "PKT_HALVES * PKT_KEY_COUNT");
_Static_assert(PKT_HALVES *PKT_KEY_COUNT == KEYMAP_KEYS,
               "the two halves' keys are every keymap position");
_Static_assert(PKT_KEY_COUNT == KEYMAP_HAND_KEYS, "a packet carries one depth per key of a half");

/* ---------------------------------------------------------------------
 * API
 * ------------------------------------------------------------------ */

enum keymap_pos merge_key_pos(enum pkt_half half, uint8_t key)
{
    return merge_positions[half * PKT_KEY_COUNT + key];
}

void merge_init(struct merge *merge)
{
    for (int half = 0; half < PKT_HALVES; half++) {
        merge->half[half].link = MERGE_SILENT;
    }
}

void merge_put(struct merge *merge, const struct pkt_frame *frame, uint32_t now_ms)
{
    struct merge_half *half = &merge->half[frame->half];

    half->link = MERGE_LIVE;
    half->heard_ms = now_ms;
    memcpy(half->depth, frame->depth, sizeof(half->depth));
}

/*
 * The age is signed, so a frame stamped after now_ms is fresh instead of
 * 2^32 ms old.  Silence is kept as a state, not worked out from the stamp
 * each time: 2^32 ms after its last packet a half's stamp would read as
 * fresh again.
 */
static enum merge_link link_at(struct merge_half *half, uint32_t now_ms)
{
    if (half->link == MERGE_LIVE && (int32_t)(now_ms - half->heard_ms) > MERGE_TIMEOUT_MS) {
        half->link = MERGE_SILENT;
    }
    return half->link;
}

void merge_read(struct merge *merge, uint32_t now_ms, uint16_t depth[KEYMAP_KEYS])
{
    for (int h = 0; h < PKT_HALVES; h++) {
        struct merge_half *half = &merge->half[h];
        enum merge_link link = link_at(half, now_ms);

        for (uint8_t key = 0; key < PKT_KEY_COUNT; key++) {
            depth[merge_key_pos((enum pkt_half)h, key)] = link == MERGE_LIVE ? half->depth[key] : 0;
        }
    }
}
