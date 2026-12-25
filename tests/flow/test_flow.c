/*
 * Unit tests for the flow rules of the radio link, and the two rules
 * together with the merge, across a radio that fades.
 *
 * The radio here is a model of one packet per 1 ms connection event.  The
 * central speaks first, and that acknowledges the packet it got before.
 * The half then replies with the next one.  A packet stays queued until it
 * is acknowledged.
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
    if (event == EVENT_LOST) {
        return;
    }
    if (front_arrived) {
        memmove(&radio[0], &radio[1], (FLOW_IN_FLIGHT_MAX - 1) * sizeof(radio[0]));
        queued--;
        front_arrived = false;
        flow_tx_done(&tx);
        hand_over();
    }
    if (queued > 0 && event == EVENT_HEARD) {
        front_arrived = true;
        if (flow_rx_accept(&rx, now_ms)) {
            merge_put(&merge, &radio[0], now_ms);
        }
    }
}

/* One millisecond: the half scans, the event runs, the central reads. */
static uint16_t one_ms_passes(uint16_t scanned, enum event event)
{
    uint16_t depth[KEYMAP_KEYS];

    now_ms++;
    put(scanned);
    hand_over();
    connection_event(event);
    merge_read(&merge, now_ms, depth);
    return depth[merge_key_pos(PKT_HALF_RIGHT, KEY)];
}

static void accept_after(uint32_t gap_ms, bool expected)
{
    now_ms += gap_ms;
    TEST_ASSERT_EQUAL_INT(expected, flow_rx_accept(&rx, now_ms));
}

void setUp(void)
{
    flow_tx_init(&tx);
    flow_rx_init(&rx);
    merge_init(&merge);
    queued = 0;
    front_arrived = false;
    now_ms = 1000;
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

void test_a_late_report_of_an_old_connection_changes_nothing(void)
{
    flow_tx_done(&tx);
    for (int i = 0; i < FLOW_IN_FLIGHT_MAX; i++) {
        put(1);
        TEST_ASSERT_EQUAL_INT(1, take());
    }
    put(2);

    TEST_ASSERT_EQUAL_INT(-1, take());
}

/* --------------------------------------------------------------------- */
/* Tests: central                                                        */
/* --------------------------------------------------------------------- */

void test_the_first_packet_of_a_connection_is_taken(void)
{
    accept_after(5000, true);
}

void test_a_gap_that_leaves_the_half_live_drops_nothing(void)
{
    accept_after(1, true);
    accept_after(MERGE_TIMEOUT_MS, true);
}

void test_a_silence_drops_as_many_packets_as_can_be_old(void)
{
    accept_after(1, true);
    accept_after(MERGE_TIMEOUT_MS + 1, false);
    for (int i = 1; i < FLOW_IN_FLIGHT_MAX; i++) {
        accept_after(1, false);
    }
    accept_after(1, true);
}

void test_a_second_silence_starts_the_count_again(void)
{
    accept_after(1, true);
    accept_after(MERGE_TIMEOUT_MS + 1, false);
    accept_after(MERGE_TIMEOUT_MS + 1, false);
    for (int i = 1; i < FLOW_IN_FLIGHT_MAX; i++) {
        accept_after(1, false);
    }
    accept_after(1, true);
}

void test_a_silence_is_counted_across_the_wrap_of_the_clock(void)
{
    now_ms = UINT32_MAX - 5;
    accept_after(0, true);
    accept_after(MERGE_TIMEOUT_MS, true);
    accept_after(MERGE_TIMEOUT_MS + 1, false);
}

/* --------------------------------------------------------------------- */
/* Tests: both halves across a fade                                      */
/* --------------------------------------------------------------------- */

void test_a_radio_that_loses_nothing_delivers_every_scan(void)
{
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

    for (int packet = 0; packet <= FLOW_IN_FLIGHT_MAX; packet++) {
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
    RUN_TEST(test_a_late_report_of_an_old_connection_changes_nothing);

    RUN_TEST(test_the_first_packet_of_a_connection_is_taken);
    RUN_TEST(test_a_gap_that_leaves_the_half_live_drops_nothing);
    RUN_TEST(test_a_silence_drops_as_many_packets_as_can_be_old);
    RUN_TEST(test_a_second_silence_starts_the_count_again);
    RUN_TEST(test_a_silence_is_counted_across_the_wrap_of_the_clock);

    RUN_TEST(test_a_radio_that_loses_nothing_delivers_every_scan);
    RUN_TEST(test_a_key_released_in_a_fade_does_not_type_again);
    RUN_TEST(test_a_key_held_through_a_silence_comes_back);

    return UNITY_END();
}
