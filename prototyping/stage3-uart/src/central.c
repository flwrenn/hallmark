/*
 * Central role: receives the peripheral's stream over the TRRS UART and,
 * on a run command, counts a window of consecutive ticks: how many
 * arrived intact, how many the parser rejected, and how many passed the
 * CRC with a broken test pattern.
 *
 * The transport calls frame_received() from the UART interrupt. The
 * window, pending ping and latest frame live behind one spinlock shared with the
 * console thread.
 */

#include "stage3.h"
#include "stage3_ping.h"

#include "transport.h"

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <stdlib.h>
#include <string.h>

/* How long past the window's own length a run waits for its last tick. */
#define RUN_MARGIN_MS   2000
#define RUN_MAX         10000000
#define LED_RECENT_MS   100
#define PING_TIMEOUT_MS 20

const char stage3_role_name[] = "central";

/*
 * One counting window.
 *
 * @active        Counting; cleared when the window closes.
 * @started       The first intact frame has arrived and set first_tick.
 * @packets       Ticks the window spans, from first_tick on.
 * @received      Intact frames for distinct ticks inside the window.
 * @mismatched    Frames that passed the CRC with a broken test pattern.
 * @out_of_order  Intact frames for a tick at or before the last one counted.
 * @first_tick    Tick of the first intact frame.
 * @last_tick     Tick of the last frame counted.
 * @close_tick    Tick of the frame that closed the window: the last tick, or
 *                a later one when the last tick was lost.
 * @first_skipped, @close_skipped  The sender's skip counts in those frames.
 * @last_cycle    Arrival time of the last frame counted, in cycles.
 * @max_gap_cycles  Longest time between two frames counted.
 */
struct window {
    bool active;
    bool started;
    uint32_t packets;
    uint32_t received;
    uint32_t mismatched;
    uint32_t out_of_order;
    uint32_t first_tick;
    uint32_t last_tick;
    uint32_t close_tick;
    uint16_t first_skipped;
    uint16_t close_skipped;
    uint32_t last_cycle;
    uint32_t max_gap_cycles;
};

static struct k_spinlock lock;
static struct window window;
static struct pkt_frame latest;
static int64_t latest_ms = -1;
static K_SEM_DEFINE(window_closed, 0, 1);
static struct stage3_ping ping;
static K_SEM_DEFINE(echo_received, 0, 1);
static int transport_err;

static void window_close(uint32_t tick, uint16_t skipped)
{
    window.active = false;
    window.close_tick = tick;
    window.close_skipped = skipped;
    k_sem_give(&window_closed);
}

static void window_count(const struct pkt_frame *frame, uint32_t now)
{
    uint32_t tick = stage3_frame_tick(frame);
    uint16_t skipped = stage3_frame_skipped(frame);

    if (!stage3_frame_intact(frame)) {
        window.mismatched++;
        return;
    }
    if (!window.started) {
        window.started = true;
        window.first_tick = tick;
        window.first_skipped = skipped;
    } else if ((int32_t)(tick - window.last_tick) <= 0) {
        window.out_of_order++;
        return;
    } else if (tick - window.first_tick >= window.packets) {
        window_close(tick, skipped);
        return;
    } else {
        window.max_gap_cycles = MAX(window.max_gap_cycles, now - window.last_cycle);
    }
    window.received++;
    window.last_tick = tick;
    window.last_cycle = now;
    if (tick - window.first_tick == window.packets - 1) {
        window_close(tick, skipped);
    }
}

static void frame_received(const struct pkt_frame *frame)
{
    uint32_t now = k_cycle_get_32();

    K_SPINLOCK(&lock) {
        if (stage3_ping_receive(&ping, frame, now)) {
            k_sem_give(&echo_received);
        } else if (frame->half == STAGE3_HALF ||
                   !stage3_ping_matches(frame, stage3_frame_tick(frame), STAGE3_ECHO)) {
            latest = *frame;
            latest_ms = k_uptime_get();
            if (window.active) {
                window_count(frame, now);
            }
        }
    }
}

int stage3_role_start(const struct device *uart)
{
    transport_err = transport_init(uart, frame_received);
    return transport_err;
}

