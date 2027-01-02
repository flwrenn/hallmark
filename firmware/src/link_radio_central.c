/*
 * Radio link -- the central's end: finds the peripheral and receives.
 *
 * Every callback here runs in a Bluetooth or system work queue thread.
 * Both are cooperative, so they do not preempt each other, and they do
 * preempt the scan thread.
 */

#include "flow.h"
#include "link.h"
#include "link_radio.h"
#include "link_test_hw.h"
#include "packet.h"

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gap.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/hci.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <bluetooth/hci_vs_sdc.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

LOG_MODULE_REGISTER(link_central, LOG_LEVEL_INF);

BUILD_ASSERT(!IS_ENABLED(CONFIG_BT_GATT_AUTO_UPDATE_MTU),
             "A connection sizes its packets once, and the central has to hear the result.");

/*
 * The connection starts at 10 ms, because LLPM needs LE 2M PHY and a
 * connection starts on 1M.  The link is lost after a second in which
 * nothing arrives.  Neither value is measured.
 */
#define SETUP_INTERVAL   8   /* units of 1.25 ms */
#define LINK_TIMEOUT     100 /* units of 10 ms */
#define LINK_INTERVAL_US 1000

static const uint8_t wanted_service[] = {LINK_RADIO_SERVICE(LINK_HALF_OTHER)};
static const struct bt_uuid_128 depths_uuid = BT_UUID_INIT_128(LINK_RADIO_DEPTHS);

static link_frame_cb frame_cb;
static struct flow_rx flow;
static bool subscribed;

/* ---------------------------------------------------------------------
 * Search
 * ------------------------------------------------------------------ */

static int connect_to(const bt_addr_le_t *peripheral)
{
    const struct bt_le_conn_param param =
            BT_LE_CONN_PARAM_INIT(SETUP_INTERVAL, SETUP_INTERVAL, 0, LINK_TIMEOUT);
    struct bt_conn *conn = NULL;
    int err = bt_conn_le_create(peripheral, BT_CONN_LE_CREATE_CONN, &param, &conn);

    if (err == 0) {
        bt_conn_unref(conn);
    }
    return err;
}

static bool find_service(struct bt_data *data, void *user_data)
{
    bool *found = user_data;

    if (data->type == BT_DATA_UUID128_ALL && data->data_len == sizeof(wanted_service) &&
        memcmp(data->data, wanted_service, sizeof(wanted_service)) == 0) {
        *found = true;
    }
    return !*found;
}

static void on_advertisement(const bt_addr_le_t *addr, int8_t rssi, uint8_t type,
                             struct net_buf_simple *data)
{
    bool found = false;
    int err;

    ARG_UNUSED(rssi);

    if (type != BT_GAP_ADV_TYPE_ADV_IND) {
        return;
    }
    bt_data_parse(data, find_service, &found);
    if (!found) {
        return;
    }
    err = bt_le_scan_stop();
    if (err == 0) {
        err = connect_to(addr);
    }
    if (err != 0) {
        LOG_ERR("Could not connect to the other half: %d", err);
        link_radio_seek_again();
    }
}

int link_radio_end_seek(const bt_addr_le_t *partner)
{
    if (partner != NULL) {
        return connect_to(partner);
    }
    return bt_le_scan_start(BT_LE_SCAN_PARAM(BT_LE_SCAN_TYPE_PASSIVE, BT_LE_SCAN_OPT_NONE,
                                             BT_GAP_SCAN_FAST_INTERVAL, BT_GAP_SCAN_FAST_WINDOW),
                            on_advertisement);
}

/* ---------------------------------------------------------------------
 * Set-up, one step per callback
 * ------------------------------------------------------------------ */

/*
 * The link carries frames at the set-up interval too, so a refusal is
 * logged and the link kept.  The PHY changes on its own time, and the step
 * runs from whichever of the two comes last.
 */
static void ask_for_interval_when_ready(struct bt_conn *conn)
{
    sdc_hci_cmd_vs_conn_update_t update = {
            .conn_interval_us = LINK_INTERVAL_US,
            .supervision_timeout = LINK_TIMEOUT,
    };
    struct bt_conn_info info;
    uint16_t handle;
    int err = bt_conn_get_info(conn, &info);

    if (err != 0 || !subscribed || info.le.phy->tx_phy != BT_GAP_LE_PHY_2M ||
        info.le.phy->rx_phy != BT_GAP_LE_PHY_2M) {
        return;
    }
    err = bt_hci_get_conn_handle(conn, &handle);
    if (err == 0) {
        update.conn_handle = handle;
        err = hci_vs_sdc_conn_update(&update);
    }
    if (err != 0) {
        LOG_ERR("No 1 ms interval, the link stays at 10 ms: %d", err);
    }
}

