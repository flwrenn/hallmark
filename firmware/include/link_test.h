/*
 * Link Test -- numbers the packets of the radio link and counts what became
 * of each scan.
 *
 * Pure C module, no RTOS dependencies.  Runs on both halves, in a build with
 * CONFIG_LINK_TEST=y, on two boards with nothing wired to them.  The packets
 * carry numbers in place of depths, so such a build types nothing.
 *
 * A scan that never reaches the central was either lost after the peripheral
 * handed it to the radio, or never handed over, because flow.h replaced it
 * with a newer one.  A count of arrivals cannot tell the two apart.  Three
 * counts kept in three places can:
 *
 *   scans     the peripheral numbers every scan
 *   sent      the peripheral numbers every packet it hands to the radio
 *   arrived   the central counts the packets
 *
 *   scans - sent                skipped: flow.h replaced the scan
 *   sent - refused - arrived    lost: the radio took the packet and it never
 *                               came.  The stack refuses a packet when it
 *                               has no room, and the peripheral counts those.
 *
 * The radio sends a packet again until it is acknowledged, so a lost packet
 * should not exist.  Each repeat takes the connection event of a later scan,
 * and that scan is skipped.  Why a scan was skipped is therefore a question
 * about connection events, which the central's controller reports one by one:
 *
 *   failed    the packet of one half did not reach the other intact
 *   empty     both did, and the peripheral's was not a new one
 *
 * A failed event is the air.  At an empty one the peripheral had nothing new
 * in the radio.  When that happens with 2 in flight and not with 3, in the
 * same minutes, the limit is the reason.
 *
 * The peripheral changes the setting under test every LINK_TEST_WINDOW_SCANS
 * scans, so that a room that changes from minute to minute changes for every
 * setting alike.  Both halves work the setting out from the number of the
 * scan, so nothing has to be agreed over the link.
 *
 *   window   0  1  2  3 | 4  5  6  7 | ...     one setting each
 *            `-- block -'                      every setting once
 *
 * Within LINK_TEST_SETTINGS blocks every setting follows every other one
 * equally often, and each such group has an order of its own.  The scans of
 * each block also start at a distance of its own from the connection events,
 * because whether a scan catches an event depends on that.  Both look random
 * and are the same in every run.  With a fixed order and a steady shift, the
 * drift between the crystals of two boards could keep step with the order,
 * and pass for a difference between the settings.
 *
 * Not reentrant.
 */

#ifndef LINK_TEST_H
#define LINK_TEST_H

#include "packet.h"

#include <stdbool.h>
#include <stdint.h>

/* ---------------------------------------------------------------------
 * Constants
 * ------------------------------------------------------------------ */

#define LINK_TEST_SETTINGS 4

/* The most any setting has in flight. */
#define LINK_TEST_IN_FLIGHT_MAX 3

/* Two seconds at one scan per millisecond. */
#define LINK_TEST_WINDOW_SCANS 2000

/* The scans at the start of a window that are not counted, while the setting before it fades. */
#define LINK_TEST_SETTLE_SCANS 200

/* Two ticks of the 32.768 kHz clock the scans run on.  16 of them are about one event. */
#define LINK_TEST_PHASE_STEP_US 61
#define LINK_TEST_PHASE_STEPS   16

/* The bytes of a packet that say something.  The rest is padding. */
#define LINK_TEST_PACKET_SIZE 16

#define LINK_TEST_CHANNELS 37

#define LINK_TEST_GAP_BINS 7

/* ---------------------------------------------------------------------
 * Types
 * ------------------------------------------------------------------ */

/**
 * What a window tests.
 *
 * @in_flight  Packets the radio may hold (flow.h).
 * @size       Bytes of payload.
 */
struct link_test_setting {
    uint8_t in_flight;
    uint8_t size;
};

/**
 * What one packet says.
 *
 * @scan        The scan it stands for, counted from 0 at the start of the
 *              peripheral.
 * @scanned_us  When that scan was, on the peripheral's clock.
 * @sent        Packets handed to the radio before this one.
 * @refused     Of those, the ones the Bluetooth stack did not take.
 */
struct link_test_packet {
    uint32_t scan;
    uint32_t scanned_us;
    uint32_t sent;
    uint16_t refused;
};

/**
 * The controller's report of one connection event.
 *
 * @counter  Number of the event.  It wraps.
 * @channel  The data channel it was on.
 * @crc      A packet came damaged.
 * @timeout  No packet came.
 * @nak      The peripheral's packet came, and says that the central's did
 *           not reach it intact.  The central's packet is also what
 *           acknowledges, so the peripheral sent an old one again.
 */
struct link_test_event {
    uint16_t counter;
    uint8_t channel;
    bool crc;
    bool timeout;
    bool nak;
};

/**
 * Everything counted since the connection began.  A failed event is in one
 * of crc, timeout, and nak.
 */
struct link_test_counts {
    uint32_t arrived;
    uint32_t events;
    uint32_t reports;
    uint32_t crc;
    uint32_t timeout;
    uint32_t nak;
};

