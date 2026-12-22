#include "channels.h"

#define MIN_CHANNELS 10
#define MIN_EVENTS   8
#define HOLD_SECONDS 3

/* Rank by miss rate. Ignore a lone miss and require at least 10% loss. */
static int worst_channel(const struct stage6_policy *policy, const struct stage6_sample *sample)
{
    int worst = -1;

    for (int c = 0; c < STAGE6_CHANNELS; c++) {
        uint32_t events = sample->events[c];
        uint32_t missed = sample->missed[c];

        if (policy->hold[c] || events < MIN_EVENTS || missed < 2 || missed * 10 < events) {
            continue;
        }
        if (worst < 0 || missed * sample->events[worst] > events * sample->missed[worst]) {
            worst = c;
        }
    }
    return worst;
}

void stage6_observe(struct stage6_sample *sample, uint8_t channel, bool missed)
{
    if (channel < STAGE6_CHANNELS) {
        sample->events[channel]++;
        sample->missed[channel] += missed;
    }
}

/* Excluded channels have no reports. Reopen them for a fresh sample after the hold, but do not
 * count them as kept in that decision, or they make room to drop channels measured as better. */
uint64_t stage6_choose(struct stage6_policy *policy, const struct stage6_sample *sample)
{
    uint64_t mask = STAGE6_ALL_CHANNELS;
    int kept = STAGE6_CHANNELS;

    for (int c = 0; c < STAGE6_CHANNELS; c++) {
        if (policy->hold[c]) {
            kept--;
            if (--policy->hold[c]) {
                mask &= ~(UINT64_C(1) << c);
            }
        }
    }
    while (kept > MIN_CHANNELS) {
        int worst = worst_channel(policy, sample);

        if (worst < 0) {
            break;
        }
        policy->hold[worst] = HOLD_SECONDS;
        mask &= ~(UINT64_C(1) << worst);
        kept--;
    }
    return mask;
}
