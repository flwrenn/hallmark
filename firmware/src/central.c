/*
 * Central -- implementation.
 */

#include "central.h"

#include "handoff.h"
#include "he_scan.h"
#include "he_scan_hw.h"
#include "link.h"
#include "merge.h"
#include "packet.h"

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>
#include <stdbool.h>
#include <string.h>

BUILD_ASSERT(SIZEOF_FIELD(struct pkt_frame, depth) == SIZEOF_FIELD(struct he_scan_result, depth),
             "a frame carries the scan's depths as they are");

static struct merge merge;
static struct handoff handoff;
static struct k_spinlock handoff_lock;

/*
 * Runs in the interrupt the transport calls back from.  The clock is
 * read before the lock is taken, so no clock call runs under it.
 */
static void on_frame(const struct pkt_frame *frame)
{
    uint32_t now_ms = k_uptime_get_32();

    K_SPINLOCK(&handoff_lock) {
        handoff_put(&handoff, frame, now_ms);
    }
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
    merge_init(&merge);
    handoff_init(&handoff, LINK_HALF_OTHER);
    return link_init(on_frame);
}

/*
 * The central's own scan is stamped now_ms, and the other half's packet
 * is stamped with its arrival time, which can be later than now_ms.
 * merge_read() takes such a packet as fresh.
 *
 * Interrupts are off for the handoff_take() call alone.  The merge runs
 * with them on.
 */
void central_scan(uint32_t now_ms, uint16_t depth[KEYMAP_KEYS])
{
    struct he_scan_result scanned;
    struct pkt_frame own = {.half = LINK_HALF_OWN};
    struct pkt_frame other;
    uint32_t heard_ms;
    bool heard;

    (void)he_scan_hw_run(&scanned);
    memcpy(own.depth, scanned.depth, sizeof(own.depth));
    merge_put(&merge, &own, now_ms);

    K_SPINLOCK(&handoff_lock) {
        heard = handoff_take(&handoff, &other, &heard_ms);
    }
    if (heard) {
        merge_put(&merge, &other, heard_ms);
    }
    merge_read(&merge, now_ms, depth);
}
