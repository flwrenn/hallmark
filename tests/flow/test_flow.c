/*
 * Unit tests for the flow rules of the radio link, and the two rules
 * together with the merge, across a radio that fades.
 *
 * The radio here is a model of one packet per 1 ms connection event.  The
 * central speaks first, and that acknowledges the packet it got before.
 * The half replies at once with the next one it holds, before flow_tx
 * hears of the acknowledgement.  A packet stays queued until it is
 * acknowledged.
 */

#include "flow.h"
#include "merge.h"
#include "unity.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define KEY   4
#define PRESS 300

/* --------------------------------------------------------------------- */
/* Fixture                                                               */
/* --------------------------------------------------------------------- */

/* What the two halves hear of one connection event. */
enum event {
    EVENT_HEARD,
    EVENT_REPLY_LOST, /* the half hears the central, not the reverse */
    EVENT_LOST,       /* neither hears the other */
};

static struct flow_tx tx;
static struct flow_rx rx;
static struct merge merge;

static struct pkt_frame radio[FLOW_IN_FLIGHT_MAX];
static int queued;
static bool front_arrived;

static uint32_t now_ms;

/* The half misses its scans. */
static bool scans_are_late;

/* The central reads the half silent, and since when. */
static bool silent;
static uint32_t silent_ms;

/* --------------------------------------------------------------------- */
/* Test helpers                                                          */
/* --------------------------------------------------------------------- */

static struct pkt_frame frame_with(uint16_t depth)
{
    struct pkt_frame frame = {.half = PKT_HALF_RIGHT};

    frame.depth[KEY] = depth;
    return frame;
}

static void put(uint16_t depth)
{
    struct pkt_frame frame = frame_with(depth);

    flow_tx_put(&tx, &frame);
}

/* The depth of the frame taken, or -1 when none may be. */
static int take(void)
{
    struct pkt_frame frame;

    return flow_tx_take(&tx, &frame) ? frame.depth[KEY] : -1;
}

static void hand_over(void)
{
    struct pkt_frame frame;

    if (flow_tx_take(&tx, &frame)) {
        TEST_ASSERT_LESS_THAN_INT(FLOW_IN_FLIGHT_MAX, queued);
        radio[queued++] = frame;
    }
}

static void connection_event(enum event event)
{
    bool acknowledged = event != EVENT_LOST && front_arrived;

    if (acknowledged) {
        memmove(&radio[0], &radio[1], (FLOW_IN_FLIGHT_MAX - 1) * sizeof(radio[0]));
        queued--;
        front_arrived = false;
    }
    if (queued > 0 && event == EVENT_HEARD) {
        front_arrived = true;
        if (flow_rx_accept(&rx, now_ms)) {
            merge_put(&merge, &radio[0], now_ms);
        }
    }
    if (acknowledged) {
        flow_tx_done(&tx);
        hand_over();
    }
}

/* The radio forgets what it held, and the half starts the connection anew. */
static void reconnect(void)
{
    queued = 0;
    front_arrived = false;
    flow_tx_init(&tx);
}

/* One millisecond: the half scans, the event runs, the central reads. */
static uint16_t one_ms_passes(uint16_t scanned, enum event event)
{
    uint16_t depth[KEYMAP_KEYS];

    now_ms++;
    if (!scans_are_late) {
        put(scanned);
        hand_over();
    }
    connection_event(event);
    merge_read(&merge, now_ms, depth);
    return depth[merge_key_pos(PKT_HALF_RIGHT, KEY)];
}

/*
 * One millisecond in which the half scans the time as a depth, so what the
 * central reads tells when it was scanned.  When the half comes back from
 * a silence, that is after the central first read it silent, and no longer
 * ago than the packets dropped can span.
 */
