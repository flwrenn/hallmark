/*
 * HE Scan -- implementation.
 */

#include "he_scan.h"

#define HE_SCAN_LEN(a) (sizeof(a) / sizeof((a)[0]))

struct step_sums {
    int32_t sum[HE_SCAN_MUXES];
    uint16_t count[HE_SCAN_MUXES];
};

/* ---------------------------------------------------------------------
 * Tables
 * ------------------------------------------------------------------ */

/* Stage 2's scan order. */
const uint8_t he_scan_addresses[] = {0, 1, 2, 3, 4, 5};

_Static_assert(HE_SCAN_LEN(he_scan_addresses) == HE_SCAN_STEPS, "HE_SCAN_STEPS");

/*
 * Placeholder until the PCB is routed: channel c of MUX m holds key
 * 6 * m + c, and channels 6 and 7 hold no key.  MUX 0 matches the Stage 2
 * breadboard, which has its six keys on channels 0 to 5.
 *
 *   channel   0    1    2    3    4    5    6    7
 *   MUX 0     K01  K02  K03  K04  K05  K06  --   --
 *   MUX 1     K07  K08  K09  K10  K11  K12  --   --
 *   MUX 2     K13  K14  K15  T1   T2   T3   --   --
 */
const uint8_t he_scan_key_map[] = {
        /* MUX 0 */
        HE_SCAN_K01,
        HE_SCAN_K02,
        HE_SCAN_K03,
        HE_SCAN_K04,
        HE_SCAN_K05,
        HE_SCAN_K06,
        HE_SCAN_KEY_NONE,
        HE_SCAN_KEY_NONE,

        /* MUX 1 */
        HE_SCAN_K07,
        HE_SCAN_K08,
        HE_SCAN_K09,
        HE_SCAN_K10,
        HE_SCAN_K11,
        HE_SCAN_K12,
        HE_SCAN_KEY_NONE,
        HE_SCAN_KEY_NONE,

        /* MUX 2 */
        HE_SCAN_K13,
        HE_SCAN_K14,
        HE_SCAN_K15,
        HE_SCAN_T1,
        HE_SCAN_T2,
        HE_SCAN_T3,
        HE_SCAN_KEY_NONE,
        HE_SCAN_KEY_NONE,
};

_Static_assert(HE_SCAN_LEN(he_scan_key_map) == HE_SCAN_MUXES * HE_SCAN_MUX_CHANNELS,
               "HE_SCAN_MUXES * HE_SCAN_MUX_CHANNELS");

/*
 * None of these is measured through a MUX.
 *
 *   averaging, samples_log2, acq_us
 *       Burst, 4x, 3 us: the only setting with a measurement behind it
 *       (Stage 1's SAADC noise floor, prototyping/README.md), and the
 *       plan Stage 2's scan-time arithmetic models.  Stage 2's bench
 *       result picks between burst and software averaging.
 *   settle_us
 *       10 us: twice Stage 2's 5 us pass line.  A short settle corrupts
 *       readings, a long one only costs 60 us a scan.
 *   polarity
 *       Not measured.  Stage 1 with a sensor decides.
 *   cal
 *       The fixture values from tests/calibration/, not tuned.
 */
const struct he_scan_config he_scan_default_config = {
        .averaging = HE_SCAN_AVG_BURST,
        .samples_log2 = 2,
        .acq_us = 3,
        .settle_us = 10,
        .polarity = HE_SCAN_PRESS_RAISES,
        .cal = {.zero_samples = 64, .rest_band = 16, .slow_shift = 10, .fast_shift = 4},
};

/* ---------------------------------------------------------------------
 * Plan
 * ------------------------------------------------------------------ */

struct he_scan_plan he_scan_make_plan(const struct he_scan_config *cfg)
{
    uint8_t n = cfg->samples_log2 < HE_SCAN_SAMPLES_LOG2_MAX ? cfg->samples_log2
                                                             : HE_SCAN_SAMPLES_LOG2_MAX;

