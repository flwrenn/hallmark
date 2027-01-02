/*
 * Central -- implementation.
 */

#include "central.h"

#include "arrivals.h"
#include "handoff.h"
#include "he_scan.h"
#include "he_scan_hw.h"
#include "link.h"
#include "merge.h"
#include "packet.h"
#include "power_hw.h"

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>
#include <stdbool.h>

LOG_MODULE_REGISTER(central, LOG_LEVEL_INF);

#define ARRIVALS_REPORT_EVERY_MS 5000

static struct merge merge;
static struct handoff handoff;
static struct arrivals arrivals;
static struct k_spinlock handoff_lock;

/*
 * Runs where the link calls back from (link.h), an interrupt or a thread
 * that preempts this one.  The lock holds off either.  The clock is read
 * before the lock is taken, so no clock call runs under it.
 */
static void on_frame(const struct pkt_frame *frame)
{
    uint32_t now_ms = k_uptime_get_32();

    K_SPINLOCK(&handoff_lock) {
        handoff_put(&handoff, frame, now_ms);
        if (IS_ENABLED(CONFIG_FAKE_HALF) && frame->half == LINK_HALF_OTHER) {
            arrivals_note(&arrivals, now_ms);
        }
    }
}

/*
 * Only a build that types over the link on bare boards reports on it here.
 * A test of the link keeps its packets and has a report of its own.  The
 * scan takes time in which packets arrive, so the clock is read again here.
 */
static void report_arrivals(void)
{
    static uint32_t reported_ms;
    uint32_t now_ms = k_uptime_get_32();
    struct arrivals taken;

    if (now_ms - reported_ms < ARRIVALS_REPORT_EVERY_MS) {
        return;
    }
    K_SPINLOCK(&handoff_lock) {
        taken = arrivals_take(&arrivals, now_ms);
    }
    LOG_INF("Link: %u packets in %u ms, longest gap %u ms", taken.packets, now_ms - reported_ms,
            taken.longest_gap_ms);
    reported_ms = now_ms;
}

/*
 * The link starts last, because on_frame() can run as soon as reception
 * starts and the handoff must be ready for it.
 */
int central_init(void)
{
    int err = he_scan_hw_init(&he_scan_default_config);

    if (err != 0) {
        return err;
    }
    power_hw_init();
    merge_init(&merge);
    handoff_init(&handoff, LINK_HALF_OTHER);
    return link_init(on_frame);
}

/*
 * The central's own scan is stamped now_ms, and the other half's packet
 * is stamped with its arrival time, which can be later than now_ms.
 * merge_read() takes such a packet as fresh.
 *
 * Interrupts are off for the handoff_take() call alone, and for the count
 * of a bare-board test.  The merge runs with them on.
 */
uint32_t central_scan(uint32_t now_ms, uint16_t depth[KEYMAP_KEYS])
{
    struct he_scan_result scanned;
    struct pkt_frame own;
    struct pkt_frame other;
    uint32_t heard_ms;
    bool heard;

    (void)he_scan_hw_run(&scanned);
    he_scan_frame(&scanned, LINK_HALF_OWN, &own);
    merge_put(&merge, &own, now_ms);

    K_SPINLOCK(&handoff_lock) {
        heard = handoff_take(&handoff, &other, &heard_ms);
    }
    if (heard) {
        merge_put(&merge, &other, heard_ms);
    }
    merge_read(&merge, now_ms, depth);
    if (IS_ENABLED(CONFIG_FAKE_HALF) && !IS_ENABLED(CONFIG_LINK_TEST)) {
        report_arrivals();
    }
    return power_hw_scan(scanned.depth, now_ms);
}
