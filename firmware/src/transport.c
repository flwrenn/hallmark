/*
 * Transport -- implementation.
 */

#include "transport.h"

#include "packet.h"

#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>

/*
 * One packet per buffer: on an aligned stream the last byte of a packet
 * fills its buffer, and the driver reports it at once instead of after
 * the idle timeout.  The driver asks for the next buffer as one starts.
 * With three in turn, the buffer it gets ended before the one that just
 * ended, so it has certainly been released.
 */
#define TRANSPORT_RX_BUF_SIZE  PKT_SIZE
#define TRANSPORT_RX_BUF_COUNT 3

/* Idle time that makes the driver report a partly filled buffer: 10 byte times at 1 Mbaud. */
#define TRANSPORT_RX_TIMEOUT_US 100

static const struct device *uart_dev;
static transport_frame_cb frame_cb;
static struct pkt_parser parser;
static uint8_t rx_buf[TRANSPORT_RX_BUF_COUNT][TRANSPORT_RX_BUF_SIZE];
static uint8_t rx_next;
static uint8_t tx_buf[PKT_SIZE];
static atomic_t tx_active;
static struct transport_stats stats;
static struct k_spinlock stats_lock;

static uint8_t *rx_buf_take(void)
{
    uint8_t *buf = rx_buf[rx_next];

    rx_next = (rx_next + 1) % TRANSPORT_RX_BUF_COUNT;
    return buf;
}

/*
 * Starts reception with a fresh parser, so a restart after a line error
 * does not join the bytes before the error to the bytes after it.
 */
static int rx_start(void)
{
    pkt_parser_init(&parser);
    return uart_rx_enable(uart_dev, rx_buf_take(), TRANSPORT_RX_BUF_SIZE, TRANSPORT_RX_TIMEOUT_US);
}

static void rx_bytes(const uint8_t *data, size_t len)
{
    struct pkt_frame frame;

    for (size_t i = 0; i < len; i++) {
        switch (pkt_parser_feed(&parser, data[i], &frame)) {
        case PKT_PARSE_FRAME:
            stats.frames++;
            if (frame_cb != NULL) {
                frame_cb(&frame);
            }
            break;
        case PKT_PARSE_REJECTED:
            stats.rejected++;
            break;
        case PKT_PARSE_PENDING:
            break;
        }
    }
}

/*
 * A line error stops reception: the driver reports UART_RX_STOPPED, then
 * UART_RX_DISABLED, and reception restarts from there.  Nothing else
 * disables it.
 */
static void on_uart_event(const struct device *dev, struct uart_event *evt, void *user_data)
{
    ARG_UNUSED(user_data);

    switch (evt->type) {
    case UART_TX_DONE:
    case UART_TX_ABORTED:
        atomic_clear(&tx_active);
        break;
    case UART_RX_RDY:
        rx_bytes(&evt->data.rx.buf[evt->data.rx.offset], evt->data.rx.len);
        break;
    case UART_RX_BUF_REQUEST:
        uart_rx_buf_rsp(dev, rx_buf_take(), TRANSPORT_RX_BUF_SIZE);
        break;
    case UART_RX_BUF_RELEASED:
        break;
    case UART_RX_STOPPED:
        stats.rx_errors++;
        break;
    case UART_RX_DISABLED:
        if (rx_start() != 0) {
            stats.rx_restart_failed++;
        }
        break;
    }
}

int transport_init(const struct device *uart, transport_frame_cb on_frame)
{
    if (!device_is_ready(uart)) {
        return -ENODEV;
    }
    uart_dev = uart;
    frame_cb = on_frame;

    int err = uart_callback_set(uart, on_uart_event, NULL);

    return err != 0 ? err : rx_start();
}

int transport_send(const struct pkt_frame *frame)
{
    if (!atomic_cas(&tx_active, 0, 1)) {
        K_SPINLOCK(&stats_lock) {
            stats.tx_busy++;
        }
        return -EBUSY;
    }
    pkt_pack(frame, tx_buf);

    int err = uart_tx(uart_dev, tx_buf, PKT_SIZE, SYS_FOREVER_US);

    if (err != 0) {
        atomic_clear(&tx_active);
    }
    return err;
}

void transport_stats_get(struct transport_stats *out)
{
    K_SPINLOCK(&stats_lock) {
        *out = stats;
    }
}
