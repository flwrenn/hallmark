/*
 * HE Scan driver -- implementation.
 *
 * Ported from the Stage 2 instrument (prototyping/stage2-mux/src/main.c),
 * which scans one MUX on AIN0.  The driver reads what to convert from the
 * struct he_scan_plan and never looks at the averaging mode.
 */

#include "he_scan_hw.h"

#include "he_scan.h"
#include "power.h"

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>
#include <cmsis_core.h>
#include <hal/nrf_gpio.h>
#include <hal/nrf_saadc.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>

#define HE_SCAN_HW_USER_NODE     DT_PATH(zephyr_user)
#define HE_SCAN_HW_CPU_HZ        64000000
#define HE_SCAN_HW_CYCLES_PER_US (HE_SCAN_HW_CPU_HZ / USEC_PER_SEC)

#define HE_SCAN_HW_AIN(node, prop, idx) CONCAT(NRF_SAADC_INPUT_AIN, DT_PROP_BY_IDX(node, prop, idx))

/*
 * Acquisition time of the VDDH conversion.  The Product Specification asks
 * for 10 us or longer on VDDHDIV5, and ZMK's battery_nrf_vddh.c uses 40.
 */
#define HE_SCAN_HW_VDDH_ACQ_US 40

BUILD_ASSERT(DT_PROP_LEN(HE_SCAN_HW_USER_NODE, mux_gpios) == HE_SCAN_ADDRESS_BITS,
             "mux-gpios lists S0, S1, S2");
BUILD_ASSERT(DT_SAME_NODE(DT_GPIO_CTLR_BY_IDX(HE_SCAN_HW_USER_NODE, mux_gpios, 0),
                          DT_GPIO_CTLR_BY_IDX(HE_SCAN_HW_USER_NODE, mux_gpios, 1)) &&
                     DT_SAME_NODE(DT_GPIO_CTLR_BY_IDX(HE_SCAN_HW_USER_NODE, mux_gpios, 0),
                                  DT_GPIO_CTLR_BY_IDX(HE_SCAN_HW_USER_NODE, mux_gpios, 2)),
             "one OUT register write must change all three address lines at once");
BUILD_ASSERT(DT_PROP_LEN(HE_SCAN_HW_USER_NODE, mux_ains) == HE_SCAN_MUXES,
             "mux-ains lists one AIN per MUX");
BUILD_ASSERT(!IS_ENABLED(CONFIG_ADC_NRFX_SAADC),
             "this module drives the SAADC registers itself; keep the Zephyr SAADC driver off");
BUILD_ASSERT(POWER_VDDH_DIVIDER == 5 && POWER_VDDH_GAIN_INVERSE == 2 &&
                     POWER_VDDH_REFERENCE_MV == 600 && POWER_VDDH_RESOLUTION_BITS == 12,
             "he_scan_hw_read_vddh() converts VDDHDIV5 at gain 1/2, the internal 0.6 V reference, "
             "and 12 bits, and power.h must compute from the same settings");

struct acq_time {
    uint8_t us;
    nrf_saadc_acqtime_t reg;
};

/* Every acquisition time the SAADC has, shortest first. */
static const struct acq_time acq_times[] = {
        {3, NRF_SAADC_ACQTIME_3US},   {5, NRF_SAADC_ACQTIME_5US},   {10, NRF_SAADC_ACQTIME_10US},
        {15, NRF_SAADC_ACQTIME_15US}, {20, NRF_SAADC_ACQTIME_20US}, {40, NRF_SAADC_ACQTIME_40US},
};

static const struct gpio_dt_spec mux_pins[] = {
        DT_FOREACH_PROP_ELEM_SEP(HE_SCAN_HW_USER_NODE, mux_gpios, GPIO_DT_SPEC_GET_BY_IDX, (, )),
};

static const nrf_saadc_input_t mux_ains[] = {
        DT_FOREACH_PROP_ELEM_SEP(HE_SCAN_HW_USER_NODE, mux_ains, HE_SCAN_HW_AIN, (, )),
};

static NRF_GPIO_Type *const mux_port =
        CONCAT(NRF_P, DT_PROP(DT_GPIO_CTLR_BY_IDX(HE_SCAN_HW_USER_NODE, mux_gpios, 0), port));

static struct he_scan scan;
static int16_t frame[HE_SCAN_FRAME_SAMPLES_MAX];
static nrf_saadc_channel_config_t key_channel;
static gpio_port_pins_t mux_mask;
static gpio_port_value_t mux_value[HE_SCAN_MUX_CHANNELS];
static uint32_t settle_cycles;
static bool initialised;

static inline uint32_t cycles_now(void)
{
    return DWT->CYCCNT;
}

/*
 * Turns the DWT cycle counter on and leaves its count alone, because
 * Zephyr's timing functions read the same counter.
 */
static void cycle_counter_start(void)
{
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
}

/*
 * The CD74HC4051 selects channel n when S2 S1 S0 hold n in binary, so bit i
 * of the channel number drives mux_pins[i].
 */
