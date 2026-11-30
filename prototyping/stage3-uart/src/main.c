/*
 * Stage 3 UART instrument. The role is fixed per build. This file holds
 * what both roles share: the line console over USB CDC ACM, the INFO
 * reply, and the bootloader reboot. README.md documents the protocol.
 */

#include "stage3.h"

#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/reboot.h>
#include <hal/nrf_power.h>
#include <string.h>

#define CMD_LINE_MAX            32
#define UF2_BOOTLOADER_GPREGRET 0x57
#define CONSOLE_POLL_MS         5

static const struct device *const console = DEVICE_DT_GET(DT_CHOSEN(zephyr_console));
static const struct device *const link_uart = DEVICE_DT_GET(DT_NODELABEL(uart0));
static const struct gpio_dt_spec led = GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios);

static int transport_err;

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
            gpio_pin_set_dt(&led, stage3_role_led());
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

static void cmd_info(void)
{
    printk("INFO,app=stage3-uart,role=%s,baud=%d,transport_err=%d", stage3_role_name,
           DT_PROP(DT_NODELABEL(uart0), current_speed), transport_err);
    stage3_role_info();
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
    } else if (!stage3_role_command(line, arg)) {
        printk("ERR,unknown command %s\n", line);
    }
}

/*
 * The app does not wait for a serial terminal, so the peripheral also runs
 * from a power bank. The device_next CDC ACM driver arms its OUT endpoint
 * only once RX is enabled, so without uart_irq_rx_enable() no command ever
 * arrives.
 */
int main(void)
{
    char line[CMD_LINE_MAX];
    int len;

    gpio_pin_configure_dt(&led, GPIO_OUTPUT_INACTIVE);
    uart_irq_rx_enable(console);
    transport_err = stage3_role_start(link_uart);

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
