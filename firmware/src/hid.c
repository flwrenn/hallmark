/*
 * HID -- implementation.
 */

#include "hid.h"

#include "boot_report.h"
#include "consumer_report.h"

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

/* States that wait for the host. */
#define HID_QUEUE_LEN 32

#define HID_RETRY_MS 20

/*
 * A host polls every millisecond.  One that has not taken a report after
 * this long is away, or does not poll that interface at all.
 */
#define HID_STALL_MS 100

#define HID_SENDER_STACK_SIZE 1024
#define HID_SENDER_PRIORITY   K_PRIO_PREEMPT(0)

/* The consumer page of the HID Usage Tables, and its Consumer Control usage. */
#define HID_CONSUMER_PAGE    0x0C
#define HID_CONSUMER_CONTROL 0x01

enum hid_iface_id {
    HID_IFACE_KEYBOARD,
    HID_IFACE_CONSUMER,
    HID_IFACE_COUNT,
};

/* The keyboard's output report: one byte of lock LEDs, as enum hid_kbd_led. */
#define HID_LED_REPORT_SIZE 1

/* The longest report of any interface. */
#define HID_REPORT_MAX BOOT_REPORT_SIZE

/* One report per interface: what the keymap held at one moment. */
struct hid_state {
    uint8_t report[HID_IFACE_COUNT][HID_REPORT_MAX];
};

/*
 * One HID interface of the USB device.
 *
 * @dev        The device of its zephyr,hid-device node.
 * @desc       Its report descriptor.
 * @desc_size  Bytes in desc.
 * @ops        The requests from the host it answers.
 * @tx         The buffer the USB stack sends its report from.
 * @size       Bytes in its report.
 * @presses    Whether going from one of its reports to another presses a
 *             key, which wakes a suspended host.
 * @taken      Given when the host takes the report in flight.
 */
struct hid_iface {
    const struct device *dev;
    const uint8_t *desc;
    uint16_t desc_size;
    const struct hid_device_ops *ops;
    uint8_t *tx;
    uint8_t size;
    bool (*presses)(const uint8_t *before, const uint8_t *after);
    struct k_sem *taken;
};

BUILD_ASSERT(DT_PROP(DT_NODELABEL(hid_keyboard), in_report_size) == BOOT_REPORT_SIZE,
             "in-report-size of the hid_keyboard node must equal BOOT_REPORT_SIZE");
BUILD_ASSERT(DT_PROP(DT_NODELABEL(hid_consumer), in_report_size) == CONSUMER_REPORT_SIZE,
             "in-report-size of the hid_consumer node must equal CONSUMER_REPORT_SIZE");
BUILD_ASSERT(CONSUMER_REPORT_SIZE <= HID_REPORT_MAX,
             "HID_REPORT_MAX must be the longest report of any interface");
BUILD_ASSERT(CONSUMER_REPORT_USAGE_MAX <= INT16_MAX,
             "a two-byte Logical Maximum is signed, so it cannot declare a higher usage");
BUILD_ASSERT(!IS_ENABLED(CONFIG_CDC_ACM_SERIAL_INITIALIZE_AT_BOOT),
             "the board's console set-up would claim the USB device before hid_init()");

/*
 * Zephyr's boot keyboard descriptor: the BOOT_REPORT_SIZE byte input
 * report boot_report.h packs, with key usages up to 0x65, and one output
 * byte for the lock LEDs.
 */
static const uint8_t hid_keyboard_desc[] = HID_KEYBOARD_REPORT_DESC();

/*
 * The CONSUMER_REPORT_SIZE byte input report consumer_report.h packs: one
 * usage of the consumer page, from 0 for none to CONSUMER_REPORT_USAGE_MAX.
 */
