/*
 * Central role: connects at the 1 ms LLPM interval and measures the link.
 * `run` counts the peripheral's 1 kHz stream and the connection events that
 * carried it, `latency` times round trips through Nordic's latency service,
 * `interval` switches the connection interval, and `chmap` picks the data
 * channels. `adaptive` changes the map during one stream window.
 */

#include "channels.h"
#include "stage6.h"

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
#define GAP_BUCKETS            10
#define MAP_PERIOD_MS          1000
#define MAP_SETTLE_MS          25
#define MAP_LOG                16
#define MISS_LOG               48
#define PING_DEFAULT           100
#define PING_MAX               10000
#define PING_TIMEOUT_MS        500
#define PING_SPACING_MS        10
#define PARAM_UPDATE_TIMEOUT_S 5

/*
 * One `run`. The stream fields count notifications with seq below expected.
 * The event fields come from the controller's report of each connection event
 * between the first and the last counted notification. An event is missed when
 * the central heard nothing in it or what it heard failed its CRC. The misses
 * are also counted per data channel, and miss_at holds the first MISS_LOG of
 * them as event numbers from the window's start: interference shows as bad
 * channels or as a rhythm.
 */
struct run {
    uint32_t expected;
    uint32_t received;
    uint32_t stray;
    uint32_t src_dropped;
    uint32_t next_seq;
    int64_t first_rx_us;
    int64_t last_rx_us;
    uint32_t max_gap_us;
    uint32_t gap_ms[GAP_BUCKETS];
    uint32_t reports;
    uint32_t events;
    uint16_t last_event;
    int64_t first_event_us;
    int64_t last_event_us;
    uint32_t crc_ok;
    uint32_t crc_err;
    uint32_t nak;
    uint32_t rx_timeout;
    uint32_t channel_events[STAGE6_CHANNELS];
    uint32_t channel_missed[STAGE6_CHANNELS];
    uint32_t missed;
    uint32_t miss_at[MISS_LOG];
    bool done;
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
};

const char stage6_role_name[] = "central";

static const struct bt_le_conn_param conn_param =
        BT_LE_CONN_PARAM_INIT(INTERVAL_LLPM, INTERVAL_LLPM, 0, SUPERVISION_TIMEOUT);

static struct bt_latency_client latency_client;
static struct bt_gatt_subscribe_params stream_sub;
static bool ready;
static int discovery_err;

static struct run run;
static struct k_spinlock sample_lock;
static uint64_t channel_mask = STAGE6_ALL_CHANNELS;
static int64_t next_map_us;
static atomic_t run_active;
static atomic_t run_disconnected;
static K_SEM_DEFINE(run_done, 0, 1);

static K_SEM_DEFINE(unsubscribed, 0, 1);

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

static uint16_t updated_interval;
static K_SEM_DEFINE(param_updated, 0, 1);

static int64_t now_us(void)
{
    return k_ticks_to_us_floor64(k_uptime_ticks());
}

static void run_finish(void)
{
    run.done = true;
    k_sem_give(&run_done);
}

static void run_count(const struct stage6_packet *pkt)
{
    int64_t now = now_us();

    if (run.received > 0) {
        uint32_t gap_us = (uint32_t)(now - run.last_rx_us);

        run.max_gap_us = MAX(run.max_gap_us, gap_us);
        run.gap_ms[MIN((gap_us + 500) / 1000, GAP_BUCKETS - 1)]++;
    } else {
        run.first_rx_us = now;
    }
    run.last_rx_us = now;
    run.received++;
    run.next_seq = pkt->seq + 1;
}

/*
 * The window is the ticks with seq below expected. It closes at its last tick,
 * or at the first later one when that last tick was dropped. dropped is the
 * peripheral's own count of unsent ticks up to the closing packet.
 */
static uint8_t on_stream(struct bt_conn *conn, struct bt_gatt_subscribe_params *params,
                         const void *data, uint16_t len)
{
    struct stage6_packet pkt;

    ARG_UNUSED(conn);
    ARG_UNUSED(params);
    if (data == NULL) {
        k_sem_give(&unsubscribed);
        return BT_GATT_ITER_STOP;
    }
    if (!atomic_get(&run_active) || run.done) {
        return BT_GATT_ITER_CONTINUE;
    }
    if (len != sizeof(pkt)) {
        run.stray++;
        return BT_GATT_ITER_CONTINUE;
    }
    memcpy(&pkt, data, sizeof(pkt));
    if (pkt.seq < run.next_seq) {
        run.stray++;
        return BT_GATT_ITER_CONTINUE;
    }
    if (pkt.seq < run.expected) {
        run_count(&pkt);
    }
    if (pkt.seq >= run.expected - 1) {
        run.src_dropped = pkt.dropped;
        run_finish();
    }
    return BT_GATT_ITER_CONTINUE;
}

