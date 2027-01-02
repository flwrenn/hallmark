/*
 * Unit tests for the numbers a test of the radio link counts, and the whole
 * count across a model of the radio whose losses are known.
 *
 * The model is one packet per 1 ms connection event, as in tests/flow/.  A
 * failed event carries nothing either way.  The half learns of an
 * acknowledgement right after the event that brought it or, when the model
 * says so, only after the next one.
 */

#include "flow.h"
#include "link_test.h"
#include "unity.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* --------------------------------------------------------------------- */
/* Fixture                                                               */
/* --------------------------------------------------------------------- */

#define BLOCK_SCANS (LINK_TEST_WINDOW_SCANS * LINK_TEST_SETTINGS)
#define GROUP_SCANS (BLOCK_SCANS * LINK_TEST_SETTINGS)

/* The clocks of the two halves are not set to each other. */
#define CENTRAL_AHEAD_US 123456789U

static struct link_test_rx rx;
static struct link_test_window finished;

static struct flow_tx tx;
static uint8_t radio[LINK_TEST_IN_FLIGHT_MAX][PKT_PAYLOAD_SIZE];
static uint16_t radio_size[LINK_TEST_IN_FLIGHT_MAX];
static int queued;
static bool front_arrived;
static int unreported; /* acknowledgements the half has not heard of */
static uint32_t sent;
static uint16_t refused;
static uint16_t event_counter;

/* Every nth connection event fails, and every nth acknowledgement is late.  0 is never. */
static uint32_t fail_every;
static uint32_t late_every;

static struct link_test_window windows[64];
static int window_count;

/* --------------------------------------------------------------------- */
/* Test helpers                                                          */
/* --------------------------------------------------------------------- */

static struct link_test_packet packet_of(uint32_t scan)
{
    return (struct link_test_packet){.scan = scan, .scanned_us = scan * 1000, .sent = scan};
}

/* The packet of scan arrives late_us after a fresh one would. */
static bool arrives(uint32_t scan, uint32_t late_us)
{
    struct link_test_packet packet = packet_of(scan);

    return link_test_receive(&rx, &packet, CENTRAL_AHEAD_US + scan * 1000 + late_us, &finished);
}

/* The packets of the scans before end arrive, and none of them ends a window. */
static void arrive_until(uint32_t from, uint32_t end)
{
    for (uint32_t scan = from; scan < end; scan++) {
        TEST_ASSERT_FALSE(arrives(scan, 0));
    }
}

/* The connection has seen the start of window 1, and the next scan is its first. */
static void window_1_starts(void)
{
    arrive_until(LINK_TEST_WINDOW_SCANS - 1, LINK_TEST_WINDOW_SCANS);
}

static void event_happens(uint16_t counter, bool crc, bool timeout)
{
    link_test_event(&rx, &(struct link_test_event){
                                 .counter = counter, .channel = 5, .crc = crc, .timeout = timeout});
}

static void hand_over(void)
{
    struct pkt_frame frame;

    if (flow_tx_take(&tx, &frame)) {
        TEST_ASSERT_LESS_THAN_INT(LINK_TEST_IN_FLIGHT_MAX, queued);
        radio_size[queued] = link_test_pack(&frame, sent++, refused, radio[queued]);
        queued++;
    }
}

static void front_reaches_the_central(uint32_t scan)
{
    struct link_test_packet packet;

    TEST_ASSERT_TRUE(link_test_unpack(radio[0], radio_size[0], &packet));
    if (link_test_receive(&rx, &packet, CENTRAL_AHEAD_US + scan * 1000 + 500, &finished)) {
        TEST_ASSERT_LESS_THAN_INT(64, window_count);
        windows[window_count++] = finished;
    }
}

/* One millisecond: the half scans, and then the event runs. */
static void one_ms_passes(uint32_t scan)
{
    bool failed = fail_every > 0 && scan % fail_every == 0;
    bool late = late_every > 0 && scan % late_every == 0;
    bool acknowledged = !failed && front_arrived;
    struct pkt_frame frame = {.half = PKT_HALF_RIGHT};

    link_test_number(scan, scan * 1000, &frame);
    tx.limit = link_test_setting_of(&frame)->in_flight;
    flow_tx_put(&tx, &frame);
    hand_over();

    if (acknowledged) {
        memmove(radio[0], radio[1], sizeof(radio) - sizeof(radio[0]));
        memmove(&radio_size[0], &radio_size[1], sizeof(radio_size) - sizeof(radio_size[0]));
        queued--;
        front_arrived = false;
    }
    if (!failed && queued > 0) {
        front_arrived = true;
        front_reaches_the_central(scan);
    }
    event_happens(event_counter++, failed, false);
    unreported += acknowledged;
    while (!late && unreported > 0) {
        unreported--;
        flow_tx_done(&tx);
        hand_over();
    }
}

