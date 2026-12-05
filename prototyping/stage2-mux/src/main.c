/*
 * Stage 2 measurement instrument. Cycles a CD74HC4051 through the channels in
 * scan_channels, reads AIN0 after each address change, and answers line
 * commands over USB CDC ACM. README.md documents the protocol.
 *
 * The SAADC is driven through its registers in polling mode, not through the
 * Zephyr ADC driver, so the time from an address change to the start of
 * acquisition is the settle delay and nothing else.
 */

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/sys/util.h>
#include <cmsis_core.h>
#include <hal/nrf_gpio.h>
#include <hal/nrf_power.h>
#include <hal/nrf_saadc.h>
#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define RATE_HZ                 1000
#define PERIOD_US               (USEC_PER_SEC / RATE_HZ)
#define STREAM_MAX_MS           (UINT32_MAX / RATE_HZ)
#define SCAN_KEYS               6
#define MUX_CHANNELS            8
#define MUX_ADDRESS_BITS        3
#define SETTLE_MAX_US           100
#define OVERSAMPLING_MAX        16
#define STEP_DEFAULT_N          200
#define STEP_MAX_N              1000
#define STEP_PRIME_US           100
#define RESOLUTION_BITS         12
#define FULLSCALE_MV            3600
#define CMD_LINE_MAX            32
#define UF2_BOOTLOADER_GPREGRET 0x57
#define USER_NODE               DT_PATH(zephyr_user)
#define CPU_HZ                  64000000

BUILD_ASSERT(DT_PROP_LEN(USER_NODE, mux_gpios) == MUX_ADDRESS_BITS, "mux-gpios lists S0, S1, S2");
BUILD_ASSERT(DT_SAME_NODE(DT_GPIO_CTLR_BY_IDX(USER_NODE, mux_gpios, 0),
                          DT_GPIO_CTLR_BY_IDX(USER_NODE, mux_gpios, 1)) &&
                     DT_SAME_NODE(DT_GPIO_CTLR_BY_IDX(USER_NODE, mux_gpios, 0),
                                  DT_GPIO_CTLR_BY_IDX(USER_NODE, mux_gpios, 2)),
             "one OUT register write must change all three address lines at once");

struct scan_config {
    uint32_t settle_us;
    uint8_t acq_us;
    uint8_t oversampling_log2;
};

struct acq_time {
    uint8_t us;
    nrf_saadc_acqtime_t reg;
};

struct frame {
    uint32_t scan_cycles;
    uint32_t conv_cycles;
    int16_t raw[SCAN_KEYS];
};

struct scan_run {
    uint32_t n;
    uint32_t late;
};

struct param {
    const char *name;
    const char *range;
    bool (*apply)(unsigned long value);
};

struct command {
    const char *name;
    void (*run)(char *arg);
};

/* MUX channels in scan order. A frame lists its readings in this order. */
static const uint8_t scan_channels[] = {0, 1, 2, 3, 4, 5};
_Static_assert(ARRAY_SIZE(scan_channels) == SCAN_KEYS, "one entry per scanned key");

static const struct acq_time acq_times[] = {
        {3, NRF_SAADC_ACQTIME_3US},   {5, NRF_SAADC_ACQTIME_5US},   {10, NRF_SAADC_ACQTIME_10US},
        {15, NRF_SAADC_ACQTIME_15US}, {20, NRF_SAADC_ACQTIME_20US}, {40, NRF_SAADC_ACQTIME_40US},
};

static const struct gpio_dt_spec mux_pins[] = {
        GPIO_DT_SPEC_GET_BY_IDX(USER_NODE, mux_gpios, 0),
        GPIO_DT_SPEC_GET_BY_IDX(USER_NODE, mux_gpios, 1),
        GPIO_DT_SPEC_GET_BY_IDX(USER_NODE, mux_gpios, 2),
};
_Static_assert(ARRAY_SIZE(mux_pins) == MUX_ADDRESS_BITS, "S0, S1, S2");

