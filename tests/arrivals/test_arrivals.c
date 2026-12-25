/*
 * Unit tests for the packet count of the bare-board link test.
 */

#include "arrivals.h"
#include "unity.h"

#include <stdint.h>

static struct arrivals arrivals;

static void assert_taken(uint32_t packets, uint32_t longest_gap_ms, uint32_t now_ms)
{
    struct arrivals taken = arrivals_take(&arrivals, now_ms);

    TEST_ASSERT_EQUAL_UINT32(packets, taken.packets);
    TEST_ASSERT_EQUAL_UINT32(longest_gap_ms, taken.longest_gap_ms);
}

void setUp(void)
{
    arrivals = (struct arrivals){0};
}

void tearDown(void)
{
}

void test_a_half_that_was_never_heard_has_no_gap(void)
{
    assert_taken(0, 0, 5000);
}

void test_the_longest_gap_between_packets_is_kept(void)
{
    arrivals_note(&arrivals, 100);
    arrivals_note(&arrivals, 101);
    arrivals_note(&arrivals, 108);
    arrivals_note(&arrivals, 109);

    assert_taken(4, 7, 110);
}

void test_a_gap_across_two_reports_counts_in_both(void)
{
    arrivals_note(&arrivals, 100);
    assert_taken(1, 50, 150);

    arrivals_note(&arrivals, 180);
    assert_taken(1, 80, 181);
}

void test_a_gap_is_counted_across_the_wrap_of_the_clock(void)
{
    arrivals_note(&arrivals, UINT32_MAX - 1);
    arrivals_note(&arrivals, 3);

    assert_taken(2, 5, 4);
}

/* The central reads its clock at the start of a scan, and a packet can arrive during it. */
void test_a_packet_that_arrives_after_the_time_of_a_report_is_no_gap(void)
{
    arrivals_note(&arrivals, 100);
    arrivals_note(&arrivals, 101);

    assert_taken(2, 1, 100);
}

int main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_a_half_that_was_never_heard_has_no_gap);
    RUN_TEST(test_the_longest_gap_between_packets_is_kept);
    RUN_TEST(test_a_gap_across_two_reports_counts_in_both);
    RUN_TEST(test_a_gap_is_counted_across_the_wrap_of_the_clock);
    RUN_TEST(test_a_packet_that_arrives_after_the_time_of_a_report_is_no_gap);

    return UNITY_END();
}