static const uint8_t hid_consumer_desc[] = {
        HID_USAGE_PAGE(HID_CONSUMER_PAGE),
        HID_USAGE(HID_CONSUMER_CONTROL),
        HID_COLLECTION(HID_COLLECTION_APPLICATION),
        HID_LOGICAL_MIN8(0),
        HID_LOGICAL_MAX16(CONSUMER_REPORT_USAGE_MAX & 0xFF, CONSUMER_REPORT_USAGE_MAX >> 8),
        HID_USAGE_MIN8(0),
        HID_USAGE_MAX16(CONSUMER_REPORT_USAGE_MAX & 0xFF, CONSUMER_REPORT_USAGE_MAX >> 8),
        HID_REPORT_SIZE(CONSUMER_REPORT_SIZE * 8),
        HID_REPORT_COUNT(1),
        /* HID_INPUT(Data,Ary,Abs) */
        HID_INPUT(0x00),
        HID_END_COLLECTION,
};

USBD_DEVICE_DEFINE(hid_usbd, DEVICE_DT_GET(DT_NODELABEL(zephyr_udc0)), HID_USB_VID, HID_USB_PID);

USBD_DESC_LANG_DEFINE(hid_lang);
USBD_DESC_MANUFACTURER_DEFINE(hid_manufacturer, "Hallmark");
USBD_DESC_PRODUCT_DEFINE(hid_product, "Hallmark Keyboard");
USBD_DESC_SERIAL_NUMBER_DEFINE(hid_serial);
USBD_DESC_CONFIG_DEFINE(hid_config_desc, "Keyboard");

/* Remote wakeup lets a key press wake a host that suspended the bus, if the host allows it. */
USBD_CONFIGURATION_DEFINE(hid_config, USB_SCD_REMOTE_WAKEUP, HID_USB_MAX_POWER_MA / 2,
                          &hid_config_desc);

K_MSGQ_DEFINE(hid_queue, sizeof(struct hid_state), HID_QUEUE_LEN, 1);

UDC_STATIC_BUF_DEFINE(hid_keyboard_tx, BOOT_REPORT_SIZE);
UDC_STATIC_BUF_DEFINE(hid_consumer_tx, CONSUMER_REPORT_SIZE);

K_SEM_DEFINE(hid_keyboard_taken, 0, 1);
K_SEM_DEFINE(hid_consumer_taken, 0, 1);

/* Defined below the requests they list, which look interfaces up in hid_ifaces. */
static const struct hid_device_ops hid_keyboard_ops;
static const struct hid_device_ops hid_consumer_ops;

static const struct hid_iface hid_ifaces[] = {
        [HID_IFACE_KEYBOARD] =
                {
                        .dev = DEVICE_DT_GET(DT_NODELABEL(hid_keyboard)),
                        .desc = hid_keyboard_desc,
                        .desc_size = sizeof(hid_keyboard_desc),
                        .ops = &hid_keyboard_ops,
                        .tx = hid_keyboard_tx,
                        .size = BOOT_REPORT_SIZE,
                        .presses = boot_report_presses,
                        .taken = &hid_keyboard_taken,
                },
        [HID_IFACE_CONSUMER] =
                {
                        .dev = DEVICE_DT_GET(DT_NODELABEL(hid_consumer)),
                        .desc = hid_consumer_desc,
                        .desc_size = sizeof(hid_consumer_desc),
                        .ops = &hid_consumer_ops,
                        .tx = hid_consumer_tx,
                        .size = CONSUMER_REPORT_SIZE,
                        .presses = consumer_report_presses,
                        .taken = &hid_consumer_taken,
                },
};

BUILD_ASSERT(ARRAY_SIZE(hid_ifaces) == HID_IFACE_COUNT, "hid_ifaces must list every interface");

/*
 * What the host has on one interface.  The sender thread and the USB
 * stack's thread share it, under hid_lock.
 *
 * @report     The last report the host took.  It also answers the host's
 *             Get Report request.
 * @in_flight  A report is with the USB stack that the host has not
 *             taken yet.
 * @ready      The host has the interface configured.
 * @idle_ms    The idle rate the host set: while the keys stay as they
 *             are, the host gets the report again after this long.  0
 *             for never.
 * @idle_from_ms  Uptime when the current idle period started: when
 *             the host took the last report, or when the USB stack
 *             refused one while the bus was not suspended.
 */
