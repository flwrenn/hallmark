/*
 * The central requests 1 ms LLPM on one link or a pair of links.
 * `run` counts the peripheral's 1 kHz stream and the connection events that
 * carried it, `latency` times round trips through Nordic's latency service,
 * `interval` switches the connection interval, and `chmap` picks the data
 * channels. `adaptive` changes the map during one stream window.
 */

#include "channels.h"
#include "stage6.h"
#include "window.h"

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/hci.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/printk.h>
#include <bluetooth/gatt_dm.h>
#include <bluetooth/hci_vs_sdc.h>
#include <bluetooth/scan.h>
#include <bluetooth/services/latency.h>
#include <bluetooth/services/latency_client.h>
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

/* Vendor code for the 1 ms LLPM interval, in the field that normally holds 1.25 ms units. */
#define INTERVAL_LLPM          0x0D01
#define SUPERVISION_TIMEOUT    400
#define RUN_MAX_PACKETS        3600000
#define RUN_GRACE_MS           3000
#define UNSUBSCRIBE_TIMEOUT_S  35
#define UNSUBSCRIBE_SETTLE_MS  200
#define DUAL                   (CONFIG_BT_MAX_CONN == 2)
#define SETUP_INTERVAL         (DUAL ? 8 : INTERVAL_LLPM)
#define MAP_PERIOD_MS          1000
#define MAP_SETTLE_MS          25
#define MAP_LOG                16
#define PING_DEFAULT           100
#define PING_MAX               10000
#define PING_TIMEOUT_MS        500
#define PING_SPACING_MS        10
#define PARAM_UPDATE_TIMEOUT_S 5

BUILD_ASSERT(CONFIG_BT_MAX_CONN <= 2);

struct link {
    struct bt_gatt_subscribe_params stream;
    struct k_sem unsubscribed;
    struct k_sem param_updated;
    uint16_t updated_interval;
    atomic_t ready;
    atomic_t disconnected;
    int discovery_err;
};

static struct link links[CONFIG_BT_MAX_CONN];
static struct stage6_window windows[CONFIG_BT_MAX_CONN];

static struct {
    bool adaptive;
    struct stage6_sample sample;
    int64_t sample_after_us;
    uint32_t decisions;
    uint32_t changes;
    uint32_t errors;
    int restore_err;
    struct {
        uint64_t mask;
        uint32_t ms;
        uint32_t reports;
        uint32_t missed;
        int err;
    } log[MAP_LOG];
} policy_run;

const char stage6_role_name[] = "central";

static const struct bt_le_conn_param conn_param =
        BT_LE_CONN_PARAM_INIT(SETUP_INTERVAL, SETUP_INTERVAL, 0, SUPERVISION_TIMEOUT);

static struct bt_latency_client latency_client;
static struct k_spinlock run_lock;
static uint64_t channel_mask = STAGE6_ALL_CHANNELS;
static int64_t next_map_us;
static bool run_active;
static K_SEM_DEFINE(run_done, 0, 1);

/*
 * The latency client keeps a pointer to the timestamp it was given and hands
 * it back with the reply, so ping_sent must outlive the request. The client
 * refuses a new request while one is unanswered. ping_awaited is set only
 * after the client accepted a request and cleared when the command stops
 * waiting, so a late reply to an earlier request is discarded and not timed.
 * A reply needs a connection event, so none can come before the flag is set.
 */
static uint32_t ping_sent;
static uint32_t ping_rtt_us;
static atomic_t ping_awaited;
static K_SEM_DEFINE(ping_done, 0, 1);

static int64_t now_us(void)
{
    return k_ticks_to_us_floor64(k_uptime_ticks());
}

static uint8_t on_stream(struct bt_conn *conn, struct bt_gatt_subscribe_params *params,
                         const void *data, uint16_t len)
{
    struct link *link = CONTAINER_OF(params, struct link, stream);
    size_t i = link - links;
    struct stage6_packet pkt;
    bool finished = false;

    ARG_UNUSED(conn);
    if (data == NULL) {
        k_sem_give(&link->unsubscribed);
        return BT_GATT_ITER_STOP;
    }
    K_SPINLOCK(&run_lock) {
        if (run_active && !windows[i].done) {
            if (len != sizeof(pkt)) {
                windows[i].stray++;
            } else {
                memcpy(&pkt, data, sizeof(pkt));
                finished = stage6_receive(windows, ARRAY_SIZE(windows), i, pkt.seq, pkt.dropped,
                                          now_us());
            }
        }
    }
    if (finished) {
        k_sem_give(&run_done);
    }
    return BT_GATT_ITER_CONTINUE;
}