/* A few scans more, because the first packet of a window ends the one before it. */
static void blocks_pass(uint32_t blocks)
{
    for (uint32_t scan = 0; scan < blocks * BLOCK_SCANS + 10; scan++) {
        one_ms_passes(scan);
    }
    TEST_ASSERT_EQUAL_INT(blocks * LINK_TEST_SETTINGS - 1, window_count);
}

static uint32_t failed_in(const struct link_test_window *w)
{
    return w->count.crc + w->count.timeout + w->count.nak;
}

static uint32_t empty_in(const struct link_test_window *w)
{
    return w->count.events - failed_in(w) - w->count.arrived;
}

void setUp(void)
{
    link_test_rx_init(&rx);
    flow_tx_init(&tx);
    memset(&finished, 0, sizeof(finished));
    queued = 0;
    front_arrived = false;
    unreported = 0;
    sent = 0;
    refused = 0;
    event_counter = UINT16_MAX - 20;
    fail_every = 0;
    late_every = 0;
    window_count = 0;
}

void tearDown(void)
{
}

/* --------------------------------------------------------------------- */
/* Tests: the settings                                                   */
/* --------------------------------------------------------------------- */

void test_every_setting_differs_and_fits_a_packet(void)
{
    for (int a = 0; a < LINK_TEST_SETTINGS; a++) {
        const struct link_test_setting *s = &link_test_settings[a];

        TEST_ASSERT_GREATER_OR_EQUAL_UINT8(LINK_TEST_PACKET_SIZE, s->size);
        TEST_ASSERT_LESS_OR_EQUAL_UINT8(PKT_PAYLOAD_SIZE, s->size);
        TEST_ASSERT_LESS_OR_EQUAL_UINT8(LINK_TEST_IN_FLIGHT_MAX, s->in_flight);
        for (int b = 0; b < a; b++) {
            TEST_ASSERT_FALSE(s->in_flight == link_test_settings[b].in_flight &&
                              s->size == link_test_settings[b].size);
        }
    }
}

void test_the_keyboards_own_setting_is_among_them(void)
{
    bool found = false;

    for (int i = 0; i < LINK_TEST_SETTINGS; i++) {
        found = found || (link_test_settings[i].in_flight == FLOW_IN_FLIGHT_MAX &&
                          link_test_settings[i].size == PKT_PAYLOAD_SIZE);
    }
    TEST_ASSERT_TRUE(found);
}

void test_every_block_has_every_setting_once(void)
{
    for (uint32_t block = 0; block < 9; block++) {
        uint32_t seen = 0;

        for (uint32_t window = 0; window < LINK_TEST_SETTINGS; window++) {
            uint32_t scan = (block * LINK_TEST_SETTINGS + window) * LINK_TEST_WINDOW_SCANS;

            TEST_ASSERT_EQUAL_UINT8(link_test_setting_at(scan),
                                    link_test_setting_at(scan + LINK_TEST_WINDOW_SCANS - 1));
            seen |= 1U << link_test_setting_at(scan);
        }
        TEST_ASSERT_EQUAL_UINT32((1U << LINK_TEST_SETTINGS) - 1, seen);
    }
}

void test_every_setting_follows_every_other_one_within_each_group(void)
{
    for (uint32_t group = 0; group < 20; group++) {
        int after[LINK_TEST_SETTINGS][LINK_TEST_SETTINGS] = {0};

        for (uint32_t window = 0; window < LINK_TEST_SETTINGS * LINK_TEST_SETTINGS; window++) {
            uint32_t scan = group * GROUP_SCANS + window * LINK_TEST_WINDOW_SCANS;

            if (window % LINK_TEST_SETTINGS > 0) {
                after[link_test_setting_at(scan - 1)][link_test_setting_at(scan)]++;
            }
        }
        for (int a = 0; a < LINK_TEST_SETTINGS; a++) {
            for (int b = 0; b < LINK_TEST_SETTINGS; b++) {
                TEST_ASSERT_EQUAL_INT(a == b ? 0 : 1, after[a][b]);
            }
        }
    }
}

