/*
 * Link -- implementation over Bluetooth, the part both ends share.
 */

#include "link_radio.h"

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gap.h>
#include <zephyr/bluetooth/hci.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>
#include <bluetooth/hci_vs_sdc.h>
#include <stdbool.h>
#include <stdint.h>

LOG_MODULE_REGISTER(link_radio, LOG_LEVEL_INF);

BUILD_ASSERT(!IS_ENABLED(CONFIG_FAKE_SCAN),
             "The fake scan stands in for both halves and never starts the link. Build it without "
             "CONFIG_LINK_RADIO.");
BUILD_ASSERT(IS_ENABLED(CONFIG_BT_CTLR_SDC_LLPM) && IS_ENABLED(CONFIG_BT_CTLR_PHY_2M),
             "Only LLPM has a 1 ms connection interval, and it needs LE 2M PHY.");
BUILD_ASSERT(CONFIG_BT_BUF_ACL_TX_SIZE >= LINK_RADIO_PDU_SIZE &&
                     CONFIG_BT_CTLR_DATA_LENGTH_MAX >= LINK_RADIO_PDU_SIZE &&
                     IS_ENABLED(CONFIG_BT_AUTO_DATA_LEN_UPDATE),
             "A frame has to fit one packet on the air, or it takes two connection events.");
BUILD_ASSERT(CONFIG_BT_CTLR_DATA_LENGTH_MAX <= LINK_RADIO_PDU_SIZE,
             "The controller refuses the 1 ms interval when longer packets may use it.");
BUILD_ASSERT(IS_ENABLED(CONFIG_BT_SMP_SC_PAIR_ONLY) && CONFIG_BT_SMP_MIN_ENC_KEY_SIZE == 16 &&
                     !IS_ENABLED(CONFIG_BT_USE_DEBUG_KEYS),
             "The halves pair with LE Secure Connections and a full-size key of their own.");
BUILD_ASSERT(
        !IS_ENABLED(CONFIG_BT_PRIVACY) && !IS_ENABLED(CONFIG_BT_SIGNING),
        "CONFIG_BT_PRIVACY and CONFIG_BT_SIGNING keep two halves from ever finishing a pairing.");
BUILD_ASSERT(CONFIG_BT_MAX_PAIRED == 1 && !IS_ENABLED(CONFIG_BT_KEYS_OVERWRITE_OLDEST) &&
                     !IS_ENABLED(CONFIG_BT_SMP_ALLOW_UNAUTH_OVERWRITE),
             "A half has one partner, and no later pairing takes its place.");

/* How long a connection may take to encrypt.  A stranger that never does would hold the only one.
 */
#define SECURE_WITHIN K_SECONDS(10)

/* The pause after a connection that failed, so a half that can never succeed does not spin. */
#define RETRY_AFTER K_SECONDS(1)

static void seek(struct k_work *work);
static void give_up_waiting(struct k_work *work);

static K_WORK_DELAYABLE_DEFINE(seek_work, seek);
static K_WORK_DELAYABLE_DEFINE(secure_work, give_up_waiting);

static bt_addr_le_t partner;
static bool paired;
static bool failed;

/* ---------------------------------------------------------------------
 * Partner
 * ------------------------------------------------------------------ */

static void take_partner(const struct bt_bond_info *info, void *user_data)
{
    ARG_UNUSED(user_data);

    partner = info->addr;
    paired = true;
}

/* A half pairs once.  Without this rule an impostor could ask a paired half to start over. */
static enum bt_security_err on_pairing_request(struct bt_conn *conn,
                                               const struct bt_conn_pairing_feat *const feat)
{
    ARG_UNUSED(conn);
    ARG_UNUSED(feat);

    if (paired) {
        LOG_ERR("Refused to pair: this half already has a partner");
        return BT_SECURITY_ERR_PAIR_NOT_ALLOWED;
    }
    return BT_SECURITY_ERR_SUCCESS;
}

