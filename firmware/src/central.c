/*
 * Central -- implementation.
 */

#include "central.h"

#include "handoff.h"
#include "he_scan.h"
#include "he_scan_hw.h"
#include "merge.h"
#include "packet.h"
#include "transport.h"

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>
#include <stdbool.h>
#include <string.h>

#define CENTRAL_LINK_NODE DT_NODELABEL(uart0)

/* Both halves send at this rate, and transport.c sizes its receive timeout for it. */
#define CENTRAL_LINK_BAUD 1000000

#define CENTRAL_OWN_HALF   (IS_ENABLED(CONFIG_CENTRAL_HALF_RIGHT) ? PKT_HALF_RIGHT : PKT_HALF_LEFT)
#define CENTRAL_OTHER_HALF (IS_ENABLED(CONFIG_CENTRAL_HALF_RIGHT) ? PKT_HALF_LEFT : PKT_HALF_RIGHT)

/*
 * 1 when the UART console is the link UART.  The link takes UART0 for
 * itself, so such a build would put the console and the packets on one
 * UART.  A build with no console chosen, or with its console off the UART
 * (CONFIG_UART_CONSOLE=n, as with RTT), has no conflict.
 */
#define CENTRAL_CONSOLE_ON_LINK                                                                    \
    (IS_ENABLED(CONFIG_UART_CONSOLE) &&                                                            \
     COND_CODE_1(DT_HAS_CHOSEN(zephyr_console),                                                    \
                 (DT_SAME_NODE(DT_CHOSEN(zephyr_console), CENTRAL_LINK_NODE)), (0)))

BUILD_ASSERT(SIZEOF_FIELD(struct pkt_frame, depth) == SIZEOF_FIELD(struct he_scan_result, depth),
             "a frame carries the scan's depths as they are");
BUILD_ASSERT(IS_ENABLED(CONFIG_FAKE_SCAN) || !CENTRAL_CONSOLE_ON_LINK,
             "UART0 is the console and the inter-half link at once. Build with "
             "-DCONFIG_FAKE_SCAN=y, which never starts the link, or move the console off UART0 "
             "(prototyping/README.md, Stage 5, conflict 2).");
BUILD_ASSERT(IS_ENABLED(CONFIG_FAKE_SCAN) ||
                     DT_PROP(CENTRAL_LINK_NODE, current_speed) == CENTRAL_LINK_BAUD,
             "UART0 is not at 1 Mbaud, the rate of the inter-half link. Build with "
             "-DCONFIG_FAKE_SCAN=y, which never starts the link, or apply "
             "firmware/boards/supermini_nrf52840_nrf52840_uf2.overlay, which gives UART0 the "
             "link's pins and rate.");

static const struct device *const link_uart = DEVICE_DT_GET(CENTRAL_LINK_NODE);

static struct merge merge;
static struct handoff handoff;
static struct k_spinlock handoff_lock;

/*
 * Runs in the interrupt the transport calls back from.  The clock is
 * read before the lock is taken, so the lock covers handoff_put() alone.
 */
static void on_frame(const struct pkt_frame *frame)
{
    uint32_t now_ms = k_uptime_get_32();

    K_SPINLOCK(&handoff_lock) {
        handoff_put(&handoff, frame, now_ms);
    }
}

/*
 * The transport starts last, because on_frame() can run as soon as
 * reception starts and the handoff must be ready for it.
 */
int central_init(void)
{
    int err = he_scan_hw_init(&he_scan_default_config);

    if (err != 0) {
        return err;
    }
    merge_init(&merge);
    handoff_init(&handoff, CENTRAL_OTHER_HALF);
    return transport_init(link_uart, on_frame);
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
    struct pkt_frame own = {.half = CENTRAL_OWN_HALF};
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
