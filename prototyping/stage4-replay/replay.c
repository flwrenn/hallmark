/*
 * Stage 4 replay -- the recorded readings of up to six keys, together,
 * through the firmware's calibration and pipeline.
 *
 *   replay COUNTS_PER_MM SENSITIVITY_MM RULE KEY... < samples
 *
 *   COUNTS_PER_MM   measured in Stage 1
 *   SENSITIVITY_MM  rapid trigger sensitivity, - for the firmware's own, or
 *                   off for a plain switch that releases only at the
 *                   release point
 *   RULE            firmware, or a time in ms: a home row key down that long
 *                   is a modifier, and no other key decides it, until
 *                   KEYMAP_QUEUE_LEN events wait (keymap.h)
 *   KEY             what the key types on the base layer: a letter, or _ for
 *                   Space.  t=1.4/180 gives T a hold depth of 1.4 mm and a
 *                   hold time of 180 ms in place of the firmware's
 *
 * Each line of samples is "<t_ms> <reading>...", one per scan, with one
 * reading per KEY, in that order.  Readings rise as a key is pressed deeper.
 *
 * Prints the thresholds in use, a line per KEY, and then, for each scan:
 *
 *   report <t_ms> <modifiers> <usage>...  what the host receives
 *   down <t_ms> <key> <order>             rapid trigger pressed a key
 *   up <t_ms> <key> <order>               rapid trigger released it
 *
 * key counts from 0.  order is the key's place among all presses so far.  The
 * keymap is fed a scan's releases in that order, then its presses in that
 * order.
 *
 * pipeline_scan_depth() decides everything.  This file calibrates each
 * reading as he_scan.c does.  Keys that are not recorded stay at rest.  It
 * reaches into struct pipeline_state for what the firmware never needs: to
 * set the thresholds of each key, at the measured counts per mm, and to see
 * which keys are down and the order they went down in.
 */

#include "he_scan.h"
#include "keymap_config.h"
#include "pipeline.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The counts/mm that pipeline.h and keymap_config.c convert their depths with. */
#define REPLAY_FIRMWARE_COUNTS_PER_MM 147.0f

/* As many keys as Stage 2 records, and as there are thumb positions. */
#define REPLAY_KEYS (KEYMAP_KEYS - POS_LT1)

#define REPLAY_FIRST_KEY_ARG 4

struct replay {
    int keys;
    float counts_per_mm;
    enum keymap_pos pos[REPLAY_KEYS];
    struct keymap_hrm hrm[REPLAY_KEYS];
    struct cal_key cal[REPLAY_KEYS];
    uint16_t layers[KEYMAP_LAYERS][KEYMAP_KEYS];
    struct pipeline_state pipeline;
};

static uint32_t now_ms;

/* A firmware depth, which assumes REPLAY_FIRMWARE_COUNTS_PER_MM, at the measured ratio. */
static uint16_t rescale(uint16_t counts, float counts_per_mm)
{
    return rt_mm_to_counts(rt_counts_to_mm(counts, REPLAY_FIRMWARE_COUNTS_PER_MM), counts_per_mm);
}

/* The position that types letter on the base layer, or POS_NONE. */
static enum keymap_pos find_key(char letter)
{
    uint8_t usage = letter == '_' ? KC_SPC : (uint8_t)(KC_A + (letter - 'a'));

    for (int pos = 0; pos < KEYMAP_KEYS; pos++) {
        uint16_t action = keymap_layers[L_BASE][pos];
        bool types = KM_KIND(action) == KM_KIND_BASIC || KM_KIND(action) == KM_KIND_HRM;

        if (types && (action & 0xFF) == usage) {
            return (enum keymap_pos)pos;
        }
    }
    return POS_NONE;
}

/* The firmware's thresholds for a position, at the measured counts per mm. */
static struct keymap_hrm firmware_thresholds(enum keymap_pos pos, float counts_per_mm)
{
    struct keymap_hrm hrm = {
            .position = pos,
            .depth_threshold_adc = KEYMAP_TAP_HOLD_DEPTH_ADC,
            .time_threshold_ms = KEYMAP_TAP_HOLD_TIME_MS,
    };

    for (int i = 0; i < KEYMAP_HRM_COUNT; i++) {
        if (keymap_hrm_table[i].position == pos) {
            hrm = keymap_hrm_table[i];
        }
    }
    hrm.depth_threshold_adc = rescale(hrm.depth_threshold_adc, counts_per_mm);
    return hrm;
}

/*
 * Puts key k at the position that types its letter, with the thresholds
 * the argument or the firmware gives it.
 */
static bool place_key(struct replay *r, int k, const char *arg)
{
    enum keymap_pos pos = find_key(arg[0]);
    char *ms;

    if (pos == POS_NONE) {
        return false;
    }
    r->pos[k] = pos;
    r->hrm[k] = firmware_thresholds(pos, r->counts_per_mm);
    if (arg[1] == '=') {
        r->hrm[k].depth_threshold_adc = rt_mm_to_counts(strtof(&arg[2], &ms), r->counts_per_mm);
        r->hrm[k].time_threshold_ms = (uint32_t)strtoul(ms + 1, NULL, 10);
    }
    return true;
}

/* How many of the recorded keys come before key k in enum keymap_pos. */
static int keys_before(const struct replay *r, int k)
{
    int before = 0;

    for (int other = 0; other < r->keys; other++) {
        before += r->pos[other] < r->pos[k];
    }
    return before;
}

/*
 * Makes time_ms alone decide every key: no reading reaches its depth, and
 * it moves, with its actions, to a thumb position.  A thumb is on neither
 * hand, so no key of its own hand makes it a letter.  The keys keep their
 * order, in which the presses of one scan reach the keymap.
 */
