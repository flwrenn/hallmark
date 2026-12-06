/*
 * Unit tests for the Stage 3 instrument's test pattern
 * (prototyping/stage3-uart/src/stage3_pattern.h): what the central counts
 * as an intact packet.
 */

#include "packet.h"
#include "stage3_pattern.h"
#include "unity.h"

#define TICK    0x0004C3A7u
#define SKIPPED 12

void setUp(void)
{
}
void tearDown(void)
{
}

void test_a_made_frame_is_intact_and_reads_back(void)
{
    struct pkt_frame frame;

    stage3_frame_make(TICK, SKIPPED, &frame);

    TEST_ASSERT_TRUE(stage3_frame_intact(&frame));
    TEST_ASSERT_EQUAL_HEX32(TICK, stage3_frame_tick(&frame));
    TEST_ASSERT_EQUAL_UINT16(SKIPPED, stage3_frame_skipped(&frame));
    TEST_ASSERT_EQUAL_INT(STAGE3_HALF, frame.half);
}

void test_a_frame_from_the_other_half_is_not_intact(void)
{
    struct pkt_frame frame;

    stage3_frame_make(TICK, SKIPPED, &frame);
    frame.half = PKT_HALF_LEFT;

    TEST_ASSERT_FALSE(stage3_frame_intact(&frame));
}

void test_a_flipped_bit_in_the_tick_or_a_check_word_is_not_intact(void)
{
    static const int words[] = {0, 1, 3, 4, 5};

    for (size_t w = 0; w < sizeof(words) / sizeof(words[0]); w++) {
        for (int bit = 0; bit < 16; bit++) {
            struct pkt_frame frame;

            stage3_frame_make(TICK, SKIPPED, &frame);
            frame.pos[words[w]] ^= (uint16_t)(1u << bit);

            TEST_ASSERT_FALSE_MESSAGE(stage3_frame_intact(&frame), "pos word left unchecked");
        }
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_made_frame_is_intact_and_reads_back);
    RUN_TEST(test_a_frame_from_the_other_half_is_not_intact);
    RUN_TEST(test_a_flipped_bit_in_the_tick_or_a_check_word_is_not_intact);
    return UNITY_END();
}