static int note_stored(const char *key, size_t len, settings_read_cb read_cb, void *cb_arg,
                       void *param)
{
    bool *stored = param;

    ARG_UNUSED(key);
    ARG_UNUSED(len);
    ARG_UNUSED(read_cb);
    ARG_UNUSED(cb_arg);

    *stored = true;
    return 1;
}

static bool pairing_is_stored(void)
{
    bool stored = false;

    (void)settings_load_subtree_direct("bt/keys", note_stored, &stored);
    return stored;
}

/*
 * The stack reports a pairing the same way when the flash did not take its
 * key.  Such a half would have no partner after its next power-up, and
 * would take the first device it meets, so the pairing is undone here.
 */
static void on_paired(struct bt_conn *conn, bool bonded)
{
    if (!bonded || !pairing_is_stored()) {
        link_radio_give_up(conn, "store the pairing", -EIO);
        (void)bt_unpair(BT_ID_DEFAULT, NULL);
        return;
    }
    paired = true;
    LOG_INF("Paired with the other half");
}

static const struct bt_conn_auth_cb pairing_rules = {.pairing_accept = on_pairing_request};
static struct bt_conn_auth_info_cb pairing_results = {.pairing_complete = on_paired};

/* ---------------------------------------------------------------------
 * Connection
 * ------------------------------------------------------------------ */

/*
 * The stored pairing is read again before each connection, so a half
 * looks for its partner as soon as it has one.  A paired central looks for
 * a few seconds at a time, so a console opened late still shows it looking.
 */
static void seek(struct k_work *work)
{
    int err;

    ARG_UNUSED(work);

    failed = false;
    paired = false;
    bt_foreach_bond(BT_ID_DEFAULT, take_partner, NULL);
    LOG_INF("Looking for %s", paired ? "the paired half" : "another half to pair with");
    err = link_radio_end_seek(paired ? &partner : NULL);
    if (err != 0) {
        LOG_ERR("Could not look for the other half: %d", err);
        link_radio_seek_again();
    }
}

static void disconnect(struct bt_conn *conn, void *user_data)
{
    ARG_UNUSED(user_data);

    failed = true;
    (void)bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
}

void link_radio_give_up(struct bt_conn *conn, const char *step, int err)
{
    struct bt_conn_info info;

    if (bt_conn_get_info(conn, &info) != 0 || info.state != BT_CONN_STATE_CONNECTED) {
        return;
    }
    LOG_ERR("Could not %s: %d", step, err);
    disconnect(conn, NULL);
}

void link_radio_seek_again(void)
{
    k_work_schedule(&seek_work, RETRY_AFTER);
}

static void give_up_waiting(struct k_work *work)
{
    ARG_UNUSED(work);

    LOG_ERR("The other end never encrypted the connection");
    bt_conn_foreach(BT_CONN_TYPE_LE, disconnect, NULL);
}

static void on_connected(struct bt_conn *conn, uint8_t err)
{
    if (err != 0) {
        return;
    }
    k_work_schedule(&secure_work, SECURE_WITHIN);
    if (IS_ENABLED(CONFIG_ROLE_CENTRAL)) {
        int refused = bt_conn_set_security(conn, BT_SECURITY_L2);

        if (refused != 0) {
            link_radio_give_up(conn, "encrypt the connection", refused);
        }
    }
}

/*
 * The partner always holds the key.  Another device behind its address
 * does not, and neither does a partner that was made to forget it.
 *
 * A half that pairs calls on_paired() before this.  A device can encrypt
 * the connection and then hold back a key it promised, and the stack waits
 * 30 s for it, so a connection without a finished pairing is ended here.
 */
