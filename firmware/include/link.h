/*
 * Link -- carries one half's key depths to the other half.
 *
 * Zephyr module, so the host tests do not compile it.  Both roles use it:
 * the central (central.h) receives through it, and the peripheral
 * (peripheral.h) sends through it.  Neither knows what carries the frames.
 *
 * link_uart.c is the link over the cable between the halves.  It owns:
 *
 *   - Which UART the link is.  UART0 at 1 Mbaud, as in the Stage 3
 *     instrument (prototyping/stage3-uart/).  The transport (transport.h)
 *     moves the packets.
 *   - The link's faults, in the log.  Every 5 s a thread below the scan
 *     thread logs each transport counter of a fault that has risen.
 *     While reception is off, or while no packet reaches the central, it
 *     logs that every time.
 *
 * A board whose console is UART0 cannot run the link, and neither can one
 * whose UART0 is not at 1 Mbaud.  link_uart.c fails those builds unless
 * CONFIG_FAKE_SCAN is set, which keeps main.c from starting the link.  The
 * UF2 variant logs over USB CDC ACM and leaves UART0 to the link.
 *
 * This header also says which half this board is, from CONFIG_HALF_LEFT or
 * CONFIG_HALF_RIGHT.  The peripheral sends its own half id, and the
 * central listens for the other half's.
 */

#ifndef LINK_H
#define LINK_H

#include "packet.h"

#include <zephyr/sys/util.h>

#define LINK_HALF_OWN   (IS_ENABLED(CONFIG_HALF_RIGHT) ? PKT_HALF_RIGHT : PKT_HALF_LEFT)
#define LINK_HALF_OTHER (IS_ENABLED(CONFIG_HALF_RIGHT) ? PKT_HALF_LEFT : PKT_HALF_RIGHT)

/**
 * Called with each valid frame that arrives, from an interrupt that can
 * preempt the scan thread (transport.h).  Keep it short.
 */
typedef void (*link_frame_cb)(const struct pkt_frame *frame);

/**
 * Start the link and the report of its faults.  Call once.
 *
 * @on_frame  Receives the frames of the other half.  NULL on a board that
 *            only sends.
 *
 * Returns 0, or the error that kept the link from starting.
 */
int link_init(link_frame_cb on_frame);

/**
 * Start sending frame to the other half, and return before it arrives.
 *
 * Call from one thread, after link_init() returned 0.  The link can lose
 * a frame, and does not tell the caller.  The next scan sends newer
 * depths, so there is nothing to send again.
 */
void link_send(const struct pkt_frame *frame);

#endif /* LINK_H */