static void one_ms_passes_and_what_comes_back_is_new(enum event event)
{
    uint16_t scanned_ms = one_ms_passes((uint16_t)(now_ms + 1), event);

    if (scanned_ms == 0) {
        silent_ms = silent ? silent_ms : now_ms;
        silent = true;
        return;
    }
    if (silent) {
        TEST_ASSERT_GREATER_THAN_UINT32(silent_ms, scanned_ms);
        TEST_ASSERT_LESS_OR_EQUAL_UINT32(FLOW_RECOVERY_PACKETS * FLOW_RECOVERY_GAP_MS,
                                         now_ms - scanned_ms);
    }
    silent = false;
}

static void fade(enum event first, int fade_ms)
{
    for (int ms = 0; ms < fade_ms; ms++) {
        one_ms_passes_and_what_comes_back_is_new(ms == 0 ? first : EVENT_LOST);
    }
}

static void recover(int heard_ms)
{
    for (int ms = 0; ms < heard_ms; ms++) {
        one_ms_passes_and_what_comes_back_is_new(EVENT_HEARD);
    }
}

static void accept_after(uint32_t gap_ms, bool expected)
{
    now_ms += gap_ms;
    TEST_ASSERT_EQUAL_INT(expected, flow_rx_accept(&rx, now_ms));
}

static void packets_are_taken(void)
{
    for (int packet = 0; packet < FLOW_RECOVERY_PACKETS; packet++) {
        (void)flow_rx_accept(&rx, now_ms);
    }
    accept_after(0, true);
}

void setUp(void)
{
    now_ms = 1000;
    scans_are_late = false;
    flow_rx_init(&rx);
    merge_init(&merge);
    reconnect();
    silent = false;
}

void tearDown(void)
{
}

/* --------------------------------------------------------------------- */
/* Tests: sender                                                         */
/* --------------------------------------------------------------------- */

void test_nothing_is_taken_before_a_scan(void)
{
    TEST_ASSERT_EQUAL_INT(-1, take());
}

void test_a_frame_is_taken_once(void)
{
    put(10);

    TEST_ASSERT_EQUAL_INT(10, take());
    TEST_ASSERT_EQUAL_INT(-1, take());
}

void test_the_radio_holds_no_more_than_the_limit(void)
{
    for (int i = 0; i < FLOW_IN_FLIGHT_MAX; i++) {
        put((uint16_t)i);
        TEST_ASSERT_EQUAL_INT(i, take());
    }
    put(99);

    TEST_ASSERT_EQUAL_INT(-1, take());
}

void test_an_acknowledgement_sends_the_newest_scan_and_not_the_ones_it_replaced(void)
{
    for (int i = 0; i < FLOW_IN_FLIGHT_MAX; i++) {
        put(1);
        (void)take();
    }
    put(2);
    put(3);
    flow_tx_done(&tx);

    TEST_ASSERT_EQUAL_INT(3, take());
    TEST_ASSERT_EQUAL_INT(-1, take());
}

void test_a_report_too_many_does_not_stop_the_sender(void)
{
    flow_tx_done(&tx);
    for (int i = 0; i < FLOW_IN_FLIGHT_MAX; i++) {
        put(1);
        TEST_ASSERT_EQUAL_INT(1, take());
    }
    put(2);

    TEST_ASSERT_EQUAL_INT(-1, take());
}

void test_a_new_connection_starts_without_the_frame_that_waited(void)
{
    put(1);
    flow_tx_init(&tx);

    TEST_ASSERT_EQUAL_INT(-1, take());
}

/* --------------------------------------------------------------------- */
/* Tests: central                                                        */
/* --------------------------------------------------------------------- */

void test_the_first_packets_are_dropped(void)
{
    for (int packet = 0; packet < FLOW_RECOVERY_PACKETS; packet++) {
        accept_after(1, false);
    }
    accept_after(1, true);
}

void test_gaps_that_leave_the_half_live_drop_nothing(void)
{
    packets_are_taken();
    for (int packet = 0; packet < 2 * FLOW_RECOVERY_PACKETS; packet++) {
        accept_after(MERGE_TIMEOUT_MS, true);
    }
}

