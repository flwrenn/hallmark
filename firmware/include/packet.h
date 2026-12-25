/*
 * Inter-half packet -- frames one half's key depths for the wire.
 *
 * Pure C module, no RTOS dependencies.  The transport moves the bytes;
 * this module only packs, unpacks, and finds packets in a byte stream.
 *
 * A half calibrates its own keys (he_scan.h), so a packet carries each
 * key's depth above rest, not its raw reading.  Depth is at most
 * PKT_DEPTH_MAX, the full range of the 12-bit ADC, so 12 bits carry it.
 *
 * The payload is what a half says (PKT_PAYLOAD_SIZE bytes):
 *
 *   [0]      half id (enum pkt_half)
 *   [1..27]  PKT_KEY_COUNT depths of 12 bits, two to every three bytes:
 *              byte 0   first depth, bits 0-7
 *              byte 1   first depth, bits 8-11, in its low nibble
 *                       second depth, bits 0-3, in its high nibble
 *              byte 2   second depth, bits 4-11
 *
 * A link that keeps packets apart and checks them itself, as a radio
 * does, carries the payload alone.  A byte stream does neither, so the
 * wire carries the payload in a packet (PKT_SIZE bytes):
 *
 *   [0]       PKT_SYNC
 *   [1..28]   the payload
 *   [29..30]  CRC-16 of bytes [0..28], low byte first
 *
 * CRC is CRC-16/IBM-3740 (also called CCITT-FALSE): poly 0x1021, init
 * 0xFFFF, no reflection, no final XOR, check value 0x29B1 over
 * "123456789".  It detects every error of 1, 2, or 3 flipped bits in a
 * packet, which tests/packet/ checks bit by bit.  CRC-8/SMBUS, which the
 * 15-byte Stage 3 packet used, misses 2-bit errors above 15 bytes.
 *
 * At 1 Mbaud a byte takes 10 us, so a packet is 310 us on the wire and
 * leaves 690 us of each 1 kHz period idle.
 */

#ifndef PACKET_H
#define PACKET_H

#include <stddef.h>
#include <stdint.h>

/* ---------------------------------------------------------------------
 * Constants
 * ------------------------------------------------------------------ */

#define PKT_SYNC         0xA5
#define PKT_KEY_COUNT    18
#define PKT_PAYLOAD_SIZE 28
#define PKT_SIZE         31

/* Largest depth a packet carries.  pkt_pack() sends a larger one as this. */
#define PKT_DEPTH_MAX 0x0FFF

_Static_assert(PKT_KEY_COUNT % 2 == 0, "depths are packed two to every three bytes");
_Static_assert(PKT_PAYLOAD_SIZE == 1 + 3 * (PKT_KEY_COUNT / 2),
               "PKT_PAYLOAD_SIZE must equal half id + depths");
_Static_assert(PKT_SIZE == 1 + PKT_PAYLOAD_SIZE + 2, "PKT_SIZE must equal sync + payload + CRC");

/* ---------------------------------------------------------------------
 * Types
 * ------------------------------------------------------------------ */

enum pkt_half {
    PKT_HALF_LEFT = 0,
    PKT_HALF_RIGHT = 1,
    PKT_HALVES,
};

/**
 * Decoded packet contents.
 *
 * @half   Which half sent the depths.
 * @depth  Each key's depth above its rest level in ADC counts, 0 to
 *         PKT_DEPTH_MAX, indexed by the half's own key number
 *         (enum he_scan_key).
 */
struct pkt_frame {
    enum pkt_half half;
    uint16_t depth[PKT_KEY_COUNT];
};

enum pkt_status {
    PKT_OK,
    PKT_ERR_SYNC,
    PKT_ERR_HALF,
    PKT_ERR_CRC,
};

enum pkt_parse_result {
    PKT_PARSE_PENDING,
    PKT_PARSE_FRAME,
    PKT_PARSE_REJECTED,
};

/**
 * Byte-stream parser state.  Initialise with pkt_parser_init().
 *
 * @buf  Bytes of the candidate packet, starting at a sync byte.
 * @len  Number of bytes held in buf.
 */
struct pkt_parser {
    uint8_t buf[PKT_SIZE];
    uint8_t len;
};

/* ---------------------------------------------------------------------
 * API
 * ------------------------------------------------------------------ */

/**
 * CRC-16/IBM-3740 of len bytes.
 */
uint16_t pkt_crc16(const uint8_t *data, size_t len);

/**
 * Write frame into out as a payload, without a sync byte or a CRC.
 */
void pkt_payload_pack(const struct pkt_frame *frame, uint8_t out[PKT_PAYLOAD_SIZE]);

/**
 * Decode one payload into *frame.
 *
 * Returns PKT_OK, or PKT_ERR_HALF for an unknown half id, and then leaves
 * *frame as it was.  It finds no other damage.  The link has to.
 */
enum pkt_status pkt_payload_unpack(const uint8_t in[PKT_PAYLOAD_SIZE], struct pkt_frame *frame);

/**
 * Write frame into out as a complete packet, CRC included.
 */
void pkt_pack(const struct pkt_frame *frame, uint8_t out[PKT_SIZE]);

/**
 * Validate one packet and decode it into *frame.
 *
 * *frame is written only when the result is PKT_OK.
 */
enum pkt_status pkt_unpack(const uint8_t in[PKT_SIZE], struct pkt_frame *frame);

/**
 * Reset the parser to wait for a sync byte.
 */
void pkt_parser_init(struct pkt_parser *parser);

/**
 * Feed one received byte.
 *
 * Returns PKT_PARSE_FRAME and writes *frame when the byte completes a
 * valid packet.  Returns PKT_PARSE_REJECTED when it completes a candidate
 * that fails validation; the parser then resumes from the next sync byte
 * inside the rejected candidate. A false candidate that happens to pass
 * validation (about 1 in 65536 for random bytes) is reported as a frame
 * and can consume the real packet that follows it.
 * Bytes before a sync byte are skipped and return PKT_PARSE_PENDING.
 */
enum pkt_parse_result pkt_parser_feed(struct pkt_parser *parser, uint8_t byte,
                                      struct pkt_frame *frame);

#endif /* PACKET_H */