static void decide_by_time_alone(struct replay *r, uint32_t time_ms)
{
    enum keymap_pos thumb[REPLAY_KEYS];

    for (int k = 0; k < r->keys; k++) {
        thumb[k] = (enum keymap_pos)(POS_LT1 + keys_before(r, k));
        for (int layer = 0; layer < KEYMAP_LAYERS; layer++) {
            r->layers[layer][thumb[k]] = keymap_layers[layer][r->pos[k]];
        }
        r->hrm[k] = (struct keymap_hrm){thumb[k], UINT16_MAX, time_ms};
    }
    memcpy(r->pos, thumb, sizeof(thumb));
}

static uint16_t sensitivity_arg(const char *arg, float counts_per_mm)
{
    if (strcmp(arg, "off") == 0) {
        return UINT16_MAX;
    }
    if (strcmp(arg, "-") == 0) {
        return rescale(PIPELINE_RT_SENSITIVITY_ADC, counts_per_mm);
    }
    return rt_mm_to_counts(strtof(arg, NULL), counts_per_mm);
}

static void start(struct replay *r, const struct rt_config *rt_cfg)
{
    pipeline_init(&r->pipeline, r->layers);
    keymap_set_hrm(&r->pipeline.keymap, r->hrm, (uint8_t)r->keys);
    for (int k = 0; k < r->keys; k++) {
        cal_init(&r->cal[k], &he_scan_default_config.cal);
        rt_init(&r->pipeline.rt[r->pos[k]], rt_cfg);
    }
}

static void print_settings(const struct replay *r, const struct rt_config *rt_cfg)
{
    printf("config actuation=%u release=%u sensitivity=%u\n", rt_cfg->actuation_adc,
           rt_cfg->release_adc, rt_cfg->rt_sensitivity);
    for (int k = 0; k < r->keys; k++) {
        uint16_t action = r->layers[L_BASE][r->pos[k]];
        bool home_row = KM_KIND(action) == KM_KIND_HRM;

        printf("key home_row=%d usage=%u modifier=%u hold_depth=%u hold_ms=%" PRIu32 "\n", home_row,
               action & 0xFF, home_row ? KM_MOD_BIT(KC_LCTL + ((action >> 8) & 0x07)) : 0,
               r->hrm[k].depth_threshold_adc, r->hrm[k].time_threshold_ms);
    }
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

static bool is_down(const struct replay *r, int k)
{
    return r->pipeline.rt[r->pos[k]].state == RT_ACTIVE;
}

static void scan(struct replay *r, const uint16_t *reading)
{
    uint16_t depth[KEYMAP_KEYS] = {0};
    bool was_down[REPLAY_KEYS];

    for (int k = 0; k < r->keys; k++) {
        depth[r->pos[k]] = cal_update(&r->cal[k], reading[k]);
        was_down[k] = is_down(r, k);
    }
    pipeline_scan_depth(&r->pipeline, depth, now_ms, print_report);
    for (int k = 0; k < r->keys; k++) {
        if (is_down(r, k) != was_down[k]) {
            printf("%s %" PRIu32 " %d %" PRIu32 "\n", was_down[k] ? "up" : "down", now_ms, k,
                   r->pipeline.order[r->pos[k]]);
        }
    }
}

/* Reads one line of samples into now_ms and reading.  False at the end. */
static bool read_scan(int keys, uint16_t *reading)
{
    if (scanf("%" SCNu32, &now_ms) != 1) {
        return false;
    }
    for (int k = 0; k < keys; k++) {
        if (scanf("%" SCNu16, &reading[k]) != 1) {
            return false;
        }
    }
    return true;
}

int main(int argc, char **argv)
{
    static struct replay r;
    uint16_t reading[REPLAY_KEYS];

    r.keys = argc - REPLAY_FIRST_KEY_ARG;
    if (r.keys < 1 || r.keys > REPLAY_KEYS) {
        fprintf(stderr,
                "usage: %s COUNTS_PER_MM SENSITIVITY_MM RULE KEY... < samples, up to %d keys\n",
                argv[0], REPLAY_KEYS);
        return 2;
    }
    r.counts_per_mm = strtof(argv[1], NULL);
    memcpy(r.layers, keymap_layers, sizeof(r.layers));

    const struct rt_config rt_cfg = {
            .rest_adc = 0,
            .actuation_adc = rescale(PIPELINE_ACTUATION_ADC, r.counts_per_mm),
            .release_adc = rescale(PIPELINE_RELEASE_ADC, r.counts_per_mm),
            .rt_sensitivity = sensitivity_arg(argv[2], r.counts_per_mm),
    };

    if (rt_cfg.release_adc < he_scan_default_config.cal.rest_band) {
        fprintf(stderr,
                "at %s counts/mm the release point is %u counts, inside calibration's rest band "
                "of %u\n",
                argv[1], rt_cfg.release_adc, he_scan_default_config.cal.rest_band);
        return 1;
    }
    for (int k = 0; k < r.keys; k++) {
        if (!place_key(&r, k, argv[REPLAY_FIRST_KEY_ARG + k])) {
            fprintf(stderr, "no key on the base layer types %s\n", argv[REPLAY_FIRST_KEY_ARG + k]);
            return 1;
        }
    }
    if (strcmp(argv[3], "firmware") != 0) {
        decide_by_time_alone(&r, (uint32_t)strtoul(argv[3], NULL, 10));
    }
    start(&r, &rt_cfg);
    print_settings(&r, &rt_cfg);
    while (read_scan(r.keys, reading)) {
        scan(&r, reading);
    }
    return 0;
}