void test_a_silence_drops_the_packets_that_can_be_old(void)
{
    packets_are_taken();
    accept_after(MERGE_TIMEOUT_MS + 1, false);
    for (int packet = 1; packet < FLOW_RECOVERY_PACKETS; packet++) {
        accept_after(1, false);
    }
    accept_after(1, true);
}

void test_a_gap_before_the_last_of_them_starts_the_count_again(void)
{
    packets_are_taken();
    accept_after(MERGE_TIMEOUT_MS + 1, false);
    for (int packet = 1; packet < FLOW_RECOVERY_PACKETS; packet++) {
        accept_after(1, false);
    }
    accept_after(FLOW_RECOVERY_GAP_MS + 1, false);
    for (int packet = 1; packet < FLOW_RECOVERY_PACKETS; packet++) {
        accept_after(1, false);
    }
    accept_after(1, true);
}

void test_a_link_with_packets_far_apart_comes_back(void)
{
    packets_are_taken();
    accept_after(MERGE_TIMEOUT_MS + 1, false);
    for (int packet = 1; packet < FLOW_RECOVERY_PACKETS; packet++) {
        accept_after(FLOW_RECOVERY_GAP_MS, false);
    }
    accept_after(FLOW_RECOVERY_GAP_MS, true);
}

void test_a_silence_is_counted_across_the_wrap_of_the_clock(void)
{
    now_ms = UINT32_MAX - 5;
    packets_are_taken();
    accept_after(MERGE_TIMEOUT_MS, true);

    now_ms = UINT32_MAX - 5;
    flow_rx_init(&rx);
    packets_are_taken();
    accept_after(MERGE_TIMEOUT_MS + 1, false);
}

/* --------------------------------------------------------------------- */
/* Tests: both halves across a fade                                      */
/* --------------------------------------------------------------------- */

void test_a_radio_that_loses_nothing_delivers_every_scan(void)
{
    recover(10);
    for (uint16_t scan = 1; scan < 200; scan++) {
        TEST_ASSERT_EQUAL_UINT16(scan, one_ms_passes(scan, EVENT_HEARD));
    }
}

/*
 * The half's key is down when the radio fades and goes up during the
 * fade.  Once the central has read the key up it never reads it down
 * again.
 */
static void assert_a_release_in_a_fade_types_nothing(enum event first, int fade_ms, int released_ms)
{
    bool read_up = false;

    setUp();
    for (int ms = 0; ms < 10; ms++) {
        (void)one_ms_passes(PRESS, EVENT_HEARD);
    }
    for (int ms = 0; ms < fade_ms + 30; ms++) {
        enum event event = ms == 0 ? first : ms < fade_ms ? EVENT_LOST : EVENT_HEARD;
        uint16_t read = one_ms_passes(ms < released_ms ? PRESS : 0, event);

        TEST_ASSERT_TRUE(read == PRESS || read == 0);
        TEST_ASSERT_FALSE_MESSAGE(read_up && read != 0, "the key went down again");
        read_up = read_up || read == 0;
    }
    TEST_ASSERT_TRUE_MESSAGE(read_up, "the key stayed held");
}

/* A fade that starts with a lost reply leaves the most old packets in the radio. */
void test_a_key_released_in_a_fade_does_not_type_again(void)
{
    for (int fade_ms = 1; fade_ms <= 60; fade_ms++) {
        for (int released_ms = 0; released_ms < fade_ms; released_ms++) {
            assert_a_release_in_a_fade_types_nothing(EVENT_LOST, fade_ms, released_ms);
            assert_a_release_in_a_fade_types_nothing(EVENT_REPLY_LOST, fade_ms, released_ms);
        }
    }
}

