/*
 * Peripheral role: advertises, hosts Nordic's latency service for the
 * central's round-trip pings, and notifies one 20-byte packet per millisecond
 * while the central is subscribed to the stream characteristic.
 */

#include "stage6.h"

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/printk.h>
#include <bluetooth/services/latency.h>
#include <string.h>

/*
 * LLPM carries one packet per connection event, and the link layer learns that
 * a packet arrived only from the central's next event. The stack reports a
 * packet here once the controller has it, not once it is acknowledged
 * (CONFIG_BT_ATT_SENT_CB_AFTER_TX is off). So up to three packets wait here
 * and three more in the controller. Beyond that the tick is dropped, so a
 * packet arrives at most about 6 ms old instead of queueing without bound.
 */
#define MAX_UNACKED       3
#define STREAM_STACK_SIZE 1024
#define STREAM_PRIORITY   K_PRIO_PREEMPT(0)

const char stage6_role_name[] = "peripheral";

static struct bt_latency latency;
static atomic_t streaming;
static atomic_t unacked;
static struct stage6_packet packet;
static K_SEM_DEFINE(stream_start, 0, 1);

static const struct bt_data ad[] = {
        BT_DATA_BYTES(BT_DATA_FLAGS, (BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR)),
        BT_DATA_BYTES(BT_DATA_UUID128_ALL, BT_UUID_LATENCY_VAL),
};

static const struct bt_data sd[] = {
        BT_DATA(BT_DATA_NAME_COMPLETE, CONFIG_BT_DEVICE_NAME, sizeof(CONFIG_BT_DEVICE_NAME) - 1),
};

static void stream_ccc_changed(const struct bt_gatt_attr *attr, uint16_t value)
{
    ARG_UNUSED(attr);
    atomic_set(&streaming, value == BT_GATT_CCC_NOTIFY);
    if (value == BT_GATT_CCC_NOTIFY) {
        k_sem_give(&stream_start);
    }
}

BT_GATT_SERVICE_DEFINE(stream_svc, BT_GATT_PRIMARY_SERVICE(STAGE6_UUID_SERVICE),
                       BT_GATT_CHARACTERISTIC(STAGE6_UUID_STREAM, BT_GATT_CHRC_NOTIFY,
                                              BT_GATT_PERM_NONE, NULL, NULL, NULL),
                       BT_GATT_CCC(stream_ccc_changed, BT_GATT_PERM_READ | BT_GATT_PERM_WRITE));

static void packet_acked(struct bt_conn *conn, void *user_data)
{
    ARG_UNUSED(conn);
    ARG_UNUSED(user_data);
    atomic_dec(&unacked);
}

/* Queues the packet unless MAX_UNACKED earlier ones still wait for their ack. */
static bool send_packet(struct bt_conn *conn, struct bt_gatt_notify_params *params)
{
    if (atomic_get(&unacked) >= MAX_UNACKED) {
        return false;
    }
    atomic_inc(&unacked);
    if (bt_gatt_notify_cb(conn, params) != 0) {
        atomic_dec(&unacked);
        return false;
    }
    return true;
}

/*
 * Sends one packet per STAGE6_PERIOD_US on an absolute schedule from the first
 * tick, so a late wake-up delays one packet instead of shifting every later
 * one. Runs until the central unsubscribes or the link drops.
 */
static void stream_run(void)
{
    struct bt_gatt_notify_params params = {
            .attr = &stream_svc.attrs[1],
            .data = &packet,
            .len = sizeof(packet),
            .func = packet_acked,
    };
    int64_t slot_us = k_ticks_to_us_floor64(k_uptime_ticks());

    struct bt_conn *conn = stage6_conn_ref(0);
    if (conn == NULL) {
        return;
    }
    packet.seq = 0;
    packet.dropped = 0;
    while (atomic_get(&streaming)) {
        k_sleep(K_TIMEOUT_ABS_US(slot_us));
        if (!send_packet(conn, &params)) {
            packet.dropped++;
        }
        packet.seq++;
        slot_us += STAGE6_PERIOD_US;
    }
    bt_conn_unref(conn);
}

static void stream_thread(void *p1, void *p2, void *p3)
{
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);
    memset(packet.pad, STAGE6_PAD_BYTE, sizeof(packet.pad));
    for (;;) {
        k_sem_take(&stream_start, K_FOREVER);
        stream_run();
    }
}

K_THREAD_DEFINE(stream_tid, STREAM_STACK_SIZE, stream_thread, NULL, NULL, NULL, STREAM_PRIORITY, 0,
                0);

static int adv_start(void)
{
    return bt_le_adv_start(BT_LE_ADV_CONN_FAST_2, ad, ARRAY_SIZE(ad), sd, ARRAY_SIZE(sd));
}

/* The peripheral asks for encryption, as in the sample; the central's discovery waits for it. */
static void connected(struct bt_conn *conn, uint8_t err)
{
    if (err == 0) {
        atomic_set(&unacked, 0);
        bt_conn_set_security(conn, BT_SECURITY_L2);
    }
}

static void disconnected(struct bt_conn *conn, uint8_t reason)
{
    ARG_UNUSED(conn);
    ARG_UNUSED(reason);
    atomic_clear(&streaming);
}

/*
 * With one connection object, advertising can restart only once the stack has
 * released it, which is after the disconnected callback returns.
 */
static void recycled(void)
{
    adv_start();
}

BT_CONN_CB_DEFINE(peripheral_callbacks) = {
        .connected = connected,
        .disconnected = disconnected,
        .recycled = recycled,
};

int stage6_role_start(void)
{
    int err = bt_latency_init(&latency, NULL);

    return err != 0 ? err : adv_start();
}

bool stage6_role_command(const char *name, const char *arg)
{
    ARG_UNUSED(name);
    ARG_UNUSED(arg);
    return false;
}

void stage6_role_info(void)
{
    printk(",streaming=%d,ticks=%u,dropped=%u", (int)atomic_get(&streaming), packet.seq,
           packet.dropped);
}
