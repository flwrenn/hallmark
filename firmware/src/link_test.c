/*
 * Link Test -- implementation.
 */

#include "link_test.h"

#include <stddef.h>
#include <string.h>

#define LEN(a) (sizeof(a) / sizeof((a)[0]))

/* The first byte of every packet.  Change it with the layout. */
#define PACKET_FORMAT 0x4C

#define PADDING 0xA5

/* ---------------------------------------------------------------------
 * Tables
 * ------------------------------------------------------------------ */

/* The sizes are a payload of the keyboard, and one of the Stage 6 bench app. */
const struct link_test_setting link_test_settings[] = {
        {.in_flight = 2, .size = PKT_PAYLOAD_SIZE},
        {.in_flight = 3, .size = PKT_PAYLOAD_SIZE},
        {.in_flight = 2, .size = 20},
        {.in_flight = 3, .size = 20},
};

_Static_assert(LEN(link_test_settings) == LINK_TEST_SETTINGS, "LINK_TEST_SETTINGS");
_Static_assert(LINK_TEST_PACKET_SIZE <= 20, "every size under test holds a packet");
_Static_assert(LINK_TEST_SETTLE_SCANS < LINK_TEST_WINDOW_SCANS, "a window counts some scans");

/* A Williams square: each setting comes once in each place, and once after each other one. */
static const uint8_t orders[][LINK_TEST_SETTINGS] = {
        {0, 1, 3, 2},
        {1, 2, 0, 3},
        {2, 3, 1, 0},
        {3, 0, 2, 1},
};

_Static_assert(LEN(orders) == LINK_TEST_SETTINGS, "one row for each block of a group");

const uint32_t link_test_gap_us[] = {1500, 2500, 3500, 5500, 10500, 20000};

_Static_assert(LEN(link_test_gap_us) + 1 == LINK_TEST_GAP_BINS,
               "the last gap count has no upper edge");

/* ---------------------------------------------------------------------
 * Both halves
 * ------------------------------------------------------------------ */

static uint32_t window_of(uint32_t scan)
{
    return scan / LINK_TEST_WINDOW_SCANS;
}

/* A number that looks random and is the same for the same n on both halves. */
static uint32_t scattered(uint32_t n)
{
    n = (n ^ (n >> 16)) * 0x45D9F3BU;
    n = (n ^ (n >> 16)) * 0x45D9F3BU;
    return n ^ (n >> 16);
}

/* One of the orders of 0 to LINK_TEST_SETTINGS - 1, picked by dice. */
static void shuffle(uint8_t order[LINK_TEST_SETTINGS], uint32_t dice)
{
    for (uint8_t i = 0; i < LINK_TEST_SETTINGS; i++) {
        uint8_t j = (uint8_t)(dice % (i + 1U));

        dice /= i + 1U;
        order[i] = order[j];
        order[j] = i;
    }
}

/* Swapping the rows or the names of a Williams square leaves one. */
uint8_t link_test_setting_at(uint32_t scan)
{
    uint32_t window = window_of(scan);
    uint32_t block = window / LINK_TEST_SETTINGS;
    uint32_t group = block / LINK_TEST_SETTINGS;
    uint8_t rows[LINK_TEST_SETTINGS] = {0};
    uint8_t names[LINK_TEST_SETTINGS] = {0};

    shuffle(rows, scattered(2 * group + 1));
    shuffle(names, scattered(2 * group + 2));
    return names[orders[rows[block % LINK_TEST_SETTINGS]][window % LINK_TEST_SETTINGS]];
}

/* ---------------------------------------------------------------------
 * The peripheral
 * ------------------------------------------------------------------ */

static void put_u32(uint8_t *out, uint32_t value)
{
    for (int i = 0; i < 4; i++) {
        out[i] = (uint8_t)(value >> (8 * i));
    }
}