/**
 * One finished window.  Every count runs from its first counted packet to
 * its last, so a window without losses has as many arrived as scans.
 *
 * @number       The window, counted from 0 at the start of the peripheral.
 * @setting      Index into link_test_settings[].
 * @scans        Scans the peripheral made.
 * @sent         Packets it handed to the radio.
 * @refused      Of those, the ones the stack did not take.
 * @count        What the central counted.  reports below events means that
 *               the controller dropped some of its reports.
 * @gap          Gaps between two packets, by length: gap[i] is at most
 *               link_test_gap_us[i], and the last one is longer than all.
 * @longest_us   The longest of them.
 * @age_mean_us  Mean time from a scan to its arrival, on a scale whose zero
 *               is the first packet of the connection.  The two clocks are
 *               not set to each other, so only differences mean anything.
 * @known_mean_us  Mean age of the newest scan the central has, over all the
 *               time in the window and on the same scale.  A scan that is
 *               missing and one that is late both raise it, so it is the
 *               number that compares two limits.
 */
struct link_test_window {
    uint32_t number;
    uint8_t setting;
    uint32_t scans;
    uint32_t sent;
    uint32_t refused;
    struct link_test_counts count;
    uint32_t gap[LINK_TEST_GAP_BINS];
    uint32_t longest_us;
    int32_t age_mean_us;
    int32_t known_mean_us;
};

/**
 * The events of each data channel, and how many of them failed.
 */
struct link_test_channels {
    uint16_t events[LINK_TEST_CHANNELS];
    uint16_t failed[LINK_TEST_CHANNELS];
};

/**
 * The central's side.  Initialise with link_test_rx_init() for each
 * connection.
 *
 * @whole     The window under count was seen from its start.
 * @counting  A packet of it has been counted.
 * @first     That packet, and first_count what was counted when it came.
 * @last      The newest counted packet, and last_count the same for it.
 * @age_us    Age of the newest packet when it arrived.
 */
struct link_test_rx {
    struct link_test_counts count;
    struct link_test_channels channels;
    uint16_t last_event;
    bool heard;
    bool whole;
    bool counting;
    uint32_t zero_us;
    uint32_t heard_us;
    int32_t age_us;
    int64_t age_sum_us;
    int64_t known_sum;  /* age times time, in us squared */
    int64_t counted_us; /* from the first counted packet to the newest */
    struct link_test_packet first;
    struct link_test_packet last;
    struct link_test_counts first_count;
    struct link_test_counts last_count;
    struct link_test_window window;
};

extern const struct link_test_setting link_test_settings[];

/* The upper edges of link_test_window.gap. */
extern const uint32_t link_test_gap_us[];

/* ---------------------------------------------------------------------
 * API: both halves
 * ------------------------------------------------------------------ */

/**
 * The setting under test when scan is made, an index into
 * link_test_settings[].
 */
uint8_t link_test_setting_at(uint32_t scan);

/* ---------------------------------------------------------------------
 * API: the peripheral
 * ------------------------------------------------------------------ */

/**
 * Put the number and the time of a scan where its depths were.
 */
void link_test_number(uint32_t scan, uint32_t now_us, struct pkt_frame *frame);

/**
 * The setting under test for a frame from link_test_number().
 */
const struct link_test_setting *link_test_setting_of(const struct pkt_frame *frame);

/**
 * Time from scan to the next one.
 *
 * @period_us  What it would be without the test.
 */
uint32_t link_test_period_us(uint32_t scan, uint32_t period_us);

/**
 * Write the packet for a frame from link_test_number().
 *
 * Returns how many bytes of payload to send, the size under test.
 */
uint16_t link_test_pack(const struct pkt_frame *frame, uint32_t sent, uint16_t refused,
                        uint8_t payload[PKT_PAYLOAD_SIZE]);

/* ---------------------------------------------------------------------
 * API: the central
 * ------------------------------------------------------------------ */

/**
 * Decode len bytes of payload.
 *
 * Returns false when they are not a packet of this test, or not of the size
 * its scan calls for.  *packet is then undefined.
 */
bool link_test_unpack(const uint8_t *payload, uint16_t len, struct link_test_packet *packet);

/**
 * Start a connection.  Its first window is not reported, because its start
 * was missed.
 */
void link_test_rx_init(struct link_test_rx *rx);

/**
 * Count one connection event.
 */
void link_test_event(struct link_test_rx *rx, const struct link_test_event *event);

/**
 * Count one packet that arrived at now_us.
 *
 * Returns true when it is the first of a new window and the one before it
 * was whole.  *finished is then that window.
 */
bool link_test_receive(struct link_test_rx *rx, const struct link_test_packet *packet,
                       uint32_t now_us, struct link_test_window *finished);

/**
 * The sum of everything the log says about a window: its numbers, and the
 * limit and the size of its setting.  A reader of the log adds them up
 * again, to notice a line that the console damaged.
 */
uint32_t link_test_sum(const struct link_test_window *window);

/**
 * Return the channel counts and start them again from 0.
 */
struct link_test_channels link_test_take_channels(struct link_test_rx *rx);

#endif /* LINK_TEST_H */
