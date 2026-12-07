/*
 * Fake Scan -- implementation.
 */

#include "fake_scan.h"

#define STEPS_LEN (sizeof(steps) / sizeof(steps[0]))

/* The steps that type.  Only FAKE_SCAN_TYPING_AND_MUTE plays the ones after them. */
#define TYPING_STEPS 9

/*
 * One slot of a script.  Either position may be POS_NONE.
 *
 * @tap   Down for FAKE_SCAN_TAP_MS at the start of the slot.
 * @hold  Down for the whole slot.  Consecutive steps with the same hold
 *        never release it.
 */
struct step {
    enum keymap_pos tap;
    enum keymap_pos hold;
};

/*
 * The Navigation layer key goes down a slot before the first Mute.  A
 * layer key pressed in the same scan as the key it shifts would be fed
 * to the keymap after it, because the pipeline feeds the presses of one
 * scan in position order.
 */
static const struct step steps[] = {
        {POS_R12, POS_NONE}, /* h */
        {POS_L06, POS_NONE}, /* a */
        {POS_R02, POS_NONE}, /* l */
        {POS_R02, POS_NONE}, /* l */
        {POS_R06, POS_NONE}, /* m */
        {POS_L06, POS_NONE}, /* a */
        {POS_L07, POS_NONE}, /* r */
        {POS_R11, POS_NONE}, /* k */
        {POS_LT3, POS_NONE}, /* Spc */

        {POS_NONE, POS_LT2}, /* NAV */
        {POS_L10, POS_LT2},  /* NAV + Mute */
        {POS_NONE, POS_LT2}, /* NAV */
        {POS_NONE, POS_LT2}, /* NAV */
        {POS_NONE, POS_LT2}, /* NAV */
        {POS_NONE, POS_LT2}, /* NAV */
        {POS_L10, POS_LT2},  /* NAV + Mute */
};

_Static_assert(TYPING_STEPS <= STEPS_LEN, "the typing steps are the first of the steps");
_Static_assert(FAKE_SCAN_LEAD_IN_MS + STEPS_LEN * FAKE_SCAN_SLOT_MS <= FAKE_SCAN_PERIOD_MS,
               "the lead-in and every step must fit in one period");
_Static_assert(FAKE_SCAN_TAP_MS < FAKE_SCAN_SLOT_MS, "a key must come up before the next tap");

static uint32_t step_count(enum fake_scan_script script)
{
    return script == FAKE_SCAN_TYPING_AND_MUTE ? STEPS_LEN : TYPING_STEPS;
}

/*
 * The positions down at timestamp_ms, as a step: its tap only while the
 * tap lasts.  Both are POS_NONE outside the steps script plays.
 */
static struct step down_at(enum fake_scan_script script, uint32_t timestamp_ms)
{
    const struct step none = {POS_NONE, POS_NONE};
    uint32_t phase_ms = timestamp_ms % FAKE_SCAN_PERIOD_MS;

    if (phase_ms < FAKE_SCAN_LEAD_IN_MS) {
        return none;
    }

    uint32_t playing_ms = phase_ms - FAKE_SCAN_LEAD_IN_MS;
    uint32_t slot = playing_ms / FAKE_SCAN_SLOT_MS;

    if (slot >= step_count(script)) {
        return none;
    }

    struct step down = steps[slot];

    if (playing_ms % FAKE_SCAN_SLOT_MS >= FAKE_SCAN_TAP_MS) {
        down.tap = POS_NONE;
    }
    return down;
}

void fake_scan_read(enum fake_scan_script script, uint32_t timestamp_ms, uint16_t raw[KEYMAP_KEYS])
{
    struct step down = down_at(script, timestamp_ms);

    for (int pos = 0; pos < KEYMAP_KEYS; pos++) {
        raw[pos] = (uint16_t)(FAKE_SCAN_REST_ADC + pos * FAKE_SCAN_REST_STEP_ADC);
    }
    if (down.tap != POS_NONE) {
        raw[down.tap] += FAKE_SCAN_TAP_DEPTH_ADC;
    }
    if (down.hold != POS_NONE) {
        raw[down.hold] += FAKE_SCAN_TAP_DEPTH_ADC;
    }
}
