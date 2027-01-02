/*
 * Pipeline -- implementation.
 */

#include "pipeline.h"

static const struct cal_config cal_cfg = {
        .zero_samples = PIPELINE_ZERO_SAMPLES,
        .rest_band = PIPELINE_REST_BAND_ADC,
        .slow_shift = PIPELINE_SLOW_SHIFT,
        .fast_shift = PIPELINE_FAST_SHIFT,
};

/* rest_adc is 0 because calibration.h already reports depth above rest. */
static const struct rt_config rt_cfg = {
        .rest_adc = 0,
        .actuation_adc = PIPELINE_ACTUATION_ADC,
        .release_adc = PIPELINE_RELEASE_ADC,
        .rt_sensitivity = PIPELINE_RT_SENSITIVITY_ADC,
};

struct scan {
    uint16_t depth[KEYMAP_KEYS];
    enum rt_event event[KEYMAP_KEYS];
};

/* --------------------------------------------------------------------- */

static enum rt_event key_event(struct pipeline_state *pl, enum keymap_pos pos, uint16_t depth,
                               uint32_t timestamp_ms)
{
    if (keymap_ignores_reversal(&pl->keymap, pos, timestamp_ms)) {
        return rt_update_held(&pl->rt[pos], depth);
    }
    return rt_update(&pl->rt[pos], depth);
}

static void send(const struct keymap_reports *reports, pipeline_report_cb on_report)
{
    for (uint8_t i = 0; i < reports->count; i++) {
        on_report(&reports->report[i]);
    }
}

static void feed_tick(struct pipeline_state *pl, uint32_t timestamp_ms,
                      pipeline_report_cb on_report)
{
    struct keymap_reports reports = keymap_tick(&pl->keymap, timestamp_ms);

    send(&reports, on_report);
}

/*
 * A position with no event this scan is still down when rapid trigger
 * holds it pressed.  One it released earlier is up, even above the
 * release point.
 */
static void feed_depths(struct pipeline_state *pl, const struct scan *scan, uint32_t timestamp_ms,
                        pipeline_report_cb on_report)
{
    for (int pos = 0; pos < KEYMAP_KEYS; pos++) {
        if (scan->event[pos] == RT_EVENT_NONE && pl->rt[pos].state == RT_ACTIVE) {
            struct keymap_reports reports = keymap_update(&pl->keymap, (enum keymap_pos)pos,
                                                          scan->depth[pos], timestamp_ms);

            send(&reports, on_report);
        }
    }
}

/* Of the positions still to release this scan, the one that went down first, else POS_NONE. */
static enum keymap_pos next_release(const struct pipeline_state *pl, const struct scan *scan)
{
    int next = POS_NONE;

    for (int pos = 0; pos < KEYMAP_KEYS; pos++) {
        if (scan->event[pos] == RT_EVENT_RELEASE &&
            (next == POS_NONE || pl->order[pos] < pl->order[next])) {
            next = pos;
        }
    }
    return (enum keymap_pos)next;
}

static void feed_releases(struct pipeline_state *pl, struct scan *scan,
                          pipeline_report_cb on_report)
{
    enum keymap_pos pos;

    while ((pos = next_release(pl, scan)) != POS_NONE) {
        struct keymap_reports reports = keymap_release(&pl->keymap, pos);

        scan->event[pos] = RT_EVENT_NONE;
        send(&reports, on_report);
    }
}

static void feed_presses(struct pipeline_state *pl, const struct scan *scan, uint32_t timestamp_ms,
                         pipeline_report_cb on_report)
{
    for (int pos = 0; pos < KEYMAP_KEYS; pos++) {
        if (scan->event[pos] == RT_EVENT_PRESS) {
            struct keymap_reports reports =
                    keymap_press(&pl->keymap, (enum keymap_pos)pos, scan->depth[pos], timestamp_ms);

            pl->order[pos] = pl->presses++;
            send(&reports, on_report);
        }
    }
}

/* --------------------------------------------------------------------- */

void pipeline_init(struct pipeline_state *pl, const uint16_t (*layers)[KEYMAP_KEYS])
{
    for (int pos = 0; pos < KEYMAP_KEYS; pos++) {
        cal_init(&pl->cal[pos], &cal_cfg);
        rt_init(&pl->rt[pos], &rt_cfg);
        pl->order[pos] = 0;
    }
    pl->presses = 0;
    keymap_init(&pl->keymap, layers);
}

void pipeline_scan_depth(struct pipeline_state *pl, const uint16_t depth[KEYMAP_KEYS],
                         uint32_t timestamp_ms, pipeline_report_cb on_report)
{
    struct scan scan;

    for (int pos = 0; pos < KEYMAP_KEYS; pos++) {
        scan.depth[pos] = depth[pos];
        scan.event[pos] = key_event(pl, (enum keymap_pos)pos, depth[pos], timestamp_ms);
    }

    feed_tick(pl, timestamp_ms, on_report);
    feed_depths(pl, &scan, timestamp_ms, on_report);
    feed_releases(pl, &scan, on_report);
    feed_presses(pl, &scan, timestamp_ms, on_report);
}

void pipeline_scan(struct pipeline_state *pl, const uint16_t raw[KEYMAP_KEYS],
                   uint32_t timestamp_ms, pipeline_report_cb on_report)
{
    uint16_t depth[KEYMAP_KEYS];

    for (int pos = 0; pos < KEYMAP_KEYS; pos++) {
        depth[pos] = cal_update(&pl->cal[pos], raw[pos]);
    }
    pipeline_scan_depth(pl, depth, timestamp_ms, on_report);
}