static void on_security_changed(struct bt_conn *conn, bt_security_t level, enum bt_security_err err)
{
    if (err == BT_SECURITY_ERR_PIN_OR_KEY_MISSING) {
        LOG_ERR("Refused a half that does not hold the key of this pairing. If you made it forget, "
                "make this half forget too (CONFIG_LINK_RADIO_FORGET)");
    }
    if (err != BT_SECURITY_ERR_SUCCESS || level < BT_SECURITY_L2) {
        link_radio_give_up(conn, "encrypt the connection", err);
        return;
    }
    if (!paired) {
        link_radio_give_up(conn, "finish the pairing", -EPERM);
        return;
    }
    k_work_cancel_delayable(&secure_work);
    link_radio_end_secured(conn);
}

static void on_disconnected(struct bt_conn *conn, uint8_t reason)
{
    ARG_UNUSED(conn);

    k_work_cancel_delayable(&secure_work);
    LOG_WRN("Lost the other half: reason 0x%02x", reason);
}

/* The stack has one connection, so the search waits until it is free again. */
static void on_recycled(void)
{
    k_work_schedule(&seek_work, failed ? RETRY_AFTER : K_NO_WAIT);
}

/*
 * The controller reports an interval in units of 1.25 ms.  An LLPM
 * interval is not a multiple of that, and comes as 0x0d00 plus the
 * milliseconds.  No standard interval is above 0x0c80.
 */
static uint32_t interval_us(uint16_t interval)
{
    return (interval & 0xff00) == 0x0d00 ? (interval & 0xffU) * 1000U : interval * 1250U;
}

static void on_interval(struct bt_conn *conn, uint16_t interval, uint16_t latency, uint16_t timeout)
{
    struct bt_conn_info info;

    ARG_UNUSED(latency);
    ARG_UNUSED(timeout);

    if (bt_conn_get_info(conn, &info) != 0) {
        return;
    }
    LOG_INF("Link up: interval %u us, PHY %uM, %u bytes per packet, security level %d",
            interval_us(interval), info.le.phy->tx_phy == BT_GAP_LE_PHY_2M ? 2 : 1,
            MIN(info.le.data_len->tx_max_len, info.le.data_len->rx_max_len),
            bt_conn_get_security(conn));
}

BT_CONN_CB_DEFINE(link_callbacks) = {
        .connected = on_connected,
        .security_changed = on_security_changed,
        .disconnected = on_disconnected,
        .recycled = on_recycled,
        .le_param_updated = on_interval,
};

/* ---------------------------------------------------------------------
 * API
 * ------------------------------------------------------------------ */

static int start_bluetooth(void)
{
    const sdc_hci_cmd_vs_llpm_mode_set_t llpm = {.enable = 1};
    int err = bt_conn_auth_cb_register(&pairing_rules);

    if (err == 0) {
        err = bt_conn_auth_info_cb_register(&pairing_results);
    }
    if (err == 0) {
        err = bt_enable(NULL);
    }
    if (err == 0) {
        err = settings_load();
    }
    return err != 0 ? err : hci_vs_sdc_llpm_mode_set(&llpm);
}

/* The stack does not report a key that the flash kept, so the flash is read again. */
static int forget_partner(void)
{
    (void)bt_unpair(BT_ID_DEFAULT, NULL);
    if (pairing_is_stored()) {
        LOG_ERR("The flash still holds the pairing. The link stays off");
        return -EIO;
    }
    LOG_WRN("Pairing forgotten. The link stays off. Flash a build without "
            "CONFIG_LINK_RADIO_FORGET");
    return 0;
}

int link_init(link_frame_cb on_frame)
{
    int err = start_bluetooth();

    if (err != 0) {
        return err;
    }
    if (IS_ENABLED(CONFIG_LINK_RADIO_FORGET)) {
        return forget_partner();
    }
    if (IS_ENABLED(CONFIG_LINK_TEST)) {
        LOG_INF("Test of the link: the packets carry numbers, and nothing is typed");
    }
    link_radio_end_init(on_frame);
    k_work_schedule(&seek_work, K_NO_WAIT);
    return 0;
}
