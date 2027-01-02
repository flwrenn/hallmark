/*
 * Link Test driver -- implementation.
 *
 * The packets and the event reports both come in the Bluetooth receive
 * thread.  The connection callback comes in a cooperative thread too, and
 * none of the three waits, so they never run into each other.
 */

#include "link_test_hw.h"

#include "link_test.h"

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/hci.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net_buf.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>
#include <bluetooth/hci_vs_sdc.h>
#include <stdbool.h>

LOG_MODULE_REGISTER(link_test, LOG_LEVEL_INF);

#define CHANNELS_EVERY_WINDOWS (LINK_TEST_SETTINGS * LINK_TEST_SETTINGS)
#define SIGNAL_EVERY           K_SECONDS(5)

static struct link_test_rx rx;

static void log_signal(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(signal_work, log_signal);

/* ---------------------------------------------------------------------
 * Report
 * ------------------------------------------------------------------ */

static void log_window(const struct link_test_window *w)
{
    const struct link_test_setting *setting = &link_test_settings[w->setting];

    LOG_INF("WINDOW n=%u limit=%u size=%u scans=%u sent=%u refused=%u arrived=%u events=%u "
            "reports=%u crc=%u timeout=%u nak=%u age=%d known=%d longest=%u "
            "gaps=%u/%u/%u/%u/%u/%u/%u sum=%u",
            w->number, setting->in_flight, setting->size, w->scans, w->sent, w->refused,
            w->count.arrived, w->count.events, w->count.reports, w->count.crc, w->count.timeout,
            w->count.nak, w->age_mean_us, w->known_mean_us, w->longest_us, w->gap[0], w->gap[1],
            w->gap[2], w->gap[3], w->gap[4], w->gap[5], w->gap[6], link_test_sum(w));
}

/* One failed/events pair for each channel. */
static void log_channels(void)
{
    static char line[LINK_TEST_CHANNELS * sizeof("65535/65535,")];
    struct link_test_channels channels = link_test_take_channels(&rx);
    size_t used = 0;

    for (int i = 0; i < LINK_TEST_CHANNELS; i++) {
        used += snprintk(&line[used], sizeof(line) - used, "%s%u/%u", i == 0 ? "" : ",",
                         channels.failed[i], channels.events[i]);
    }
    LOG_INF("CHANNELS %s", line);
}

void link_test_hw_receive(const uint8_t *payload, uint16_t len)
{
    uint32_t now_us = (uint32_t)k_ticks_to_us_floor64(k_uptime_ticks());
    struct link_test_packet packet;
    struct link_test_window finished;

    if (!link_test_unpack(payload, len, &packet)) {
        LOG_ERR("A packet of %u bytes is not from this test", len);
        return;
    }
    if (!link_test_receive(&rx, &packet, now_us, &finished)) {
        return;
    }
    log_window(&finished);
    if ((finished.number + 1) % CHANNELS_EVERY_WINDOWS == 0) {
        log_channels();
    }
}

/* ---------------------------------------------------------------------
 * Connection events
 * ------------------------------------------------------------------ */

static bool on_vendor_event(struct net_buf_simple *buf)
{
    const sdc_hci_subevent_vs_qos_conn_event_report_t *report;

    if (net_buf_simple_pull_u8(buf) != SDC_HCI_SUBEVENT_VS_QOS_CONN_EVENT_REPORT) {
        return false;
    }
    report = (const void *)buf->data;
    link_test_event(&rx, &(struct link_test_event){
                                 .counter = report->event_counter,
                                 .channel = report->channel_index,
                                 .crc = report->crc_error_count > 0,
                                 .timeout = report->rx_timeout,
                                 .nak = report->nak_count > 0,
                         });
    return true;
}

/* ---------------------------------------------------------------------
 * Signal
 * ------------------------------------------------------------------ */

static void log_signal_of(struct bt_conn *conn, void *user_data)
{
    struct bt_hci_cp_read_rssi *request;
    struct net_buf *response = NULL;
    struct net_buf *buf;
    uint16_t handle;

    ARG_UNUSED(user_data);

    if (bt_hci_get_conn_handle(conn, &handle) != 0) {
        return;
    }
    buf = bt_hci_cmd_alloc(K_FOREVER);
    request = net_buf_add(buf, sizeof(*request));
    request->handle = sys_cpu_to_le16(handle);
    if (bt_hci_cmd_send_sync(BT_HCI_OP_READ_RSSI, buf, &response) != 0) {
        return;
    }
    LOG_INF("SIGNAL rssi=%d", ((const struct bt_hci_rp_read_rssi *)response->data)->rssi);
    net_buf_unref(response);
}

static void log_signal(struct k_work *work)
{
    ARG_UNUSED(work);

    bt_conn_foreach(BT_CONN_TYPE_LE, log_signal_of, NULL);
    k_work_schedule(&signal_work, SIGNAL_EVERY);
}

/* ---------------------------------------------------------------------
 * Start
 * ------------------------------------------------------------------ */

static void on_connected(struct bt_conn *conn, uint8_t err)
{
    ARG_UNUSED(conn);
    ARG_UNUSED(err);

    link_test_rx_init(&rx);
}

BT_CONN_CB_DEFINE(link_test_callbacks) = {
        .connected = on_connected,
};

void link_test_hw_init(void)
{
    const sdc_hci_cmd_vs_qos_conn_event_report_enable_t enable = {.enable = 1};
    int err = bt_hci_register_vnd_evt_cb(on_vendor_event);

    if (err == 0) {
        err = hci_vs_sdc_qos_conn_event_report_enable(&enable);
    }
    if (err != 0) {
        LOG_ERR("No reports of the connection events: %d", err);
    }
    k_work_schedule(&signal_work, SIGNAL_EVERY);
}
