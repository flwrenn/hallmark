/*
 * Link -- implementation.
 */

#include "link.h"

#include "transport.h"

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/sys/util.h>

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

static const struct device *const link_uart = DEVICE_DT_GET(LINK_NODE);

int link_init(transport_frame_cb on_frame)
{
    return transport_init(link_uart, on_frame);
}