static void cmd_ping(void)
{
    static uint32_t seq;
    struct pkt_frame request;
    struct stage3_ping result;
    int err;
    bool answered;

    if (transport_err != 0) {
        printk("ERR,transport did not start %d\n", transport_err);
        return;
    }
    if (++seq == 0) {
        seq++;
    }
    stage3_ping_make(seq, STAGE3_REQUEST, &request);
    k_sem_reset(&echo_received);
    K_SPINLOCK(&lock) {
        ping = (struct stage3_ping){.pending = seq, .sent_cycle = k_cycle_get_32()};
    }
    err = transport_send(&request);
    answered = err == 0 && k_sem_take(&echo_received, K_MSEC(PING_TIMEOUT_MS)) == 0;
    K_SPINLOCK(&lock) {
        result = ping;
        ping.pending = 0;
    }
    printk("PING,seq=%u,send_err=%d,timed_out=%d,mismatched=%u", seq, err, err == 0 && !answered,
           result.mismatched);
    if (answered) {
        printk(",rtt_us=%u", k_cyc_to_us_floor32(result.rtt_cycles));
    }
    printk("\n");
}

/*
 * Rejected candidates and UART line errors are counted while the command
 * runs, including before the first tick and after the last. A refused RX
 * restart leaves reception off, so report the total even on later runs.
 */
static void cmd_run(const char *arg)
{
    long packets = strtol(arg, NULL, 10);
    struct transport_stats before;
    struct transport_stats after;
    struct window w;

    if (packets < 1 || packets > RUN_MAX) {
        printk("ERR,packets must be 1 to %d\n", RUN_MAX);
        return;
    }
    transport_stats_get(&before);
    k_sem_reset(&window_closed);
    K_SPINLOCK(&lock) {
        window = (struct window){.active = true, .packets = (uint32_t)packets};
    }
    (void)k_sem_take(&window_closed, K_MSEC(packets + RUN_MARGIN_MS));
    K_SPINLOCK(&lock) {
        w = window;
        window.active = false;
    }
    transport_stats_get(&after);

    printk("RUN,packets=%u,received=%u,mismatched=%u,out_of_order=%u,rejected=%u,rx_errors=%u,"
           "rx_restart_failed=%u,first_tick=%u,last_tick=%u,close_tick=%u,src_skipped=%u,"
           "max_gap_us=%u,timed_out=%d\n",
           w.packets, w.received, w.mismatched, w.out_of_order, after.rejected - before.rejected,
           after.rx_errors - before.rx_errors, after.rx_restart_failed, w.first_tick, w.last_tick,
           w.close_tick, (uint16_t)(w.close_skipped - w.first_skipped),
           k_cyc_to_us_floor32(w.max_gap_cycles), w.active);
}

bool stage3_role_command(const char *name, const char *arg)
{
    if (strcmp(name, "ping") == 0) {
        cmd_ping();
        return true;
    }
    if (strcmp(name, "run") == 0) {
        cmd_run(arg);
        return true;
    }
    return false;
}

/* Prints the link totals and the pattern words the central decoded last. */
void stage3_role_info(void)
{
    struct transport_stats stats;
    struct pkt_frame frame;
    int64_t at_ms;

    transport_stats_get(&stats);
    K_SPINLOCK(&lock) {
        frame = latest;
        at_ms = latest_ms;
    }
    printk(",frames=%u,rejected=%u,rx_errors=%u,rx_restart_failed=%u", stats.frames, stats.rejected,
           stats.rx_errors, stats.rx_restart_failed);
    if (at_ms < 0) {
        printk(",last_age_ms=none");
        return;
    }
    printk(",last_age_ms=%u,half=%d,pos=%u", (uint32_t)(k_uptime_get() - at_ms), frame.half,
           frame.depth[0]);
    for (int k = 1; k < PKT_KEY_COUNT; k++) {
        printk("/%u", frame.depth[k]);
    }
}

/* Lit while frames arrive. */
bool stage3_role_led(void)
{
    int64_t at_ms;

    K_SPINLOCK(&lock) {
        at_ms = latest_ms;
    }
    return at_ms >= 0 && k_uptime_get() - at_ms < LED_RECENT_MS;
}