static int mux_setup(void)
{
    int err;

    for (size_t i = 0; i < ARRAY_SIZE(mux_pins); i++) {
        err = gpio_pin_configure_dt(&mux_pins[i], GPIO_OUTPUT_INACTIVE);
        if (err != 0) {
            return err;
        }
        mux_mask |= BIT(mux_pins[i].pin);
    }
    for (uint8_t ch = 0; ch < HE_SCAN_MUX_CHANNELS; ch++) {
        for (size_t i = 0; i < ARRAY_SIZE(mux_pins); i++) {
            if (ch & BIT(i)) {
                mux_value[ch] |= BIT(mux_pins[i].pin);
            }
        }
    }
    return 0;
}

/*
 * Changes all three address lines with one store to the port's OUT register,
 * so no MUX sees an address between the old and the new channel, and returns
 * the cycle count right after that store.  The Zephyr GPIO API writes OUTSET
 * and then OUTCLR, which passes through other channels.  Callers hold
 * irq_lock(), so nothing else writes OUT between the read and the store.
 */
static uint32_t mux_select(uint8_t channel)
{
    uint32_t out = nrf_gpio_port_out_read(mux_port);

    nrf_gpio_port_out_write(mux_port, (out & ~mux_mask) | mux_value[channel]);
    return cycles_now();
}

static void saadc_wait(nrf_saadc_event_t event)
{
    while (!nrf_saadc_event_check(NRF_SAADC, event)) {
    }
    nrf_saadc_event_clear(NRF_SAADC, event);
}

static nrf_saadc_acqtime_t acq_time_reg(uint8_t us)
{
    size_t i = 0;

    while (i < ARRAY_SIZE(acq_times) - 1 && acq_times[i].us < us) {
        i++;
    }
    return acq_times[i].reg;
}

static void select_inputs(const struct he_scan_plan *plan, uint8_t conversion)
{
    for (uint8_t i = 0; i < plan->inputs; i++) {
        nrf_saadc_channel_input_set(NRF_SAADC, i, mux_ains[he_scan_plan_mux(plan, conversion, i)],
                                    NRF_SAADC_INPUT_DISABLED);
    }
}

static void buffer_start(const struct he_scan_plan *plan, int16_t *dst)
{
    nrf_saadc_buffer_init(NRF_SAADC, dst, plan->inputs);
    nrf_saadc_task_trigger(NRF_SAADC, NRF_SAADC_TASK_START);
    saadc_wait(NRF_SAADC_EVENT_STARTED);
}

static void conversion_start(const struct he_scan_plan *plan, uint8_t conversion, int16_t *dst)
{
    select_inputs(plan, conversion);
    buffer_start(plan, dst);
}

/*
 * One SAMPLE task fills the buffer: the enabled channels one after another,
 * or the whole oversampled burst of one.
 */
static void conversion_finish(void)
{
    nrf_saadc_task_trigger(NRF_SAADC, NRF_SAADC_TASK_SAMPLE);
    saadc_wait(NRF_SAADC_EVENT_END);
}

static void mux_settle(uint8_t address)
{
    uint32_t t_switch = mux_select(address);

    while (cycles_now() - t_switch < settle_cycles) {
    }
}

/*
 * One address step.  The SAADC is started before the address write, so
 * nothing but the settle delay separates that write from the start of
 * acquisition.  Only the first conversion follows an address change, so
 * only it waits for the MUXes to settle.  Interrupts are off for the whole
 * step, so each key is sampled the same time after the write in every scan.
 */
static void scan_step(const struct he_scan_plan *plan, uint8_t address, int16_t *dst)
{
    unsigned int key = irq_lock();

    conversion_start(plan, 0, dst);
    mux_settle(address);
    conversion_finish();
    for (uint8_t c = 1; c < plan->conversions; c++) {
        conversion_start(plan, c, &dst[c * plan->inputs]);
        conversion_finish();
    }
    irq_unlock(key);
}

/*
 * Burst mode makes one SAMPLE task produce the whole oversampled average.
 * key_channel keeps the configuration of every key channel, which
 * he_scan_hw_read_vddh() puts back on channel 0.
 */
static void saadc_setup(const struct he_scan_config *cfg, const struct he_scan_plan *plan)
{
    key_channel = (nrf_saadc_channel_config_t){
            .resistor_p = NRF_SAADC_RESISTOR_DISABLED,
            .resistor_n = NRF_SAADC_RESISTOR_DISABLED,
            .gain = NRF_SAADC_GAIN1_6,
            .reference = NRF_SAADC_REFERENCE_INTERNAL,
            .acq_time = acq_time_reg(cfg->acq_us),
            .mode = NRF_SAADC_MODE_SINGLE_ENDED,
            .burst = plan->oversample_log2 > 0 ? NRF_SAADC_BURST_ENABLED : NRF_SAADC_BURST_DISABLED,
    };

    for (uint8_t i = 0; i < plan->inputs; i++) {
        nrf_saadc_channel_init(NRF_SAADC, i, &key_channel);
    }
    nrf_saadc_resolution_set(NRF_SAADC, NRF_SAADC_RESOLUTION_12BIT);
    nrf_saadc_oversample_set(NRF_SAADC, (nrf_saadc_oversample_t)plan->oversample_log2);
    nrf_saadc_enable(NRF_SAADC);

    select_inputs(plan, 0);
    he_scan_hw_calibrate_offset();
}