static void run_count_event(const sdc_hci_subevent_vs_qos_conn_event_report_t *evt)
{
    int64_t now = now_us();
    struct stage6_window *w =
            stage6_event(windows, ARRAY_SIZE(windows), evt->conn_handle, evt->event_counter, now);
    if (w == NULL) {
        return;
    }
    w->crc_ok += evt->crc_ok_count;
    w->crc_err += evt->crc_error_count;
    w->nak += evt->nak_count;
    w->rx_timeout += evt->rx_timeout;
    if (evt->channel_index >= STAGE6_CHANNELS) {
        return;
    }
    bool missed = evt->crc_error_count > 0 || evt->rx_timeout;

    if (policy_run.adaptive && now >= policy_run.sample_after_us) {
        stage6_observe(&policy_run.sample, evt->channel_index, missed);
    }
    w->channel_events[evt->channel_index]++;
    if (missed) {
        w->channel_missed[evt->channel_index]++;
        if (w->missed < MISS_LOG) {
            w->miss_at[w->missed] = w->events;
        }
        w->missed++;
    }
}

static bool on_vs_evt(struct net_buf_simple *buf)
{
    if (net_buf_simple_pull_u8(buf) != SDC_HCI_SUBEVENT_VS_QOS_CONN_EVENT_REPORT) {
        return false;
    }
    K_SPINLOCK(&run_lock) {
        if (run_active) {
            run_count_event((const void *)buf->data);
        }
    }
    return true;
}

static int enable_qos_conn_evt_report(void)
{
    sdc_hci_cmd_vs_qos_conn_event_report_enable_t cmd = {.enable = true};
    int err = bt_hci_register_vnd_evt_cb(on_vs_evt);

    return err != 0 ? err : hci_vs_sdc_qos_conn_event_report_enable(&cmd);
}

static int read_rssi(struct bt_conn *conn, int8_t *rssi)
{
    struct bt_hci_cp_read_rssi *cp;
    struct net_buf *rsp = NULL;
    struct net_buf *buf;
    uint16_t handle;
    int err = bt_hci_get_conn_handle(conn, &handle);

    if (err != 0) {
        return err;
    }
    buf = bt_hci_cmd_alloc(K_FOREVER);
    cp = net_buf_add(buf, sizeof(*cp));
    cp->handle = sys_cpu_to_le16(handle);
    err = bt_hci_cmd_send_sync(BT_HCI_OP_READ_RSSI, buf, &rsp);
    if (err != 0) {
        return err;
    }
    *rssi = ((const struct bt_hci_rp_read_rssi *)rsp->data)->rssi;
    net_buf_unref(rsp);
    return 0;
}

/*
 * Parses a whole decimal number from 1 to max. An empty arg gives fallback, and
 * a fallback of 0 makes the argument required. Returns 0 on a bad argument.
 */
static uint32_t parse_count(const char *arg, uint32_t fallback, uint32_t max)
{
    char *end;
    unsigned long value;

    if (arg[0] == '\0') {
        return fallback;
    }
    value = strtoul(arg, &end, 10);
    if (!isdigit((unsigned char)arg[0]) || *end != '\0' || value == 0 || value > max) {
        return 0;
    }
    return (uint32_t)value;
}