struct hid_host {
    uint8_t report[HID_REPORT_MAX];
    bool in_flight;
    bool ready;
    uint32_t idle_ms;
    int64_t idle_from_ms;
};

static struct hid_host hid_hosts[HID_IFACE_COUNT];
static struct k_spinlock hid_lock;

/* The lock LEDs the host last set on the keyboard, for hid_lock_leds(). */
static atomic_t hid_leds;

/*
 * Given whenever the sender may have something new to do: a state
 * queued, an idle rate set, an interface configured, a report taken, or
 * the bus resumed.
 */
K_SEM_DEFINE(hid_work, 0, 1);

/* ---------------------------------------------------------------------
 * Requests from the host.  Each runs on the USB stack's thread.
 * ------------------------------------------------------------------ */

static enum hid_iface_id iface_of(const struct device *dev)
{
    return dev == hid_ifaces[HID_IFACE_CONSUMER].dev ? HID_IFACE_CONSUMER : HID_IFACE_KEYBOARD;
}

static int on_get_report(const struct device *dev, const uint8_t type, const uint8_t id,
                         const uint16_t len, uint8_t *const buf)
{
    const enum hid_iface_id iface_id = iface_of(dev);
    const uint8_t size = hid_ifaces[iface_id].size;

    ARG_UNUSED(id);

    if (type != HID_REPORT_TYPE_INPUT || len < size) {
        return -ENOTSUP;
    }
    K_SPINLOCK(&hid_lock) {
        memcpy(buf, hid_hosts[iface_id].report, size);
    }
    return size;
}

/*
 * The only report a host sets is the keyboard's output report, the lock
 * LED byte, which has the same layout in boot and report protocol.  It
 * has no report ID, so a request that names one, or that is not one
 * byte long, is not that report.
 */
static int on_set_report(const struct device *dev, const uint8_t type, const uint8_t id,
                         const uint16_t len, const uint8_t *const buf)
{
    ARG_UNUSED(dev);

    if (type != HID_REPORT_TYPE_OUTPUT || id != 0 || len != HID_LED_REPORT_SIZE) {
        return -ENOTSUP;
    }
    atomic_set(&hid_leds, buf[0]);
    return 0;
}

/* The host configured the interface of dev, or stopped using it. */
static void on_iface_ready(const struct device *dev, const bool ready)
{
    const enum hid_iface_id id = iface_of(dev);

    K_SPINLOCK(&hid_lock) {
        hid_hosts[id].ready = ready;
    }
    k_sem_give(&hid_work);
}

/*
 * A host that stops using the keyboard, by a bus reset or by leaving its
 * configuration, takes its lock state with it.
 */
static void on_keyboard_ready(const struct device *dev, const bool ready)
{
    on_iface_ready(dev, ready);
    if (!ready) {
        atomic_clear(&hid_leds);
    }
}

/*
 * Neither interface has report IDs, so the host sets the rate of id 0,
 * in milliseconds.  The USB stack keeps that rate too, and answers the
 * host's Get Idle request with it.  The new rate counts from the last
 * report at once, even in the last 4 ms of a period, where HID 1.11 lets
 * that period finish first.
 */
static void on_set_idle(const struct device *dev, const uint8_t id, const uint32_t duration)
{
    const enum hid_iface_id iface_id = iface_of(dev);

    if (id != 0) {
        return;
    }
    K_SPINLOCK(&hid_lock) {
        hid_hosts[iface_id].idle_ms = duration;
    }
    k_sem_give(&hid_work);
}

/*
 * The protocol changes nothing.  The keyboard's input report has the
 * boot layout in report protocol too.
 */
