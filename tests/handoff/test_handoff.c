/*
 * Unit tests for the handoff: packets put where they arrive, and what the
 * scan takes out.
 *
 * Most tests listen for the right half, as a left central does.  The last
 * group listens for the left half.
 */

#include "handoff.h"
#include "packet.h"
#include "unity.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

static struct handoff handoff;

/* --------------------------------------------------------------------- */
/* Helpers                                                               */
/* --------------------------------------------------------------------- */

/* A frame whose depths differ from key to key. */
static struct pkt_frame frame_of(enum pkt_half half, uint16_t base)
{
    struct pkt_frame frame = {.half = half};

    for (int key = 0; key < PKT_KEY_COUNT; key++) {
        frame.depth[key] = (uint16_t)(base + key);
    }
    return frame;
}

static void put(enum pkt_half half, uint16_t base, uint32_t at_ms)
{
    struct pkt_frame frame = frame_of(half, base);

    handoff_put(&handoff, &frame, at_ms);
}

/* Takes a packet and checks that it is the one put as (half, base, at_ms). */
static void assert_takes(enum pkt_half half, uint16_t base, uint32_t at_ms)
{
    struct pkt_frame taken;
    uint32_t heard_ms = 0;

    memset(&taken, 0xFF, sizeof(taken));
    TEST_ASSERT_TRUE(handoff_take(&handoff, &taken, &heard_ms));

    TEST_ASSERT_EQUAL_INT(half, taken.half);
    for (int key = 0; key < PKT_KEY_COUNT; key++) {
        TEST_ASSERT_EQUAL_UINT16(base + key, taken.depth[key]);
    }
    TEST_ASSERT_EQUAL_UINT32(at_ms, heard_ms);
}

/* Checks that no packet waits, and that a take then writes nothing. */
static void assert_nothing_to_take(void)
{
    struct pkt_frame untouched;
    struct pkt_frame taken;
    uint32_t heard_ms = 0xA5A5A5A5;

    memset(&untouched, 0xFF, sizeof(untouched));
    memset(&taken, 0xFF, sizeof(taken));
    TEST_ASSERT_FALSE(handoff_take(&handoff, &taken, &heard_ms));

    TEST_ASSERT_EQUAL_MEMORY(&untouched, &taken, sizeof(taken));
    TEST_ASSERT_EQUAL_HEX32(0xA5A5A5A5, heard_ms);
}

void setUp(void)
{
    handoff_init(&handoff, PKT_HALF_RIGHT);
}

void tearDown(void)
{
}

/* --------------------------------------------------------------------- */
/* Tests: one packet                                                     */
/* --------------------------------------------------------------------- */

void test_nothing_to_take_before_a_packet_arrives(void)
{
    assert_nothing_to_take();
}

void test_a_packet_is_taken_with_its_arrival_time(void)
{
    put(PKT_HALF_RIGHT, 200, 1000);

    assert_takes(PKT_HALF_RIGHT, 200, 1000);
}

void test_the_next_packet_is_taken_after_the_one_before_it(void)
{
    put(PKT_HALF_RIGHT, 200, 1000);
    assert_takes(PKT_HALF_RIGHT, 200, 1000);
    put(PKT_HALF_RIGHT, 300, 1001);

    assert_takes(PKT_HALF_RIGHT, 300, 1001);
    assert_nothing_to_take();
}

/* --------------------------------------------------------------------- */
/* Tests: packets that arrive faster than the scan takes them            */
/* --------------------------------------------------------------------- */

void test_a_newer_packet_replaces_the_one_that_waits(void)
{
    put(PKT_HALF_RIGHT, 200, 1000);
    put(PKT_HALF_RIGHT, 300, 1001);

    assert_takes(PKT_HALF_RIGHT, 300, 1001);
}

/* The clock merge_read() is given wraps, so an arrival time is not an order. */
void test_the_last_packet_put_wins_whatever_its_arrival_time(void)
{
    put(PKT_HALF_RIGHT, 200, UINT32_MAX);
    put(PKT_HALF_RIGHT, 300, 0);

    assert_takes(PKT_HALF_RIGHT, 300, 0);
}

/* --------------------------------------------------------------------- */
/* Tests: a packet of the half the handoff does not listen for           */
/* --------------------------------------------------------------------- */

void test_a_stray_packet_is_not_taken(void)
{
    put(PKT_HALF_LEFT, 100, 1000);

    assert_nothing_to_take();
}

void test_a_stray_packet_leaves_the_packet_that_waits(void)
{
    put(PKT_HALF_RIGHT, 200, 1000);
    put(PKT_HALF_LEFT, 100, 1001);

    assert_takes(PKT_HALF_RIGHT, 200, 1000);
    assert_nothing_to_take();
}

/* --------------------------------------------------------------------- */
/* Tests: starting again                                                 */
/* --------------------------------------------------------------------- */

void test_init_drops_the_packet_that_waits(void)
{
    put(PKT_HALF_RIGHT, 200, 1000);
    handoff_init(&handoff, PKT_HALF_RIGHT);

    assert_nothing_to_take();
}

/* --------------------------------------------------------------------- */
/* Tests: listening for the left half, as a right central does           */
/* --------------------------------------------------------------------- */

void test_a_handoff_for_the_left_half_takes_left_packets(void)
{
    handoff_init(&handoff, PKT_HALF_LEFT);
    put(PKT_HALF_LEFT, 100, 1000);

    assert_takes(PKT_HALF_LEFT, 100, 1000);
}

void test_a_handoff_for_the_left_half_drops_right_packets(void)
{
    handoff_init(&handoff, PKT_HALF_LEFT);
    put(PKT_HALF_RIGHT, 200, 1000);

    assert_nothing_to_take();
}

/* --------------------------------------------------------------------- */
/* Runner                                                                */
/* --------------------------------------------------------------------- */

int main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_nothing_to_take_before_a_packet_arrives);
    RUN_TEST(test_a_packet_is_taken_with_its_arrival_time);
    RUN_TEST(test_the_next_packet_is_taken_after_the_one_before_it);

    RUN_TEST(test_a_newer_packet_replaces_the_one_that_waits);
    RUN_TEST(test_the_last_packet_put_wins_whatever_its_arrival_time);

    RUN_TEST(test_a_stray_packet_is_not_taken);
    RUN_TEST(test_a_stray_packet_leaves_the_packet_that_waits);

    RUN_TEST(test_init_drops_the_packet_that_waits);

    RUN_TEST(test_a_handoff_for_the_left_half_takes_left_packets);
    RUN_TEST(test_a_handoff_for_the_left_half_drops_right_packets);

    return UNITY_END();
}
