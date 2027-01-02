/*
 * The firmware's own path from readings to reports, for test_stage4.py to
 * hold replay.c against.
 *
 *   reference LETTER... < samples
 *
 * Takes replay.c's samples and prints its report lines.  The readings go in
 * as SAADC samples, through the modules a wired board runs them through, each
 * with its own settings:
 *
 *   he_scan_update() -> he_scan_frame() -> merge_put(), for each half
 *   merge_read() -> pipeline_scan_depth()
 */

#include "he_scan.h"
#include "keymap_config.h"
#include "merge.h"
#include "pipeline.h"

#include <inttypes.h>
#include <stdio.h>

/* What a key with no recording reads, all the time. */
#define REFERENCE_REST 1900

static struct he_scan scans[PKT_HALVES];
static struct merge merge;
static struct pipeline_state pipeline;
static uint16_t readings[PKT_HALVES][HE_SCAN_KEYS];
static uint32_t now_ms;

/* The reading of the key that types letter on the base layer, or NULL. */
static uint16_t *reading_of(char letter)
{
    uint8_t usage = letter == '_' ? KC_SPC : (uint8_t)(KC_A + (letter - 'a'));

    for (int half = 0; half < PKT_HALVES; half++) {
        for (uint8_t key = 0; key < HE_SCAN_KEYS; key++) {
            if ((keymap_layers[L_BASE][merge_key_pos(half, key)] & 0xFF) == usage) {
                return &readings[half][key];
            }
        }
    }
    return NULL;
}

static void scan_half(enum pkt_half half)
{
    const struct he_scan_plan *plan = &scans[half].plan;
    int16_t samples[HE_SCAN_FRAME_SAMPLES_MAX];
    struct he_scan_result result;
    struct pkt_frame frame;
    int n = 0;

    for (int step = 0; step < HE_SCAN_STEPS; step++) {
        for (uint8_t c = 0; c < plan->conversions; c++) {
            for (uint8_t i = 0; i < plan->inputs; i++) {
                uint8_t mux = he_scan_plan_mux(plan, c, i);

                samples[n++] =
                        (int16_t)readings[half][he_scan_key_at(mux, he_scan_addresses[step])];
            }
        }
    }
    he_scan_update(&scans[half], samples, &result);
    he_scan_frame(&result, half, &frame);
    merge_put(&merge, &frame, now_ms);
}

static void print_report(const struct keymap_held *report)
{
    printf("report %" PRIu32 " %u", now_ms, report->mods);
    for (int usage = 0; usage < KEYMAP_USAGE_BYTES * 8; usage++) {
        if (report->keys[usage / 8] & (1u << (usage % 8))) {
            printf(" %d", usage);
        }
    }
    putchar('\n');
}

int main(int argc, char **argv)
{
    uint16_t depth[KEYMAP_KEYS];

    merge_init(&merge);
    pipeline_init(&pipeline, keymap_layers);
    for (int half = 0; half < PKT_HALVES; half++) {
        he_scan_init(&scans[half], &he_scan_default_config);
        for (int key = 0; key < HE_SCAN_KEYS; key++) {
            readings[half][key] = REFERENCE_REST;
        }
    }
    while (scanf("%" SCNu32, &now_ms) == 1) {
        for (int i = 1; i < argc; i++) {
            if (scanf("%" SCNu16, reading_of(argv[i][0])) != 1) {
                return 1;
            }
        }
        scan_half(PKT_HALF_LEFT);
        scan_half(PKT_HALF_RIGHT);
        merge_read(&merge, now_ms, depth);
        pipeline_scan_depth(&pipeline, depth, now_ms, print_report);
    }
    return 0;
}