static uint32_t get_u32(const uint8_t *in)
{
    return in[0] | (uint32_t)in[1] << 8 | (uint32_t)in[2] << 16 | (uint32_t)in[3] << 24;
}

/* A number in two depths.  They never pass pkt_payload_pack(), which keeps 12 bits of each. */
static uint32_t number_in(const uint16_t depth[2])
{
    return depth[0] | (uint32_t)depth[1] << 16;
}

static void put_number(uint16_t depth[2], uint32_t value)
{
    depth[0] = (uint16_t)value;
    depth[1] = (uint16_t)(value >> 16);
}

void link_test_number(uint32_t scan, uint32_t now_us, struct pkt_frame *frame)
{
    put_number(&frame->depth[0], scan);
    put_number(&frame->depth[2], now_us);
}

const struct link_test_setting *link_test_setting_of(const struct pkt_frame *frame)
{
    return &link_test_settings[link_test_setting_at(number_in(&frame->depth[0]))];
}

uint32_t link_test_period_us(uint32_t scan, uint32_t period_us)
{
    uint32_t block_scans = LINK_TEST_WINDOW_SCANS * LINK_TEST_SETTINGS;
    bool block_ends = (scan + 1) % block_scans == 0;
    uint32_t steps = scattered(~(scan / block_scans)) % LINK_TEST_PHASE_STEPS;

    return period_us + (block_ends ? steps * LINK_TEST_PHASE_STEP_US : 0);
}

uint16_t link_test_pack(const struct pkt_frame *frame, uint32_t sent, uint16_t refused,
                        uint8_t payload[PKT_PAYLOAD_SIZE])
{
    uint32_t scan = number_in(&frame->depth[0]);

    memset(payload, PADDING, PKT_PAYLOAD_SIZE);
    payload[0] = PACKET_FORMAT;
    payload[1] = link_test_setting_at(scan);
    put_u32(&payload[2], scan);
    put_u32(&payload[6], number_in(&frame->depth[2]));
    put_u32(&payload[10], sent);
    payload[14] = (uint8_t)refused;
    payload[15] = (uint8_t)(refused >> 8);
    return link_test_settings[payload[1]].size;
}

/* ---------------------------------------------------------------------
 * The central
 * ------------------------------------------------------------------ */

bool link_test_unpack(const uint8_t *payload, uint16_t len, struct link_test_packet *packet)
{
    uint8_t setting;

    if (len < LINK_TEST_PACKET_SIZE || payload[0] != PACKET_FORMAT) {
        return false;
    }
    *packet = (struct link_test_packet){
            .scan = get_u32(&payload[2]),
            .scanned_us = get_u32(&payload[6]),
            .sent = get_u32(&payload[10]),
            .refused = (uint16_t)(payload[14] | payload[15] << 8),
    };
    setting = link_test_setting_at(packet->scan);
    return payload[1] == setting && len == link_test_settings[setting].size;
}

void link_test_rx_init(struct link_test_rx *rx)
{
    *rx = (struct link_test_rx){0};
}

void link_test_event(struct link_test_rx *rx, const struct link_test_event *event)
{
    uint16_t passed = (uint16_t)(event->counter - rx->last_event);

    rx->count.events += rx->count.reports > 0 ? passed : 1;
    rx->last_event = event->counter;
    rx->count.reports++;
    rx->count.crc += event->crc;
    rx->count.timeout += event->timeout && !event->crc;
    rx->count.nak += event->nak && !event->crc && !event->timeout;
    if (event->channel < LINK_TEST_CHANNELS) {
        rx->channels.events[event->channel]++;
        rx->channels.failed[event->channel] += event->crc || event->timeout || event->nak;
    }
}

static struct link_test_counts since(const struct link_test_counts *first,
                                     const struct link_test_counts *last)
{
    return (struct link_test_counts){
            .arrived = last->arrived - first->arrived,
            .events = last->events - first->events,
            .reports = last->reports - first->reports,
            .crc = last->crc - first->crc,
            .timeout = last->timeout - first->timeout,
            .nak = last->nak - first->nak,
    };
}

