/*
 * Keymap implementation -- layer resolution, tap-hold decisions, and
 * the reports the host receives.
 */

#include "keymap.h"

#include <stddef.h>

_Static_assert(KEYMAP_LAYERS <= 16, "layer masks are 16 bits wide");
_Static_assert(KEYMAP_MAX_REPORTS <= UINT8_MAX, "report counts are 8 bits wide");

/* --------------------------------------------------------------------- */

/* The bit of a usage in its byte of keymap_held.keys, keys[usage / 8]. */
static uint8_t usage_bit(uint8_t usage)
{
    return (uint8_t)(1u << (usage % 8));
}

/* The bit of a layer.  0 past the last layer. */
static uint16_t layer_bit(unsigned int layer)
{
    return layer < KEYMAP_LAYERS ? (uint16_t)(1u << layer) : 0;
}

/* L_BASE, the toggled layers, and every layer a held position keeps active. */
static uint16_t active_layers(const struct keymap_state *km)
{
    uint16_t active = (uint16_t)(km->toggled | (1u << L_BASE));

    for (int pos = 0; pos < KEYMAP_KEYS; pos++) {
        active |= km->holds[pos].layers;
    }
    return active;
}

/* The highest active layer whose entry for pos is not KC_TRNS, else L_BASE. */
static enum keymap_layer resolve_layer(const struct keymap_state *km, enum keymap_pos pos)
{
    uint16_t active = active_layers(km);

    for (int layer = KEYMAP_LAYERS - 1; layer > L_BASE; layer--) {
        if ((active & (1u << layer)) && km->layers[layer][pos] != KC_TRNS) {
            return (enum keymap_layer)layer;
        }
    }
    return L_BASE;
}

static uint16_t resolve(const struct keymap_state *km, enum keymap_pos pos)
{
    return km->layers[resolve_layer(km, pos)][pos];
}

static bool is_tap_hold(uint16_t action)
{
    return KM_KIND(action) == KM_KIND_TH || KM_KIND(action) == KM_KIND_HRM;
}

/*
 * A position's tap-hold thresholds: its keymap_hrm_table entry, else
 * the KEYMAP_TAP_HOLD_ defaults.  Depth arrives above rest, so
 * rest_adc is 0.
 */
static struct hrm_config tap_hold_config(enum keymap_pos pos)
{
    struct hrm_config cfg = {
            .depth_threshold_adc = KEYMAP_TAP_HOLD_DEPTH_ADC,
            .time_threshold_ms = KEYMAP_TAP_HOLD_TIME_MS,
    };

    for (int i = 0; i < KEYMAP_HRM_COUNT; i++) {
        if (keymap_hrm_table[i].position == pos) {
            cfg.depth_threshold_adc = keymap_hrm_table[i].depth_threshold_adc;
            cfg.time_threshold_ms = keymap_hrm_table[i].time_threshold_ms;
        }
    }
    return cfg;
}

/*
 * One keyboard usage held together with weak_mods, which last only
 * until the next press.  Modifier usages 0xE0 to 0xE7 become their
 * modifier bit, held until the release.  Usage 0 means no event and
 * usages above KC_RGUI are reserved, so neither holds a key.
 */
static struct keymap_hold usage_hold(uint8_t usage, uint8_t weak_mods)
{
    struct keymap_hold hold = {.weak_mods = weak_mods};

    if (usage >= KC_LCTL && usage <= KC_RGUI) {
        hold.mods |= KM_MOD_BIT(usage);
    } else if (usage < KC_LCTL) {
        hold.usage = usage;
    }
    return hold;
}

/*
 * What a one-shot key holds: its modifiers while it is down, and the
 * modifiers to arm when it goes up.  A press while they are all armed
 * disarms them instead, so a second tap cancels the first.
 */
static struct keymap_hold one_shot_hold(struct keymap_state *km, uint8_t mods)
{
    struct keymap_hold hold = {.mods = mods};

    if ((km->one_shot & mods) == mods) {
        km->one_shot &= (uint8_t)~mods;
    } else {
        hold.one_shot = mods;
    }
    return hold;
}

/*
 * What a KM_MACRO id holds.  A key macro's modifiers last only until
 * the next press, like the Shift of a KM_S key.  A Caps Word macro
 * holds nothing: it flips Caps Word here instead.  An id past the
 * table holds nothing.
 */
