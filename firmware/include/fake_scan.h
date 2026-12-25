/*
 * Fake Scan -- stands in for keys on a bare board.
 *
 * Pure C with no RTOS dependencies, but not an algorithm module.  It
 * makes up the readings a scan of real keys would return, so the rest of
 * the firmware runs on a board with no sensor wired.  The default build
 * scans real keys and never calls it.  Two builds do:
 *
 *   CONFIG_FAKE_SCAN=y   One board stands in for both halves.  main.c calls
 *                        fake_scan_read() in place of central_scan().
 *   CONFIG_FAKE_HALF=y   Each board stands in for its own keys alone, and
 *                        the link between the two is real.  he_scan_fake.c
 *                        calls fake_scan_samples() in place of the SAADC.
 *
 * Every FAKE_SCAN_PERIOD_MS it plays a script, one step each
 * FAKE_SCAN_SLOT_MS.  A step taps one key at the start of its slot, holds
 * one key down for the whole slot, or both.  Each period starts with
 * FAKE_SCAN_LEAD_IN_MS of every key at rest, which leaves time for the
 * baselines to zero and for the host to enumerate the keyboard.
 *
 * FAKE_SCAN_TYPING taps, one key at a time, the positions that spell
 * "hallmark " on the base layer of keymap_layers.
 *
 * FAKE_SCAN_TYPING_AND_MUTE then holds the Navigation layer key and
 * taps Mute on that layer twice, 500 ms apart.  It is the bench check of
 * the consumer control report.  Mute twice is the one consumer key that
 * leaves the host as it was, whatever state it was in.
 *
 * FAKE_SCAN_TYPING_LEFT and FAKE_SCAN_TYPING_RIGHT type "draft" and
 * "hello", each with the keys of one half.  A peripheral plays the one of
 * its half, and the central plays FAKE_SCAN_AT_REST, so every letter the
 * host receives has crossed the link.
 *
 * Each key rests at a reading of its own, as real sensors do.  A key
 * that is down reads FAKE_SCAN_TAP_DEPTH_ADC deeper, which is past
 * actuation and short of the depth that turns a home row key into a
 * modifier.
 */

#ifndef FAKE_SCAN_H
#define FAKE_SCAN_H

#include "he_scan.h"
#include "keymap_config.h"
#include "packet.h"

#include <stdint.h>

#define FAKE_SCAN_PERIOD_MS  5000
#define FAKE_SCAN_LEAD_IN_MS 3000

/* Each tap holds its key down for FAKE_SCAN_TAP_MS at the start of its slot. */
#define FAKE_SCAN_SLOT_MS 100
#define FAKE_SCAN_TAP_MS  40

/* 1.1mm at the ~147 counts/mm keymap_config.c assumes. */
#define FAKE_SCAN_TAP_DEPTH_ADC 160

/* Rest reading of the first position, and the step to each next one. */
#define FAKE_SCAN_REST_ADC      1000
#define FAKE_SCAN_REST_STEP_ADC 10

/* What a period plays. */
enum fake_scan_script {
    FAKE_SCAN_TYPING,          /* Types "hallmark " */
    FAKE_SCAN_TYPING_AND_MUTE, /* Types "hallmark ", then taps Mute twice */
    FAKE_SCAN_TYPING_LEFT,     /* Types "draft", all on the left half */
    FAKE_SCAN_TYPING_RIGHT,    /* Types "hello", all on the right half */
    FAKE_SCAN_AT_REST,         /* Presses nothing */
};

/**
 * Write the readings of the scan taken at timestamp_ms into raw, one per
 * position, indexed by enum keymap_pos.  Readings increase as a key is
 * pressed deeper.
 *
 * @script  What each period plays.  Pass the same one on every call.
 */
void fake_scan_read(enum fake_scan_script script, uint32_t timestamp_ms, uint16_t raw[KEYMAP_KEYS]);

/**
 * Write the SAADC samples of one half's scan taken at timestamp_ms, in
 * the frame he_scan_update() takes.  Every sample of a key is its reading.
 *
 * @half     Whose keys to sample.
 * @plan     The plan of the scan that takes the frame.
 * @samples  Receives he_scan_plan_samples(plan) values.
 */
void fake_scan_samples(enum fake_scan_script script, uint32_t timestamp_ms, enum pkt_half half,
                       const struct he_scan_plan *plan, int16_t *samples);

#endif /* FAKE_SCAN_H */