    if (cfg->averaging == HE_SCAN_AVG_SOFTWARE) {
        return (struct he_scan_plan){
                .conversions = (uint8_t)(1u << n),
                .inputs = HE_SCAN_MUXES,
                .oversample_log2 = 0,
        };
    }
    return (struct he_scan_plan){
            .conversions = HE_SCAN_MUXES,
            .inputs = 1,
            .oversample_log2 = n,
    };
}

/*
 * A plan with one input per conversion gives each MUX a conversion of its
 * own.  A plan with every input enabled reads MUX i on input i.
 */
uint8_t he_scan_plan_mux(const struct he_scan_plan *plan, uint8_t conversion, uint8_t input)
{
    return plan->inputs == 1 ? conversion : input;
}

uint16_t he_scan_plan_samples(const struct he_scan_plan *plan)
{
    return (uint16_t)(HE_SCAN_STEPS * plan->conversions * plan->inputs);
}

/* ---------------------------------------------------------------------
 * Keys
 * ------------------------------------------------------------------ */

enum he_scan_key he_scan_key_at(uint8_t mux, uint8_t channel)
{
    return (enum he_scan_key)he_scan_key_map[mux * HE_SCAN_MUX_CHANNELS + channel];
}

/*
 * keymap_config.c lists each half's positions in enum he_scan_key order.
 */
enum keymap_pos he_scan_key_pos(enum pkt_half half, enum he_scan_key key)
{
    return half == PKT_HALF_RIGHT ? keymap_right_hand[key] : keymap_left_hand[key];
}

/* ---------------------------------------------------------------------
 * Scan
 * ------------------------------------------------------------------ */

static struct step_sums sum_step(const struct he_scan_plan *plan, const int16_t *samples)
{
    struct step_sums sums = {0};

    for (uint8_t c = 0; c < plan->conversions; c++) {
        for (uint8_t i = 0; i < plan->inputs; i++) {
            uint8_t mux = he_scan_plan_mux(plan, c, i);

            sums.sum[mux] += samples[c * plan->inputs + i];
            sums.count[mux]++;
        }
    }
    return sums;
}

/*
 * SAADC samples can be slightly negative.
 */
static uint16_t mean_counts(int32_t sum, uint16_t count)
{
    int32_t mean;

    if (sum <= 0) {
        return 0;
    }
    mean = (sum + count / 2) / count;

    return mean > HE_SCAN_ADC_MAX ? HE_SCAN_ADC_MAX : (uint16_t)mean;
}

static uint16_t to_reading(enum he_scan_polarity polarity, uint16_t counts)
{
    return polarity == HE_SCAN_PRESS_LOWERS ? (uint16_t)(HE_SCAN_ADC_MAX - counts) : counts;
}

void he_scan_init(struct he_scan *scan, const struct he_scan_config *cfg)
{
    scan->cfg = cfg;
    scan->plan = he_scan_make_plan(cfg);

    for (int key = 0; key < HE_SCAN_KEYS; key++) {
        cal_init(&scan->keys[key], &cfg->cal);
    }
}

void he_scan_update(struct he_scan *scan, const int16_t *samples, struct he_scan_result *out)
{
    uint16_t step_samples = (uint16_t)(scan->plan.conversions * scan->plan.inputs);

    for (uint8_t step = 0; step < HE_SCAN_STEPS; step++) {
        struct step_sums sums = sum_step(&scan->plan, &samples[step * step_samples]);

        for (uint8_t mux = 0; mux < HE_SCAN_MUXES; mux++) {
            enum he_scan_key key = he_scan_key_at(mux, he_scan_addresses[step]);
            uint16_t counts = mean_counts(sums.sum[mux], sums.count[mux]);
            uint16_t reading = to_reading(scan->cfg->polarity, counts);

            out->reading[key] = reading;
            out->depth[key] = cal_update(&scan->keys[key], reading);
        }
    }
}