static struct keymap_hold macro_hold(struct keymap_state *km, unsigned int id)
{
    struct keymap_hold hold = {0};

    if (id >= KEYMAP_MACROS) {
        return hold;
    }
    switch (keymap_macros[id].kind) {
    case KEYMAP_MACRO_KEY:
        return usage_hold((uint8_t)keymap_macros[id].usage, keymap_macros[id].mods);
    case KEYMAP_MACRO_CONSUMER:
        hold.consumer = keymap_macros[id].usage;
        break;
    case KEYMAP_MACRO_ONE_SHOT:
        return one_shot_hold(km, keymap_macros[id].mods);
    case KEYMAP_MACRO_CAPS_WORD:
        km->caps_word = !km->caps_word;
        break;
    }
    return hold;
}

/*
 * What an action holds from the moment its press applies.  The one
 * place action kinds are told apart.  KM_TG holds nothing: it flips its
 * layer here instead.  KM_TH and KM_HRM hold their tap key, or once
 * decision is HRM_HOLD, the layer in bits 8-11 or the modifier in bits
 * 8-10.  KM_UC holds nothing.
 */
static struct keymap_hold press_action(struct keymap_state *km, uint16_t action,
                                       enum hrm_action decision)
{
    struct keymap_hold hold = {0};

    switch (KM_KIND(action)) {
    case KM_KIND_BASIC:
        return usage_hold((uint8_t)action, 0);
    case KM_KIND_S:
        return usage_hold((uint8_t)action, KM_MOD_BIT(KC_LSFT));
    case KM_KIND_MO:
        hold.layers = layer_bit(action & ~KM_KIND_MO);
        break;
    case KM_KIND_TG:
        km->toggled ^= layer_bit(action & ~KM_KIND_TG);
        break;
    case KM_KIND_TH:
        if (decision != HRM_HOLD) {
            return usage_hold((uint8_t)action, 0);
        }
        hold.layers = layer_bit((action >> 8) & 0x0F);
        break;
    case KM_KIND_HRM:
        if (decision != HRM_HOLD) {
            return usage_hold((uint8_t)action, 0);
        }
        hold.mods = KM_MOD_BIT(KC_LCTL + ((action >> 8) & 0x07));
        break;
    case KM_KIND_OS:
        return one_shot_hold(km, usage_hold((uint8_t)action, 0).mods);
    case KM_KIND_MACRO:
        return macro_hold(km, KM_MACRO_ID(action));
    default:
        break;
    }
    return hold;
}

/* Tells the SOCD pair of pos, if it has one, that pos went down or up. */
static void socd_edge(struct keymap_state *km, enum keymap_pos pos, bool down)
{
    for (int i = 0; i < KEYMAP_SOCD_PAIRS; i++) {
        struct socd_pair *pair = &km->socd[i];

        if (pos == keymap_socd_pairs[i].pos_a && down) {
            socd_press_a(pair);
        } else if (pos == keymap_socd_pairs[i].pos_a) {
            socd_release_a(pair);
        } else if (pos == keymap_socd_pairs[i].pos_b && down) {
            socd_press_b(pair);
        } else if (pos == keymap_socd_pairs[i].pos_b) {
            socd_release_b(pair);
        }
    }
}

/* True while pos is down in a SOCD pair whose other key was pressed later and is still down. */
static bool socd_loses(const struct keymap_state *km, enum keymap_pos pos)
{
    for (int i = 0; i < KEYMAP_SOCD_PAIRS; i++) {
        const struct socd_pair *pair = &km->socd[i];
        struct socd_result won = socd_resolve(pair);

        if (pos == keymap_socd_pairs[i].pos_a && pair->a_active && !won.a_output) {
            return true;
        }
        if (pos == keymap_socd_pairs[i].pos_b && pair->b_active && !won.b_output) {
            return true;
        }
    }
    return false;
}

/* Ends the Shift of every KM_S key still down, so it never shifts a later press. */
static void clear_weak_mods(struct keymap_state *km)
{
    for (int pos = 0; pos < KEYMAP_KEYS; pos++) {
        km->holds[pos].weak_mods = 0;
    }
}

