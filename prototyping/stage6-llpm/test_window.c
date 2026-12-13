#include "window.h"

#undef NDEBUG
#include <assert.h>

int main(void)
{
    struct stage6_window w[] = {
            {.handle = 42, .expected = 10000},
            {.handle = 5, .expected = 10000},
    };

    assert(!stage6_receive(w, 2, 0, 0, 0, 0));
    assert(!stage6_receive(w, 2, 0, 12, 4, 12000));
    assert(!stage6_event(w, 2, 42, 100, 12500));
    assert(!stage6_receive(w, 2, 1, 0, 0, 12600));

    for (int i = 1; i <= 10000; i++) {
        int64_t now = 13000 + i * 1000;

        assert(!stage6_receive(w, 2, 0, i + 12, 4, now));
        assert(!stage6_event(w, 2, 7, i, now));
        if (i < 10000) {
            assert(stage6_event(w, 2, 42, 65530 + i, now) == &w[0]);
        }
        if (i % 2 == 1) {
            assert(!stage6_receive(w, 2, 1, i, i / 2, now + 100));
            assert(stage6_event(w, 2, 5, i / 2, now + 100) == &w[1]);
        }
    }
    assert(!stage6_event(w, 2, 42, 20000, 10013500));
    assert(stage6_receive(w, 2, 1, 10001, 5000, 10014100));
    assert(w[0].received == 10000 && w[0].src_dropped == 0);
    assert(w[1].received == 5000 && w[1].src_dropped == 5000);
    assert(w[0].events == 9998 && w[0].last_event_us - w[0].first_event_us == 9998000);
    assert(w[1].events == 4999 && w[1].last_event_us - w[1].first_event_us == 9998000);
    assert(w[0].gap_ms[1] == 9999 && w[1].gap_ms[2] == 4999);

    struct stage6_window single = {.expected = 5};
    assert(!stage6_receive(&single, 1, 0, 0, 0, 0));
    assert(stage6_event(&single, 1, 0, 65535, 1000));
    assert(!stage6_receive(&single, 1, 0, 0, 0, 1200));
    assert(stage6_event(&single, 1, 0, 2, 4000));
    assert(stage6_receive(&single, 1, 0, 4, 3, 4100));
    assert(single.received == 2 && single.src_dropped == 3 && single.stray == 1);
    assert(single.reports == 2 && single.events == 3);
}