static void run_count_event(const sdc_hci_subevent_vs_qos_conn_event_report_t *evt)
{
    int64_t now = now_us();

    if (run.reports > 0) {
        run.events += (uint16_t)(evt->event_counter - run.last_event);
    } else {
        run.first_event_us = now;
    }
    run.last_event = evt->event_counter;
    run.last_event_us = now;
    run.reports++;
    run.crc_ok += evt->crc_ok_count;
    run.crc_err += evt->crc_error_count;
    run.nak += evt->nak_count;
    run.rx_timeout += evt->rx_timeout;
    if (evt->channel_index >= STAGE6_CHANNELS) {
        return;
    }
    bool missed = evt->crc_error_count > 0 || evt->rx_timeout;

    if (run.adaptive) {
        K_SPINLOCK(&sample_lock) {
            if (now >= run.sample_after_us) {
                stage6_observe(&run.sample, evt->channel_index, missed);
            }
        }
    }
    run.channel_events[evt->channel_index]++;
    if (missed) {
        run.channel_missed[evt->channel_index]++;
        if (run.missed < MISS_LOG) {
            run.miss_at[run.missed] = run.events;
        }
        run.missed++;
    }
}

static bool on_vs_evt(struct net_buf_simple *buf)
{
    if (net_buf_simple_pull_u8(buf) != SDC_HCI_SUBEVENT_VS_QOS_CONN_EVENT_REPORT) {
        return false;
    }
    if (atomic_get(&run_active) && run.received > 0 && !run.done) {
        run_count_event((const void *)buf->data);
    }
    return true;
}

static int enable_qos_conn_evt_report(void)
{
    sdc_hci_cmd_vs_qos_conn_event_report_enable_t cmd = {.enable = true};
    int err = bt_hci_register_vnd_evt_cb(on_vs_evt);

    return err != 0 ? err : hci_vs_sdc_qos_conn_event_report_enable(&cmd);
}