static struct link_test_window finish(const struct link_test_rx *rx)
{
    struct link_test_window window = rx->window;
    struct link_test_counts count = since(&rx->first_count, &rx->last_count);

    window.number = window_of(rx->first.scan);
    window.setting = link_test_setting_at(rx->first.scan);
    window.scans = rx->last.scan - rx->first.scan;
    window.sent = rx->last.sent - rx->first.sent;
    window.refused = (uint16_t)(rx->last.refused - rx->first.refused);
    window.count = count;
    window.age_mean_us = (int32_t)(rx->age_sum_us / (int64_t)(count.arrived + 1));
    window.known_mean_us = rx->counted_us > 0 ? (int32_t)(rx->known_sum / rx->counted_us) : 0;
    return window;
}

static void start_window(struct link_test_rx *rx)
{
    rx->whole = true;
    rx->counting = false;
    rx->age_sum_us = 0;
    rx->known_sum = 0;
    rx->counted_us = 0;
    rx->window = (struct link_test_window){0};
}

/* Until the next packet the newest scan only grows older, from rx->age_us on. */
static void note_gap(struct link_test_rx *rx, uint32_t gap_us)
{
    struct link_test_window *window = &rx->window;
    size_t length = 0;

    rx->known_sum += (int64_t)gap_us * rx->age_us + (int64_t)gap_us * gap_us / 2;
    rx->counted_us += gap_us;

    while (length < LEN(link_test_gap_us) && gap_us > link_test_gap_us[length]) {
        length++;
    }
    window->gap[length]++;
    if (gap_us > window->longest_us) {
        window->longest_us = gap_us;
    }
}

/*
 * The first packet of a connection sets the zero of the ages.  It is never
 * in a counted window, and rx->last is then only its number.
 */
bool link_test_receive(struct link_test_rx *rx, const struct link_test_packet *packet,
                       uint32_t now_us, struct link_test_window *finished)
{
    uint32_t sent_ago_us = now_us - packet->scanned_us;
    bool settling = packet->scan % LINK_TEST_WINDOW_SCANS < LINK_TEST_SETTLE_SCANS;
    bool ended = false;
    int32_t age_us;

    rx->count.arrived++;
    if (!rx->heard) {
        rx->heard = true;
        rx->zero_us = sent_ago_us;
    } else if (window_of(packet->scan) != window_of(rx->last.scan)) {
        ended = rx->whole && rx->counting;
        if (ended) {
            *finished = finish(rx);
        }
        start_window(rx);
    }

    age_us = (int32_t)(sent_ago_us - rx->zero_us);
    if (rx->whole && !settling) {
        if (rx->counting) {
            note_gap(rx, now_us - rx->heard_us);
        } else {
            rx->counting = true;
            rx->first = *packet;
            rx->first_count = rx->count;
        }
        rx->age_sum_us += age_us;
        rx->last_count = rx->count;
    }
    rx->last = *packet;
    rx->age_us = age_us;
    rx->heard_us = now_us;
    return ended;
}

uint32_t link_test_sum(const struct link_test_window *window)
{
    const struct link_test_setting *setting = &link_test_settings[window->setting];
    const struct link_test_counts *count = &window->count;
    uint32_t sum = window->number + setting->in_flight + setting->size + window->scans +
                   window->sent + window->refused + count->arrived + count->events +
                   count->reports + count->crc + count->timeout + count->nak +
                   (uint32_t)window->age_mean_us + (uint32_t)window->known_mean_us +
                   window->longest_us;

    for (int i = 0; i < LINK_TEST_GAP_BINS; i++) {
        sum += window->gap[i];
    }
    return sum;
}

struct link_test_channels link_test_take_channels(struct link_test_rx *rx)
{
    struct link_test_channels taken = rx->channels;

    rx->channels = (struct link_test_channels){0};
    return taken;
}
