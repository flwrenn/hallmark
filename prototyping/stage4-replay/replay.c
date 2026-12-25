/*
 * Stage 4 replay -- one key's recorded readings through the firmware's
 * calibration, rapid trigger, and home row mod code.
 *
 *   replay COUNTS_PER_MM KEY SENSITIVITY_MM HOLD_MM HOLD_MS < samples
 *
 *   COUNTS_PER_MM   measured in Stage 1
 *   KEY             letter the key taps on the base layer, or - for a key
 *                   with no home row mod
 *   SENSITIVITY_MM  rapid trigger sensitivity, or off for a plain switch
 *                   that releases only at the release point
 *   HOLD_MM         depth past which a tap of another key decides a hold, or
 *                   off for time alone
 *   HOLD_MS         time that decides a hold
 *
 * A - in place of one of the last three takes the firmware's own value.
 * Each line of samples is "<t_ms> <reading>", one per scan, and readings
 * rise as the key is pressed deeper.
 *
 * Prints the thresholds in use, then one line per event: "press <t_ms>",
 * "hold <t_ms>", or "release <t_ms>".  A release with no hold since its
 * press is a tap.
 *
 * The modules run in the order the firmware runs them: he_scan.c
 * calibrates each reading, then pipeline.c feeds rapid trigger and the
 * home row mod decision.  A key replays alone, without the keymap (keymap.h).
 * So a hold here is one that time decides.  The holds and taps that another
 * key decides do not appear, nor does the queue (KEYMAP_QUEUE_LEN).
 */

#include "he_scan.h"
#include "home_row_mod.h"
#include "keymap_config.h"
#include "pipeline.h"
#include "rapid_trigger.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The counts/mm that pipeline.h and keymap_config.c convert their depths with. */
#define REPLAY_FIRMWARE_COUNTS_PER_MM 147.0f

struct replay_key {
    bool home_row;
    struct cal_key cal;
    struct rt_key_state rt;
    struct hrm_key_state hrm;
    struct hrm_config hrm_cfg;
};

/* A firmware depth, which assumes REPLAY_FIRMWARE_COUNTS_PER_MM, at the measured ratio. */
static uint16_t rescale(uint16_t counts, float counts_per_mm)
{
    return rt_mm_to_counts(rt_counts_to_mm(counts, REPLAY_FIRMWARE_COUNTS_PER_MM), counts_per_mm);
}

static bool is_firmware_value(const char *arg)
{
    return strcmp(arg, "-") == 0;
}

/* The thresholds of the home row key that taps letter, or NULL when no such key does. */
static const struct keymap_hrm *find_home_row(char letter)
{
    for (int i = 0; i < KEYMAP_HRM_COUNT; i++) {
        uint8_t tap = keymap_layers[L_BASE][keymap_hrm_table[i].position] & 0xFF;

        if (tap == KC_A + (letter - 'a')) {
            return &keymap_hrm_table[i];
        }
    }
    return NULL;
}

/*
 * A depth threshold: the firmware's own value for -, or UINT16_MAX for
 * off, which no 12-bit reading reaches.
 */
static uint16_t depth_arg(const char *arg, uint16_t firmware_value, float counts_per_mm)
{
    if (strcmp(arg, "off") == 0) {
        return UINT16_MAX;
    }
    if (is_firmware_value(arg)) {
        return rescale(firmware_value, counts_per_mm);
    }
    return rt_mm_to_counts(strtof(arg, NULL), counts_per_mm);
}

/* A key with no home row mod never becomes a hold. */
static struct hrm_config hold_config(const struct keymap_hrm *home_row, const char *mm,
                                     const char *ms, float counts_per_mm)
{
    if (home_row == NULL) {
        return (struct hrm_config){.depth_threshold_adc = UINT16_MAX,
                                   .time_threshold_ms = UINT32_MAX};
    }
    return (struct hrm_config){
            .depth_threshold_adc = depth_arg(mm, home_row->depth_threshold_adc, counts_per_mm),
            .time_threshold_ms = is_firmware_value(ms) ? home_row->time_threshold_ms
                                                       : (uint32_t)strtoul(ms, NULL, 10),
    };
}

/* What keymap_ignores_reversal() says of a key replayed alone: it is undecided, or a hold. */
static bool ignores_reversal(const struct replay_key *key)
{
    return key->home_row && key->hrm.action != HRM_TAP;
}

/*
 * pipeline_scan_depth() for one key: a home row key that is down goes up
 * at the actuation point, a release resolves the decision, and a press
 * starts one with its own depth as the first sample.
 */
static void feed(struct replay_key *key, uint32_t t_ms, uint16_t reading)
{
    uint16_t depth = cal_update(&key->cal, reading);
    enum rt_event event =
            ignores_reversal(key) ? rt_update_held(&key->rt, depth) : rt_update(&key->rt, depth);

    if (event == RT_EVENT_RELEASE) {
        hrm_release(&key->hrm);
        printf("release %" PRIu32 "\n", t_ms);
        return;
    }
    if (event == RT_EVENT_PRESS) {
        hrm_press(&key->hrm, t_ms);
        printf("press %" PRIu32 "\n", t_ms);
    }

    bool was_hold = key->hrm.action == HRM_HOLD;

    if (hrm_update(&key->hrm, depth, t_ms, &key->hrm_cfg) == HRM_HOLD && !was_hold) {
        printf("hold %" PRIu32 "\n", t_ms);
    }
}

int main(int argc, char **argv)
{
    if (argc != 6) {
        fprintf(stderr, "usage: %s COUNTS_PER_MM KEY SENSITIVITY_MM HOLD_MM HOLD_MS < samples\n",
                argv[0]);
        return 2;
    }

    float counts_per_mm = strtof(argv[1], NULL);
    const struct keymap_hrm *home_row = find_home_row(argv[2][0]);
    const struct cal_config *cal_cfg = &he_scan_default_config.cal;
    struct rt_config rt_cfg = {
            .rest_adc = 0,
            .actuation_adc = rescale(PIPELINE_ACTUATION_ADC, counts_per_mm),
            .release_adc = rescale(PIPELINE_RELEASE_ADC, counts_per_mm),
            .rt_sensitivity = depth_arg(argv[3], PIPELINE_RT_SENSITIVITY_ADC, counts_per_mm),
    };

    if (rt_cfg.release_adc < cal_cfg->rest_band) {
        fprintf(stderr,
                "at %s counts/mm the release point is %u counts, inside calibration's rest band "
                "of %u\n",
                argv[1], rt_cfg.release_adc, cal_cfg->rest_band);
        return 1;
    }

    struct replay_key key = {
            .home_row = home_row != NULL,
            .hrm_cfg = hold_config(home_row, argv[4], argv[5], counts_per_mm),
    };

    cal_init(&key.cal, cal_cfg);
    rt_init(&key.rt, &rt_cfg);
    hrm_init(&key.hrm);
    printf("config home_row=%d actuation=%u release=%u sensitivity=%u hold_depth=%u "
           "hold_ms=%" PRIu32 "\n",
           home_row != NULL, rt_cfg.actuation_adc, rt_cfg.release_adc, rt_cfg.rt_sensitivity,
           key.hrm_cfg.depth_threshold_adc, key.hrm_cfg.time_threshold_ms);

    uint32_t t_ms;
    uint16_t reading;

    while (scanf("%" SCNu32 " %" SCNu16, &t_ms, &reading) == 2) {
        feed(&key, t_ms, reading);
    }
    return 0;
}