static NRF_GPIO_Type *const mux_port =
        CONCAT(NRF_P, DT_PROP(DT_GPIO_CTLR_BY_IDX(USER_NODE, mux_gpios, 0), port));

static const struct device *const console = DEVICE_DT_GET(DT_CHOSEN(zephyr_console));

static struct scan_config config = {.settle_us = 0, .acq_us = 3, .oversampling_log2 = 2};
static gpio_port_pins_t mux_mask;
static gpio_port_value_t mux_value[MUX_CHANNELS];
static volatile int16_t saadc_result;
static int setup_err;

static inline uint32_t cycles_now(void)
{
    return DWT->CYCCNT;
}

static uint32_t cycles_to_ns(uint32_t cycles)
{
    return (uint32_t)((uint64_t)cycles * NSEC_PER_SEC / CPU_HZ);
}

static uint32_t settle_cycles(void)
{
    return config.settle_us * (CPU_HZ / USEC_PER_SEC);
}

static void cycle_counter_start(void)
{
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
}

/*
 * The CD74HC4051 selects channel n when S2 S1 S0 hold n in binary, so bit i of
 * the channel number drives mux_pins[i].
 */
static int mux_setup(void)
{
    int err;

    for (size_t i = 0; i < ARRAY_SIZE(mux_pins); i++) {
        err = gpio_pin_configure_dt(&mux_pins[i], GPIO_OUTPUT_INACTIVE);
        if (err) {
            return err;
        }
        mux_mask |= BIT(mux_pins[i].pin);
    }
    for (uint8_t ch = 0; ch < MUX_CHANNELS; ch++) {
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
 * so the MUX never sees an address between the old and the new channel, and
 * returns the cycle count right after that store. The Zephyr GPIO API writes
 * OUTSET and then OUTCLR, which passes through other channels. Callers hold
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

static const struct acq_time *find_acq_time(unsigned long us)
{
    for (size_t i = 0; i < ARRAY_SIZE(acq_times); i++) {
        if (acq_times[i].us == us) {
            return &acq_times[i];
        }
    }
    return NULL;
}

/*
 * Selects channel, waits settle cycles from the address write, then converts.
 * The SAADC is started before the address write, so nothing but the settle
 * delay separates the switch from the start of acquisition. Returns the cycles
 * spent starting and converting, which is what each further AIN would cost in
 * a scan with three MUXes on shared address lines. Call with interrupts locked.
 */
static uint32_t read_channel(uint8_t channel, uint32_t settle, int16_t *raw)
{
    uint32_t t0 = cycles_now();
    uint32_t conv;
    uint32_t t_switch;

    nrf_saadc_buffer_init(NRF_SAADC, (nrf_saadc_value_t *)&saadc_result, 1);
    nrf_saadc_task_trigger(NRF_SAADC, NRF_SAADC_TASK_START);
    saadc_wait(NRF_SAADC_EVENT_STARTED);
    conv = cycles_now() - t0;

    t_switch = mux_select(channel);
    while (cycles_now() - t_switch < settle) {
    }

    t0 = cycles_now();
    nrf_saadc_task_trigger(NRF_SAADC, NRF_SAADC_TASK_SAMPLE);
    saadc_wait(NRF_SAADC_EVENT_END);
    conv += cycles_now() - t0;
    *raw = saadc_result;
    return conv;
}

/*
 * Configures AIN0 on SAADC channel 0 from config, then runs offset calibration.
 * Burst mode makes one SAMPLE task produce the whole oversampled average.
 * After calibration the SAADC is started on a scratch buffer and stopped, the
 * sequence nrfx_saadc_offset_calibrate() uses to drop stray post-calibration
 * samples before a real conversion.
 */
static void saadc_configure(void)
{
    static int16_t scratch[2];
    nrf_saadc_channel_config_t ch = {
            .resistor_p = NRF_SAADC_RESISTOR_DISABLED,
            .resistor_n = NRF_SAADC_RESISTOR_DISABLED,
            .gain = NRF_SAADC_GAIN1_6,
            .reference = NRF_SAADC_REFERENCE_INTERNAL,
            .acq_time = find_acq_time(config.acq_us)->reg,
            .mode = NRF_SAADC_MODE_SINGLE_ENDED,
            .burst = config.oversampling_log2 ? NRF_SAADC_BURST_ENABLED : NRF_SAADC_BURST_DISABLED,
    };

    nrf_saadc_channel_init(NRF_SAADC, 0, &ch);
    nrf_saadc_channel_input_set(NRF_SAADC, 0, NRF_SAADC_INPUT_AIN0, NRF_SAADC_INPUT_DISABLED);
    nrf_saadc_resolution_set(NRF_SAADC, NRF_SAADC_RESOLUTION_12BIT);
    nrf_saadc_oversample_set(NRF_SAADC, (nrf_saadc_oversample_t)config.oversampling_log2);
    nrf_saadc_enable(NRF_SAADC);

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

/*
 * One pass over scan_channels with interrupts locked, so an interrupt can
 * neither stretch the scan time nor add settling time after a switch.
 */
static void scan(struct frame *f)
{
    uint32_t settle = settle_cycles();
    unsigned int key = irq_lock();
    uint32_t t0 = cycles_now();

    f->conv_cycles = 0;
    for (size_t i = 0; i < ARRAY_SIZE(scan_channels); i++) {
        f->conv_cycles += read_channel(scan_channels[i], settle, &f->raw[i]);
    }
    f->scan_cycles = cycles_now() - t0;
    irq_unlock(key);
}

/*
 * Polls one input byte. Returns 0 with the byte in c, or -1 when none is
 * waiting. An LF right after a CR belongs to that CR's line terminator, so it
 * is consumed here and neither ends an empty line nor stops a stream.
 */
static int console_read(unsigned char *c)
{
    static bool after_cr;
    bool paired_lf;

    do {
        if (uart_poll_in(console, c) != 0) {
            return -1;
        }
        paired_lf = after_cr && *c == '\n';
        after_cr = *c == '\r';
    } while (paired_lf);
    return 0;
}

/*
 * Scans once per PERIOD_US on an absolute schedule and prints each frame.
 * Stops after count frames (0 means no limit) or at the first input byte,
 * which it consumes. A frame is late when it starts a full period or more
 * after its slot.
 */
static struct scan_run stream_frames(uint32_t count)
{
    struct scan_run run = {0};
    struct frame f;
    unsigned char c;
    int64_t slot_us = k_ticks_to_us_floor64(k_uptime_ticks());

    while ((count == 0 || run.n < count) && console_read(&c) != 0) {
        k_sleep(K_TIMEOUT_ABS_US(slot_us));
        if (k_ticks_to_us_floor64(k_uptime_ticks()) >= slot_us + PERIOD_US) {
            run.late++;
        }
        scan(&f);
        printk("F,%u,%u,%u", run.n, cycles_to_ns(f.scan_cycles), cycles_to_ns(f.conv_cycles));
        for (size_t i = 0; i < ARRAY_SIZE(f.raw); i++) {
            printk(",%d", f.raw[i]);
        }
        printk("\n");
        run.n++;
        slot_us += PERIOD_US;
    }
    return run;
}

/*
 * Parses the next space-separated whole number from *s into out and advances
 * *s past it. Fails on a missing token, a non-digit, or a value above max.
 */
static bool next_uint(char **s, unsigned long max, unsigned long *out)
{
    char *end;

    while (**s == ' ') {
        (*s)++;
    }
    if (!isdigit((unsigned char)**s)) {
        return false;
    }
    *out = strtoul(*s, &end, 10);
    if ((*end != '\0' && *end != ' ') || *out > max) {
        return false;
    }
    *s = end;
    return true;
}

static bool at_end(const char *s)
{
    while (*s == ' ') {
        s++;
    }
    return *s == '\0';
}

static void print_config(const char *tag)
{
    printk("%s,settle_us=%u,acq_us=%u,oversampling=%u\n", tag, config.settle_us, config.acq_us,
           1U << config.oversampling_log2);
}

static bool apply_settle(unsigned long us)
{
    if (us > SETTLE_MAX_US) {
        return false;
    }
    config.settle_us = us;
    return true;
}

static bool apply_acq(unsigned long us)
{
    if (find_acq_time(us) == NULL) {
        return false;
    }
    config.acq_us = us;
    saadc_configure();
    return true;
}

static bool apply_oversampling(unsigned long n)
{
    if (n == 0 || n > OVERSAMPLING_MAX || !IS_POWER_OF_TWO(n)) {
        return false;
    }
    config.oversampling_log2 = LOG2(n);
    saadc_configure();
    return true;
}

static const struct param params[] = {
        {"settle", "0 to 100", apply_settle},
        {"acq", "3, 5, 10, 15, 20, 40", apply_acq},
        {"os", "1, 2, 4, 8, 16", apply_oversampling},
};

static void cmd_info(char *arg)
{
    ARG_UNUSED(arg);
    printk("INFO,app=stage2-mux,rate_hz=%d,keys=%d,scan=", RATE_HZ, SCAN_KEYS);
    for (size_t i = 0; i < ARRAY_SIZE(scan_channels); i++) {
        printk("%s%u", i ? "-" : "", scan_channels[i]);
    }
    printk(",settle_us=%u,acq_us=%u,oversampling=%u,resolution=%d,fullscale_mv=%d,"
           "cpu_hz=%d,setup_err=%d\n",
           config.settle_us, config.acq_us, 1U << config.oversampling_log2, RESOLUTION_BITS,
           FULLSCALE_MV, CPU_HZ, setup_err);
}

static void cmd_set(char *arg)
{
    char *value = strchr(arg, ' ');
    unsigned long v;

    if (value != NULL) {
        *value++ = '\0';
    }
    for (size_t i = 0; i < ARRAY_SIZE(params); i++) {
        if (strcmp(params[i].name, arg) != 0) {
            continue;
        }
        if (value == NULL || !next_uint(&value, ULONG_MAX, &v) || !at_end(value) ||
            !params[i].apply(v)) {
            printk("ERR,bad value for %s; use %s\n", params[i].name, params[i].range);
            return;
        }
        print_config("OK");
        return;
    }
    printk("ERR,unknown setting %s; use set settle|acq|os <value>\n", arg);
}

/*
 * No argument streams until the next input byte. A given duration must be a
 * whole number of milliseconds from 1 to STREAM_MAX_MS.
 */
static void cmd_stream(char *arg)
{
    unsigned long ms = 0;
    struct scan_run run;

    if (!at_end(arg) && (!next_uint(&arg, STREAM_MAX_MS, &ms) || ms == 0 || !at_end(arg))) {
        printk("ERR,bad duration; use stream [ms] with ms from 1 to %u\n",
               (unsigned int)STREAM_MAX_MS);
        return;
    }
    printk("STREAM_START,rate_hz=%d,n=%lu,settle_us=%u,acq_us=%u,oversampling=%u\n", RATE_HZ,
           ms * RATE_HZ / MSEC_PER_SEC, config.settle_us, config.acq_us,
           1U << config.oversampling_log2);
    run = stream_frames(ms * RATE_HZ / MSEC_PER_SEC);
    printk("STREAM_END,n=%u,late=%u\n", run.n, run.late);
}

/*
 * Repeats n times: select from, wait STEP_PRIME_US, convert (which leaves the
 * sampling capacitor at from's voltage, as the previous key in a scan does),
 * then select to, wait the settle delay, and convert. Reports to's readings.
 * Sigma uses n - 1; n * sum_sq stays below 2^45 for 1000 12-bit readings.
 */
static void cmd_step(char *arg)
{
    unsigned long from;
    unsigned long to;
    unsigned long n = STEP_DEFAULT_N;
    uint32_t prime = STEP_PRIME_US * (CPU_HZ / USEC_PER_SEC);
    uint32_t settle = settle_cycles();
    int64_t from_sum = 0;
    int64_t sum = 0;
    int64_t sum_sq = 0;
    int16_t lo = INT16_MAX;
    int16_t hi = INT16_MIN;
    int16_t a;
    int16_t b;

    if (!next_uint(&arg, MUX_CHANNELS - 1, &from) || !next_uint(&arg, MUX_CHANNELS - 1, &to) ||
        (!at_end(arg) && (!next_uint(&arg, STEP_MAX_N, &n) || n < 2)) || !at_end(arg)) {
        printk("ERR,use step <from 0-7> <to 0-7> [n 2-%d]\n", STEP_MAX_N);
        return;
    }
    for (unsigned long i = 0; i < n; i++) {
        unsigned int key = irq_lock();

        read_channel(from, prime, &a);
        read_channel(to, settle, &b);
        irq_unlock(key);
        from_sum += a;
        sum += b;
        sum_sq += (int64_t)b * b;
        lo = MIN(lo, b);
        hi = MAX(hi, b);
    }

    double dn = n;
    double var = (dn * sum_sq - (double)sum * sum) / (dn * (dn - 1));

    printk("STEP,from=%lu,to=%lu,settle_us=%u,n=%lu,from_mean=%.3f,to_mean=%.3f,to_sigma=%.3f,"
           "to_min=%d,to_max=%d\n",
           from, to, config.settle_us, n, from_sum / dn, sum / dn, sqrt(var), lo, hi);
}

static void cmd_bootloader(char *arg)
{
    ARG_UNUSED(arg);
    printk("BOOTLOADER\n");
    k_msleep(100);
    nrf_power_gpregret_set(NRF_POWER, 0, UF2_BOOTLOADER_GPREGRET);
    sys_reboot(SYS_REBOOT_COLD);
}

static const struct command commands[] = {
        {"info", cmd_info}, {"set", cmd_set},      {"stream", cmd_stream},
        {"step", cmd_step}, {"b", cmd_bootloader},
};

static void dispatch(char *line)
{
    char *arg = strchr(line, ' ');

    if (arg != NULL) {
        *arg++ = '\0';
    } else {
        arg = line + strlen(line);
    }
    for (size_t i = 0; i < ARRAY_SIZE(commands); i++) {
        if (strcmp(commands[i].name, line) == 0) {
            commands[i].run(arg);
            return;
        }
    }
    printk("ERR,unknown command %s; use info, set, stream [ms], step, b\n", line);
}

/*
 * Blocks until a line ends in CR or LF. Returns its length, 0 for an empty
 * line, or -1 when it overflowed buf and was dropped.
 */
static int read_line(char *buf, size_t size)
{
    size_t len = 0;
    bool overflow = false;
    unsigned char c;

    for (;;) {
        if (console_read(&c) != 0) {
            k_msleep(5);
            continue;
        }
        if (c == '\r' || c == '\n') {
            buf[len] = '\0';
            return overflow ? -1 : (int)len;
        }
        if (len < size - 1) {
            buf[len++] = c;
        } else {
            overflow = true;
        }
    }
}

/*
 * The device_next CDC ACM driver arms its OUT endpoint only once RX is
 * enabled, so without uart_irq_rx_enable() no command ever arrives.
 */
int main(void)
{
    char line[CMD_LINE_MAX];
    int len;

    cycle_counter_start();
    setup_err = mux_setup();
    saadc_configure();
    uart_irq_rx_enable(console);

    for (;;) {
        len = read_line(line, sizeof(line));
        if (len < 0) {
            printk("ERR,line longer than %d bytes\n", CMD_LINE_MAX - 1);
        } else if (len > 0) {
            dispatch(line);
        }
    }
    return 0;
}
