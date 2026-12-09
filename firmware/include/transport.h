/*
 * Transport -- moves inter-half packets over a UART.
 *
 * Zephyr module, so the host tests do not compile it.  It owns one UART
 * through Zephyr's async API: transport_send() packs a frame and starts
 * a DMA transfer, and DMA reception feeds every received byte to the
 * packet parser, which calls back with each valid packet.
 *
 * The UART needs the async API on its instance (CONFIG_UART_ASYNC_API,
 * and CONFIG_UART_<n>_INTERRUPT_DRIVEN=n on nRF), with its baud rate set
 * in devicetree.  The Stage 3 instrument (prototyping/stage3-uart/) is
 * the reference wiring.
 */

#ifndef TRANSPORT_H
#define TRANSPORT_H

#include "packet.h"

#include <zephyr/device.h>
#include <stdint.h>

/**
 * Called from an interrupt with each valid packet.  The nRF UARTE driver
 * reports received bytes from the UARTE interrupt and, when its receive
 * timeout fires, from the system timer interrupt.
 *
 * Keep it short: the next packet's bytes arrive while it runs.
 */
typedef void (*transport_frame_cb)(const struct pkt_frame *frame);

/**
 * Link counters since transport_init().  Each wraps at 2^32.
 *
 * @frames             Valid packets handed to the callback.
 * @rejected           Complete candidates the parser rejected (CRC or half
 *                     id).
 * @rx_errors          Times reception stopped on a line error (overrun,
 *                     parity, framing, or break).  A restart follows each.
 * @rx_restart_failed  Restarts the driver refused.  Nothing retries one, so
 *                     reception is off once this is not 0.
 * @tx_busy            transport_send() calls refused because a send was
 *                     still on the wire.
 */
struct transport_stats {
    uint32_t frames;
    uint32_t rejected;
    uint32_t rx_errors;
    uint32_t rx_restart_failed;
    uint32_t tx_busy;
};

/**
 * Take over uart and start receiving.  on_frame may be NULL on a half
 * that only sends.
 *
 * Returns 0, -ENODEV when uart is not ready, or the driver's error when
 * it refuses the async API.
 */
int transport_init(const struct device *uart, transport_frame_cb on_frame);

/**
 * Pack frame and start sending it.
 *
 * Returns 0 once the transfer has started, -EBUSY while the previous
 * packet is still on the wire, or the driver's error.
 */
int transport_send(const struct pkt_frame *frame);

/**
 * Copy the counters into *out.
 */
void transport_stats_get(struct transport_stats *out);

#endif /* TRANSPORT_H */
