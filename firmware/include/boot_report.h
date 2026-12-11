/*
 * Boot Report -- the 8-byte HID keyboard input report.
 *
 * Pure C module, no RTOS dependencies.  Packs the usages the Keymap
 * module holds into the layout of the HID boot keyboard, which a host
 * reads the same way in boot protocol and in report protocol:
 *
 *   [0]     modifiers, laid out as keymap_held.mods
 *   [1]     reserved, 0
 *   [2..7]  the held usages, lowest first, 0 for an empty slot
 *
 * The report has room for BOOT_REPORT_KEYS usages.  With more held, every
 * key slot reads BOOT_REPORT_ROLLOVER and the modifiers are still
 * reported.  A host keeps the keys it already had while it reads that.
 */

#ifndef BOOT_REPORT_H
#define BOOT_REPORT_H

#include "keymap.h"

#include <stdbool.h>
#include <stdint.h>

#define BOOT_REPORT_SIZE 8
#define BOOT_REPORT_KEYS 6

/* ErrorRollOver, the keyboard usage for more keys held than the report fits. */
#define BOOT_REPORT_ROLLOVER 0x01

/**
 * Write the report for *held into out.
 */
void boot_report_pack(const struct keymap_held *held, uint8_t out[BOOT_REPORT_SIZE]);

/**
 * Whether going from report before to report after presses a key: after
 * holds a modifier or a key slot usage that before does not.  When
 * before reads rollover, which keys it held is unknown, so only a
 * modifier counts.
 */
bool boot_report_presses(const uint8_t before[BOOT_REPORT_SIZE],
                         const uint8_t after[BOOT_REPORT_SIZE]);

#endif /* BOOT_REPORT_H */
