/*
 * Radio link -- the peripheral's end: advertises and sends.
 *
 * link_send() runs in the scan thread.  The callbacks run in Bluetooth and
 * system work queue threads, which preempt it, so every flow call runs
 * under one spinlock.  Only link_send() adds a frame.  The threads that
 * preempt it run until they are done, because the stack never waits for a
 * buffer in them, so frames reach the radio in the order they were scanned.
 */

#include "flow.h"
#include "link.h"
#include "link_radio.h"
#include "link_test.h"
#include "packet.h"

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gap.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <stdbool.h>
#include <stdint.h>

BUILD_ASSERT(IS_ENABLED(CONFIG_BT_ATT_SENT_CB_AFTER_TX),
             "flow.h counts a frame as in flight until the other half acknowledges it.");
BUILD_ASSERT(CONFIG_BT_ATT_TX_COUNT >
                     (IS_ENABLED(CONFIG_LINK_TEST) ? LINK_TEST_IN_FLIGHT_MAX : FLOW_IN_FLIGHT_MAX),
             "The scan thread would wait for a buffer that only an acknowledgement frees.");
BUILD_ASSERT(!IS_ENABLED(CONFIG_BT_GAP_AUTO_UPDATE_CONN_PARAMS),
             "The peripheral would ask the central to leave the 1 ms interval.");
BUILD_ASSERT(!IS_ENABLED(CONFIG_BT_SETTINGS_CCC_STORE_ON_WRITE),
             "A flash write would hold up the reports of acknowledgements while keys are sent.");

#define DEPTHS_ATTR 2 /* the value of the only characteristic below */

static const struct bt_uuid_128 service_uuid = BT_UUID_INIT_128(LINK_RADIO_SERVICE(LINK_HALF_OWN));
static const struct bt_uuid_128 depths_uuid = BT_UUID_INIT_128(LINK_RADIO_DEPTHS);

BT_GATT_SERVICE_DEFINE(depth_service, BT_GATT_PRIMARY_SERVICE(&service_uuid),
                       BT_GATT_CHARACTERISTIC(&depths_uuid.uuid, BT_GATT_CHRC_NOTIFY,
                                              BT_GATT_PERM_READ_ENCRYPT, NULL, NULL, NULL),
                       BT_GATT_CCC(NULL, BT_GATT_PERM_READ_ENCRYPT | BT_GATT_PERM_WRITE_ENCRYPT));

/* Flags, and the service a central looks for. */
static const struct bt_data advertised[] = {
        BT_DATA_BYTES(BT_DATA_FLAGS, BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR),
        BT_DATA_BYTES(BT_DATA_UUID128_ALL, LINK_RADIO_SERVICE(LINK_HALF_OWN)),
};

static struct flow_tx flow;
static struct k_spinlock flow_lock;

/* Set while a connection has room for a whole payload in one notification. */
static atomic_t open;

/* What a test of the link has handed to the stack, and what the stack refused of it. */
static uint32_t test_sent;
static uint16_t test_refused;

/* ---------------------------------------------------------------------
 * Search
 * ------------------------------------------------------------------ */

int link_radio_end_seek(const bt_addr_le_t *partner)
{
    if (partner != NULL) {
        return bt_le_adv_start(BT_LE_ADV_PARAM(BT_LE_ADV_OPT_CONN | BT_LE_ADV_OPT_DIR_MODE_LOW_DUTY,
                                               BT_GAP_ADV_FAST_INT_MIN_1, BT_GAP_ADV_FAST_INT_MAX_1,
                                               partner),
                               NULL, 0, NULL, 0);
    }
    return bt_le_adv_start(BT_LE_ADV_CONN_FAST_1, advertised, ARRAY_SIZE(advertised), NULL, 0);
}

/* ---------------------------------------------------------------------
 * Send
 * ------------------------------------------------------------------ */

static void send_newest(void);

static void frame_left_the_radio(void)
{
    K_SPINLOCK(&flow_lock) {
        flow_tx_done(&flow);
    }
}

static void on_acknowledged(struct bt_conn *conn, void *user_data)
{
    ARG_UNUSED(conn);
    ARG_UNUSED(user_data);

    frame_left_the_radio();
    send_newest();
}

/*
 * Write what the radio sends for frame, and return its size.  No other
 * frame can be taken between flow_tx_take() and this call, because only the
 * scan thread adds one and the other threads finish first.  So a test of
 * the link counts the packets in the order they were taken.
 */
static uint16_t pack(const struct pkt_frame *frame, uint8_t payload[PKT_PAYLOAD_SIZE])
{
    if (IS_ENABLED(CONFIG_LINK_TEST)) {
        return link_test_pack(frame, test_sent++, test_refused, payload);
    }
    pkt_payload_pack(frame, payload);
    return PKT_PAYLOAD_SIZE;
}

/*
 * The stack refuses a notification until the connection is encrypted and
 * the central has subscribed.  The frame is then dropped, and the next
 * scan brings another.
 */
static void send_newest(void)
{
    uint8_t payload[PKT_PAYLOAD_SIZE];
    struct bt_gatt_notify_params params = {
            .attr = &depth_service.attrs[DEPTHS_ATTR],
            .data = payload,
            .func = on_acknowledged,
    };
    struct pkt_frame frame;
    bool ready = false;

    K_SPINLOCK(&flow_lock) {
        ready = flow_tx_take(&flow, &frame);
    }
    if (!ready) {
        return;
    }
    params.len = pack(&frame, payload);
    if (bt_gatt_notify_cb(NULL, &params) != 0) {
        test_refused += IS_ENABLED(CONFIG_LINK_TEST);
        frame_left_the_radio();
    }
}

void link_send(const struct pkt_frame *frame)
{
    if (!atomic_get(&open)) {
        return;
    }
    K_SPINLOCK(&flow_lock) {
        if (IS_ENABLED(CONFIG_LINK_TEST)) {
            flow.limit = link_test_setting_of(frame)->in_flight;
        }
        flow_tx_put(&flow, frame);
    }
    send_newest();
}

/* ---------------------------------------------------------------------
 * Connection
 * ------------------------------------------------------------------ */

/*
 * A stored subscription comes back before the central has sized the
 * packets, so sending waits for that.  Only the first exchange counts,
 * because a later one would forget the frames in flight.  None is left
 * from an earlier connection: the stack reports the last of them before
 * it calls on_disconnected().
 */
static void on_mtu(struct bt_conn *conn, uint16_t tx, uint16_t rx)
{
    ARG_UNUSED(tx);
    ARG_UNUSED(rx);

    if (atomic_get(&open) || bt_gatt_get_mtu(conn) < LINK_RADIO_ATT_MTU) {
        return;
    }
    K_SPINLOCK(&flow_lock) {
        flow_tx_init(&flow);
    }
    atomic_set(&open, 1);
}

static void on_disconnected(struct bt_conn *conn, uint8_t reason)
{
    ARG_UNUSED(conn);
    ARG_UNUSED(reason);

    atomic_clear(&open);
}

BT_CONN_CB_DEFINE(peripheral_callbacks) = {
        .disconnected = on_disconnected,
};

/* The central takes every step from here. */
void link_radio_end_secured(struct bt_conn *conn)
{
    ARG_UNUSED(conn);
}

void link_radio_end_init(link_frame_cb on_frame)
{
    static struct bt_gatt_cb gatt_callbacks = {.att_mtu_updated = on_mtu};

    ARG_UNUSED(on_frame);

    bt_gatt_cb_register(&gatt_callbacks);
}