static void on_phy(struct bt_conn *conn, struct bt_conn_le_phy_info *phy)
{
    ARG_UNUSED(phy);

    ask_for_interval_when_ready(conn);
}

/*
 * No data means that the subscription has ended or could not start.  A
 * payload of another size, or of no half, is not from this link.  A test of
 * the link keeps its packets here, so nothing reaches the keymap.
 */
static uint8_t on_depths(struct bt_conn *conn, struct bt_gatt_subscribe_params *params,
                         const void *data, uint16_t len)
{
    struct pkt_frame frame;

    ARG_UNUSED(params);

    if (data == NULL) {
        link_radio_give_up(conn, "stay subscribed to the depths", -ENOENT);
        return BT_GATT_ITER_STOP;
    }
    if (IS_ENABLED(CONFIG_LINK_TEST)) {
        link_test_hw_receive(data, len);
        return BT_GATT_ITER_CONTINUE;
    }
    if (len == PKT_PAYLOAD_SIZE && pkt_payload_unpack(data, &frame) == PKT_OK &&
        flow_rx_accept(&flow, k_uptime_get_32())) {
        frame_cb(&frame);
    }
    return BT_GATT_ITER_CONTINUE;
}

static void on_subscribed(struct bt_conn *conn, uint8_t err,
                          struct bt_gatt_subscribe_params *params)
{
    ARG_UNUSED(params);

    if (err != 0) {
        link_radio_give_up(conn, "subscribe to the depths", err);
        return;
    }
    subscribed = true;
    ask_for_interval_when_ready(conn);
}

/* The subscription ends with the connection, so each one subscribes again. */
static void subscribe(struct bt_conn *conn, uint16_t value_handle)
{
    static struct bt_gatt_discover_params find_ccc;
    static struct bt_gatt_subscribe_params params;
    int err;

    params = (struct bt_gatt_subscribe_params){
            .notify = on_depths,
            .subscribe = on_subscribed,
            .value = BT_GATT_CCC_NOTIFY,
            .value_handle = value_handle,
            .ccc_handle = BT_GATT_AUTO_DISCOVER_CCC_HANDLE,
            .end_handle = BT_ATT_LAST_ATTRIBUTE_HANDLE,
            .disc_params = &find_ccc,
            .min_security = BT_SECURITY_L2,
    };
    find_ccc = (struct bt_gatt_discover_params){0};
    atomic_set_bit(params.flags, BT_GATT_SUBSCRIBE_FLAG_VOLATILE);

    err = bt_gatt_subscribe(conn, &params);
    if (err != 0) {
        link_radio_give_up(conn, "subscribe to the depths", err);
    }
}

static uint8_t on_characteristic(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                                 struct bt_gatt_discover_params *params)
{
    ARG_UNUSED(params);

    if (attr == NULL) {
        link_radio_give_up(conn, "find the depths of the other half", -ENOENT);
    } else {
        subscribe(conn, ((const struct bt_gatt_chrc *)attr->user_data)->value_handle);
    }
    return BT_GATT_ITER_STOP;
}

static void on_mtu(struct bt_conn *conn, uint8_t err, struct bt_gatt_exchange_params *exchanged)
{
    static struct bt_gatt_discover_params params;
    int refused;

    ARG_UNUSED(exchanged);

    if (err != 0 || bt_gatt_get_mtu(conn) < LINK_RADIO_ATT_MTU) {
        link_radio_give_up(conn, "size the packets", err != 0 ? err : -EMSGSIZE);
        return;
    }
    params = (struct bt_gatt_discover_params){
            .uuid = &depths_uuid.uuid,
            .func = on_characteristic,
            .start_handle = BT_ATT_FIRST_ATTRIBUTE_HANDLE,
            .end_handle = BT_ATT_LAST_ATTRIBUTE_HANDLE,
            .type = BT_GATT_DISCOVER_CHARACTERISTIC,
    };
    refused = bt_gatt_discover(conn, &params);
    if (refused != 0) {
        link_radio_give_up(conn, "find the depths of the other half", refused);
    }
}

void link_radio_end_secured(struct bt_conn *conn)
{
    static struct bt_gatt_exchange_params params = {.func = on_mtu};
    int err;

    err = bt_gatt_exchange_mtu(conn, &params);
    if (err != 0) {
        link_radio_give_up(conn, "size the packets", err);
    }
}

void link_radio_end_init(link_frame_cb on_frame)
{
    frame_cb = on_frame;
    flow_rx_init(&flow);
    if (IS_ENABLED(CONFIG_LINK_TEST)) {
        link_test_hw_init();
    }
}

static void on_disconnected(struct bt_conn *conn, uint8_t reason)
{
    ARG_UNUSED(conn);
    ARG_UNUSED(reason);

    subscribed = false;
}

BT_CONN_CB_DEFINE(central_callbacks) = {
        .le_phy_updated = on_phy,
        .disconnected = on_disconnected,
};
