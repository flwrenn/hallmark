/*
 * HID -- presents a USB HID keyboard and sends it the Keymap's reports.
 *
 * Zephyr module, so the host tests do not compile it.  It owns the USB
 * device, whose one configuration holds the keyboard and, on a board
 * whose console is a CDC ACM UART, that UART beside it.  The board's own
 * console set-up (CONFIG_CDC_ACM_SERIAL_INITIALIZE_AT_BOOT) must be off,
 * because it would claim the USB device for the console alone.
 *
 * The devicetree needs one zephyr,hid-device node with protocol-code
 * "keyboard" and an in-report-size of BOOT_REPORT_SIZE.
 *
 * hid_send() queues a report and returns.  A thread hands the queue to
 * the host in order, one report each time the host polls:
 *
 *   - A host that listens receives every report.  A burst longer than
 *     the queue loses its oldest reports, so the host can miss a key but
 *     always ends on the newest state.
 *   - A host that is away (not enumerated yet, suspended, or not polling
 *     for more than 100 ms) does not receive what is typed meanwhile.
 *     When it listens again it receives the newest state once, so no key
 *     stays down.  The exception is a report already handed to the USB
 *     stack when the host stopped polling.  It cannot be taken back, so
 *     the host receives it late, just before the newest state.  A
 *     shorter pause loses nothing.  The queue is sent in order after it.
 *   - A bus reset cancels the report in flight, and the USB stack reports
 *     that as sent, so it may not be sent again.  The host starts again
 *     with every key up, and the next report it takes brings it up to
 *     date.
 *
 * Not handled yet: waking a suspended host, the lock LEDs a host sets,
 * and the idle rate, which is accepted but never repeats a report.
 */

#ifndef HID_H
#define HID_H

#include "keymap.h"

/**
 * Register the keyboard and start the USB device.  Call once, before
 * hid_send().  On a board whose console is a CDC ACM UART, the console
 * has no output until this returns.
 *
 * Returns 0, -ENODEV when the HID device is not ready, or the USB
 * stack's error.
 */
int hid_init(void);

/**
 * Queue the report for *held.  Never blocks.  Call from one thread only.
 */
void hid_send(const struct keymap_held *held);

#endif /* HID_H */