static int read_rssi(int8_t *rssi)
{
    struct bt_hci_cp_read_rssi *cp;
    struct net_buf *rsp = NULL;
    struct net_buf *buf;
    uint16_t handle;
    int err = bt_hci_get_conn_handle(stage6_conn, &handle);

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

static void run_print(bool timed_out, int rssi_err, int8_t rssi)
{
    if (run.adaptive) {
        for (size_t i = 0; i < MIN(run.decisions, MAP_LOG); i++) {
            printk("MAP,ms=%u,mask=%010llx,reports=%u,missed=%u,err=%d\n", run.log[i].ms,
                   run.log[i].mask, run.log[i].reports, run.log[i].missed, run.log[i].err);
        }
        printk("ADAPT,decisions=%u,changes=%u,errors=%u,restore_err=%d\n", run.decisions,
               run.changes, run.errors, run.restore_err);
    }
    printk("GAPS");
    for (size_t i = 0; i < GAP_BUCKETS; i++) {
        printk(",ms%u=%u", (unsigned int)i, run.gap_ms[i]);
    }
    printk("\nCHANNELS");
    for (size_t i = 0; i < STAGE6_CHANNELS; i++) {
        printk(",c%u=%u/%u", (unsigned int)i, run.channel_missed[i], run.channel_events[i]);
    }
    printk("\nMISSES,n=%u", run.missed);
    for (size_t i = 0; i < MIN(run.missed, MISS_LOG); i++) {
        printk(",m%u=%u", (unsigned int)i, run.miss_at[i]);
    }
    printk("\nRUN,expected=%u,received=%u,stray=%u,src_dropped=%u,rx_span_us=%u,max_gap_us=%u,"
           "reports=%u,events=%u,event_span_us=%u,crc_ok=%u,crc_err=%u,nak=%u,rx_timeout=%u,"
           "rssi_err=%d,rssi=%d,timed_out=%d,connected=%d\n",
           run.expected, run.received, run.stray, run.src_dropped,
           (uint32_t)(run.last_rx_us - run.first_rx_us), run.max_gap_us, run.reports, run.events,
           (uint32_t)(run.last_event_us - run.first_event_us), run.crc_ok, run.crc_err, run.nak,
           run.rx_timeout, rssi_err, rssi, timed_out,
           stage6_conn != NULL && !atomic_get(&run_disconnected));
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

    K_SPINLOCK(&sample_lock) {
        sample = run.sample;
        run.sample = (struct stage6_sample){0};
    }
    mask = stage6_choose(&next, &sample);
    if (mask != channel_mask) {
        err = set_channels(mask);
        if (err == 0) {
            int64_t after = now_us() + MAP_SETTLE_MS * USEC_PER_MSEC;

            K_SPINLOCK(&sample_lock) {
                run.sample = (struct stage6_sample){0};
                run.sample_after_us = after;
            }
            run.changes++;
        } else {
            run.errors++;
        }
    }
    if (err == 0) {
        *policy = next;
    }
    if (run.decisions < MAP_LOG) {
        size_t i = run.decisions;

        run.log[i].ms = elapsed_ms;
        run.log[i].mask = mask;
        run.log[i].err = err;
        for (size_t c = 0; c < STAGE6_CHANNELS; c++) {
            run.log[i].reports += sample.events[c];
            run.log[i].missed += sample.missed[c];
        }
    }
    run.decisions++;
}

static bool wait_for_run(uint32_t timeout_ms)
{
    struct stage6_policy policy = {0};
    int64_t start = now_us();
    int64_t deadline = start + (int64_t)timeout_ms * USEC_PER_MSEC;

    if (!run.adaptive) {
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

/*
 * Subscribing starts the peripheral's stream at seq 0 and unsubscribing stops
 * it. bt_gatt_unsubscribe() zeroes the value it was given, so each run sets it
 * again. The wait covers the window's own length plus RUN_GRACE_MS, and a
 * disconnect ends it early. The stack forbids reusing the subscription until
 * it has called on_stream() with no data, so the run ends only then. The
 * settle time after that lets the peripheral's stream thread see the stop
 * before the next run restarts it.
 */
static void cmd_run(const char *arg, bool adaptive)
{
    uint32_t n = parse_count(arg, 0, RUN_MAX_PACKETS);
    int8_t rssi = 0;
    bool timed_out;
    int rssi_err;
    int err;

    if (n == 0) {
        printk("ERR,bad count %s; use run <packets> from 1 to %d\n", arg, RUN_MAX_PACKETS);
        return;
    }
    atomic_set(&run_disconnected, 0);
    if (!ready) {
        printk("ERR,not ready: no connection with the stream discovered\n");
        return;
    }
    if (adaptive && channel_mask != STAGE6_ALL_CHANNELS) {
        printk("ERR,adaptive needs all channels; use chmap 1fffffffff\n");
        return;
    }
    memset(&run, 0, sizeof(run));
    run.adaptive = adaptive;
    run.expected = n;
    k_sem_reset(&run_done);
    k_sem_reset(&unsubscribed);
    atomic_set(&run_active, 1);
    stream_sub.value = BT_GATT_CCC_NOTIFY;
    err = bt_gatt_subscribe(stage6_conn, &stream_sub);
    if (err != 0) {
        atomic_set(&run_active, 0);
        printk("ERR,subscribe failed %d\n", err);
        return;
    }
    timed_out = wait_for_run(n * MSEC_PER_SEC / STAGE6_RATE_HZ + RUN_GRACE_MS);
    atomic_set(&run_active, 0);
    rssi_err = stage6_conn != NULL ? read_rssi(&rssi) : -ENOTCONN;
    if (stage6_conn != NULL && bt_gatt_unsubscribe(stage6_conn, &stream_sub) == 0) {
        k_sem_take(&unsubscribed, K_SECONDS(UNSUBSCRIBE_TIMEOUT_S));
        k_msleep(UNSUBSCRIBE_SETTLE_MS);
    }
    if (adaptive && channel_mask != STAGE6_ALL_CHANNELS) {
        run.restore_err = set_channels(STAGE6_ALL_CHANNELS);
        k_msleep(MAP_SETTLE_MS);
    }
    run_print(timed_out, rssi_err, rssi);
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
    if (!ready) {
        printk("ERR,not ready: no connection with the latency service discovered\n");
        return;
    }
    for (uint32_t i = 0; i < n && stage6_conn != NULL; i++) {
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
    sdc_hci_cmd_vs_conn_update_t cmd = {
            .conn_interval_us = us,
            .conn_latency = 0,
            .supervision_timeout = SUPERVISION_TIMEOUT,
    };
    uint16_t handle;
    int err;

    if (us == 0) {
        printk("ERR,bad interval %s; use interval <us>\n", arg);
        return;
    }
    err = stage6_conn != NULL ? bt_hci_get_conn_handle(stage6_conn, &handle) : -ENOTCONN;
    if (err == 0) {
        cmd.conn_handle = handle;
        k_sem_reset(&param_updated);
        err = hci_vs_sdc_conn_update(&cmd);
    }
    if (err != 0) {
        printk("ERR,interval update failed %d\n", err);
        return;
    }
    if (k_sem_take(&param_updated, K_SECONDS(PARAM_UPDATE_TIMEOUT_S)) != 0) {
        printk("ERR,no interval update within %d s\n", PARAM_UPDATE_TIMEOUT_S);
        return;
    }
    printk("INTERVAL,requested_us=%u,reported_units=0x%04x\n", us, updated_interval);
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

static void discovery_failed(struct bt_conn *conn, int err, void *context)
{
    ARG_UNUSED(conn);
    ARG_UNUSED(context);
    discovery_err = err;
}

static void discovery_not_found(struct bt_conn *conn, void *context)
{
    discovery_failed(conn, -ENOENT, context);
}

/* The stream needs its value handle to match notifications and its CCC handle to subscribe. */
static void stream_discovered(struct bt_gatt_dm *dm, void *context)
{
    const struct bt_gatt_dm_attr *chrc = bt_gatt_dm_char_by_uuid(dm, STAGE6_UUID_STREAM);
    const struct bt_gatt_dm_attr *value = bt_gatt_dm_desc_by_uuid(dm, chrc, STAGE6_UUID_STREAM);
    const struct bt_gatt_dm_attr *ccc = bt_gatt_dm_desc_by_uuid(dm, chrc, BT_UUID_GATT_CCC);

    ARG_UNUSED(context);
    if (chrc == NULL || value == NULL || ccc == NULL) {
        discovery_err = -ENOENT;
    } else {
        memset(&stream_sub, 0, sizeof(stream_sub));
        stream_sub.notify = on_stream;
        stream_sub.value = BT_GATT_CCC_NOTIFY;
        stream_sub.value_handle = value->handle;
        stream_sub.ccc_handle = ccc->handle;
        atomic_set_bit(stream_sub.flags, BT_GATT_SUBSCRIBE_FLAG_VOLATILE);
        ready = true;
    }
    bt_gatt_dm_data_release(dm);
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

    ARG_UNUSED(context);
    discovery_err = bt_latency_handles_assign(dm, &latency_client);
    bt_gatt_dm_data_release(dm);
    if (discovery_err == 0) {
        discovery_err = bt_gatt_dm_start(conn, STAGE6_UUID_SERVICE, &stream_discovery_cb, NULL);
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
    if (err == 0) {
        bt_scan_stop();
    }
}

static void disconnected(struct bt_conn *conn, uint8_t reason)
{
    ARG_UNUSED(conn);
    ARG_UNUSED(reason);
    ready = false;
    atomic_set(&run_disconnected, 1);
    k_sem_give(&run_done);
    bt_scan_start(BT_SCAN_TYPE_SCAN_PASSIVE);
}

/* The peripheral asks for encryption on connect; discovery starts once the link has it. */
static void security_changed(struct bt_conn *conn, bt_security_t level, enum bt_security_err err)
{
    ARG_UNUSED(level);
    if (err != BT_SECURITY_ERR_SUCCESS) {
        discovery_err = -EACCES;
        bt_conn_disconnect(conn, BT_HCI_ERR_PAIRING_NOT_SUPPORTED);
        return;
    }
    discovery_err = bt_gatt_dm_start(conn, BT_UUID_LATENCY, &latency_discovery_cb, NULL);
}

static void le_param_updated(struct bt_conn *conn, uint16_t interval, uint16_t latency,
                             uint16_t timeout)
{
    ARG_UNUSED(conn);
    ARG_UNUSED(latency);
    ARG_UNUSED(timeout);
    updated_interval = interval;
    k_sem_give(&param_updated);
}

BT_CONN_CB_DEFINE(central_callbacks) = {
        .connected = connected,
        .disconnected = disconnected,
        .security_changed = security_changed,
        .le_param_updated = le_param_updated,
};

/* Connects to the first advertiser that carries the latency service UUID, at the LLPM interval. */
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
    err = bt_scan_filter_add(BT_SCAN_FILTER_TYPE_UUID, BT_UUID_LATENCY);
    if (err != 0) {
        return err;
    }
    return bt_scan_filter_enable(BT_SCAN_UUID_FILTER, false);
}

int stage6_role_start(void)
{
    int err = bt_latency_client_init(&latency_client, &latency_client_cb);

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
    if (strcmp(name, "run") == 0) {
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
    printk(",ready=%d,discovery_err=%d", ready, discovery_err);
}