/* Ends the consumer usage of every key still down, so a consumer key takes over. */
static void clear_consumer(struct keymap_state *km)
{
    for (int pos = 0; pos < KEYMAP_KEYS; pos++) {
        km->holds[pos].consumer = 0;
    }
}

/*
 * A key takes the armed one-shot modifiers, which then end as its own
 * weak modifiers do.  One-shot keys still down arm nothing when they go
 * up, because they modified this key as plain modifiers.
 */
static void take_one_shot(struct keymap_state *km, struct keymap_hold *key)
{
    key->weak_mods |= km->one_shot;
    km->one_shot = 0;
    for (int pos = 0; pos < KEYMAP_KEYS; pos++) {
        km->holds[pos].one_shot = 0;
    }
}

/*
 * Caps Word meets the key a slot now holds.  A letter or - gets Shift
 * until the next press.  A digit without Shift, Backspace, or Delete
 * goes out as it is.  Any other key, and any key pressed with Ctrl,
 * Alt, or GUI held, turns Caps Word off.
 */
static void caps_word_key(struct keymap_state *km, int slot)
{
    const uint8_t shift = KM_MOD_BIT(KC_LSFT) | KM_MOD_BIT(KC_RSFT);
    struct keymap_hold *key = &km->holds[slot];
    uint8_t mods = keymap_get_held(km).mods;
    uint8_t usage = key->usage;

    if (mods & (uint8_t)~shift) {
        km->caps_word = false;
    } else if ((usage >= KC_A && usage <= KC_Z) || usage == KC_MINS) {
        key->weak_mods |= KM_MOD_BIT(KC_LSFT);
    } else if (usage == KC_BSPC || usage == KC_DEL) {
        return;
    } else if (usage < KC_1 || usage > KC_0 || (mods & shift)) {
        km->caps_word = false;
    }
}

/*
 * An action is pressed into a hold slot and reaches the host.  before
 * is what the host saw last.  A keyboard or consumer usage it held goes
 * up in a first report, so the host sees the press as a new key-down.
 * Usage 0 is never held.
 */
static void apply_press(struct keymap_state *km, int slot, uint16_t action,
                        enum hrm_action decision, struct keymap_held before,
                        struct keymap_reports *out)
{
    struct keymap_hold hold;
    struct keymap_held after;
    struct keymap_held up;

    clear_weak_mods(km);
    hold = press_action(km, action, decision);
    if (hold.consumer != 0) {
        clear_consumer(km);
    }
    if (hold.usage != 0 || hold.consumer != 0) {
        take_one_shot(km, &hold);
    }
    km->holds[slot] = hold;
    if (km->caps_word && hold.usage != 0) {
        caps_word_key(km, slot);
    }
    after = keymap_get_held(km);
    up = after;
    up.keys[hold.usage / 8] &= (uint8_t)~usage_bit(hold.usage);
    if (hold.consumer != 0) {
        up.consumer = 0;
    }
    if ((before.keys[hold.usage / 8] & usage_bit(hold.usage)) ||
        (hold.consumer != 0 && before.consumer == hold.consumer)) {
        out->report[out->count++] = up;
    }
    out->report[out->count++] = after;
}

/*
 * The press of a position reaches the host with the action the active
 * layers give it.  A press that resolves from KEYMAP_SOCD_LAYER joins
 * its SOCD pair.
 */
static void apply_key_press(struct keymap_state *km, enum keymap_pos pos, enum hrm_action decision,
                            struct keymap_reports *out)
{
    struct keymap_held before = keymap_get_held(km);
    enum keymap_layer layer = resolve_layer(km, pos);

    if (layer == KEYMAP_SOCD_LAYER) {
        socd_edge(km, pos, true);
    }
    apply_press(km, pos, km->layers[layer][pos], decision, before, out);
}

static void apply_release(struct keymap_state *km, enum keymap_pos pos, struct keymap_reports *out)
{
    km->one_shot |= km->holds[pos].one_shot;
    km->holds[pos] = (struct keymap_hold){0};
    socd_edge(km, pos, false);
    out->report[out->count++] = keymap_get_held(km);
}

