/*
 * Stage 6 LLPM instrument, ported from the nRF Connect SDK sample
 * samples/bluetooth/llpm. The role is fixed per build instead of asked on the
 * console. This file holds what both roles share: the line console over USB
 * CDC ACM, the INFO reply, and the bootloader reboot. README.md documents the
 * protocol.
 */

#include "stage6.h"

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/reboot.h>
#include <bluetooth/hci_vs_sdc.h>
#include <hal/nrf_clock.h>
#include <hal/nrf_power.h>
#include <string.h>

#define CMD_LINE_MAX            32
#define UF2_BOOTLOADER_GPREGRET 0x57
#define CONSOLE_POLL_MS         5
#define LED_BLINK_MS            500

static struct bt_conn *connections[CONFIG_BT_MAX_CONN];
static struct k_spinlock conn_lock;
static atomic_t connected_count;

struct bt_conn *stage6_conn_ref(size_t index)
{
    struct bt_conn *conn = NULL;

    K_SPINLOCK(&conn_lock) {
        if (connections[index] != NULL) {
            conn = bt_conn_ref(connections[index]);
        }
    }
    return conn;
}

static const struct device *const console = DEVICE_DT_GET(DT_CHOSEN(zephyr_console));
static const struct gpio_dt_spec led = GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios);

static int bt_err;
static int llpm_err;
static int role_err;
static uint32_t connects;
static uint8_t last_disconnect;

static void connected(struct bt_conn *conn, uint8_t err)
{
    if (err == 0) {
        K_SPINLOCK(&conn_lock) {
            connections[bt_conn_index(conn)] = bt_conn_ref(conn);
        }
        atomic_inc(&connected_count);
        connects++;
    }
}

static void disconnected(struct bt_conn *conn, uint8_t reason)
{
    last_disconnect = reason;
    K_SPINLOCK(&conn_lock) {
        connections[bt_conn_index(conn)] = NULL;
    }
    atomic_dec(&connected_count);
    bt_conn_unref(conn);
}

BT_CONN_CB_DEFINE(conn_callbacks) = {
        .connected = connected,
        .disconnected = disconnected,
};

/*
 * Without this the SoftDevice Controller rejects the 1 ms interval. It is off
 * after every HCI reset, so it runs after bt_enable().
 */
static int enable_llpm_mode(void)
{
    sdc_hci_cmd_vs_llpm_mode_set_t cmd = {.enable = true};

    return hci_vs_sdc_llpm_mode_set(&cmd);
}

/* The LED is solid while connected and blinks while scanning or advertising. */
static void led_update(void)
{
    gpio_pin_set_dt(&led, atomic_get(&connected_count) == CONFIG_BT_MAX_CONN ||
                                  (k_uptime_get() / LED_BLINK_MS) % 2 == 0);
}

/*
 * Polls one input byte. Returns 0 with the byte in c, or -1 when none is
 * waiting. An LF right after a CR belongs to that CR's line terminator, so it
 * is consumed here and does not end an empty line.
 */
static int console_read(unsigned char *c)
{
    static bool after_cr;
    bool paired_lf;

    do {
        if (uart_poll_in(console, c) != 0) {
            return -1;
        }
        paired_lf = after_cr && *c == '\n';
        after_cr = *c == '\r';
    } while (paired_lf);
    return 0;
}

/*
 * Blocks until a line ends in CR or LF. Returns its length, 0 for an empty
 * line, or -1 when it overflowed buf and was dropped.
 */
static int read_line(char *buf, size_t size)
{
    size_t len = 0;
    bool overflow = false;
    unsigned char c;

    for (;;) {
        if (console_read(&c) != 0) {
            led_update();
            k_msleep(CONSOLE_POLL_MS);
            continue;
        }
        if (c == '\r' || c == '\n') {
            buf[len] = '\0';
            return overflow ? -1 : (int)len;
        }
        if (len < size - 1) {
            buf[len++] = c;
        } else {
            overflow = true;
        }
    }
}

