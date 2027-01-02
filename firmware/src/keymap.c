/*
 * Keymap implementation -- layer resolution, combos, tap-hold
 * decisions, Unicode typing, and the reports the host receives.
 */

#include "keymap.h"

#include <stddef.h>

/* What combo_for_oldest returns when the oldest press is a key of its own. */
#define COMBO_NONE (-1)

/* What combo_for_oldest returns while later presses could still complete a combo. */
#define COMBO_WAIT (-2)

/* What waiting_press returns for a position with no press in the queue. */
#define NOT_WAITING (-1)

_Static_assert(KEYMAP_LAYERS <= 16, "layer masks are 16 bits wide");
_Static_assert(KEYMAP_MAX_REPORTS <= UINT8_MAX, "report counts are 8 bits wide");
_Static_assert(KEYMAP_KEYS <= 64, "position sets are 64 bits wide");
_Static_assert(KEYMAP_COMBO_SLOTS < UINT8_MAX, "combo_of holds a combo index plus 1");
_Static_assert(KEYMAP_COMBOS <= KEYMAP_COMBO_SLOTS, "keymap_combos fits the combo slots");
_Static_assert(KEYMAP_SOCD_PAIRS <= KEYMAP_SOCD_SLOTS, "keymap_socd_pairs fits the SOCD slots");
_Static_assert(KEYMAP_UC_TAPS <= UINT8_MAX, "typing counts taps in 8 bits");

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

/* The bit of a position in a set of positions. */
static uint64_t pos_bit(enum keymap_pos pos)
{
    return (uint64_t)1 << pos;
}

/* L_BASE, the toggled layers, and every layer a hold keeps active. */
static uint16_t active_layers(const struct keymap_state *km)
{
    uint16_t active = (uint16_t)(km->toggled | (1u << L_BASE));

    for (int slot = 0; slot < KEYMAP_HOLDS; slot++) {
        active |= km->holds[slot].layers;
    }
    return active;
}