static bool oldest_is_undecided(const struct keymap_state *km)
{
    const struct keymap_event *oldest = &km->queue[0];

    return oldest->down && is_tap_hold(resolve(km, oldest->pos)) &&
           oldest->hrm.action == HRM_PENDING;
}

static void drop_oldest(struct keymap_state *km)
{
    km->queued--;
    for (int i = 0; i < km->queued; i++) {
        km->queue[i] = km->queue[i + 1];
    }
}

/* Applies waiting events, oldest first, up to the first undecided tap-hold press. */
static void drain(struct keymap_state *km, struct keymap_reports *out)
{
    while (km->queued > 0 && !oldest_is_undecided(km)) {
        const struct keymap_event *oldest = &km->queue[0];

        if (oldest->down) {
            apply_key_press(km, oldest->pos, oldest->hrm.action, out);
        } else {
            apply_release(km, oldest->pos, out);
        }
        drop_oldest(km);
    }
}

/*
 * Queues an event behind those waiting and applies what it can.  A
 * queue still full after draining starts with an undecided tap-hold
 * press, which becomes a tap to make room.
 */
static void push(struct keymap_state *km, struct keymap_event event, struct keymap_reports *out)
{
    drain(km, out);
    if (km->queued == KEYMAP_QUEUE_LEN) {
        apply_key_press(km, km->queue[0].pos, HRM_TAP, out);
        drop_oldest(km);
        drain(km, out);
    }
    km->queue[km->queued++] = event;
    drain(km, out);
}

/* The waiting press of a position still down, else NULL. */
static struct keymap_event *waiting_press(struct keymap_state *km, enum keymap_pos pos)
{
    for (int i = km->queued - 1; i >= 0; i--) {
        if (km->queue[i].pos == pos) {
            return km->queue[i].down ? &km->queue[i] : NULL;
        }
    }
    return NULL;
}

/* --------------------------------------------------------------------- */

void keymap_init(struct keymap_state *km, const uint16_t (*layers)[KEYMAP_KEYS])
{
    *km = (struct keymap_state){.layers = layers};
    for (int i = 0; i < KEYMAP_SOCD_PAIRS; i++) {
        socd_init(&km->socd[i]);
    }
}

struct keymap_reports keymap_press(struct keymap_state *km, enum keymap_pos pos, uint16_t depth,
                                   uint32_t timestamp_ms)
{
    struct keymap_reports out = {0};

    if ((unsigned int)pos < KEYMAP_KEYS) {
        struct keymap_event press = {.pos = pos, .down = true};
        struct hrm_config cfg = tap_hold_config(pos);

        hrm_press(&press.hrm, timestamp_ms);
        hrm_update(&press.hrm, depth, timestamp_ms, &cfg);
        push(km, press, &out);
    }
    return out;
}

struct keymap_reports keymap_release(struct keymap_state *km, enum keymap_pos pos)
{
    struct keymap_reports out = {0};

    if ((unsigned int)pos < KEYMAP_KEYS) {
        struct keymap_event *press = waiting_press(km, pos);

        if (press != NULL) {
            hrm_release(&press->hrm);
        }
        push(km, (struct keymap_event){.pos = pos}, &out);
    }
    return out;
}

struct keymap_reports keymap_update(struct keymap_state *km, enum keymap_pos pos, uint16_t depth,
                                    uint32_t timestamp_ms)
{
    struct keymap_reports out = {0};
    struct keymap_event *press = waiting_press(km, pos);

    if (press != NULL) {
        struct hrm_config cfg = tap_hold_config(pos);

        hrm_update(&press->hrm, depth, timestamp_ms, &cfg);
        drain(km, &out);
    }
    return out;
}

struct keymap_held keymap_get_held(const struct keymap_state *km)
{
    struct keymap_held held = {.mods = km->one_shot};

    for (int pos = 0; pos < KEYMAP_KEYS; pos++) {
        struct keymap_hold hold = km->holds[pos];

        if (socd_loses(km, (enum keymap_pos)pos)) {
            continue;
        }
        held.mods |= hold.mods;
        held.mods |= hold.weak_mods;
        if (hold.usage != 0) {
            held.keys[hold.usage / 8] |= usage_bit(hold.usage);
        }
        if (hold.consumer != 0) {
            held.consumer = hold.consumer;
        }
    }
    return held;
}