/* Three fades with some packets between them, with and without a new connection. */
void test_no_old_scan_comes_back_from_a_broken_recovery(void)
{
    for (int first_ms = 1; first_ms <= MERGE_TIMEOUT_MS + 4; first_ms++) {
        for (int heard_ms = 0; heard_ms <= 2 * FLOW_IN_FLIGHT_MAX; heard_ms++) {
            for (int later_ms = 1; later_ms <= MERGE_TIMEOUT_MS + 4; later_ms++) {
                for (int variant = 0; variant < 4; variant++) {
                    enum event first = variant & 1 ? EVENT_REPLY_LOST : EVENT_LOST;

                    setUp();
                    recover(10);
                    fade(first, first_ms);
                    recover(heard_ms);
                    if (variant & 2) {
                        reconnect();
                    }
                    fade(first, later_ms);
                    recover(heard_ms);
                    fade(first, later_ms);
                    recover(10);
                    TEST_ASSERT_FALSE_MESSAGE(silent, "the half did not come back");
                }
            }
        }
    }
}

/*
 * The scan that waits in flow_tx grows old when the next scans are late.
 * The fade starts with a lost reply, so it waits behind two old packets.
 */
void test_no_old_scan_comes_back_when_scans_are_late(void)
{
    for (int fade_ms = 1; fade_ms <= MERGE_TIMEOUT_MS + 10; fade_ms++) {
        for (int late_at_ms = 0; late_at_ms < fade_ms + 10; late_at_ms++) {
            for (int late_ms = 1; late_ms <= 8; late_ms++) {
                setUp();
                recover(10);
                for (int ms = 0; ms < fade_ms + 20; ms++) {
                    enum event event = ms == 0        ? EVENT_REPLY_LOST
                                       : ms < fade_ms ? EVENT_LOST
                                                      : EVENT_HEARD;

                    scans_are_late = ms >= late_at_ms && ms < late_at_ms + late_ms;
                    one_ms_passes_and_what_comes_back_is_new(event);
                }
                TEST_ASSERT_FALSE_MESSAGE(silent, "the half did not come back");
            }
        }
    }
}

void test_a_key_held_through_a_silence_comes_back(void)
{
    uint16_t read = PRESS;

    for (int ms = 0; ms < 10; ms++) {
        (void)one_ms_passes(PRESS, EVENT_HEARD);
    }
    for (int ms = 0; ms <= MERGE_TIMEOUT_MS; ms++) {
        read = one_ms_passes(PRESS, EVENT_LOST);
    }
    TEST_ASSERT_EQUAL_UINT16(0, read);

    for (int packet = 0; packet <= FLOW_RECOVERY_PACKETS; packet++) {
        read = one_ms_passes(PRESS, EVENT_HEARD);
    }
    TEST_ASSERT_EQUAL_UINT16(PRESS, read);
}

/* --------------------------------------------------------------------- */
/* Runner                                                                */
/* --------------------------------------------------------------------- */

int main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_nothing_is_taken_before_a_scan);
    RUN_TEST(test_a_frame_is_taken_once);
    RUN_TEST(test_the_radio_holds_no_more_than_the_limit);
    RUN_TEST(test_an_acknowledgement_sends_the_newest_scan_and_not_the_ones_it_replaced);
    RUN_TEST(test_a_report_too_many_does_not_stop_the_sender);
    RUN_TEST(test_a_new_connection_starts_without_the_frame_that_waited);

    RUN_TEST(test_the_first_packets_are_dropped);
    RUN_TEST(test_gaps_that_leave_the_half_live_drop_nothing);
    RUN_TEST(test_a_silence_drops_the_packets_that_can_be_old);
    RUN_TEST(test_a_gap_before_the_last_of_them_starts_the_count_again);
    RUN_TEST(test_a_link_with_packets_far_apart_comes_back);
    RUN_TEST(test_a_silence_is_counted_across_the_wrap_of_the_clock);

    RUN_TEST(test_a_radio_that_loses_nothing_delivers_every_scan);
    RUN_TEST(test_a_key_released_in_a_fade_does_not_type_again);
    RUN_TEST(test_no_old_scan_comes_back_from_a_broken_recovery);
    RUN_TEST(test_no_old_scan_comes_back_when_scans_are_late);
    RUN_TEST(test_a_key_held_through_a_silence_comes_back);

    return UNITY_END();
}
