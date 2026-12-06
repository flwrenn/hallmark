/*
 * Boot Report -- implementation.
 */

#include "boot_report.h"

#include <stdbool.h>
#include <string.h>

#define MODS_OFFSET 0
#define KEYS_OFFSET 2

_Static_assert(BOOT_REPORT_SIZE == KEYS_OFFSET + BOOT_REPORT_KEYS,
               "BOOT_REPORT_SIZE must equal modifiers + reserved + key slots");

static bool is_held(const struct keymap_held *held, unsigned int usage)
{
    return (held->keys[usage / 8] >> (usage % 8)) & 1u;
}

void boot_report_pack(const struct keymap_held *held, uint8_t out[BOOT_REPORT_SIZE])
{
    unsigned int count = 0;

    memset(out, 0, BOOT_REPORT_SIZE);
    out[MODS_OFFSET] = held->mods;

    for (unsigned int usage = 0; usage < KEYMAP_USAGE_BYTES * 8; usage++) {
        if (!is_held(held, usage)) {
            continue;
        }
        if (count == BOOT_REPORT_KEYS) {
            memset(&out[KEYS_OFFSET], BOOT_REPORT_ROLLOVER, BOOT_REPORT_KEYS);
            return;
        }
        out[KEYS_OFFSET + count++] = (uint8_t)usage;
    }
}