static void on_set_protocol(const struct device *dev, const uint8_t proto)
{
    ARG_UNUSED(dev);
    ARG_UNUSED(proto);
}

/*
 * The host took the report in flight on the interface of dev, which
 * starts an idle period there.  A bus reset that cancels the report ends
 * here too.
 *
 * The semaphore is given after the lock is released.  That is safe only
 * because the USB stack's thread is cooperative: the sender cannot run
 * between the two, submit the next report, and take this give for it.
 * hid_work is given too, for a sender that stopped waiting on taken and
 * sleeps until a retry while the next idle period may end sooner.
 */
static void on_report_done(const struct device *dev, const uint8_t *const report)
{
    const enum hid_iface_id id = iface_of(dev);
    const int64_t now = k_uptime_get();

    K_SPINLOCK(&hid_lock) {
        memcpy(hid_hosts[id].report, report, hid_ifaces[id].size);
        hid_hosts[id].in_flight = false;
        hid_hosts[id].idle_from_ms = now;
    }
    k_sem_give(hid_ifaces[id].taken);
    k_sem_give(&hid_work);
}

static const struct hid_device_ops hid_keyboard_ops = {
        .iface_ready = on_keyboard_ready,
        .get_report = on_get_report,
        .set_report = on_set_report,
        .set_idle = on_set_idle,
        .set_protocol = on_set_protocol,
        .input_report_done = on_report_done,
};

/*
 * No set_report, because the interface has no output report, and no
 * set_protocol, because it is not a boot interface.
 */
static const struct hid_device_ops hid_consumer_ops = {
        .iface_ready = on_iface_ready,
        .get_report = on_get_report,
        .set_idle = on_set_idle,
        .input_report_done = on_report_done,
};

/* ---------------------------------------------------------------------
 * Sender thread
 * ------------------------------------------------------------------ */

/* What an interface still needs before its host has the report wanted there. */
enum hid_need {
    HID_NEED_NOTHING, /* The host took that report last */
    HID_NEED_SUBMIT,  /* The host took another report last, or its idle period is over */
    HID_NEED_WAIT,    /* An earlier report is in flight, and it cannot be taken back */
};

/*
 * Whether the host of *host wants its report repeated: it set an idle
 * rate on an interface it has configured, and no report is in flight
 * there.  Call under hid_lock.
 */
static bool repeats(const struct hid_host *host)
{
    return host->ready && host->idle_ms != 0 && !host->in_flight;
}

/* Uptime when the next idle period of *host ends.  Call under hid_lock, while repeats(host). */
static int64_t repeat_due_ms(const struct hid_host *host)
{
    return host->idle_from_ms + host->idle_ms;
}

/*
 * What interface id needs before its host has the report of *want.  No
 * repeat is due while the bus is suspended, so a repeat that falls due
 * then goes out once the bus resumes.  The bus is read here, for each
 * interface, because a stall on the interface before can last 100 ms.
 */
static enum hid_need need_of(enum hid_iface_id id, const struct hid_state *want)
{
    const bool asleep = usbd_is_suspended(&hid_usbd);
    const int64_t now = k_uptime_get();
    enum hid_need need = HID_NEED_NOTHING;

    K_SPINLOCK(&hid_lock) {
        const struct hid_host *host = &hid_hosts[id];

        if (host->in_flight) {
            need = HID_NEED_WAIT;
        } else if (memcmp(want->report[id], host->report, hid_ifaces[id].size) != 0) {
            need = HID_NEED_SUBMIT;
        } else if (!asleep && repeats(host) && now >= repeat_due_ms(host)) {
            need = HID_NEED_SUBMIT;
        }
    }
    return need;
}

/*
 * Whether going from state *before to state *after presses a key, on
 * any interface.  Both are states of the queue, not what the host has:
 * the host's reports stand still while it sleeps, so a key it took down
 * before it suspended the bus, then released, would not count as
 * pressed again.
 */