/* A fixed order could keep step with the drift between two boards. */
void test_the_order_does_not_repeat_from_group_to_group(void)
{
    int first[LINK_TEST_SETTINGS] = {0};

    for (uint32_t group = 0; group < 40; group++) {
        first[link_test_setting_at(group * GROUP_SCANS)]++;
    }
    for (int setting = 0; setting < LINK_TEST_SETTINGS; setting++) {
        TEST_ASSERT_INT_WITHIN(6, 10, first[setting]);
    }
}

/* The scans shift only between two blocks, and over many blocks by every distance alike. */
void test_the_scans_shift_by_a_distance_of_its_own_after_each_block(void)
{
    int seen[LINK_TEST_PHASE_STEPS] = {0};

    for (uint32_t scan = 0; scan < 2 * BLOCK_SCANS - 1; scan++) {
        if (scan != BLOCK_SCANS - 1) {
            TEST_ASSERT_EQUAL_UINT32(1000, link_test_period_us(scan, 1000));
        }
    }
    for (uint32_t block = 1; block <= 20 * LINK_TEST_PHASE_STEPS; block++) {
        uint32_t shift_us = link_test_period_us(block * BLOCK_SCANS - 1, 1000) - 1000;

        TEST_ASSERT_EQUAL_UINT32(0, shift_us % LINK_TEST_PHASE_STEP_US);
        TEST_ASSERT_LESS_THAN_UINT32(LINK_TEST_PHASE_STEPS, shift_us / LINK_TEST_PHASE_STEP_US);
        seen[shift_us / LINK_TEST_PHASE_STEP_US]++;
    }
    for (int step = 0; step < LINK_TEST_PHASE_STEPS; step++) {
        TEST_ASSERT_INT_WITHIN(14, 20, seen[step]);
    }
}

/* --------------------------------------------------------------------- */
/* Tests: a packet                                                       */
/* --------------------------------------------------------------------- */

void test_a_packet_says_what_was_put_in_it(void)
{
    uint8_t payload[PKT_PAYLOAD_SIZE];
    struct pkt_frame frame = {.half = PKT_HALF_LEFT};
    struct link_test_packet packet;
    uint16_t size;

    link_test_number(0xFEDCBA98, 0x89ABCDEF, &frame);
    size = link_test_pack(&frame, 0xC0FFEE11, 0xBEEF, payload);

    TEST_ASSERT_EQUAL_UINT16(link_test_setting_of(&frame)->size, size);
    TEST_ASSERT_TRUE(link_test_unpack(payload, size, &packet));
    TEST_ASSERT_EQUAL_HEX32(0xFEDCBA98, packet.scan);
    TEST_ASSERT_EQUAL_HEX32(0x89ABCDEF, packet.scanned_us);
    TEST_ASSERT_EQUAL_HEX32(0xC0FFEE11, packet.sent);
    TEST_ASSERT_EQUAL_HEX16(0xBEEF, packet.refused);
}

void test_a_packet_of_another_build_or_size_is_refused(void)
{
    uint8_t payload[PKT_PAYLOAD_SIZE];
    struct pkt_frame frame = {.half = PKT_HALF_RIGHT};
    struct link_test_packet packet;
    uint16_t size;

    link_test_number(7, 7000, &frame);
    size = link_test_pack(&frame, 7, 0, payload);

    TEST_ASSERT_FALSE(link_test_unpack(payload, size - 1, &packet));
    TEST_ASSERT_FALSE(link_test_unpack(payload, LINK_TEST_PACKET_SIZE - 1, &packet));
    payload[1]++;
    TEST_ASSERT_FALSE(link_test_unpack(payload, size, &packet));
    pkt_payload_pack(&(struct pkt_frame){.half = PKT_HALF_RIGHT}, payload);
    TEST_ASSERT_FALSE(link_test_unpack(payload, sizeof(payload), &packet));
}

/* --------------------------------------------------------------------- */
/* Tests: a window                                                       */
/* --------------------------------------------------------------------- */

