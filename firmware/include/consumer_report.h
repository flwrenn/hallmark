/*
 * Consumer Report -- the 2-byte HID consumer control input report.
 *
 * Pure C module, no RTOS dependencies.  Packs the consumer usage the
 * Keymap module holds (HID usage page 0x0C: media, brightness, and
 * browser keys) into the report of a consumer control interface:
 *
 *   [0]  low byte of the held usage, 0 for none
 *   [1]  high byte of the held usage
 *
 * The report carries one usage, from 0 to CONSUMER_REPORT_USAGE_MAX.  A
 * usage above that is outside what the report descriptor declares, so
 * it packs as none.
 */

#ifndef CONSUMER_REPORT_H
#define CONSUMER_REPORT_H

#include "keymap.h"

#include <stdbool.h>
#include <stdint.h>

#define CONSUMER_REPORT_SIZE 2

/* Highest usage the report can carry; hid.c's descriptor declares 0..this. */
#define CONSUMER_REPORT_USAGE_MAX 0x03FF

/**
 * Write the report for *held into out.
 */
void consumer_report_pack(const struct keymap_held *held, uint8_t out[CONSUMER_REPORT_SIZE]);

/**
 * Whether going from report before to report after presses a key: after
 * holds a usage, and not the one before holds.
 */
bool consumer_report_presses(const uint8_t before[CONSUMER_REPORT_SIZE],
                             const uint8_t after[CONSUMER_REPORT_SIZE]);

#endif /* CONSUMER_REPORT_H */
