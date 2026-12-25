/*
 * Inter-half packet -- implementation.
 */

#include "packet.h"

#include <string.h>

#define PKT_CRC16_INIT    0xFFFF
#define PKT_PAYLOAD_INDEX 1
#define PKT_CRC_INDEX     (PKT_SIZE - 2)

/* Inside the payload. */
#define PKT_HALF_INDEX  0
#define PKT_DEPTH_INDEX 1

/*
 * One byte at a time, without a table: the five steps below leave crc as
 * eight shift-and-XOR rounds of the polynomial 0x1021 would.  tests/packet/
 * compares it with those rounds.
 */
uint16_t pkt_crc16(const uint8_t *data, size_t len)
{
    uint16_t crc = PKT_CRC16_INIT;

    for (size_t i = 0; i < len; i++) {
        crc = (uint16_t)((crc >> 8) | (crc << 8));
        crc ^= data[i];
        crc ^= (uint16_t)((crc & 0xFF) >> 4);
        crc ^= (uint16_t)(crc << 12);
        crc ^= (uint16_t)((crc & 0xFF) << 5);
    }
    return crc;
}

static uint16_t clamp_depth(uint16_t depth)
{
    return depth > PKT_DEPTH_MAX ? PKT_DEPTH_MAX : depth;
}

void pkt_payload_pack(const struct pkt_frame *frame, uint8_t out[PKT_PAYLOAD_SIZE])
{
    out[PKT_HALF_INDEX] = (uint8_t)frame->half;
    for (int pair = 0; pair < PKT_KEY_COUNT / 2; pair++) {
        uint16_t first = clamp_depth(frame->depth[2 * pair]);
        uint16_t second = clamp_depth(frame->depth[2 * pair + 1]);
        uint8_t *bytes = &out[PKT_DEPTH_INDEX + 3 * pair];

        bytes[0] = (uint8_t)(first & 0xFF);
        bytes[1] = (uint8_t)((first >> 8) | ((second & 0x0F) << 4));
        bytes[2] = (uint8_t)(second >> 4);
    }
}

void pkt_pack(const struct pkt_frame *frame, uint8_t out[PKT_SIZE])
{
    out[0] = PKT_SYNC;
    pkt_payload_pack(frame, &out[PKT_PAYLOAD_INDEX]);

    uint16_t crc = pkt_crc16(out, PKT_CRC_INDEX);

    out[PKT_CRC_INDEX] = (uint8_t)(crc & 0xFF);
    out[PKT_CRC_INDEX + 1] = (uint8_t)(crc >> 8);
}

enum pkt_status pkt_payload_unpack(const uint8_t in[PKT_PAYLOAD_SIZE], struct pkt_frame *frame)
{
    if (in[PKT_HALF_INDEX] >= PKT_HALVES) {
        return PKT_ERR_HALF;
    }

    frame->half = (enum pkt_half)in[PKT_HALF_INDEX];
    for (int pair = 0; pair < PKT_KEY_COUNT / 2; pair++) {
        const uint8_t *bytes = &in[PKT_DEPTH_INDEX + 3 * pair];

        frame->depth[2 * pair] = (uint16_t)(bytes[0] | ((bytes[1] & 0x0F) << 8));
        frame->depth[2 * pair + 1] = (uint16_t)((bytes[1] >> 4) | (bytes[2] << 4));
    }
    return PKT_OK;
}

enum pkt_status pkt_unpack(const uint8_t in[PKT_SIZE], struct pkt_frame *frame)
{
    if (in[0] != PKT_SYNC) {
        return PKT_ERR_SYNC;
    }
    if (pkt_crc16(in, PKT_CRC_INDEX) != (in[PKT_CRC_INDEX] | (in[PKT_CRC_INDEX + 1] << 8))) {
        return PKT_ERR_CRC;
    }
    return pkt_payload_unpack(&in[PKT_PAYLOAD_INDEX], frame);
}

void pkt_parser_init(struct pkt_parser *parser)
{
    parser->len = 0;
}

/*
 * Drop the rejected candidate's leading sync byte and keep everything
 * from the next sync byte on, which may start a real packet.
 */
static void pkt_parser_resync(struct pkt_parser *parser)
{
    const uint8_t *next = memchr(&parser->buf[1], PKT_SYNC, parser->len - 1u);

    if (next == NULL) {
        parser->len = 0;
        return;
    }

    uint8_t skip = (uint8_t)(next - parser->buf);

    memmove(parser->buf, next, parser->len - skip);
    parser->len -= skip;
}

enum pkt_parse_result pkt_parser_feed(struct pkt_parser *parser, uint8_t byte,
                                      struct pkt_frame *frame)
{
    if (parser->len == 0 && byte != PKT_SYNC) {
        return PKT_PARSE_PENDING;
    }

    parser->buf[parser->len++] = byte;
    if (parser->len < PKT_SIZE) {
        return PKT_PARSE_PENDING;
    }

    if (pkt_unpack(parser->buf, frame) == PKT_OK) {
        parser->len = 0;
        return PKT_PARSE_FRAME;
    }

    pkt_parser_resync(parser);
    return PKT_PARSE_REJECTED;
}
