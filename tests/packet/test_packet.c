/*
 * Unit tests for the inter-half packet: pack, unpack, CRC, and the
 * byte-stream parser.
 */

#include "packet.h"
#include "unity.h"

#include <string.h>

#define MAX_FRAMES 4

/* --------------------------------------------------------------------- */
/* Test helpers                                                          */
/* --------------------------------------------------------------------- */

static const struct pkt_frame frame_a = {
        .half = PKT_HALF_LEFT,
        .depth = {200, 900, 0x0FFF, 0, 0x0123, 0x0ABC, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 0x0FED,
                  0x0321},
};

/* Depths whose bytes contain PKT_SYNC, so a lost sync byte leaves
 * false sync bytes in the stream. */
static const struct pkt_frame frame_b = {
        .half = PKT_HALF_RIGHT,
        .depth = {0x05A5, 0x0A5A, 0x00A5, 0x0A50, 303, 220, 0x05A5, 0x0A5A, 1, 2, 3, 4, 5, 6, 7, 8,
                  0x0A5A, 0x05A5},
};

/*
 * Results of feeding a byte stream through a fresh parser.
 */
struct feed_result {
    int frames;
    int rejected;
    struct pkt_frame frame[MAX_FRAMES];
};

static struct feed_result feed_all(const uint8_t *bytes, size_t len)
{
    struct pkt_parser parser;
    struct feed_result res = {0};
    struct pkt_frame frame;

    pkt_parser_init(&parser);
    for (size_t i = 0; i < len; i++) {
        switch (pkt_parser_feed(&parser, bytes[i], &frame)) {
        case PKT_PARSE_FRAME:
            TEST_ASSERT_LESS_THAN_INT(MAX_FRAMES, res.frames);
            res.frame[res.frames++] = frame;
            break;
        case PKT_PARSE_REJECTED:
            res.rejected++;
            break;
        case PKT_PARSE_PENDING:
            break;
        }
    }
    return res;
}

static void assert_frame_equal(const struct pkt_frame *expected, const struct pkt_frame *actual)
{
    TEST_ASSERT_EQUAL_INT(expected->half, actual->half);
    TEST_ASSERT_EQUAL_UINT16_ARRAY(expected->depth, actual->depth, PKT_KEY_COUNT);
}

