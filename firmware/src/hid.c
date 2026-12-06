/*
 * HID -- implementation.
 */

#include "hid.h"

#include "boot_report.h"

#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/usb/class/usbd_hid.h>
#include <zephyr/usb/usbd.h>

#include <string.h>

LOG_MODULE_REGISTER(hid, LOG_LEVEL_INF);

/*
 * The pid.codes test IDs.  They are free for a bench and must be
 * replaced before a board leaves it.
 */
#define HID_USB_VID 0x1209
#define HID_USB_PID 0x0001

/* As the board's console set-up asked for.  bMaxPower counts in 2 mA units. */
#define HID_USB_MAX_POWER_MA 250

/* Reports that wait for the host. */
#define HID_QUEUE_LEN 32

#define HID_RETRY_MS 20

/*
 * A host polls every millisecond.  One that takes this long over a report
 * was away while later reports queued up.
 */
#define HID_STALL_MS 100

#define HID_SENDER_STACK_SIZE 1024
#define HID_SENDER_PRIORITY   K_PRIO_PREEMPT(0)

static const struct device *const hid_dev = DEVICE_DT_GET_ONE(zephyr_hid_device);

BUILD_ASSERT(DT_PROP(DT_COMPAT_GET_ANY_STATUS_OKAY(zephyr_hid_device), in_report_size) ==
                     BOOT_REPORT_SIZE,
             "in-report-size of the zephyr,hid-device node must equal BOOT_REPORT_SIZE");
BUILD_ASSERT(!IS_ENABLED(CONFIG_CDC_ACM_SERIAL_INITIALIZE_AT_BOOT),
             "the board's console set-up would claim the USB device before hid_init()");

/*
 * Zephyr's boot keyboard descriptor: the BOOT_REPORT_SIZE byte input
 * report boot_report.h packs, with key usages up to 0x65, and one output
 * byte for the lock LEDs.
 */
static const uint8_t hid_report_desc[] = HID_KEYBOARD_REPORT_DESC();

USBD_DEVICE_DEFINE(hid_usbd, DEVICE_DT_GET(DT_NODELABEL(zephyr_udc0)), HID_USB_VID, HID_USB_PID);

USBD_DESC_LANG_DEFINE(hid_lang);
USBD_DESC_MANUFACTURER_DEFINE(hid_manufacturer, "Hallmark");
USBD_DESC_PRODUCT_DEFINE(hid_product, "Hallmark Keyboard");
USBD_DESC_SERIAL_NUMBER_DEFINE(hid_serial);
USBD_DESC_CONFIG_DEFINE(hid_config_desc, "Keyboard");

USBD_CONFIGURATION_DEFINE(hid_config, 0, HID_USB_MAX_POWER_MA / 2, &hid_config_desc);

K_MSGQ_DEFINE(hid_queue, BOOT_REPORT_SIZE, HID_QUEUE_LEN, 1);

UDC_STATIC_BUF_DEFINE(hid_tx_report, BOOT_REPORT_SIZE);

/* The last report the host took, for its Get Report request. */
static uint8_t hid_host_report[BOOT_REPORT_SIZE];
static struct k_spinlock hid_host_report_lock;

/* ---------------------------------------------------------------------
 * Requests from the host.  Each runs on the USB stack's thread.
 * ------------------------------------------------------------------ */

static int on_get_report(const struct device *dev, const uint8_t type, const uint8_t id,
                         const uint16_t len, uint8_t *const buf)
{
    ARG_UNUSED(dev);
    ARG_UNUSED(id);

    if (type != HID_REPORT_TYPE_INPUT || len < BOOT_REPORT_SIZE) {
        return -ENOTSUP;
    }
    K_SPINLOCK(&hid_host_report_lock) {
        memcpy(buf, hid_host_report, BOOT_REPORT_SIZE);
    }
    return BOOT_REPORT_SIZE;
}

/*
 * The only report a host sets is the lock LED byte.  The board has no
 * lock LEDs, so the byte is accepted and dropped.
 */
static int on_set_report(const struct device *dev, const uint8_t type, const uint8_t id,
                         const uint16_t len, const uint8_t *const buf)
{
    ARG_UNUSED(dev);
    ARG_UNUSED(id);
    ARG_UNUSED(len);
    ARG_UNUSED(buf);

    return type == HID_REPORT_TYPE_OUTPUT ? 0 : -ENOTSUP;
}

/*
 * Accepted so the host's request does not stall.  No report is repeated
 * while the keys stay as they are.
 */
static void on_set_idle(const struct device *dev, const uint8_t id, const uint32_t duration)
{
    ARG_UNUSED(dev);
    ARG_UNUSED(id);
    ARG_UNUSED(duration);
}

/*
 * The protocol changes nothing.  The input report has the boot layout
 * in report protocol too.
 */
static void on_set_protocol(const struct device *dev, const uint8_t proto)
{
    ARG_UNUSED(dev);
    ARG_UNUSED(proto);
}

static const struct hid_device_ops hid_ops = {
        .get_report = on_get_report,
        .set_report = on_set_report,
        .set_idle = on_set_idle,
        .set_protocol = on_set_protocol,
};