/* The highest active layer, as its KM_LAYER_BIT.  L_BASE is always active. */
static uint16_t highest_layer_bit(const struct keymap_state *km)
{
    uint16_t active = active_layers(km);
    uint16_t bit = KM_LAYER_BIT(KEYMAP_LAYERS - 1);

    while (!(active & bit)) {
        bit >>= 1;
    }
    return bit;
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
 * Whether a position is a tap-hold key on some layer.  The layer a press
 * resolves through is not known while layer keys ahead of it still wait.
 */
static bool can_be_tap_hold(const struct keymap_state *km, enum keymap_pos pos)
{
    for (int layer = 0; layer < KEYMAP_LAYERS; layer++) {
        if (is_tap_hold(km->layers[layer][pos])) {
            return true;
        }
    }
    return false;
}

/*
 * A position's tap-hold thresholds: its entry in the keymap's table, else
 * the KEYMAP_TAP_HOLD_ defaults.  Depth arrives above rest, so
 * rest_adc is 0.
 */
static struct hrm_config tap_hold_config(const struct keymap_state *km, enum keymap_pos pos)
{
    struct hrm_config cfg = {
            .depth_threshold_adc = KEYMAP_TAP_HOLD_DEPTH_ADC,
            .time_threshold_ms = KEYMAP_TAP_HOLD_TIME_MS,
    };

    for (int i = 0; i < km->hrm_count; i++) {
        if (km->hrm[i].position == pos) {
            cfg.depth_threshold_adc = km->hrm[i].depth_threshold_adc;
            cfg.time_threshold_ms = km->hrm[i].time_threshold_ms;
        }
    }
    return cfg;
}

static bool is_left(enum keymap_pos pos)
{
    for (int i = 0; i < KEYMAP_HAND_KEYS; i++) {
        if (keymap_left_hand[i] == pos) {
            return true;
        }
    }
    return false;
}

/* Whether two finger keys are on one half.  Thumb positions come last in enum keymap_pos. */
static bool same_hand(enum keymap_pos a, enum keymap_pos b)
{
    return a < POS_LT1 && b < POS_LT1 && is_left(a) == is_left(b);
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

static bool is_typing(const struct keymap_state *km)
{
    return km->typing.next < km->typing.count;
}

/* Appends the taps of a sequence part, up to the first with no modifier and no usage. */
static void add_taps(struct keymap_typing *typing, const struct keymap_tap *taps, int len)
{
    for (int i = 0; i < len && (taps[i].mods != 0 || taps[i].usage != 0); i++) {
        typing->taps[typing->count++] = taps[i];
    }
}

/* The usage that types one hex digit: 0-9 on the number row, a-f as letters. */
static uint8_t hex_digit_usage(unsigned int digit)
{
    if (digit == 0) {
        return KC_0;
    }
    return (uint8_t)(digit < 10 ? KC_1 + digit - 1 : KC_A + digit - 10);
}

/* Appends a tap per hex digit of codepoint, with no leading zeros. */
static void add_hex(struct keymap_typing *typing, uint16_t codepoint)
{
    int shift = 12;

    while (shift > 0 && ((codepoint >> shift) & 0x0F) == 0) {
        shift -= 4;
    }
    for (; shift >= 0; shift -= 4) {
        typing->taps[typing->count++] =
                (struct keymap_tap){.usage = hex_digit_usage((codepoint >> shift) & 0x0F)};
    }
}

/* Appends the shortcut keymap_uc_shortcuts lists for codepoint, if any. */
static void add_shortcut(struct keymap_typing *typing, uint16_t codepoint)
{
    for (int i = 0; i < KEYMAP_UC_SHORTCUTS; i++) {
        if (keymap_uc_shortcuts[i].codepoint == codepoint) {
            typing->taps[typing->count++] = keymap_uc_shortcuts[i].tap;
            return;
        }
    }
}

/*
 * A KM_UC press starts typing codepoint the way the current host
 * does.  It uses up the armed one-shot modifiers unsent.  If it types
 * anything, every key still down lets go of its keyboard usage and
 * modifiers, so neither is held while it types or comes back after.
 */
static void start_typing(struct keymap_state *km, uint16_t codepoint)
{
    const struct keymap_uc_input *input = &keymap_uc_inputs[km->uc_host];
    struct keymap_typing *typing = &km->typing;

    *typing = (struct keymap_typing){0};
    if (input->method == KEYMAP_UC_SHORTCUT) {
        add_shortcut(typing, codepoint);
    } else {
        add_taps(typing, input->open, KEYMAP_UC_OPEN_TAPS);
        add_hex(typing, codepoint);
        add_taps(typing, input->close, KEYMAP_UC_CLOSE_TAPS);
    }
    km->one_shot = 0;
    for (int slot = 0; slot < KEYMAP_HOLDS; slot++) {
        km->holds[slot].one_shot = 0;
        if (typing->count > 0) {
            km->holds[slot].usage = 0;
            km->holds[slot].mods = 0;
        }
    }
}

/*
 * The next tap of the sequence reaches the host: its modifiers and
 * usage down, then up.  The last one goes up into what is held.
 */
static void type_tap(struct keymap_state *km, struct keymap_reports *out)
{
    struct keymap_tap tap = km->typing.taps[km->typing.next++];
    struct keymap_held down = {.mods = tap.mods, .consumer = keymap_get_held(km).consumer};
    struct keymap_held up = {.consumer = down.consumer};

    if (tap.usage != 0) {
        down.keys[tap.usage / 8] |= usage_bit(tap.usage);
    }
    km->typing.last_ms = km->now_ms;
    out->report[out->count++] = down;
    out->report[out->count++] = is_typing(km) ? up : keymap_get_held(km);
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
 * holds nothing: it flips Caps Word here instead, and UC_NEXT moves
 * KM_UC keys to the next host.  An id past the table holds nothing.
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
    case KEYMAP_MACRO_UC_NEXT:
        km->uc_host = (enum keymap_uc_host)((km->uc_host + 1) % KEYMAP_UC_HOSTS);
        break;
    }
    return hold;
}

/*
 * What an action holds from the moment its press applies.  KM_TG holds
 * nothing: it flips its layer here instead.  KM_TH and KM_HRM hold their
 * tap key, or once decision is HRM_HOLD, the layer in bits 8-11 or the
 * modifier in bits 8-10.  KM_UC holds nothing: it starts typing its
 * codepoint here.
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
    case KM_KIND_UC:
        start_typing(km, action & ~KM_KIND_UC);
        break;
    default:
        break;
    }
    return hold;
}

/*
 * Tells the SOCD pairs of pos whose layer is in layers that pos went
 * down or up.  A release names every layer: it changes nothing in a
 * pair the press did not join.
 */
static void socd_edge(struct keymap_state *km, enum keymap_pos pos, uint16_t layers, bool down)
{
    for (int i = 0; i < km->socd_count; i++) {
        const struct keymap_socd_pair *keys = &km->socd_pairs[i];
        struct socd_pair *pair = &km->socd[i];

        if (!(layers & KM_LAYER_BIT(keys->layer))) {
            continue;
        }
        if (pos == keys->pos_a && down) {
            socd_press_a(pair);
        } else if (pos == keys->pos_a) {
            socd_release_a(pair);
        } else if (pos == keys->pos_b && down) {
            socd_press_b(pair);
        } else if (pos == keys->pos_b) {
            socd_release_b(pair);
        }
    }
}

/* True while pos is down in a SOCD pair whose other key was pressed later and is still down. */
static bool socd_loses(const struct keymap_state *km, enum keymap_pos pos)
{
    for (int i = 0; i < km->socd_count; i++) {
        const struct socd_pair *pair = &km->socd[i];
        struct socd_result won = socd_resolve(pair);

        if (pos == km->socd_pairs[i].pos_a && pair->a_active && !won.a_output) {
            return true;
        }
        if (pos == km->socd_pairs[i].pos_b && pair->b_active && !won.b_output) {
            return true;
        }
    }
    return false;
}

/* Ends the Shift of every KM_S key still down, so it never shifts a later press. */
static void clear_weak_mods(struct keymap_state *km)
{
    for (int slot = 0; slot < KEYMAP_HOLDS; slot++) {
        km->holds[slot].weak_mods = 0;
    }
}

/* Ends the consumer usage of every key still down, so a consumer key takes over. */
static void clear_consumer(struct keymap_state *km)
{
    for (int slot = 0; slot < KEYMAP_HOLDS; slot++) {
        km->holds[slot].consumer = 0;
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
    for (int slot = 0; slot < KEYMAP_HOLDS; slot++) {
        km->holds[slot].one_shot = 0;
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
 * Usage 0 is never held.  The first tap of a KM_UC sequence does the
 * same with the usage it types.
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
    if (is_typing(km)) {
        uint8_t first = km->typing.taps[0].usage;

        if (before.keys[first / 8] & usage_bit(first)) {
            out->report[out->count++] = (struct keymap_held){.consumer = before.consumer};
        }
        type_tap(km, out);
        return;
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
 * layers give it.  It joins each SOCD pair of the layer it resolves
 * from.
 */
static void apply_key_press(struct keymap_state *km, enum keymap_pos pos, enum hrm_action decision,
                            struct keymap_reports *out)
{
    struct keymap_held before = keymap_get_held(km);
    enum keymap_layer layer = resolve_layer(km, pos);

    socd_edge(km, pos, KM_LAYER_BIT(layer), true);
    apply_press(km, pos, km->layers[layer][pos], decision, before, out);
}

/* The hold slot of a position: its own, or that of the output of the combo that took its press. */
static int hold_slot(const struct keymap_state *km, enum keymap_pos pos)
{
    return km->combo_of[pos] != 0 ? KEYMAP_KEYS + km->combo_of[pos] - 1 : (int)pos;
}

/*
 * A position went up and empties its hold slot.  The first key of a combo
 * to go up empties the slot of the combo's output.
 */
static void apply_release(struct keymap_state *km, enum keymap_pos pos, struct keymap_reports *out)
{
    int slot = hold_slot(km, pos);

    km->combo_of[pos] = 0;
    km->one_shot |= km->holds[slot].one_shot;
    km->holds[slot] = (struct keymap_hold){0};
    socd_edge(km, pos, KM_ALL_LAYERS, false);
    out->report[out->count++] = keymap_get_held(km);
}

static bool oldest_is_undecided(const struct keymap_state *km)
{
    const struct keymap_event *oldest = &km->queue[0];

    return oldest->down && is_tap_hold(resolve(km, oldest->pos)) &&
           oldest->hrm.action == HRM_PENDING;
}

/* Removes the waiting event at index. */
static void drop(struct keymap_state *km, int index)
{
    km->queued--;
    for (int i = index; i < km->queued; i++) {
        km->queue[i] = km->queue[i + 1];
    }
}

/* The positions of a combo, as a set. */
static uint64_t combo_keys(const struct keymap_combo *combo)
{
    uint64_t keys = 0;

    for (int i = 0; i < KEYMAP_COMBO_MAX_KEYS && combo->positions[i] != POS_NONE; i++) {
        keys |= pos_bit(combo->positions[i]);
    }
    return keys;
}

/* The combo of exactly these positions that applies on the layer of bit top, else COMBO_NONE. */
static int combo_of_keys(const struct keymap_state *km, uint16_t top, uint64_t keys)
{
    for (int i = 0; i < km->combo_count; i++) {
        if ((km->combos[i].layers & top) && combo_keys(&km->combos[i]) == keys) {
            return i;
        }
    }
    return COMBO_NONE;
}

/* How many combos that apply on the layer of bit top have all of these positions. */
static int combos_with_keys(const struct keymap_state *km, uint16_t top, uint64_t keys)
{
    int count = 0;

    for (int i = 0; i < km->combo_count; i++) {
        count += (km->combos[i].layers & top) && (keys & ~combo_keys(&km->combos[i])) == 0;
    }
    return count;
}

/*
 * Whether the oldest waiting event, a press, starts a combo: the
 * combo's index, COMBO_NONE when the press is a key of its own, or
 * COMBO_WAIT while later presses could still complete a combo.  With
 * closed set, the chord ends where the queue does, so nothing waits.
 *
 * The chord is the oldest press and the presses behind it, while some
 * combo has all of them.  Releases of other positions do not break it,
 * but a position that went up cannot join it, because its release
 * would then apply after the combo.  keymap.h lists what closes it.
 *
 * Only the combos of the highest active layer count.  Every event
 * ahead of the oldest press has applied, so that is the highest layer
 * active when the press went down.
 */
static int combo_for_oldest(const struct keymap_state *km, bool closed)
{
    uint32_t start_ms = km->queue[0].hrm.press_start_ms;
    uint16_t top = highest_layer_bit(km);
    uint64_t chord = 0;
    uint64_t released = 0;
    int combo = COMBO_NONE;

    for (int i = 0; i < km->queued; i++) {
        const struct keymap_event *event = &km->queue[i];
        uint64_t key = pos_bit(event->pos);

        if (!event->down && (chord & key)) {
            return combo;
        }
        if (!event->down) {
            released |= key;
            continue;
        }
        if ((released & key) || event->hrm.press_start_ms - start_ms > KEYMAP_COMBO_TIMEOUT_MS ||
            combos_with_keys(km, top, chord | key) == 0) {
            return combo;
        }
        chord |= key;
        if (combo_of_keys(km, top, chord) != COMBO_NONE) {
            combo = combo_of_keys(km, top, chord);
        }
    }
    if (closed || km->now_ms - start_ms > KEYMAP_COMBO_TIMEOUT_MS) {
        return combo;
    }
    if (combo_of_keys(km, top, chord) != COMBO_NONE && combos_with_keys(km, top, chord) == 1) {
        return combo;
    }
    return COMBO_WAIT;
}

/*
 * A combo reaches the host in place of its keys.  Their presses, the
 * first waiting press of each, leave the queue, and each position
 * remembers the combo until it goes up.
 */
static void apply_combo(struct keymap_state *km, int combo, struct keymap_reports *out)
{
    uint64_t keys = combo_keys(&km->combos[combo]);
    int i = 0;

    while (i < km->queued) {
        const struct keymap_event *event = &km->queue[i];

        if (event->down && (keys & pos_bit(event->pos))) {
            keys &= ~pos_bit(event->pos);
            km->combo_of[event->pos] = (uint8_t)(combo + 1);
            drop(km, i);
        } else {
            i++;
        }
    }
    apply_press(km, KEYMAP_KEYS + combo, km->combos[combo].output, HRM_TAP, keymap_get_held(km),
                out);
}

/*
 * Applies waiting events, oldest first, up to the first press that
 * still waits: on a combo, or on its own tap-hold decision.  Nothing
 * applies while a KM_UC key types.
 */
static void drain(struct keymap_state *km, struct keymap_reports *out)
{
    while (km->queued > 0 && !is_typing(km)) {
        const struct keymap_event *oldest = &km->queue[0];
        int combo = oldest->down ? combo_for_oldest(km, false) : COMBO_NONE;

        if (combo == COMBO_WAIT || (combo == COMBO_NONE && oldest_is_undecided(km))) {
            return;
        }
        if (combo != COMBO_NONE) {
            apply_combo(km, combo, out);
        } else if (oldest->down) {
            apply_key_press(km, oldest->pos, oldest->hrm.action, out);
            drop(km, 0);
        } else {
            apply_release(km, oldest->pos, out);
            drop(km, 0);
        }
    }
}

/*
 * Queues an event behind those waiting and applies what it can.  A
 * queue still full after draining waits on a KM_UC key typing, whose
 * taps then all go out, or starts with a press that waits.  To make
 * room its chord closes as it stands: a complete combo applies, else
 * the press is a key of its own, and a tap if undecided.
 */
static void push(struct keymap_state *km, struct keymap_event event, struct keymap_reports *out)
{
    drain(km, out);
    if (km->queued == KEYMAP_QUEUE_LEN && is_typing(km)) {
        while (is_typing(km)) {
            type_tap(km, out);
        }
        drain(km, out);
    }
    if (km->queued == KEYMAP_QUEUE_LEN) {
        enum hrm_action decision = km->queue[0].hrm.action;
        int combo = combo_for_oldest(km, true);

        if (combo != COMBO_NONE) {
            apply_combo(km, combo, out);
        } else {
            apply_key_press(km, km->queue[0].pos, decision == HRM_HOLD ? HRM_HOLD : HRM_TAP, out);
            drop(km, 0);
        }
        drain(km, out);
    }
    km->queue[km->queued++] = event;
    drain(km, out);
}

/* The queue index of the waiting press of a position still down, else NOT_WAITING. */
static int waiting_press(const struct keymap_state *km, enum keymap_pos pos)
{
    for (int i = km->queued - 1; i >= 0; i--) {
        if (km->queue[i].pos == pos) {
            return km->queue[i].down ? i : NOT_WAITING;
        }
    }
    return NOT_WAITING;
}

/*
 * A key at pos goes down.  Unless it can be a tap-hold key, it makes the
 * undecided keys of its hand taps.  Presses of plain keys carry a
 * decision too, which nothing reads.
 */
static void decide_by_press(struct keymap_state *km, enum keymap_pos pos)
{
    if (can_be_tap_hold(km, pos)) {
        return;
    }
    for (int i = 0; i < km->queued; i++) {
        if (km->queue[i].down && same_hand(km->queue[i].pos, pos)) {
            hrm_make_tap(&km->queue[i].hrm);
        }
    }
}

/*
 * The waiting press at index tapped is about to go up, so its key was
 * tapped after every press ahead of it.
 */
static void decide_by_tap(struct keymap_state *km, int tapped)
{
    for (int i = 0; i < tapped; i++) {
        struct keymap_event *event = &km->queue[i];

        if (event->down && !same_hand(event->pos, km->queue[tapped].pos)) {
            struct hrm_config cfg = tap_hold_config(km, event->pos);

            hrm_other_tapped(&event->hrm, &cfg);
        }
    }
}

/* --------------------------------------------------------------------- */

void keymap_init(struct keymap_state *km, const uint16_t (*layers)[KEYMAP_KEYS])
{
    *km = (struct keymap_state){
            .layers = layers,
            .hrm = keymap_hrm_table,
            .hrm_count = KEYMAP_HRM_COUNT,
            .combos = keymap_combos,
            .combo_count = KEYMAP_COMBOS,
            .socd_pairs = keymap_socd_pairs,
            .socd_count = KEYMAP_SOCD_PAIRS,
            .uc_host = KEYMAP_UC_DEFAULT_HOST,
    };
    for (int i = 0; i < KEYMAP_SOCD_SLOTS; i++) {
        socd_init(&km->socd[i]);
    }
}

void keymap_set_hrm(struct keymap_state *km, const struct keymap_hrm *table, uint8_t count)
{
    km->hrm = table;
    km->hrm_count = count;
}

void keymap_set_combos(struct keymap_state *km, const struct keymap_combo *combos, uint8_t count)
{
    km->combos = combos;
    km->combo_count = count < KEYMAP_COMBO_SLOTS ? count : KEYMAP_COMBO_SLOTS;
}

void keymap_set_socd(struct keymap_state *km, const struct keymap_socd_pair *pairs, uint8_t count)
{
    km->socd_pairs = pairs;
    km->socd_count = count < KEYMAP_SOCD_SLOTS ? count : KEYMAP_SOCD_SLOTS;
}

struct keymap_reports keymap_press(struct keymap_state *km, enum keymap_pos pos, uint16_t depth,
                                   uint32_t timestamp_ms)
{
    struct keymap_reports out = {0};

    if ((unsigned int)pos < KEYMAP_KEYS) {
        struct keymap_event press = {.pos = pos, .down = true};
        struct hrm_config cfg = tap_hold_config(km, pos);

        km->now_ms = timestamp_ms;
        hrm_press(&press.hrm, timestamp_ms);
        hrm_update(&press.hrm, depth, timestamp_ms, &cfg);
        decide_by_press(km, pos);
        push(km, press, &out);
    }
    return out;
}

struct keymap_reports keymap_release(struct keymap_state *km, enum keymap_pos pos)
{
    struct keymap_reports out = {0};

    if ((unsigned int)pos < KEYMAP_KEYS) {
        int press = waiting_press(km, pos);

        if (press != NOT_WAITING) {
            decide_by_tap(km, press);
            hrm_release(&km->queue[press].hrm);
        }
        push(km, (struct keymap_event){.pos = pos}, &out);
    }
    return out;
}

struct keymap_reports keymap_update(struct keymap_state *km, enum keymap_pos pos, uint16_t depth,
                                    uint32_t timestamp_ms)
{
    struct keymap_reports out = {0};
    int press = waiting_press(km, pos);

    if (press != NOT_WAITING) {
        struct hrm_config cfg = tap_hold_config(km, pos);

        km->now_ms = timestamp_ms;
        hrm_update(&km->queue[press].hrm, depth, timestamp_ms, &cfg);
        drain(km, &out);
    }
    return out;
}

struct keymap_reports keymap_tick(struct keymap_state *km, uint32_t timestamp_ms)
{
    struct keymap_reports out = {0};

    km->now_ms = timestamp_ms;
    if (is_typing(km) && timestamp_ms - km->typing.last_ms >= KEYMAP_UC_TAP_MS) {
        type_tap(km, &out);
        drain(km, &out);
    }
    return out;
}

struct keymap_held keymap_get_held(const struct keymap_state *km)
{
    struct keymap_held held = {.mods = km->one_shot};

    for (int slot = 0; slot < KEYMAP_HOLDS; slot++) {
        struct keymap_hold hold = km->holds[slot];

        if (slot < KEYMAP_KEYS && socd_loses(km, (enum keymap_pos)slot)) {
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

bool keymap_ignores_reversal(const struct keymap_state *km, enum keymap_pos pos,
                             uint32_t timestamp_ms)
{
    const struct keymap_hold *hold = &km->holds[hold_slot(km, pos)];
    struct hrm_config cfg = tap_hold_config(km, pos);
    bool combo_late = timestamp_ms - km->queue[0].hrm.press_start_ms > KEYMAP_COMBO_TIMEOUT_MS;

    switch (waiting_press(km, pos)) {
    case NOT_WAITING:
        return hold->mods != 0 || hold->layers != 0;
    case 0:
        return !oldest_is_undecided(km) || hrm_may_hold(&km->queue[0].hrm, &cfg) ||
               combo_for_oldest(km, combo_late) == COMBO_WAIT;
    default:
        return true;
    }
}