/* The CRC as its definition gives it: eight shift-and-XOR rounds per byte. */
static uint16_t crc16_by_bit(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFF;

    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)(data[i] << 8);
        for (int bit = 0; bit < 8; bit++) {
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

static void set_crc(uint8_t pkt[PKT_SIZE])
{
    uint16_t crc = pkt_crc16(pkt, PKT_SIZE - 2);

    pkt[PKT_SIZE - 2] = (uint8_t)(crc & 0xFF);
    pkt[PKT_SIZE - 1] = (uint8_t)(crc >> 8);
}

static void flip(uint8_t pkt[PKT_SIZE], int bit)
{
    pkt[bit / 8] ^= (uint8_t)(1u << (bit % 8));
}

void setUp(void)
{
}
void tearDown(void)
{
}

/* --------------------------------------------------------------------- */
/* Tests: CRC                                                            */
/* --------------------------------------------------------------------- */

/* Check value for CRC-16/IBM-3740 from the reveng CRC catalogue. */
void test_crc16_known_answer(void)
{
    const char *check = "123456789";

    TEST_ASSERT_EQUAL_HEX16(0x29B1, pkt_crc16((const uint8_t *)check, strlen(check)));
}

void test_crc16_of_nothing_is_its_initial_value(void)
{
    TEST_ASSERT_EQUAL_HEX16(0xFFFF, pkt_crc16(NULL, 0));
}

void test_crc16_matches_its_definition_for_every_byte_value(void)
{
    uint8_t data[PKT_SIZE];

    for (int value = 0; value < 256; value++) {
        for (size_t i = 0; i < sizeof(data); i++) {
            data[i] = (uint8_t)(value + 37 * i);
        }
        TEST_ASSERT_EQUAL_HEX16(crc16_by_bit(data, sizeof(data)), pkt_crc16(data, sizeof(data)));
    }
}

/* --------------------------------------------------------------------- */
/* Tests: pack and unpack                                                */
/* --------------------------------------------------------------------- */

/*
 * frame_a starts 200 (0x0C8), 900 (0x384), 0xFFF, 0 and ends 0xFED, 0x321.
 */
void test_pack_layout(void)
{
    uint8_t pkt[PKT_SIZE];
    uint16_t crc;

    pkt_pack(&frame_a, pkt);
    crc = crc16_by_bit(pkt, PKT_SIZE - 2);

    TEST_ASSERT_EQUAL_HEX8(PKT_SYNC, pkt[0]);
    TEST_ASSERT_EQUAL_HEX8(PKT_HALF_LEFT, pkt[1]);
    TEST_ASSERT_EQUAL_HEX8(0xC8, pkt[2]);
    TEST_ASSERT_EQUAL_HEX8(0x40, pkt[3]);
    TEST_ASSERT_EQUAL_HEX8(0x38, pkt[4]);
    TEST_ASSERT_EQUAL_HEX8(0xFF, pkt[5]);
    TEST_ASSERT_EQUAL_HEX8(0x0F, pkt[6]);
    TEST_ASSERT_EQUAL_HEX8(0x00, pkt[7]);
    TEST_ASSERT_EQUAL_HEX8(0xED, pkt[26]);
    TEST_ASSERT_EQUAL_HEX8(0x1F, pkt[27]);
    TEST_ASSERT_EQUAL_HEX8(0x32, pkt[28]);
    TEST_ASSERT_EQUAL_HEX8(crc & 0xFF, pkt[29]);
    TEST_ASSERT_EQUAL_HEX8(crc >> 8, pkt[30]);
}

void test_round_trip_left(void)
{
    uint8_t pkt[PKT_SIZE];
    struct pkt_frame out;

    pkt_pack(&frame_a, pkt);

    TEST_ASSERT_EQUAL_INT(PKT_OK, pkt_unpack(pkt, &out));
    assert_frame_equal(&frame_a, &out);
}

void test_round_trip_right(void)
{
    uint8_t pkt[PKT_SIZE];
    struct pkt_frame out;

    pkt_pack(&frame_b, pkt);

    TEST_ASSERT_EQUAL_INT(PKT_OK, pkt_unpack(pkt, &out));
    assert_frame_equal(&frame_b, &out);
}

/* One key at full depth among keys at rest, then the reverse. */
void test_each_key_keeps_its_depth_beside_any_neighbour(void)
{
    for (int key = 0; key < PKT_KEY_COUNT; key++) {
        for (int inverted = 0; inverted < 2; inverted++) {
            struct pkt_frame in = {.half = PKT_HALF_RIGHT};
            struct pkt_frame out;
            uint8_t pkt[PKT_SIZE];

            for (int k = 0; k < PKT_KEY_COUNT; k++) {
                in.depth[k] = ((k == key) != inverted) ? PKT_DEPTH_MAX : 0;
            }
            pkt_pack(&in, pkt);

            TEST_ASSERT_EQUAL_INT(PKT_OK, pkt_unpack(pkt, &out));
            assert_frame_equal(&in, &out);
        }
    }
}

void test_a_depth_above_the_maximum_is_sent_as_the_maximum(void)
{
    struct pkt_frame in = frame_a;
    struct pkt_frame out;
    uint8_t pkt[PKT_SIZE];

    in.depth[4] = PKT_DEPTH_MAX + 1;
    in.depth[5] = 0xFFFF;
    pkt_pack(&in, pkt);

    TEST_ASSERT_EQUAL_INT(PKT_OK, pkt_unpack(pkt, &out));
    TEST_ASSERT_EQUAL_UINT16(PKT_DEPTH_MAX, out.depth[4]);
    TEST_ASSERT_EQUAL_UINT16(PKT_DEPTH_MAX, out.depth[5]);
    TEST_ASSERT_EQUAL_UINT16(frame_a.depth[3], out.depth[3]);
    TEST_ASSERT_EQUAL_UINT16(frame_a.depth[6], out.depth[6]);
}

void test_every_single_bit_flip_detected(void)
{
    uint8_t pkt[PKT_SIZE];
    struct pkt_frame out;

    pkt_pack(&frame_a, pkt);
    for (int bit = 0; bit < PKT_SIZE * 8; bit++) {
        flip(pkt, bit);
        TEST_ASSERT_NOT_EQUAL_INT(PKT_OK, pkt_unpack(pkt, &out));
        flip(pkt, bit);
    }
}

void test_every_double_bit_flip_detected(void)
{
    uint8_t pkt[PKT_SIZE];
    struct pkt_frame out;

    pkt_pack(&frame_b, pkt);
    for (int a = 0; a < PKT_SIZE * 8; a++) {
        flip(pkt, a);
        for (int b = a + 1; b < PKT_SIZE * 8; b++) {
            flip(pkt, b);
            TEST_ASSERT_NOT_EQUAL_INT(PKT_OK, pkt_unpack(pkt, &out));
            flip(pkt, b);
        }
        flip(pkt, a);
    }
}

void test_every_triple_bit_flip_detected(void)
{
    uint8_t pkt[PKT_SIZE];
    struct pkt_frame out;
    int passed = 0;

    pkt_pack(&frame_b, pkt);
    for (int a = 0; a < PKT_SIZE * 8; a++) {
        flip(pkt, a);
        for (int b = a + 1; b < PKT_SIZE * 8; b++) {
            flip(pkt, b);
            for (int c = b + 1; c < PKT_SIZE * 8; c++) {
                flip(pkt, c);
                passed += pkt_unpack(pkt, &out) == PKT_OK;
                flip(pkt, c);
            }
            flip(pkt, b);
        }
        flip(pkt, a);
    }

    TEST_ASSERT_EQUAL_INT(0, passed);
}

void test_wrong_sync_rejected(void)
{
    uint8_t pkt[PKT_SIZE];
    struct pkt_frame out;

    pkt_pack(&frame_a, pkt);
    pkt[0] = 0x5A;

    TEST_ASSERT_EQUAL_INT(PKT_ERR_SYNC, pkt_unpack(pkt, &out));
}

void test_unknown_half_rejected_even_with_valid_crc(void)
{
    uint8_t pkt[PKT_SIZE];
    struct pkt_frame out;

    pkt_pack(&frame_a, pkt);
    pkt[1] = PKT_HALVES;
    set_crc(pkt);

    TEST_ASSERT_EQUAL_INT(PKT_ERR_HALF, pkt_unpack(pkt, &out));
}

void test_unpack_leaves_frame_untouched_on_error(void)
{
    uint8_t pkt[PKT_SIZE];
    struct pkt_frame out = frame_b;

    pkt_pack(&frame_a, pkt);
    pkt[PKT_SIZE - 1] ^= 0x01;

    TEST_ASSERT_EQUAL_INT(PKT_ERR_CRC, pkt_unpack(pkt, &out));
    assert_frame_equal(&frame_b, &out);
}

/* --------------------------------------------------------------------- */
/* Tests: payload                                                        */
/* --------------------------------------------------------------------- */

/* frame_a as packet.h lays a payload out, written by hand. */
static const uint8_t payload_a[PKT_PAYLOAD_SIZE] = {
        0x00, 0xC8, 0x40, 0x38, 0xFF, 0x0F, 0x00, 0x23, 0xC1, 0xAB, 0x07, 0x80, 0x00, 0x09,
        0xA0, 0x00, 0x0B, 0xC0, 0x00, 0x0D, 0xE0, 0x00, 0x0F, 0x00, 0x01, 0xED, 0x1F, 0x32,
};

void test_pack_payload_layout(void)
{
    uint8_t payload[PKT_PAYLOAD_SIZE];

    pkt_payload_pack(&frame_a, payload);

    TEST_ASSERT_EQUAL_HEX8_ARRAY(payload_a, payload, PKT_PAYLOAD_SIZE);
}

void test_unpack_payload_layout(void)
{
    struct pkt_frame out;

    TEST_ASSERT_EQUAL_INT(PKT_OK, pkt_payload_unpack(payload_a, &out));
    assert_frame_equal(&frame_a, &out);
}

void test_a_payload_of_an_unknown_half_leaves_the_frame_untouched(void)
{
    uint8_t payload[PKT_PAYLOAD_SIZE];
    struct pkt_frame out = frame_b;

    pkt_payload_pack(&frame_a, payload);
    payload[0] = PKT_HALVES;

    TEST_ASSERT_EQUAL_INT(PKT_ERR_HALF, pkt_payload_unpack(payload, &out));
    assert_frame_equal(&frame_b, &out);
}

/* --------------------------------------------------------------------- */
/* Tests: byte-stream parser                                             */
/* --------------------------------------------------------------------- */

void test_parser_single_packet(void)
{
    uint8_t stream[PKT_SIZE];

    pkt_pack(&frame_a, stream);
    struct feed_result res = feed_all(stream, sizeof(stream));

    TEST_ASSERT_EQUAL_INT(1, res.frames);
    TEST_ASSERT_EQUAL_INT(0, res.rejected);
    assert_frame_equal(&frame_a, &res.frame[0]);
}

void test_parser_back_to_back_packets(void)
{
    uint8_t stream[2 * PKT_SIZE];

    pkt_pack(&frame_a, stream);
    pkt_pack(&frame_b, stream + PKT_SIZE);
    struct feed_result res = feed_all(stream, sizeof(stream));

    TEST_ASSERT_EQUAL_INT(2, res.frames);
    TEST_ASSERT_EQUAL_INT(0, res.rejected);
    assert_frame_equal(&frame_a, &res.frame[0]);
    assert_frame_equal(&frame_b, &res.frame[1]);
}

void test_parser_truncated_packet_yields_nothing(void)
{
    uint8_t stream[PKT_SIZE];

    pkt_pack(&frame_a, stream);
    struct feed_result res = feed_all(stream, PKT_SIZE - 1);

    TEST_ASSERT_EQUAL_INT(0, res.frames);
    TEST_ASSERT_EQUAL_INT(0, res.rejected);
}

void test_parser_recovers_after_truncated_packet(void)
{
    uint8_t stream[2 * PKT_SIZE - 1];

    pkt_pack(&frame_b, stream);
    pkt_pack(&frame_a, stream + PKT_SIZE - 1);
    struct feed_result res = feed_all(stream, sizeof(stream));

    TEST_ASSERT_EQUAL_INT(1, res.frames);
    TEST_ASSERT_GREATER_THAN_INT(0, res.rejected);
    assert_frame_equal(&frame_a, &res.frame[0]);
}

void test_parser_skips_garbage_before_packet(void)
{
    uint8_t stream[6 + PKT_SIZE] = {0x00, 0xA5, 0x13, 0xA5, 0xA5, 0xFF};

    pkt_pack(&frame_a, stream + 6);
    struct feed_result res = feed_all(stream, sizeof(stream));

    TEST_ASSERT_EQUAL_INT(1, res.frames);
    assert_frame_equal(&frame_a, &res.frame[0]);
}

void test_parser_recovers_after_lost_sync_byte(void)
{
    uint8_t stream[2 * PKT_SIZE - 1];

    pkt_pack(&frame_b, stream);
    memmove(stream, stream + 1, PKT_SIZE - 1);
    pkt_pack(&frame_a, stream + PKT_SIZE - 1);
    struct feed_result res = feed_all(stream, sizeof(stream));

    TEST_ASSERT_EQUAL_INT(1, res.frames);
    TEST_ASSERT_GREATER_THAN_INT(0, res.rejected);
    assert_frame_equal(&frame_a, &res.frame[0]);
}

void test_parser_rejects_corrupt_packet_and_keeps_next(void)
{
    uint8_t stream[2 * PKT_SIZE];

    pkt_pack(&frame_a, stream);
    pkt_pack(&frame_b, stream + PKT_SIZE);
    stream[5] ^= 0x10;
    struct feed_result res = feed_all(stream, sizeof(stream));

    TEST_ASSERT_EQUAL_INT(1, res.frames);
    TEST_ASSERT_GREATER_THAN_INT(0, res.rejected);
    assert_frame_equal(&frame_b, &res.frame[0]);
}

/* --------------------------------------------------------------------- */
/* Runner                                                                */
/* --------------------------------------------------------------------- */

int main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_crc16_known_answer);
    RUN_TEST(test_crc16_of_nothing_is_its_initial_value);
    RUN_TEST(test_crc16_matches_its_definition_for_every_byte_value);

    RUN_TEST(test_pack_layout);
    RUN_TEST(test_round_trip_left);
    RUN_TEST(test_round_trip_right);
    RUN_TEST(test_each_key_keeps_its_depth_beside_any_neighbour);
    RUN_TEST(test_a_depth_above_the_maximum_is_sent_as_the_maximum);
    RUN_TEST(test_every_single_bit_flip_detected);
    RUN_TEST(test_every_double_bit_flip_detected);
    RUN_TEST(test_every_triple_bit_flip_detected);
    RUN_TEST(test_wrong_sync_rejected);
    RUN_TEST(test_unknown_half_rejected_even_with_valid_crc);
    RUN_TEST(test_unpack_leaves_frame_untouched_on_error);

    RUN_TEST(test_pack_payload_layout);
    RUN_TEST(test_unpack_payload_layout);
    RUN_TEST(test_a_payload_of_an_unknown_half_leaves_the_frame_untouched);

    RUN_TEST(test_parser_single_packet);
    RUN_TEST(test_parser_back_to_back_packets);
    RUN_TEST(test_parser_truncated_packet_yields_nothing);
    RUN_TEST(test_parser_recovers_after_truncated_packet);
    RUN_TEST(test_parser_skips_garbage_before_packet);
    RUN_TEST(test_parser_recovers_after_lost_sync_byte);
    RUN_TEST(test_parser_rejects_corrupt_packet_and_keeps_next);

    return UNITY_END();
}