static void run_print(size_t index, bool timed_out, int rssi_err, int8_t rssi)
{
    const struct stage6_window *w = &windows[index];
    if (policy_run.adaptive) {
        for (size_t i = 0; i < MIN(policy_run.decisions, MAP_LOG); i++) {
            printk("MAP,ms=%u,mask=%010llx,reports=%u,missed=%u,err=%d\n", policy_run.log[i].ms,
                   policy_run.log[i].mask, policy_run.log[i].reports, policy_run.log[i].missed,
                   policy_run.log[i].err);
        }
        printk("ADAPT,decisions=%u,changes=%u,errors=%u,restore_err=%d\n", policy_run.decisions,
               policy_run.changes, policy_run.errors, policy_run.restore_err);
    }
    printk("GAPS");
    for (size_t i = 0; i < GAP_BUCKETS; i++) {
        printk(",ms%u=%u", (unsigned int)i, w->gap_ms[i]);
    }
    printk("\nCHANNELS");
    for (size_t i = 0; i < STAGE6_CHANNELS; i++) {
        printk(",c%u=%u/%u", (unsigned int)i, w->channel_missed[i], w->channel_events[i]);
    }
    printk("\nMISSES,n=%u", w->missed);
    for (size_t i = 0; i < MIN(w->missed, MISS_LOG); i++) {
        printk(",m%u=%u", (unsigned int)i, w->miss_at[i]);
    }
    printk("\nRUN,expected=%u,received=%u,stray=%u,src_dropped=%u,rx_span_us=%u,max_gap_us=%u,"
           "reports=%u,events=%u,event_span_us=%u,crc_ok=%u,crc_err=%u,nak=%u,rx_timeout=%u,"
           "rssi_err=%d,rssi=%d,timed_out=%d,connected=%d\n",
           w->expected, w->received, w->stray, w->src_dropped,
           (uint32_t)(w->last_rx_us - w->first_rx_us), w->max_gap_us, w->reports, w->events,
           (uint32_t)(w->last_event_us - w->first_event_us), w->crc_ok, w->crc_err, w->nak,
           w->rx_timeout, rssi_err, rssi, timed_out, !atomic_get(&links[index].disconnected));
}

/* LE Set Host Channel Classification requires one second between commands, even across runs. */
static int set_channels(uint64_t mask)
{
    uint8_t map[5];
    int err;

    if (mask == channel_mask) {
        return 0;
    }
    if (now_us() < next_map_us) {
        k_sleep(K_TIMEOUT_ABS_US(next_map_us));
    }
    sys_put_le40(mask, map);
    err = bt_le_set_chan_map(map);
    next_map_us = now_us() + MAP_PERIOD_MS * USEC_PER_MSEC;
    if (err == 0) {
        channel_mask = mask;
    }
    return err;
}

/* The command thread owns the policy and synchronous HCI calls. Delivery counts
 * all reports, even while the new classification propagates through the link layer. */
static void update_channels(struct stage6_policy *policy, uint32_t elapsed_ms)
{
    struct stage6_policy next = *policy;
    struct stage6_sample sample;
    uint64_t mask;
    int err = 0;

    K_SPINLOCK(&run_lock) {
        sample = policy_run.sample;
        policy_run.sample = (struct stage6_sample){0};
    }
    mask = stage6_choose(&next, &sample);
    if (mask != channel_mask) {
        err = set_channels(mask);
        if (err == 0) {
            int64_t after = now_us() + MAP_SETTLE_MS * USEC_PER_MSEC;

            K_SPINLOCK(&run_lock) {
                policy_run.sample = (struct stage6_sample){0};
                policy_run.sample_after_us = after;
            }
            policy_run.changes++;
        } else {
            policy_run.errors++;
        }
    }
    if (err == 0) {
        *policy = next;
    }
    if (policy_run.decisions < MAP_LOG) {
        size_t i = policy_run.decisions;

        policy_run.log[i].ms = elapsed_ms;
        policy_run.log[i].mask = mask;
        policy_run.log[i].err = err;
        for (size_t c = 0; c < STAGE6_CHANNELS; c++) {
            policy_run.log[i].reports += sample.events[c];
            policy_run.log[i].missed += sample.missed[c];
        }
    }
    policy_run.decisions++;
}

static bool wait_for_run(uint32_t timeout_ms)
{
    struct stage6_policy policy = {0};
    int64_t start = now_us();
    int64_t deadline = start + (int64_t)timeout_ms * USEC_PER_MSEC;

    if (!policy_run.adaptive) {
        return k_sem_take(&run_done, K_MSEC(timeout_ms)) != 0;
    }
    for (;;) {
        int64_t wake = MIN(deadline, now_us() + MAP_PERIOD_MS * USEC_PER_MSEC);

        if (k_sem_take(&run_done, K_TIMEOUT_ABS_US(wake)) == 0) {
            return false;
        }
        if (now_us() >= deadline) {
            return true;
        }
        update_channels(&policy, (now_us() - start) / USEC_PER_MSEC);
    }
}

