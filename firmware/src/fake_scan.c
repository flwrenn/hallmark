/*
 * Fake Scan -- implementation.
 */

#include "fake_scan.h"

#define SCRIPT_LEN (sizeof(script) / sizeof(script[0]))

static const enum keymap_pos script[] = {
        POS_R12, /* h */
        POS_L06, /* a */
        POS_R02, /* l */
        POS_R02, /* l */
        POS_R06, /* m */
        POS_L06, /* a */
        POS_L07, /* r */
        POS_R11, /* k */
        POS_LT3, /* Spc */
};

_Static_assert(FAKE_SCAN_LEAD_IN_MS + SCRIPT_LEN * FAKE_SCAN_SLOT_MS <= FAKE_SCAN_PERIOD_MS,
               "the lead-in and every tap must fit in one period");
_Static_assert(FAKE_SCAN_TAP_MS < FAKE_SCAN_SLOT_MS, "a key must come up before the next tap");

static enum keymap_pos pos_down(uint32_t timestamp_ms)
{
    uint32_t phase_ms = timestamp_ms % FAKE_SCAN_PERIOD_MS;

    if (phase_ms < FAKE_SCAN_LEAD_IN_MS) {
        return POS_NONE;
    }

    uint32_t typing_ms = phase_ms - FAKE_SCAN_LEAD_IN_MS;
    uint32_t slot = typing_ms / FAKE_SCAN_SLOT_MS;

    if (slot >= SCRIPT_LEN || typing_ms % FAKE_SCAN_SLOT_MS >= FAKE_SCAN_TAP_MS) {
        return POS_NONE;
    }
    return script[slot];
}

void fake_scan_read(uint32_t timestamp_ms, uint16_t raw[KEYMAP_KEYS])
{
    enum keymap_pos down = pos_down(timestamp_ms);

    for (int pos = 0; pos < KEYMAP_KEYS; pos++) {
        raw[pos] = (uint16_t)(FAKE_SCAN_REST_ADC + pos * FAKE_SCAN_REST_STEP_ADC);
    }
    if (down != POS_NONE) {
        raw[down] += FAKE_SCAN_TAP_DEPTH_ADC;
    }
}