static const char *lfclk_source(void)
{
    nrf_clock_lfclk_t src;

    if (!nrf_clock_is_running(NRF_CLOCK, NRF_CLOCK_DOMAIN_LFCLK, &src)) {
        return "stopped";
    }
    switch (src) {
    case NRF_CLOCK_LFCLK_XTAL:
        return "xtal";
    case NRF_CLOCK_LFCLK_RC:
        return "rc";
    default:
        return "synth";
    }
}

/*
 * reported_interval_us is the host's view of the interval, not a measurement.
 * For the 1 ms LLPM interval the host holds the vendor code 0x0D01 in 1.25 ms
 * units, so it reads 4161250 here.
 */
static void cmd_info(void)
{
    bt_addr_le_t addr = {0};
    size_t count = 1;
    char addr_str[BT_ADDR_LE_STR_LEN] = "none";
    struct bt_conn_info info;

    bt_id_get(&addr, &count);
    if (count > 0) {
        bt_addr_le_to_str(&addr, addr_str, sizeof(addr_str));
    }
    printk("INFO,app=stage6-llpm,role=%s,addr=%s,lfclk=%s,tx_dbm=%d,bt_err=%d,llpm_err=%d,"
           "role_err=%d,connects=%u,last_disconnect=0x%02x",
           stage6_role_name, addr_str, lfclk_source(), CONFIG_BT_CTLR_TX_PWR_DBM, bt_err, llpm_err,
           role_err, connects, last_disconnect);
    for (size_t i = 0; i < ARRAY_SIZE(connections); i++) {
        struct bt_conn *conn = stage6_conn_ref(i);
        const char *prefix = i == 0 ? "" : "second_";

        if (conn != NULL && bt_conn_get_info(conn, &info) == 0) {
            printk(",%sconnected=1,%sreported_interval_us=%u,%stx_phy=%u,%srx_phy=%u,%ssecurity=%u",
                   prefix, prefix, info.le.interval_us, prefix, info.le.phy->tx_phy, prefix,
                   info.le.phy->rx_phy, prefix, info.security.level);
            bt_addr_le_to_str(bt_conn_get_dst(conn), addr_str, sizeof(addr_str));
            printk(",%speer=%s", prefix, addr_str);
        } else {
            printk(",%sconnected=0", prefix);
        }
        if (conn != NULL) {
            bt_conn_unref(conn);
        }
    }
    stage6_role_info();
    printk("\n");
}

static void cmd_bootloader(void)
{
    printk("BOOTLOADER\n");
    k_msleep(100);
    nrf_power_gpregret_set(NRF_POWER, 0, UF2_BOOTLOADER_GPREGRET);
    sys_reboot(SYS_REBOOT_COLD);
}

static void dispatch(char *line)
{
    char *arg = strchr(line, ' ');

    if (arg != NULL) {
        *arg++ = '\0';
    } else {
        arg = line + strlen(line);
    }
    if (strcmp(line, "info") == 0) {
        cmd_info();
    } else if (strcmp(line, "b") == 0) {
        cmd_bootloader();
    } else if (!stage6_role_command(line, arg)) {
        printk("ERR,unknown command %s\n", line);
    }
}

/*
 * The app does not wait for a serial terminal before it starts Bluetooth, as
 * the sample does, because the peripheral must also run from a power bank.
 * The device_next CDC ACM driver arms its OUT endpoint only once RX is
 * enabled, so without uart_irq_rx_enable() no command ever arrives.
 */
int main(void)
{
    char line[CMD_LINE_MAX];
    int len;

    gpio_pin_configure_dt(&led, GPIO_OUTPUT_INACTIVE);
    uart_irq_rx_enable(console);

    bt_err = bt_enable(NULL);
    if (bt_err == 0) {
        llpm_err = enable_llpm_mode();
    }
    if (bt_err == 0 && llpm_err == 0) {
        role_err = stage6_role_start();
    }

    for (;;) {
        len = read_line(line, sizeof(line));
        if (len < 0) {
            printk("ERR,line longer than %d bytes\n", CMD_LINE_MAX - 1);
        } else if (len > 0) {
            dispatch(line);
        }
    }
    return 0;
}