void test_the_first_window_of_a_connection_is_not_reported(void)
{
    arrive_until(500, LINK_TEST_WINDOW_SCANS);
    TEST_ASSERT_FALSE(arrives(LINK_TEST_WINDOW_SCANS, 0));
}

void test_a_window_without_losses_has_as_many_arrived_as_scans(void)
{
    window_1_starts();
    arrive_until(LINK_TEST_WINDOW_SCANS, 2 * LINK_TEST_WINDOW_SCANS);

    TEST_ASSERT_TRUE(arrives(2 * LINK_TEST_WINDOW_SCANS, 0));
    TEST_ASSERT_EQUAL_UINT32(1, finished.number);
    TEST_ASSERT_EQUAL_UINT8(link_test_setting_at(LINK_TEST_WINDOW_SCANS), finished.setting);
    TEST_ASSERT_EQUAL_UINT32(LINK_TEST_WINDOW_SCANS - LINK_TEST_SETTLE_SCANS - 1, finished.scans);
    TEST_ASSERT_EQUAL_UINT32(finished.scans, finished.sent);
    TEST_ASSERT_EQUAL_UINT32(finished.scans, finished.count.arrived);
    TEST_ASSERT_EQUAL_UINT32(finished.scans, finished.gap[0]);
    TEST_ASSERT_EQUAL_UINT32(1000, finished.longest_us);
    TEST_ASSERT_EQUAL_INT32(0, finished.age_mean_us);
}

void test_gaps_are_sorted_by_length(void)
{
    const uint32_t gaps_ms[] = {1, 2, 3, 5, 10, 20, 21};
    uint32_t scan = LINK_TEST_WINDOW_SCANS + LINK_TEST_SETTLE_SCANS;

    window_1_starts();
    arrive_until(LINK_TEST_WINDOW_SCANS, scan + 1);
    for (int i = 0; i < LINK_TEST_GAP_BINS; i++) {
        scan += gaps_ms[i];
        TEST_ASSERT_FALSE(arrives(scan, 0));
    }
    TEST_ASSERT_TRUE(arrives(2 * LINK_TEST_WINDOW_SCANS, 0));

    for (int i = 0; i < LINK_TEST_GAP_BINS; i++) {
        TEST_ASSERT_EQUAL_UINT32(1, finished.gap[i]);
    }
    TEST_ASSERT_EQUAL_UINT32(21000, finished.longest_us);
    TEST_ASSERT_EQUAL_UINT32(62, finished.scans);
    TEST_ASSERT_EQUAL_UINT32(7, finished.count.arrived);
}

/*
 * Without losses the newest scan is half a millisecond older than a fresh
 * one on average, because it ages from one packet to the next.
 */
void test_a_missing_scan_and_a_late_one_both_leave_the_central_with_an_older_one(void)
{
    uint32_t first = LINK_TEST_WINDOW_SCANS + LINK_TEST_SETTLE_SCANS;
    int32_t known_us[3];

    for (int fault = 0; fault < 3; fault++) {
        setUp();
        window_1_starts();
        for (uint32_t scan = LINK_TEST_WINDOW_SCANS; scan <= first + 100; scan++) {
            bool missing = fault == 1 && scan == first + 50;

            if (!missing) {
                TEST_ASSERT_FALSE(arrives(scan, fault == 2 && scan >= first + 50 ? 1000 : 0));
            }
        }
        TEST_ASSERT_TRUE(arrives(2 * LINK_TEST_WINDOW_SCANS, 0));
        known_us[fault] = finished.known_mean_us;
    }
    TEST_ASSERT_EQUAL_INT32(500, known_us[0]);
    TEST_ASSERT_EQUAL_INT32(500 + 1000 / 100, known_us[1]);
    TEST_ASSERT_INT32_WITHIN(10, 500 + 1000 * 51 / 101, known_us[2]);
}

/* The central's clock wraps in the window, and the packets of three scans come at once. */
void test_an_age_is_counted_across_the_wrap_of_the_clock(void)
{
    for (uint32_t scan = LINK_TEST_WINDOW_SCANS - 1; scan <= 2 * LINK_TEST_WINDOW_SCANS; scan++) {
        struct link_test_packet packet = packet_of(scan);
        uint32_t came_ms = scan >= 3000 && scan < 3002 ? 3002 : scan;

        (void)link_test_receive(&rx, &packet, UINT32_MAX - 2500 * 1000 + came_ms * 1000, &finished);
    }
    TEST_ASSERT_EQUAL_INT32((2000 + 1000) / (int32_t)(finished.count.arrived + 1),
                            finished.age_mean_us);
    TEST_ASSERT_EQUAL_UINT32(3000, finished.longest_us);
}