static bool presses(const struct hid_state *before, const struct hid_state *after)
{
    bool pressed = false;

    for (enum hid_iface_id id = 0; id < HID_IFACE_COUNT && !pressed; id++) {
        pressed = hid_ifaces[id].presses(before->report[id], after->report[id]);
    }
    return pressed;
}

static void begin_flight(enum hid_iface_id id)
{
    K_SPINLOCK(&hid_lock) {
        hid_hosts[id].in_flight = true;
    }
}

/*
 * Takes back a refused report on interface id.  restart_idle starts a new
 * idle period there.
 */
static void end_flight(enum hid_iface_id id, bool restart_idle)
{
    const int64_t now = k_uptime_get();

    K_SPINLOCK(&hid_lock) {
        hid_hosts[id].in_flight = false;
        if (restart_idle) {
            hid_hosts[id].idle_from_ms = now;
        }
    }
}

/*
 * Hands the report of *want for interface id to the USB stack and waits
 * up to HID_STALL_MS for the host to take it.  Call only while no report
 * is in flight there.  The USB stack refuses the report at once while
 * the device is not configured or the bus is suspended.
 *
 * Returns false when the report was refused, or when the host has not
 * taken it yet.  It then stays in flight, and the host receives it when
 * it next polls the interface.  A report refused with -EPERM, which the
 * USB stack returns while the bus is suspended, leaves the idle period
 * as it was, so a repeat due during the suspend goes out on the resume.
 * Any other refusal starts an idle period, so a refused repeat is not
 * tried again at once.
 */
static bool submit(enum hid_iface_id id, const struct hid_state *want)
{
    const struct hid_iface *iface = &hid_ifaces[id];
    int err;

    memcpy(iface->tx, want->report[id], iface->size);
    k_sem_reset(iface->taken);
    begin_flight(id);
    err = hid_device_submit_report(iface->dev, iface->size, iface->tx);
    if (err != 0) {
        end_flight(id, err != -EPERM);
        return false;
    }
    return k_sem_take(iface->taken, K_MSEC(HID_STALL_MS)) == 0;
}

/*
 * Brings the host up to *want.  Each interface whose host last took
 * another report is handed its report, the keyboard first.  The call
 * waits for the host to take one report before it hands over the next,
 * so a host that polls both interfaces never takes a later report before
 * an earlier one.
 *
 * An interface the host does not poll must not hold up the other one: a
 * BIOS polls only the keyboard.  After HID_STALL_MS the report stays in
 * flight and the call moves on.  Until the host takes that report, the
 * interface is skipped.
 *
 * While the host has suspended the bus, the USB stack refuses every
 * report, so a host that slept receives the newest state once it
 * resumes, like any host that was away.  wake, set for a state fresh
 * from the queue that presses a key, also asks the host to resume.  The
 * USB stack counts the bus as resumed as soon as the device starts the
 * wakeup signal, so the key that wakes the host reaches it if it is
 * still down then, as it is after any press but the shortest.  The USB
 * stack refuses the request unless the host allowed remote wakeup
 * before it suspended the bus, and a refusal changes nothing.  A
 * release asks nothing, so letting go of a sleep shortcut does not wake
 * the host straight back up, and a state offered again does not ask
 * again.
 *
 * An interface whose idle period is over is handed its report again, in
 * the same order.  The host already has that report, so a repeat cannot
 * put two changes out of order.  A repeat that falls due while the bus
 * is suspended waits for the resume, and a repeat never wakes the host.
 *
 * Returns false when the sender should look again within HID_RETRY_MS:
 * the host lacks a report of *want, a report is in flight, or a repeat
 * was refused.
 */
static bool deliver(const struct hid_state *want, bool wake)
{
    bool settled = true;

    if (wake && usbd_is_suspended(&hid_usbd)) {
        (void)usbd_wakeup_request(&hid_usbd);
    }

    for (enum hid_iface_id id = 0; id < HID_IFACE_COUNT; id++) {
        enum hid_need need = need_of(id, want);

        if (need == HID_NEED_WAIT || (need == HID_NEED_SUBMIT && !submit(id, want))) {
            settled = false;
        }
    }
    return settled;
}

