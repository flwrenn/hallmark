/*
 * Radio link -- what its two ends share.
 *
 * Zephyr module, so the host tests do not compile it.  Internal to the
 * link: central.c and peripheral.c include link.h and never this.
 *
 * link_radio.c starts Bluetooth, finds the other half, and keeps the link
 * private.  link_radio_central.c and link_radio_peripheral.c are the two
 * ends, and a build has one of them.
 *
 * A connection goes through these steps:
 *
 *   peripheral   advertises
 *   central      connects, encrypts, sizes the packets, finds the depth
 *                characteristic, subscribes, asks for the 1 ms interval
 *   peripheral   sends a frame per scan (flow.h)
 *
 * A step that fails ends the connection, and the halves start again from
 * the first one.  So does a link that is lost.  The merge has released
 * the peripheral's keys by then (merge.h).
 *
 * Which half may connect.  Two halves that have never been paired take the
 * first other half they meet, agree on a key, and store it.  From then on
 * a half is paired: the peripheral advertises to its partner alone, the
 * central connects to its partner alone, and neither pairs with anyone
 * again.  The key encrypts everything after it, and a half that cannot
 * prove it holds the key gets no further than the encryption step.
 *
 * What that does not cover.  The first pairing is not authenticated.  A
 * half with no partner yet takes the first device that presents itself as
 * the other half, so someone within range at that moment can take the
 * place of a half.  Someone who only listens cannot read the keys, then
 * or later.
 *
 * To pair a half again, flash it once with CONFIG_LINK_RADIO_FORGET=y.
 *
 * LLPM is Nordic's Low Latency Packet Mode, a mode of the SoftDevice
 * Controller with connection intervals down to 1 ms.  An event carries one
 * packet each way, on LE 2M PHY only.
 *
 * Two bare boards have run this link.  docs/firmware.md says what they showed.
 */

#ifndef LINK_RADIO_H
#define LINK_RADIO_H

#include "flow.h"
#include "link.h"
#include "packet.h"

#include <zephyr/bluetooth/addr.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/sys/util.h>

/*
 * The UUIDs of the link.  Change the first number with the payload
 * (packet.h).  Halves that differ do not pair, and two that were paired
 * before connect and give up when the central finds no depths.  A test of
 * the link (link_test.h) has a payload of its own, so it has its own UUIDs,
 * and a keyboard never reads its numbers as keys.
 */
#define LINK_RADIO_UUID(n)                                                                         \
    BT_UUID_128_ENCODE((IS_ENABLED(CONFIG_LINK_TEST) ? 0xc1073e90 : 0xc1073e80) + (n), 0xf7a5,     \
                       0x4ef5, 0x9813, 0xfb7ef315b207)

/*
 * The service the peripheral offers, a UUID for each half, so a central
 * finds the other half and not a second one of its own.
 */
#define LINK_RADIO_SERVICE(half) LINK_RADIO_UUID(half)

/* The characteristic that notifies one payload per scan. */
#define LINK_RADIO_DEPTHS LINK_RADIO_UUID(2)

/* A notification is its opcode and its handle, and then the payload. */
#define LINK_RADIO_ATT_MTU (1 + 2 + PKT_PAYLOAD_SIZE)

/*
 * One frame on the air: the notification behind an L2CAP header.  LLPM
 * sends one packet per event, so a frame in two would take two events.
 */
#define LINK_RADIO_PDU_SIZE (4 + LINK_RADIO_ATT_MTU)

/**
 * End a connection that cannot carry the link, and log what failed.  The
 * search starts again after a pause.  A connection that is already ending
 * makes its steps fail too, so this does nothing then.
 *
 * @step  What the half was doing.
 * @err   The error it got.
 */
void link_radio_give_up(struct bt_conn *conn, const char *step, int err);

/**
 * Start the search again after a pause.  For an end whose search stopped
 * without a connection.
 */
void link_radio_seek_again(void);

/* ---------------------------------------------------------------------
 * What each end defines
 * ------------------------------------------------------------------ */

/**
 * Prepare this end.  Called once, before the first link_radio_end_seek().
 *
 * @on_frame  As link_init() was given it.
 */
void link_radio_end_init(link_frame_cb on_frame);

/**
 * Start looking for the other half.
 *
 * @partner  The half this one is paired with, or NULL when it is not
 *           paired and takes the first other half it finds.
 *
 * Returns 0, or an error, and is then called again.
 */
int link_radio_end_seek(const bt_addr_le_t *partner);

/**
 * The connection is encrypted with the partner's key.
 */
void link_radio_end_secured(struct bt_conn *conn);

#endif /* LINK_RADIO_H */
