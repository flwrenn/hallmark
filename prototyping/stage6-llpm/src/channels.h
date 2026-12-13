#ifndef STAGE6_CHANNELS_H
#define STAGE6_CHANNELS_H

#include <stdbool.h>
#include <stdint.h>

#define STAGE6_CHANNELS     37
#define STAGE6_ALL_CHANNELS ((UINT64_C(1) << STAGE6_CHANNELS) - 1)

struct stage6_sample {
    uint16_t events[STAGE6_CHANNELS];
    uint16_t missed[STAGE6_CHANNELS];
};

struct stage6_policy {
    uint8_t hold[STAGE6_CHANNELS];
};

void stage6_observe(struct stage6_sample *sample, uint8_t channel, bool missed);

/* Start with a zeroed policy. Commit the new policy only if the controller accepts the map. */
uint64_t stage6_choose(struct stage6_policy *policy, const struct stage6_sample *sample);

#endif