/*
 * How long the sender may sleep before it next calls deliver(): until the
 * earliest idle period ends, and at most HID_RETRY_MS unless settled,
 * the last return of deliver().  No repeat is due while the bus is
 * suspended.  The resume gives hid_work.
 */
static k_timeout_t next_wait(bool settled)
{
    int64_t wait_ms = settled ? INT64_MAX : HID_RETRY_MS;

    if (!usbd_is_suspended(&hid_usbd)) {
        const int64_t now = k_uptime_get();

        K_SPINLOCK(&hid_lock) {
            for (enum hid_iface_id id = 0; id < HID_IFACE_COUNT; id++) {
                if (repeats(&hid_hosts[id])) {
                    wait_ms = MIN(wait_ms, MAX(repeat_due_ms(&hid_hosts[id]) - now, 0));
                }
            }
        }
    }
    return wait_ms == INT64_MAX ? K_FOREVER : K_MSEC(wait_ms);
}

/*
 * Takes the queue in order.  want is the newest state taken from it,
 * and before the one taken just ahead of it.  While the queue is empty
 * the sender sleeps on hid_work, for as long as next_wait() allows.
 * While the host lacks a report of want, that is HID_RETRY_MS.  A
 * timeout leaves want as it was, so the reports the host lacks are
 * offered again, and a newer state replaces it.  An interface that was
 * away therefore next receives the newest state, not what was typed
 * meanwhile, and no interface receives a change it already has.
 */
static void sender(void *p1, void *p2, void *p3)
{
    struct hid_state want = {0};
    bool settled = true;

    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    for (;;) {
        const struct hid_state before = want;
        bool fresh = k_msgq_get(&hid_queue, &want, K_NO_WAIT) == 0;

        if (!fresh) {
            (void)k_sem_take(&hid_work, next_wait(settled));
            fresh = k_msgq_get(&hid_queue, &want, K_NO_WAIT) == 0;
        }
        settled = deliver(&want, fresh && presses(&before, &want));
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
 *
 * A resume wakes the sender, which hands over what the host missed
 * while the bus slept and resumes the idle repeats.
 */
static void on_usb_msg(struct usbd_context *const ctx, const struct usbd_msg *const msg)
{
    ARG_UNUSED(ctx);

    if (msg->type == USBD_MSG_CONFIGURATION && msg->status != 0) {
        LOG_INF("USB host configured the device");
    }
    if (msg->type == USBD_MSG_RESUME) {
        k_sem_give(&hid_work);
    }
}

/*
 * Gives each HID device its report descriptor and the requests it
 * answers.  The USB stack takes them only before it is initialised.
 */
static int register_ifaces(void)
{
    int err = 0;

    for (enum hid_iface_id id = 0; id < HID_IFACE_COUNT && err == 0; id++) {
        const struct hid_iface *iface = &hid_ifaces[id];

        err = device_is_ready(iface->dev)
                      ? hid_device_register(iface->dev, iface->desc, iface->desc_size, iface->ops)
                      : -ENODEV;
    }
    return err;
}

int hid_init(void)
{
    int err = register_ifaces();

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
    struct hid_state state = {0};
    struct hid_state oldest;

    boot_report_pack(held, state.report[HID_IFACE_KEYBOARD]);
    consumer_report_pack(held, state.report[HID_IFACE_CONSUMER]);
    while (k_msgq_put(&hid_queue, &state, K_NO_WAIT) != 0) {
        if (k_msgq_get(&hid_queue, &oldest, K_NO_WAIT) == 0) {
            LOG_WRN("report queue full, dropped the oldest state");
        }
    }
    k_sem_give(&hid_work);
}

uint8_t hid_lock_leds(void)
{
    return (uint8_t)atomic_get(&hid_leds);
}
