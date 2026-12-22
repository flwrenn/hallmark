#include "channels.h"

#undef NDEBUG
#include <assert.h>

#define CHANNEL(c) (UINT64_C(1) << (c))

/* Each second, report only the channels the last accepted map allows. */
static uint64_t second(struct stage6_policy *policy, uint64_t map, uint64_t noisy)
{
    struct stage6_sample sample = {0};

    for (int i = 0; i < 25; i++) {
        for (int c = 0; c < STAGE6_CHANNELS; c++) {
            if (map & CHANNEL(c)) {
                stage6_observe(&sample, c, (noisy & CHANNEL(c)) && i % 2 == 0);
            }
        }
    }
    return stage6_choose(policy, &sample);
}

static void moving_interference(void)
{
    const uint64_t first = CHANNEL(0) | CHANNEL(1);
    const uint64_t next = CHANNEL(35) | CHANNEL(36);
    struct stage6_policy policy = {0};
    uint64_t map = second(&policy, STAGE6_ALL_CHANNELS, first);

    assert(map == (STAGE6_ALL_CHANNELS & ~first));
    map = second(&policy, map, next);
    assert(map == (STAGE6_ALL_CHANNELS & ~(first | next)));
    map = second(&policy, map, next);
    map = second(&policy, map, next);
    assert(map == (STAGE6_ALL_CHANNELS & ~next));
    map = second(&policy, map, next);
    assert(map == STAGE6_ALL_CHANNELS);
    map = second(&policy, map, next);
    assert(map == (STAGE6_ALL_CHANNELS & ~next));
    for (int i = 0; i < 3; i++) {
        map = second(&policy, map, 0);
    }
    assert(map == STAGE6_ALL_CHANNELS);
}

static void sparse_reports(void)
{
    struct stage6_sample sample = {0};
    struct stage6_policy policy = {0};

    for (int i = 0; i < 25; i++) {
        stage6_observe(&sample, 37, true);
        stage6_observe(&sample, 0, i < 2);
        stage6_observe(&sample, 1, i < 3);
    }
    for (int i = 0; i < 8; i++) {
        stage6_observe(&sample, 2, i == 0);
        if (i < 7) {
            stage6_observe(&sample, 3, true);
        }
    }
    assert(stage6_choose(&policy, &sample) == (STAGE6_ALL_CHANNELS & ~CHANNEL(1)));
}

static void keep_best_ten(void)
{
    struct stage6_sample sample = {0};
    struct stage6_policy policy = {0};

    for (int c = 0; c < STAGE6_CHANNELS; c++) {
        for (int i = 0; i < (c < 10 ? 50 : 10); i++) {
            stage6_observe(&sample, c, i < (c < 10 ? 10 : 8));
        }
    }
    uint64_t map = stage6_choose(&policy, &sample);
    assert(map == 0x3ff);
    assert(second(&policy, map, STAGE6_ALL_CHANNELS) == map);
}

/* Every channel loses 10% or more. Channels 0 to 9 lose the least. */
static void returning_channels_keep_best(void)
{
    const uint64_t best = 0x3ff;
    struct stage6_policy policy = {0};
    uint64_t map = STAGE6_ALL_CHANNELS;

    for (int s = 1; s <= 9; s++) {
        struct stage6_sample sample = {0};

        for (int i = 0; i < 25; i++) {
            for (int c = 0; c < STAGE6_CHANNELS; c++) {
                if (map & CHANNEL(c)) {
                    stage6_observe(&sample, c, i < ((best & CHANNEL(c)) ? 3 : 10));
                }
            }
        }
        map = stage6_choose(&policy, &sample);
        assert(map == (s % 4 == 0 ? STAGE6_ALL_CHANNELS : best));
    }
}

int main(void)
{
    moving_interference();
    sparse_reports();
    keep_best_ten();
    returning_channels_keep_best();
}