/* ---------------------------------------------------------------------
 * Sender thread
 * ------------------------------------------------------------------ */

/*
 * Hands hid_tx_report to the host and waits until the host has taken it.
 * The USB stack refuses the report at once while the keyboard is not
 * configured or the bus is suspended.
 *
 * Returns false when the host did not take it, or took HID_STALL_MS over
 * it.  The reports that queued up behind a stall were typed at a host
 * that was away, so they are dropped down to the newest, which is left
 * in hid_tx_report as the state still to send.  The stalled report
 * itself cannot be taken back, and the host receives it late.
 */
static bool deliver(void)
{
    int64_t start_ms = k_uptime_get();

    if (hid_device_submit_report(hid_dev, BOOT_REPORT_SIZE, hid_tx_report) != 0) {
        return false;
    }
    K_SPINLOCK(&hid_host_report_lock) {
        memcpy(hid_host_report, hid_tx_report, BOOT_REPORT_SIZE);
    }
    if (k_uptime_delta(&start_ms) <= HID_STALL_MS) {
        return true;
    }
    while (k_msgq_get(&hid_queue, hid_tx_report, K_NO_WAIT) == 0) {
    }
    return false;
}

/*
 * Sends the queue in order.  After a report the host missed, the wait
 * for the next one times out every HID_RETRY_MS.  A timeout leaves
 * hid_tx_report as it was, so the missed report is offered again, and a
 * newer report replaces it.  Either way the host next receives the
 * newest state it has not seen.
 */
static void sender(void *p1, void *p2, void *p3)
{
    bool missed = false;

    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    for (;;) {
        k_msgq_get(&hid_queue, hid_tx_report, missed ? K_MSEC(HID_RETRY_MS) : K_FOREVER);
        missed = !deliver();
    }
}

K_THREAD_DEFINE(hid_sender, HID_SENDER_STACK_SIZE, sender, NULL, NULL, NULL, HID_SENDER_PRIORITY, 0,
                0);

/* ---------------------------------------------------------------------
 * API
 * ------------------------------------------------------------------ */

static int add_descriptors(void)
{
    int err = usbd_add_descriptor(&hid_usbd, &hid_lang);

    if (err == 0) {
        err = usbd_add_descriptor(&hid_usbd, &hid_manufacturer);
    }
    if (err == 0) {
        err = usbd_add_descriptor(&hid_usbd, &hid_product);
    }
    if (err == 0) {
        err = usbd_add_descriptor(&hid_usbd, &hid_serial);
    }
    return err;
}

/*
 * One full-speed configuration with every class instance in the
 * devicetree.  A CDC ACM UART spans two interfaces joined by an
 * interface association, which the device announces with the
 * miscellaneous class triple.
 */
static int add_configuration(void)
{
    const bool cdc_acm = IS_ENABLED(CONFIG_USBD_CDC_ACM_CLASS);
    int err = usbd_add_configuration(&hid_usbd, USBD_SPEED_FS, &hid_config);

    if (err == 0) {
        err = usbd_register_all_classes(&hid_usbd, USBD_SPEED_FS, 1, NULL);
    }
    if (err == 0) {
        err = usbd_device_set_code_triple(&hid_usbd, USBD_SPEED_FS,
                                          cdc_acm ? USB_BCC_MISCELLANEOUS : 0, cdc_acm ? 0x02 : 0,
                                          cdc_acm ? 0x01 : 0);
    }
    return err;
}

/*
 * Console lines written before the host configures the device wait in
 * the CDC ACM UART's buffer, and only the next write sends them.  This
 * line is that write, so the boot log reaches a host that took longer
 * than the log thread's start-up delay, such as one waiting on the
 * user to allow a new accessory.
 */
static void on_usb_msg(struct usbd_context *const ctx, const struct usbd_msg *const msg)
{
    ARG_UNUSED(ctx);

    if (msg->type == USBD_MSG_CONFIGURATION && msg->status != 0) {
        LOG_INF("USB host configured the device");
    }
}

int hid_init(void)
{
    int err;

    if (!device_is_ready(hid_dev)) {
        return -ENODEV;
    }

    err = hid_device_register(hid_dev, hid_report_desc, sizeof(hid_report_desc), &hid_ops);
    if (err == 0) {
        err = add_descriptors();
    }
    if (err == 0) {
        err = add_configuration();
    }
    if (err == 0) {
        err = usbd_msg_register_cb(&hid_usbd, on_usb_msg);
    }
    if (err == 0) {
        err = usbd_init(&hid_usbd);
    }
    if (err == 0) {
        err = usbd_enable(&hid_usbd);
    }
    return err;
}

void hid_send(const struct keymap_held *held)
{
    uint8_t report[BOOT_REPORT_SIZE];
    uint8_t oldest[BOOT_REPORT_SIZE];

    boot_report_pack(held, report);
    while (k_msgq_put(&hid_queue, report, K_NO_WAIT) != 0) {
        if (k_msgq_get(&hid_queue, oldest, K_NO_WAIT) == 0) {
            LOG_WRN("report queue full, dropped the oldest report");
        }
    }
}
