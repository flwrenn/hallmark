/*
 * Consumer Report -- implementation.
 */

#include "consumer_report.h"

#include <string.h>

#define USAGE_LOW_OFFSET  0
#define USAGE_HIGH_OFFSET 1

_Static_assert(CONSUMER_REPORT_SIZE == USAGE_HIGH_OFFSET + 1,
               "CONSUMER_REPORT_SIZE must equal the two bytes of one usage");

void consumer_report_pack(const struct keymap_held *held, uint8_t out[CONSUMER_REPORT_SIZE])
{
    uint16_t usage = held->consumer <= CONSUMER_REPORT_USAGE_MAX ? held->consumer : 0;

    out[USAGE_LOW_OFFSET] = (uint8_t)(usage & 0xFF);
    out[USAGE_HIGH_OFFSET] = (uint8_t)(usage >> 8);
}

bool consumer_report_presses(const uint8_t before[CONSUMER_REPORT_SIZE],
                             const uint8_t after[CONSUMER_REPORT_SIZE])
{
    static const uint8_t none[CONSUMER_REPORT_SIZE] = {0};

    return memcmp(after, none, CONSUMER_REPORT_SIZE) != 0 &&
           memcmp(after, before, CONSUMER_REPORT_SIZE) != 0;
}
