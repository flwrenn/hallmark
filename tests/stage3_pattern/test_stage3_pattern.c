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

void test_a_flipped_bit_in_any_word_is_not_intact(void)
{
    for (int k = 0; k < PKT_KEY_COUNT; k++) {
        for (int bit = 0; bit < 12; bit++) {
            struct pkt_frame frame;

            stage3_frame_make(TICK, SKIPPED, &frame);
            frame.depth[k] ^= (uint16_t)(1u << bit);

            TEST_ASSERT_FALSE_MESSAGE(stage3_frame_intact(&frame), "word left unchecked");
        }
    }
}

void test_the_whole_tick_and_skip_count_read_back(void)
{
    struct pkt_frame frame;

    stage3_frame_make(0xFEDCBA98u, 0xF123, &frame);

    TEST_ASSERT_TRUE(stage3_frame_intact(&frame));
    TEST_ASSERT_EQUAL_HEX32(0xFEDCBA98u, stage3_frame_tick(&frame));
    TEST_ASSERT_EQUAL_HEX16(0xF123, stage3_frame_skipped(&frame));
}

void test_every_word_fits_a_packet_depth(void)
{
    struct pkt_frame sent;
    struct pkt_frame received;
    uint8_t wire[PKT_SIZE];

    stage3_frame_make(0xFFFFFFFFu, 0xFFFF, &sent);
    pkt_pack(&sent, wire);

    TEST_ASSERT_EQUAL_INT(PKT_OK, pkt_unpack(wire, &received));
    TEST_ASSERT_EQUAL_UINT16_ARRAY(sent.depth, received.depth, PKT_KEY_COUNT);
}

/*
 * Bytes 7 to 9 hold the skip count from its bit 4 up.  XOR-ing them with
 * 0x01, 0x10, 0x21 adds the CRC-16 polynomial 0x11021, so the CRC does
 * not change.
 */
void test_a_skip_count_changed_under_a_passing_crc_is_not_intact(void)
{
    struct pkt_frame sent;
    struct pkt_frame received;
    uint8_t wire[PKT_SIZE];

    stage3_frame_make(TICK, 0, &sent);
    pkt_pack(&sent, wire);
    wire[7] ^= 0x01;
    wire[8] ^= 0x10;
    wire[9] ^= 0x21;

    TEST_ASSERT_EQUAL_INT(PKT_OK, pkt_unpack(wire, &received));
    TEST_ASSERT_EQUAL_UINT16(16, stage3_frame_skipped(&received));
    TEST_ASSERT_FALSE(stage3_frame_intact(&received));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_made_frame_is_intact_and_reads_back);
    RUN_TEST(test_a_frame_from_the_other_half_is_not_intact);
    RUN_TEST(test_a_flipped_bit_in_any_word_is_not_intact);
    RUN_TEST(test_the_whole_tick_and_skip_count_read_back);
    RUN_TEST(test_every_word_fits_a_packet_depth);
    RUN_TEST(test_a_skip_count_changed_under_a_passing_crc_is_not_intact);
    return UNITY_END();
}
