/*
 * Link -- this board's end of the wire between the halves.
 *
 * Zephyr module, so the host tests do not compile it.  Both roles use it:
 * the central (central.h) receives through it, and the peripheral
 * (peripheral.h) sends through it.  It owns two facts and one report:
 *
 *   - Which UART the link is.  UART0 at 1 Mbaud, as in the Stage 3
 *     instrument (prototyping/stage3-uart/).  The transport (transport.h)
 *     moves the packets.
 *   - Which half this board is.  CONFIG_HALF_LEFT or CONFIG_HALF_RIGHT.
 *     The peripheral sends its own half id, and the central listens for
 *     the other half's.
 *   - The link's faults, in the log.  Every 5 s a thread below the scan
 *     thread logs each transport counter of a fault that has risen.
 *     While reception is off, or while no packet reaches the central, it
 *     logs that every time.
 *
 * A board whose console is UART0 cannot run the link, and neither can one
 * whose UART0 is not at 1 Mbaud.  link.c fails those builds unless
 * CONFIG_FAKE_SCAN is set, which keeps main.c from starting the link.  The
 * UF2 variant logs over USB CDC ACM and leaves UART0 to the link.
 */

#ifndef LINK_H
#define LINK_H

#include "packet.h"
#include "transport.h"

#include <zephyr/sys/util.h>

#define LINK_HALF_OWN   (IS_ENABLED(CONFIG_HALF_RIGHT) ? PKT_HALF_RIGHT : PKT_HALF_LEFT)
#define LINK_HALF_OTHER (IS_ENABLED(CONFIG_HALF_RIGHT) ? PKT_HALF_LEFT : PKT_HALF_RIGHT)

/**
 * Give the link UART to the transport, start receiving, and start the
 * report of the link's faults.  Call once.
 *
 * @on_frame  Called from an interrupt with each valid packet, as
 *            transport_frame_cb describes.  NULL on a board that only
 *            sends.
 *
 * Returns what transport_init() returns.
 */
int link_init(transport_frame_cb on_frame);

#endif /* LINK_H */
