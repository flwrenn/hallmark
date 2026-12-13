/*
 * Shared by both roles of the Stage 6 LLPM instrument: the 1 kHz stream the
 * peripheral notifies and the central counts, and what each role file gives
 * main.c.
 */

#ifndef STAGE6_H
#define STAGE6_H

#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/sys/util.h>
#include <stdbool.h>
#include <stdint.h>

#define STAGE6_RATE_HZ     1000
#define STAGE6_PERIOD_US   (USEC_PER_SEC / STAGE6_RATE_HZ)
#define STAGE6_PAYLOAD_LEN 20
#define STAGE6_PAD_BYTE    0xA5

#define STAGE6_UUID_SERVICE_VAL                                                                    \
    BT_UUID_128_ENCODE(0x48a11a00, 0x5e61, 0x4c6c, 0x9b0e, 0x6c6c706d0001)
#define STAGE6_UUID_STREAM_VAL                                                                     \
    BT_UUID_128_ENCODE(0x48a11a01, 0x5e61, 0x4c6c, 0x9b0e, 0x6c6c706d0001)
#define STAGE6_UUID_SERVICE BT_UUID_DECLARE_128(STAGE6_UUID_SERVICE_VAL)
#define STAGE6_UUID_STREAM  BT_UUID_DECLARE_128(STAGE6_UUID_STREAM_VAL)

/*
 * One stream notification. The peripheral makes one per STAGE6_PERIOD_US tick
 * and numbers it with the tick, so a tick it could not send leaves a gap in
 * seq. dropped counts the ticks before this one that were not sent. Both
 * boards are little-endian, so the struct goes on air as it is.
 */
struct stage6_packet {
    uint32_t seq;
    uint32_t dropped;
    uint8_t pad[STAGE6_PAYLOAD_LEN - 2 * sizeof(uint32_t)];
};

BUILD_ASSERT(sizeof(struct stage6_packet) == STAGE6_PAYLOAD_LEN);

/* Hold a reference across commands so a reconnect cannot reuse the slot. */
struct bt_conn *stage6_conn_ref(size_t index);

extern const char stage6_role_name[];

/* Starts scanning or advertising. Called once, after LLPM mode is enabled. */
int stage6_role_start(void);

/* Runs the role's command name with arg. Returns false when the role has no such command. */
bool stage6_role_command(const char *name, const char *arg);

/* Prints the role's ",key=value" fields of the INFO line, without a newline. */
void stage6_role_info(void);

#endif
