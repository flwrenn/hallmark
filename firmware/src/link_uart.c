/*
 * Link -- implementation over the cable between the halves.
 */

#include "link.h"

#include "transport.h"

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>
#include <stdint.h>

LOG_MODULE_REGISTER(link, LOG_LEVEL_INF);

#define LINK_NODE DT_NODELABEL(uart0)

/* Both halves run UART0 at this rate, and transport.c sizes its receive timeout for it. */
#define LINK_BAUD 1000000

/*
 * 1 when the UART console is the link UART.  The link takes UART0 for
 * itself, so such a build would put the console and the packets on one
 * UART.  A build with no console chosen, or with its console off the UART
 * (CONFIG_UART_CONSOLE=n, as with RTT), has no conflict.
 */
#define LINK_CONSOLE_ON_LINK                                                                       \
    (IS_ENABLED(CONFIG_UART_CONSOLE) &&                                                            \
     COND_CODE_1(DT_HAS_CHOSEN(zephyr_console),                                                    \
                 (DT_SAME_NODE(DT_CHOSEN(zephyr_console), LINK_NODE)), (0)))

BUILD_ASSERT(IS_ENABLED(CONFIG_FAKE_SCAN) || !LINK_CONSOLE_ON_LINK,
             "UART0 is the console and the inter-half link at once. Build the central with "
             "-DCONFIG_FAKE_SCAN=y, which never starts the link, or move the console off UART0 "
             "(prototyping/README.md, Stage 5, conflict 2).");
BUILD_ASSERT(IS_ENABLED(CONFIG_FAKE_SCAN) || DT_PROP(LINK_NODE, current_speed) == LINK_BAUD,
             "UART0 is not at 1 Mbaud, the rate of the inter-half link. Build the central with "
             "-DCONFIG_FAKE_SCAN=y, which never starts the link, or apply "
             "firmware/boards/supermini_nrf52840_nrf52840_uf2.overlay, which gives UART0 the "
             "link's pins and rate.");

#define LINK_REPORT_EVERY_MS   5000
#define LINK_REPORT_STACK_SIZE 1024

/* Below the scan thread, so a report cannot preempt a scan. */
#define LINK_REPORT_PRIORITY K_LOWEST_APPLICATION_THREAD_PRIO

static const struct device *const link_uart = DEVICE_DT_GET(LINK_NODE);
static struct k_thread report_thread;
static K_KERNEL_STACK_DEFINE(report_stack, LINK_REPORT_STACK_SIZE);

static void report_rise(const char *fault, uint32_t count, uint32_t *logged)
{
    if (count != *logged) {
        LOG_WRN("%s: %u since start", fault, count);
        *logged = count;
    }
}

/*
 * A counter is logged when it has risen since the last report.  The two
 * lines about reception describe a state that lasts, so they repeat for
 * a console opened after the link broke.  Only the central is sent
 * packets, so only there does their absence show a fault.
 */
static void report(void *p1, void *p2, void *p3)
{
    struct transport_stats logged = {0};
    struct transport_stats now;

    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    while (1) {
        k_msleep(LINK_REPORT_EVERY_MS);
        transport_stats_get(&now);
        report_rise("Rejected packet candidates", now.rejected, &logged.rejected);
        report_rise("UART line errors", now.rx_errors, &logged.rx_errors);
        report_rise("Refused sends", now.tx_busy, &logged.tx_busy);
        if (now.rx_restart_failed != 0) {
            LOG_ERR("Reception is off until a reset: the UART refused to restart");
        } else if (IS_ENABLED(CONFIG_ROLE_CENTRAL) && now.frames == logged.frames) {
            LOG_WRN("No packet from the other half in %d ms", LINK_REPORT_EVERY_MS);
        }
        logged.frames = now.frames;
    }
}

int link_init(link_frame_cb on_frame)
{
    int err = transport_init(link_uart, on_frame);

    if (err != 0) {
        return err;
    }
    k_thread_create(&report_thread, report_stack, K_KERNEL_STACK_SIZEOF(report_stack), report, NULL,
                    NULL, NULL, LINK_REPORT_PRIORITY, 0, K_NO_WAIT);
    return 0;
}

/* The transport counts a send it refuses, and report() logs the count. */
void link_send(const struct pkt_frame *frame)
{
    (void)transport_send(frame);
}