void test_reports_the_controller_dropped_show_as_events_without_one(void)
{
    window_1_starts();
    arrive_until(LINK_TEST_WINDOW_SCANS, LINK_TEST_WINDOW_SCANS + LINK_TEST_SETTLE_SCANS + 1);
    event_happens(UINT16_MAX, false, false);
    TEST_ASSERT_FALSE(arrives(LINK_TEST_WINDOW_SCANS + LINK_TEST_SETTLE_SCANS + 1, 0));
    event_happens(0, true, false);
    event_happens(1, false, true);
    event_happens(5, false, false);
    TEST_ASSERT_FALSE(arrives(LINK_TEST_WINDOW_SCANS + LINK_TEST_SETTLE_SCANS + 2, 0));
    TEST_ASSERT_TRUE(arrives(2 * LINK_TEST_WINDOW_SCANS, 0));

    TEST_ASSERT_EQUAL_UINT32(7, finished.count.events);
    TEST_ASSERT_EQUAL_UINT32(4, finished.count.reports);
    TEST_ASSERT_EQUAL_UINT32(1, finished.count.crc);
    TEST_ASSERT_EQUAL_UINT32(1, finished.count.timeout);
}

/* An event can be reported as failed in two ways, and it is still one event. */
void test_a_failed_event_is_counted_once(void)
{
    window_1_starts();
    arrive_until(LINK_TEST_WINDOW_SCANS, LINK_TEST_WINDOW_SCANS + LINK_TEST_SETTLE_SCANS + 1);
    for (uint8_t ways = 1; ways < 8; ways++) {
        link_test_event(&rx, &(struct link_test_event){.counter = ways,
                                                       .channel = 5,
                                                       .crc = ways & 1,
                                                       .timeout = ways & 2,
                                                       .nak = ways & 4});
    }
    TEST_ASSERT_FALSE(arrives(LINK_TEST_WINDOW_SCANS + LINK_TEST_SETTLE_SCANS + 1, 0));
    TEST_ASSERT_TRUE(arrives(2 * LINK_TEST_WINDOW_SCANS, 0));

    TEST_ASSERT_EQUAL_UINT32(4, finished.count.crc);
    TEST_ASSERT_EQUAL_UINT32(2, finished.count.timeout);
    TEST_ASSERT_EQUAL_UINT32(1, finished.count.nak);
}

void test_the_sum_has_every_number_of_a_window_in_it(void)
{
    const struct link_test_window window = {
            .number = 1,
            .setting = 1,
            .scans = 2,
            .sent = 4,
            .refused = 8,
            .count = {.arrived = 16,
                      .events = 32,
                      .reports = 64,
                      .crc = 128,
                      .timeout = 256,
                      .nak = 512},
            .gap = {1 << 10, 1 << 11, 1 << 12, 1 << 13, 1 << 14, 1 << 15, 1 << 16},
            .longest_us = 1 << 17,
            .age_mean_us = 1 << 18,
            .known_mean_us = -1,
    };
    const struct link_test_setting *setting = &link_test_settings[1];

    TEST_ASSERT_EQUAL_UINT32((1U << 19) - 2 + setting->in_flight + setting->size,
                             link_test_sum(&window));
}

void test_a_new_connection_starts_over(void)
{
    window_1_starts();
    arrive_until(LINK_TEST_WINDOW_SCANS, LINK_TEST_WINDOW_SCANS + 500);
    link_test_rx_init(&rx);
    arrive_until(LINK_TEST_WINDOW_SCANS + 900, 2 * LINK_TEST_WINDOW_SCANS);

    TEST_ASSERT_FALSE(arrives(2 * LINK_TEST_WINDOW_SCANS, 0));
}

void test_the_channels_start_again_once_taken(void)
{
    struct link_test_channels taken;

    event_happens(1, false, false);
    event_happens(2, true, false);
    event_happens(3, false, true);
    link_test_event(&rx, &(struct link_test_event){.counter = 4, .channel = 5, .nak = true});
    taken = link_test_take_channels(&rx);
    TEST_ASSERT_EQUAL_UINT16(4, taken.events[5]);
    TEST_ASSERT_EQUAL_UINT16(3, taken.failed[5]);

    taken = link_test_take_channels(&rx);
    TEST_ASSERT_EQUAL_UINT16(0, taken.events[5]);
}

