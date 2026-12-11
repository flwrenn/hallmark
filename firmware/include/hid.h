/*
 * HID -- presents a USB HID keyboard and consumer control, and sends
 * them the Keymap's reports.
 *
 * Zephyr module, so the host tests do not compile it.  It owns the USB
 * device, whose one configuration holds two HID interfaces and, on a
 * board whose console is a CDC ACM UART, that UART beside them:
 *
 *   keyboard          the boot keyboard report boot_report.h packs
 *   consumer control  the consumer report consumer_report.h packs: one
 *                     media, brightness, or browser key
 *
 * They are two interfaces so that neither report needs a report ID.
 * The keyboard report stays the bare boot report a BIOS reads.
 *
 * The board's own console set-up
 * (CONFIG_CDC_ACM_SERIAL_INITIALIZE_AT_BOOT) must be off, because it
 * would claim the USB device for the console alone.
 *
 * The devicetree needs two zephyr,hid-device nodes: hid_keyboard, with
 * protocol-code "keyboard" and an in-report-size of BOOT_REPORT_SIZE,
 * and hid_consumer, with no protocol-code and an in-report-size of
 * CONSUMER_REPORT_SIZE.
 *
 * hid_send() queues what the keymap holds and returns.  A thread takes
 * the queue in order.  An interface is sent a report only when it
 * differs from the last one the host took there, or when the idle rate
 * below is due, so a layer key sends nothing and a consumer key sends no
 * keyboard report.  The thread
 * waits for the host to take each report before it hands over the next,
 * on either interface, so keyboard and consumer keys reach the host in
 * the order the keymap produced them.  When one state changes both, the
 * keyboard report goes first.
 *
 *   - A host that listens receives every change.  A burst longer than
 *     the queue loses its oldest states, so the host can miss a key but
 *     always ends on the newest state.
 *   - A host that is away (not enumerated yet, suspended, or not polling
 *     for more than 100 ms) does not receive what is typed meanwhile.
 *     When it listens again it receives the newest state once, so no key
 *     stays down.  The exception is a report already handed to the USB
 *     stack when the host stopped polling.  It cannot be taken back, so
 *     the host receives it late, just before the newest state.  A
 *     shorter pause loses nothing.  The queue is sent in order after it.
 *   - A host that polls one interface only, as a BIOS polls the
 *     keyboard, keeps that interface.  The first report for the other
 *     one holds the thread for 100 ms.  After that the unpolled
 *     interface is away, as above, and no longer waited for.
 *   - A bus reset cancels the report in flight, and the USB stack reports
 *     that as sent, so it may not be sent again.  The host starts again
 *     with every key up, and the next change on that interface brings
 *     it up to date.
 *
 *   - A key press wakes a host that suspended the bus, if the host
 *     allowed remote wakeup.  The USB stack counts the bus as resumed as
 *     soon as the device starts the wakeup signal, so the key that woke
 *     the host reaches it if it is still down then, as it is after any
 *     press but the shortest.  A release wakes no host, so letting go
 *     of a sleep shortcut does not wake it straight back up.  The test
 *     is on the reports, so with a keymap_socd_pairs entry, releasing
 *     the later key of a pair brings back the earlier one, still held,
 *     and that counts as a press.  The default layout has no such pair.
 *
 *   - A host that sets an idle rate on an interface receives that
 *     interface's report again each time the rate passes after it took
 *     the last one there.  A repeat goes out in order like any report,
 *     waits while the bus is suspended, and never wakes the host.  The
 *     rate is 0, never repeat, at power-up, which is what the USB stack
 *     answers a Get Idle request with before a host sets one.  Neither
 *     resets it on a bus reset, so a host that sets none keeps the last
 *     host's rate, and the two never disagree.  Before a host sets a
 *     rate the keyboard repeats nothing, where HID 1.11 Appendix F has a
 *     boot keyboard report on every poll until Set Idle.  Two departures
 *     from section 7.2.4.  A new rate counts from the last report at
 *     once, even in the last 4 ms of a period, where the spec lets that
 *     period finish first, so a rate of 0 set then drops that period's
 *     repeat, which carries no new data.  And the one 100 ms wait for an
 *     interface the host does not poll, which a repeat there starts as a
 *     change would, holds up the other interface's reports and repeats
 *     too.
 *
 * hid_lock_leds() reads the lock LEDs (Num, Caps, Scroll Lock, Compose,
 * Kana) the host last set on the keyboard.  Nothing on the board shows
 * them yet.
 *
 * NKRO is not handled.  The keyboard sends the boot report only, so a
 * seventh key held reads as rollover.
 */

#ifndef HID_H
#define HID_H

#include "keymap.h"

#include <zephyr/usb/class/hid.h>

#include <stdint.h>

/**
 * Register the keyboard and the consumer control, and start the USB
 * device.  Call once, before hid_send().  On a board whose console is a
 * CDC ACM UART, the console has no output until this returns.
 *
 * Returns 0, -ENODEV when a HID device is not ready, or the USB stack's
 * error.
 */
int hid_init(void);

/**
 * Queue the reports for *held, one per interface.  Never blocks.  Call
 * from one thread only.
 */
void hid_send(const struct keymap_held *held);

/**
 * The lock LEDs the host last set on the keyboard, as bits of enum
 * hid_kbd_led: HID_KBD_LED_CAPS_LOCK while Caps Lock is on, and so on.
 * 0 until a host sets them, and again once the host stops using the
 * keyboard (a bus reset, or leaving its configuration).  Call from any
 * thread.
 */
uint8_t hid_lock_leds(void);

#endif /* HID_H */