int he_scan_hw_init(const struct he_scan_config *cfg)
{
    int err;

    if (initialised) {
        return -EALREADY;
    }
    if (!gpio_is_ready_dt(&mux_pins[0])) {
        return -ENODEV;
    }
    err = mux_setup();
    if (err != 0) {
        return err;
    }

    cycle_counter_start();
    settle_cycles = cfg->settle_us * HE_SCAN_HW_CYCLES_PER_US;
    he_scan_init(&scan, cfg);
    saadc_setup(cfg, &scan.plan);
    initialised = true;
    return 0;
}

uint32_t he_scan_hw_run(struct he_scan_result *out)
{
    const struct he_scan_plan *plan = &scan.plan;
    uint16_t step_samples = (uint16_t)(plan->conversions * plan->inputs);
    uint32_t t0 = cycles_now();
    uint32_t cycles;

    for (uint8_t step = 0; step < HE_SCAN_STEPS; step++) {
        scan_step(plan, he_scan_addresses[step], &frame[step * step_samples]);
    }
    cycles = cycles_now() - t0;

    he_scan_update(&scan, frame, out);
    return cycles / HE_SCAN_HW_CYCLES_PER_US;
}

/*
 * Channel 0 as the VDDH conversion needs it.  Only the gain and the
 * acquisition time differ from a key channel.  The reference and the mode
 * are set again here because power.h computes from them.  The burst setting
 * is the key channel's, so the burst plan returns the SAADC's average.
 */
static nrf_saadc_channel_config_t vddh_channel(void)
{
    nrf_saadc_channel_config_t ch = key_channel;

    ch.gain = NRF_SAADC_GAIN1_2;
    ch.reference = NRF_SAADC_REFERENCE_INTERNAL;
    ch.mode = NRF_SAADC_MODE_SINGLE_ENDED;
    ch.acq_time = acq_time_reg(HE_SCAN_HW_VDDH_ACQ_US);
    return ch;
}

/*
 * The number of enabled channels must not change (anomaly 212), so only
 * channel 0 is pointed at VDDHDIV5, and the cycle fills a buffer of
 * plan->inputs samples as a key conversion does.  In the three-channel plan
 * the other channels convert their MUX outputs, and those samples are thrown
 * away.  Channel 0 then gets its key configuration back, and the inputs of
 * a scan's first conversion are selected.
 */
int16_t he_scan_hw_read_vddh(void)
{
    static int16_t samples[HE_SCAN_MUXES];
    const struct he_scan_plan *plan = &scan.plan;
    const nrf_saadc_channel_config_t vddh = vddh_channel();

    nrf_saadc_channel_init(NRF_SAADC, 0, &vddh);
    nrf_saadc_channel_input_set(NRF_SAADC, 0, NRF_SAADC_INPUT_VDDHDIV5, NRF_SAADC_INPUT_DISABLED);
    buffer_start(plan, samples);
    conversion_finish();

    nrf_saadc_channel_init(NRF_SAADC, 0, &key_channel);
    select_inputs(plan, 0);
    return samples[0];
}

/*
 * After calibration the SAADC is started on a scratch buffer and stopped,
 * the sequence nrfx_saadc_offset_calibrate() uses to drop stray
 * post-calibration samples before a real conversion.
 */
void he_scan_hw_calibrate_offset(void)
{
    static int16_t scratch[2];

    nrf_saadc_event_clear(NRF_SAADC, NRF_SAADC_EVENT_CALIBRATEDONE);
    nrf_saadc_task_trigger(NRF_SAADC, NRF_SAADC_TASK_CALIBRATEOFFSET);
    saadc_wait(NRF_SAADC_EVENT_CALIBRATEDONE);
    nrf_saadc_buffer_init(NRF_SAADC, scratch, ARRAY_SIZE(scratch));
    nrf_saadc_event_clear(NRF_SAADC, NRF_SAADC_EVENT_STARTED);
    nrf_saadc_task_trigger(NRF_SAADC, NRF_SAADC_TASK_START);
    saadc_wait(NRF_SAADC_EVENT_STARTED);
    nrf_saadc_event_clear(NRF_SAADC, NRF_SAADC_EVENT_STOPPED);
    nrf_saadc_task_trigger(NRF_SAADC, NRF_SAADC_TASK_STOP);
    saadc_wait(NRF_SAADC_EVENT_STOPPED);
    nrf_saadc_event_clear(NRF_SAADC, NRF_SAADC_EVENT_END);
    nrf_saadc_event_clear(NRF_SAADC, NRF_SAADC_EVENT_DONE);
}