/* --------------------------------------------------------------------- */
/* Tests: both halves over a radio whose losses are known                */
/* --------------------------------------------------------------------- */

void test_a_radio_that_loses_nothing_skips_nothing(void)
{
    blocks_pass(4);
    for (int i = 0; i < window_count; i++) {
        TEST_ASSERT_EQUAL_UINT32(windows[i].scans, windows[i].count.arrived);
        TEST_ASSERT_EQUAL_UINT32(windows[i].scans, windows[i].sent);
        TEST_ASSERT_EQUAL_UINT32(0, failed_in(&windows[i]));
        TEST_ASSERT_EQUAL_UINT32(0, empty_in(&windows[i]));
    }
}

/* The scans that go missing are all skipped, and the failed events account for each of them. */
void test_events_that_fail_are_told_from_packets_that_are_lost(void)
{
    fail_every = 25;
    blocks_pass(4);
    for (int i = 0; i < window_count; i++) {
        const struct link_test_window *w = &windows[i];

        TEST_ASSERT_EQUAL_UINT32(w->sent, w->count.arrived);
        TEST_ASSERT_UINT32_WITHIN(2, w->scans / fail_every, w->scans - w->sent);
        TEST_ASSERT_UINT32_WITHIN(1, w->scans / fail_every, failed_in(w));
        TEST_ASSERT_UINT32_WITHIN(2, 0, empty_in(w));
    }
}

/* With 2 in flight a late acknowledgement leaves the next event empty.  A third packet fills it. */
void test_a_late_acknowledgement_leaves_an_empty_event_only_with_2_in_flight(void)
{
    late_every = 10;
    blocks_pass(4);
    for (int i = 0; i < window_count; i++) {
        const struct link_test_window *w = &windows[i];
        uint32_t expected =
                link_test_settings[w->setting].in_flight == 2 ? w->scans / late_every : 0;

        TEST_ASSERT_EQUAL_UINT32(0, failed_in(w));
        TEST_ASSERT_EQUAL_UINT32(w->sent, w->count.arrived);
        TEST_ASSERT_UINT32_WITHIN(1, expected, empty_in(w));
        TEST_ASSERT_UINT32_WITHIN(1, expected, w->scans - w->sent);
    }
}

/* --------------------------------------------------------------------- */
/* Runner                                                                */
/* --------------------------------------------------------------------- */

int main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_every_setting_differs_and_fits_a_packet);
    RUN_TEST(test_the_keyboards_own_setting_is_among_them);
    RUN_TEST(test_every_block_has_every_setting_once);
    RUN_TEST(test_every_setting_follows_every_other_one_within_each_group);
    RUN_TEST(test_the_order_does_not_repeat_from_group_to_group);
    RUN_TEST(test_the_scans_shift_by_a_distance_of_its_own_after_each_block);

    RUN_TEST(test_a_packet_says_what_was_put_in_it);
    RUN_TEST(test_a_packet_of_another_build_or_size_is_refused);

    RUN_TEST(test_the_first_window_of_a_connection_is_not_reported);
    RUN_TEST(test_a_window_without_losses_has_as_many_arrived_as_scans);
    RUN_TEST(test_gaps_are_sorted_by_length);
    RUN_TEST(test_a_missing_scan_and_a_late_one_both_leave_the_central_with_an_older_one);
    RUN_TEST(test_an_age_is_counted_across_the_wrap_of_the_clock);
    RUN_TEST(test_reports_the_controller_dropped_show_as_events_without_one);
    RUN_TEST(test_a_failed_event_is_counted_once);
    RUN_TEST(test_the_sum_has_every_number_of_a_window_in_it);
    RUN_TEST(test_a_new_connection_starts_over);
    RUN_TEST(test_the_channels_start_again_once_taken);

    RUN_TEST(test_a_radio_that_loses_nothing_skips_nothing);
    RUN_TEST(test_events_that_fail_are_told_from_packets_that_are_lost);
    RUN_TEST(test_a_late_acknowledgement_leaves_an_empty_event_only_with_2_in_flight);

    return UNITY_END();
}
