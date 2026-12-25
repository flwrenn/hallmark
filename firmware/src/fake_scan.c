/*
 * Fake Scan -- implementation.
 */

#include "fake_scan.h"

#include "merge.h"

#define LEN(a) (sizeof(a) / sizeof((a)[0]))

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
static const struct step typing[] = {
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

static const struct step typing_left[] = {
        {POS_L14, POS_NONE}, /* d */
        {POS_L07, POS_NONE}, /* r */
        {POS_L06, POS_NONE}, /* a */
        {POS_L03, POS_NONE}, /* f */
        {POS_L09, POS_NONE}, /* t */
};

static const struct step typing_right[] = {
        {POS_R12, POS_NONE}, /* h */
        {POS_R08, POS_NONE}, /* e */
        {POS_R02, POS_NONE}, /* l */
        {POS_R02, POS_NONE}, /* l */
        {POS_R10, POS_NONE}, /* o */
};

/* What each script plays, in order from the end of the lead-in. */
static const struct script {
    const struct step *steps;
    uint32_t count;
} scripts[] = {
        [FAKE_SCAN_TYPING] = {typing, TYPING_STEPS},
        [FAKE_SCAN_TYPING_AND_MUTE] = {typing, LEN(typing)},
        [FAKE_SCAN_TYPING_LEFT] = {typing_left, LEN(typing_left)},
        [FAKE_SCAN_TYPING_RIGHT] = {typing_right, LEN(typing_right)},
        [FAKE_SCAN_AT_REST] = {typing, 0},
};

_Static_assert(TYPING_STEPS <= LEN(typing), "the typing steps are the first of the steps");
_Static_assert(FAKE_SCAN_LEAD_IN_MS + LEN(typing) * FAKE_SCAN_SLOT_MS <= FAKE_SCAN_PERIOD_MS,
               "the lead-in and every step of the longest script must fit in one period");
_Static_assert(FAKE_SCAN_TAP_MS < FAKE_SCAN_SLOT_MS, "a key must come up before the next tap");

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

    if (slot >= scripts[script].count) {
        return none;
    }

    struct step down = scripts[script].steps[slot];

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

/* A MUX channel with no key reads 0. */
static int16_t sample_of(const uint16_t raw[KEYMAP_KEYS], enum pkt_half half, uint8_t key)
{
    return key == HE_SCAN_KEY_NONE ? 0 : (int16_t)raw[merge_key_pos(half, key)];
}

void fake_scan_samples(enum fake_scan_script script, uint32_t timestamp_ms, enum pkt_half half,
                       const struct he_scan_plan *plan, int16_t *samples)
{
    uint16_t raw[KEYMAP_KEYS];

    fake_scan_read(script, timestamp_ms, raw);
    for (uint8_t step = 0; step < HE_SCAN_STEPS; step++) {
        for (uint8_t c = 0; c < plan->conversions; c++) {
            for (uint8_t i = 0; i < plan->inputs; i++) {
                uint8_t mux = he_scan_plan_mux(plan, c, i);

                *samples++ = sample_of(raw, half, he_scan_key_at(mux, he_scan_addresses[step]));
            }
        }
    }
}