static int update_interval(struct bt_conn *conn, uint32_t us)
{
    struct link *link = &links[bt_conn_index(conn)];
    sdc_hci_cmd_vs_conn_update_t cmd = {
            .conn_interval_us = us,
            .conn_latency = 0,
            .supervision_timeout = SUPERVISION_TIMEOUT,
    };
    uint16_t handle;
    int err = bt_hci_get_conn_handle(conn, &handle);

    if (err == 0) {
        cmd.conn_handle = handle;
        k_sem_reset(&link->param_updated);
        err = hci_vs_sdc_conn_update(&cmd);
    }
    if (err == 0) {
        err = k_sem_take(&link->param_updated, K_SECONDS(PARAM_UPDATE_TIMEOUT_S));
        if (!atomic_get(&link->ready)) {
            return -ENOTCONN;
        }
    }
    return err;
}

struct participant {
    struct bt_conn *conn;
    bt_addr_le_t addr;
    int interval_err;
    int rssi_err;
    int8_t rssi;
    bool subscribed;
};

static void cmd_run(const char *arg, bool adaptive)
{
    uint32_t n = parse_count(arg, 0, RUN_MAX_PACKETS);
    struct participant peers[CONFIG_BT_MAX_CONN] = {0};
    bool timed_out = false;
    int err = 0;

    if (n == 0 || (DUAL && n < 10000)) {
        printk("ERR,bad count %s; use %d to %d\n", arg, DUAL ? 10000 : 1, RUN_MAX_PACKETS);
        return;
    }
    if (adaptive && channel_mask != STAGE6_ALL_CHANNELS) {
        printk("ERR,adaptive needs all channels; use chmap 1fffffffff\n");
        return;
    }
    memset(windows, 0, sizeof(windows));
    memset(&policy_run, 0, sizeof(policy_run));
    policy_run.adaptive = adaptive;
    k_sem_reset(&run_done);
    for (size_t i = 0; i < ARRAY_SIZE(peers); i++) {
        struct bt_conn *conn = stage6_conn_ref(i);

        peers[i].conn = conn;
        atomic_clear(&links[i].disconnected);
        if (!conn || !atomic_get(&links[i].ready) ||
            bt_hci_get_conn_handle(conn, &windows[i].handle) != 0) {
            printk("ERR,link %u not ready\n", (unsigned)i);
            goto release;
        }
        windows[i].expected = n;
        peers[i].addr = *bt_conn_get_dst(conn);
    }
    if (DUAL) {
        for (size_t i = 0; i < ARRAY_SIZE(peers); i++) {
            peers[i].interval_err = update_interval(peers[i].conn, STAGE6_PERIOD_US);
        }
        k_msleep(500);
    }

    K_SPINLOCK(&run_lock) {
        run_active = true;
    }
    for (size_t i = 0; i < ARRAY_SIZE(peers); i++) {
        k_sem_reset(&links[i].unsubscribed);
        links[i].stream.value = BT_GATT_CCC_NOTIFY;
        err = bt_gatt_subscribe(peers[i].conn, &links[i].stream);
        if (err != 0) {
            break;
        }
        peers[i].subscribed = true;
    }
    if (err == 0) {
        timed_out = wait_for_run(n * MSEC_PER_SEC / STAGE6_RATE_HZ + RUN_GRACE_MS);
    }
    K_SPINLOCK(&run_lock) {
        run_active = false;
    }
    for (size_t i = 0; i < ARRAY_SIZE(peers); i++) {
        struct participant *p = &peers[i];
        if (!p->subscribed) {
            continue;
        }
        p->rssi_err = read_rssi(p->conn, &p->rssi);
        if (bt_gatt_unsubscribe(p->conn, &links[i].stream) != 0 ||
            k_sem_take(&links[i].unsubscribed, K_SECONDS(UNSUBSCRIBE_TIMEOUT_S)) != 0) {
            /* The stack may still own the subscription. Retire this link before reuse. */
            atomic_clear(&links[i].ready);
            atomic_set(&links[i].disconnected, 1);
            bt_conn_disconnect(p->conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
        }
    }
    /* The peripheral thread must see the stop before another CCC write. */
    k_msleep(UNSUBSCRIBE_SETTLE_MS);
    if (err != 0) {
        printk("ERR,subscribe failed %d\n", err);
        goto release;
    }
    if (adaptive && channel_mask != STAGE6_ALL_CHANNELS) {
        policy_run.restore_err = set_channels(STAGE6_ALL_CHANNELS);
        k_msleep(MAP_SETTLE_MS);
    }
    for (size_t i = 0; i < ARRAY_SIZE(peers); i++) {
        if (DUAL) {
            char addr[BT_ADDR_LE_STR_LEN];
            bt_addr_le_to_str(&peers[i].addr, addr, sizeof(addr));
            printk("LINK,peer=%s,handle=%u,interval_err=%d,start_seq=%u,finished=%d\n", addr,
                   windows[i].handle, peers[i].interval_err, windows[i].start_seq, windows[i].done);
        }
        run_print(i, timed_out, peers[i].rssi_err, peers[i].rssi);
    }
release:
    for (size_t i = 0; i < ARRAY_SIZE(peers); i++) {
        if (peers[i].conn != NULL) {
            bt_conn_unref(peers[i].conn);
        }
    }
}

static void on_latency_response(const void *buf, uint16_t len)
{
    ARG_UNUSED(buf);
    if (atomic_get(&ping_awaited) && len == sizeof(ping_sent)) {
        ping_rtt_us = k_cyc_to_us_floor32(k_cycle_get_32() - ping_sent);
        k_sem_give(&ping_done);
    }
}

static const struct bt_latency_client_cb latency_client_cb = {
        .latency_response = on_latency_response,
};

/*
 * One GATT write the peripheral must answer. Returns true with half the round
 * trip in us, which is the sample's definition of latency. Returns false when
 * an earlier ping is still unanswered, the write is refused, or no reply comes
 * in time.
 */
static bool ping_once(uint32_t *us)
{
    bool answered;

    ping_sent = k_cycle_get_32();
    if (bt_latency_request(&latency_client, &ping_sent, sizeof(ping_sent)) != 0) {
        return false;
    }
    k_sem_reset(&ping_done);
    atomic_set(&ping_awaited, 1);
    answered = k_sem_take(&ping_done, K_MSEC(PING_TIMEOUT_MS)) == 0;
    atomic_set(&ping_awaited, 0);
    *us = ping_rtt_us / 2;
    return answered;
}

/* The stream must be off, since pings and stream share the one packet per connection event. */
static void cmd_latency(const char *arg)
{
    uint32_t n = parse_count(arg, PING_DEFAULT, PING_MAX);
    uint32_t answered = 0;
    uint32_t min_us = UINT32_MAX;
    uint32_t max_us = 0;
    uint64_t sum_us = 0;

    if (n == 0) {
        printk("ERR,bad count %s; use latency [pings] from 1 to %d\n", arg, PING_MAX);
        return;
    }
    if (!atomic_get(&links[0].ready)) {
        printk("ERR,not ready: no connection with the latency service discovered\n");
        return;
    }
    for (uint32_t i = 0; i < n && atomic_get(&links[0].ready); i++) {
        uint32_t us;

        if (ping_once(&us)) {
            answered++;
            sum_us += us;
            min_us = MIN(min_us, us);
            max_us = MAX(max_us, us);
        }
        k_msleep(PING_SPACING_MS);
    }
    printk("LATENCY,n=%u,answered=%u,min_us=%u,mean_us=%u,max_us=%u\n", n, answered,
           answered ? min_us : 0, answered ? (uint32_t)(sum_us / answered) : 0, max_us);
}

/*
 * Asks the controller for a new interval in microseconds: 1000 to 7000 are
 * LLPM intervals and 7500 is the shortest standard one. reported_units is what
 * the controller then reports, in 1.25 ms units or as the vendor code 0x0D01.
 */
static void cmd_interval(const char *arg)
{
    uint32_t us = parse_count(arg, 0, UINT16_MAX);
    struct bt_conn *conn;
    int err;

    if (us == 0) {
        printk("ERR,bad interval %s; use interval <us>\n", arg);
        return;
    }
    conn = stage6_conn_ref(0);
    err = conn ? update_interval(conn, us) : -ENOTCONN;
    if (conn != NULL) {
        bt_conn_unref(conn);
    }
    if (err != 0) {
        printk("ERR,interval update failed %d\n", err);
        return;
    }
    printk("INTERVAL,requested_us=%u,reported_units=0x%04x\n", us, links[0].updated_interval);
}

/*
 * Sets which of the 37 data channels the link may use, as a hex mask with
 * channel 0 in the lowest bit. The link layer hops over the rest, so masking
 * the channels under a WiFi network takes its beacons out of the link.
 */
static void cmd_chmap(const char *arg)
{
    char *end;
    unsigned long long mask = strtoull(arg, &end, 16);
    int err;

    if (arg[0] == '\0' || *end != '\0' || (mask & (mask - 1)) == 0 || mask > STAGE6_ALL_CHANNELS) {
        printk("ERR,bad channel mask %s; use chmap <hex>, 1fffffffff for all 37\n", arg);
        return;
    }
    err = set_channels(mask);
    if (err != 0) {
        printk("ERR,channel map failed %d\n", err);
        return;
    }
    printk("CHMAP,mask=%010llx\n", mask);
}

/* The discovery manager is shared. Only scan for the next peer after the
 * previous discovery released it, or a failed connection was recycled. */
static atomic_t connecting;

static void scan_next(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(scan_work, scan_next);

static void schedule_scan(void)
{
    k_work_reschedule(&scan_work, K_MSEC(100));
}

static void scan_next(struct k_work *work)
{
    bool vacant = false;

    ARG_UNUSED(work);
    if (atomic_get(&connecting)) {
        return;
    }
    for (size_t i = 0; i < ARRAY_SIZE(links); i++) {
        struct bt_conn *conn = stage6_conn_ref(i);
        if (conn == NULL) {
            vacant = true;
        } else {
            bt_conn_unref(conn);
            if (!atomic_get(&links[i].ready)) {
                return;
            }
        }
    }
    if (vacant) {
        int err = bt_scan_start(BT_SCAN_TYPE_SCAN_PASSIVE);
        if (err != 0 && err != -EALREADY) {
            schedule_scan();
        }
    }
}

static void scan_error(struct bt_scan_device_info *info)
{
    ARG_UNUSED(info);
    schedule_scan();
}

static void scan_connecting(struct bt_scan_device_info *info, struct bt_conn *conn)
{
    ARG_UNUSED(info);
    ARG_UNUSED(conn);
    atomic_set(&connecting, 1);
}

BT_SCAN_CB_INIT(scan_callbacks, NULL, NULL, scan_error, scan_connecting);

static void discovery_failed(struct bt_conn *conn, int err, void *context)
{
    ARG_UNUSED(context);
    links[bt_conn_index(conn)].discovery_err = err;
    bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
}

static void discovery_not_found(struct bt_conn *conn, void *context)
{
    discovery_failed(conn, -ENOENT, context);
}

static void stream_discovered(struct bt_gatt_dm *dm, void *context)
{
    struct bt_conn *conn = bt_gatt_dm_conn_get(dm);
    struct link *link = &links[bt_conn_index(conn)];
    const struct bt_gatt_dm_attr *chrc = bt_gatt_dm_char_by_uuid(dm, STAGE6_UUID_STREAM);
    const struct bt_gatt_dm_attr *value =
            chrc ? bt_gatt_dm_desc_by_uuid(dm, chrc, STAGE6_UUID_STREAM) : NULL;
    const struct bt_gatt_dm_attr *ccc =
            chrc ? bt_gatt_dm_desc_by_uuid(dm, chrc, BT_UUID_GATT_CCC) : NULL;

    if (value == NULL || ccc == NULL) {
        bt_gatt_dm_data_release(dm);
        discovery_not_found(conn, context);
        return;
    }
    link->stream = (struct bt_gatt_subscribe_params){
            .notify = on_stream,
            .value_handle = value->handle,
            .ccc_handle = ccc->handle,
    };
    atomic_set_bit(link->stream.flags, BT_GATT_SUBSCRIBE_FLAG_VOLATILE);
    bt_gatt_dm_data_release(dm);
    link->discovery_err = 0;
    atomic_set(&link->ready, 1);
    if (DUAL) {
        k_work_reschedule(&scan_work, K_NO_WAIT);
    }
}

static const struct bt_gatt_dm_cb stream_discovery_cb = {
        .completed = stream_discovered,
        .service_not_found = discovery_not_found,
        .error_found = discovery_failed,
};

/* The discovery manager holds one service at a time, so the stream's follows the latency's. */
static void latency_discovered(struct bt_gatt_dm *dm, void *context)
{
    struct bt_conn *conn = bt_gatt_dm_conn_get(dm);

    int err = bt_latency_handles_assign(dm, &latency_client);
    bt_gatt_dm_data_release(dm);
    if (err == 0) {
        err = bt_gatt_dm_start(conn, STAGE6_UUID_SERVICE, &stream_discovery_cb, NULL);
    }
    if (err != 0) {
        discovery_failed(conn, err, context);
    }
}

static const struct bt_gatt_dm_cb latency_discovery_cb = {
        .completed = latency_discovered,
        .service_not_found = discovery_not_found,
        .error_found = discovery_failed,
};

static void connected(struct bt_conn *conn, uint8_t err)
{
    ARG_UNUSED(conn);
    ARG_UNUSED(err);
    atomic_clear(&connecting);
}

static void disconnected(struct bt_conn *conn, uint8_t reason)
{
    struct link *link = &links[bt_conn_index(conn)];

    ARG_UNUSED(reason);
    atomic_clear(&link->ready);
    atomic_set(&link->disconnected, 1);
    k_sem_give(&link->param_updated);
    k_sem_give(&run_done);
}

static void security_changed(struct bt_conn *conn, bt_security_t level, enum bt_security_err err)
{
    int rc;

    if (err != BT_SECURITY_ERR_SUCCESS || level < BT_SECURITY_L2) {
        discovery_failed(conn, -EACCES, NULL);
        return;
    }
    if (DUAL) {
        rc = bt_gatt_dm_start(conn, STAGE6_UUID_SERVICE, &stream_discovery_cb, NULL);
    } else {
        rc = bt_gatt_dm_start(conn, BT_UUID_LATENCY, &latency_discovery_cb, NULL);
    }
    if (rc != 0) {
        discovery_failed(conn, rc, NULL);
    }
}

static void le_param_updated(struct bt_conn *conn, uint16_t interval, uint16_t latency,
                             uint16_t timeout)
{
    struct link *link = &links[bt_conn_index(conn)];

    ARG_UNUSED(latency);
    ARG_UNUSED(timeout);
    link->updated_interval = interval;
    k_sem_give(&link->param_updated);
}

BT_CONN_CB_DEFINE(central_callbacks) = {
        .connected = connected,
        .disconnected = disconnected,
        .recycled = schedule_scan,
        .security_changed = security_changed,
        .le_param_updated = le_param_updated,
};

/* With two links, start at 10 ms as in the multi-link nRF Desktop dongle. */
static int scan_init(void)
{
    const struct bt_le_scan_param scan_param = {
            .type = BT_LE_SCAN_TYPE_PASSIVE,
            .options = BT_LE_SCAN_OPT_FILTER_DUPLICATE,
            .interval = 0x0010,
            .window = 0x0010,
    };
    const struct bt_scan_init_param init = {
            .connect_if_match = true,
            .scan_param = &scan_param,
            .conn_param = &conn_param,
    };
    int err;

    bt_scan_init(&init);
    bt_scan_cb_register(&scan_callbacks);
    err = bt_scan_filter_add(BT_SCAN_FILTER_TYPE_UUID, BT_UUID_LATENCY);
    if (err != 0) {
        return err;
    }
    return bt_scan_filter_enable(BT_SCAN_UUID_FILTER, false);
}

int stage6_role_start(void)
{
    int err = DUAL ? 0 : bt_latency_client_init(&latency_client, &latency_client_cb);

    for (size_t i = 0; i < ARRAY_SIZE(links); i++) {
        k_sem_init(&links[i].param_updated, 0, 1);
        k_sem_init(&links[i].unsubscribed, 0, 1);
    }

    if (err == 0) {
        err = scan_init();
    }
    if (err == 0) {
        err = enable_qos_conn_evt_report();
    }
    return err != 0 ? err : bt_scan_start(BT_SCAN_TYPE_SCAN_PASSIVE);
}

bool stage6_role_command(const char *name, const char *arg)
{
    if (DUAL) {
        if (strcmp(name, "dual") != 0) {
            return false;
        }
        cmd_run(arg, false);
    } else if (strcmp(name, "run") == 0) {
        cmd_run(arg, false);
    } else if (strcmp(name, "adaptive") == 0) {
        cmd_run(arg, true);
    } else if (strcmp(name, "latency") == 0) {
        cmd_latency(arg);
    } else if (strcmp(name, "interval") == 0) {
        cmd_interval(arg);
    } else if (strcmp(name, "chmap") == 0) {
        cmd_chmap(arg);
    } else {
        return false;
    }
    return true;
}

void stage6_role_info(void)
{
    bool ready = true;

    for (size_t i = 0; i < ARRAY_SIZE(links); i++) {
        ready = ready && atomic_get(&links[i].ready);
        printk(",%sdiscovery_err=%d", i == 0 ? "" : "second_", links[i].discovery_err);
    }
    printk(",links=%u,ready=%d", CONFIG_BT_MAX_CONN, ready);
}
