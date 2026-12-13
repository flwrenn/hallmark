/*
 * Peripheral role: from power-up, sends one inter-half packet per
 * millisecond over the TRRS UART. Each packet carries the tick number and
 * the count of earlier ticks it could not send, so the central can tell
 * loss on the wire from ticks the sender skipped.
 */

#include "stage3.h"
#include "stage3_ping.h"

#include "transport.h"

#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/printk.h>

#define STREAM_STACK_SIZE 1024
#define STREAM_PRIORITY   K_PRIO_PREEMPT(0)
#define LED_BLINK_MS      250

const char stage3_role_name[] = "peripheral";

static atomic_t ticks;
static atomic_t skipped;
static atomic_t echo_pending;
static int last_send_err;
static K_SEM_DEFINE(stream_start, 0, 1);

/* Only the stream thread transmits. The central waits for each echo before sending again. */
static void request_received(const struct pkt_frame *frame)
{
    uint32_t seq = stage3_frame_tick(frame);

    if (stage3_ping_matches(frame, seq, STAGE3_REQUEST)) {
        atomic_set(&echo_pending, (atomic_val_t)seq);
    }
}

/*
 * Sends one packet per STAGE3_PERIOD_US on an absolute schedule from the
 * first tick, so a late wake-up delays one packet instead of shifting
 * every later one. A tick whose send fails is skipped, not retried.
 */
static void stream_thread(void *p1, void *p2, void *p3)
{
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    struct pkt_frame frame;
    int64_t slot_us;
    int err;

    k_sem_take(&stream_start, K_FOREVER);
    slot_us = k_ticks_to_us_floor64(k_uptime_ticks());
    for (;;) {
        k_sleep(K_TIMEOUT_ABS_US(slot_us));
        uint32_t seq = (uint32_t)atomic_clear(&echo_pending);

        if (seq != 0) {
            stage3_ping_make(seq, STAGE3_ECHO, &frame);
        } else {
            stage3_frame_make((uint32_t)atomic_get(&ticks), (uint16_t)atomic_get(&skipped), &frame);
        }
        err = transport_send(&frame);
        if (err != 0) {
            last_send_err = err;
            atomic_inc(&skipped);
        }
        atomic_inc(&ticks);
        slot_us += STAGE3_PERIOD_US;
    }
}

K_THREAD_DEFINE(stream_tid, STREAM_STACK_SIZE, stream_thread, NULL, NULL, NULL, STREAM_PRIORITY, 0,
                0);

int stage3_role_start(const struct device *uart)
{
    int err = transport_init(uart, request_received);

    if (err == 0) {
        k_sem_give(&stream_start);
    }
    return err;
}

bool stage3_role_command(const char *name, const char *arg)
{
    ARG_UNUSED(name);
    ARG_UNUSED(arg);
    return false;
}

void stage3_role_info(void)
{
    struct transport_stats stats;

    transport_stats_get(&stats);
    printk(",ticks=%u,skipped=%u,last_send_err=%d,tx_busy=%u", (uint32_t)atomic_get(&ticks),
           (uint32_t)atomic_get(&skipped), last_send_err, stats.tx_busy);
}

/* Blinks while the stream runs and stays off when the transport did not start. */
bool stage3_role_led(void)
{
    return atomic_get(&ticks) > 0 && (k_uptime_get() / LED_BLINK_MS) % 2 == 0;
}
