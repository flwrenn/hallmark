/*
 * Keymap -- turns key positions going down and up into the HID
 * keyboard usages and modifiers held now.
 *
 * Pure C module, no RTOS dependencies.  Runs on the central device
 * after rapid trigger, one call per press or release event.
 *
 * Each press resolves its position through the active layers once and
 * records what that action holds.  The release clears the record, so a
 * key releases what it pressed even if the layers changed meanwhile.
 * Momentary layers and HID output are the union of those records, so
 * a layer or usage stays held until its last holder lets go.
 *
 * A press of a usage already held, such as [ rolled into { (Shift and
 * [), yields two reports: the usage up, then down again.  The host sees
 * a key-down only when the usage was up in the report before.
 *
 * The Shift of a KM_S key is the exception.  It lasts while the key is
 * down, and only until the next press of any position, so a key rolled
 * into a shifted key is not shifted too.  It does not come back when
 * that later key goes up.
 *
 * Handled: basic and modifier keycodes, KM_S, KM_MO, KM_TG, and
 * KC_TRNS.  Every other action kind holds nothing yet.
 */

#ifndef KEYMAP_H
#define KEYMAP_H

#include "keymap_config.h"

#include <stdint.h>

/* ---------------------------------------------------------------------
 * Types
 * ------------------------------------------------------------------ */

/* Bytes in the bitmap of non-modifier keyboard usages, 0x00 to 0xDF. */
#define KEYMAP_USAGE_BYTES (KC_LCTL / 8)

/**
 * Keyboard usages (HID usage page 0x07) held now.  Shaped so the HID
 * module can build either a 6KRO boot report or an NKRO bitmap.
 *
 * @mods  Bit n set: modifier usage 0xE0 + n is held.  Same layout as
 *        the modifier byte of a HID keyboard report.
 * @keys  Bit (u % 8) of keys[u / 8] set: usage u is held.  Usage 0
 *        (no event) is never set.
 */
struct keymap_held {
    uint8_t mods;
    uint8_t keys[KEYMAP_USAGE_BYTES];
};

/* Most reports one press or release yields. */
#define KEYMAP_MAX_REPORTS 2

/**
 * The reports one press or release yields, to send to the host in
 * order.
 *
 * @count   Reports in report[].  0 for an ignored event, 2 for a press
 *          of a usage already held, else 1.
 * @report  The last one is what keymap_get_held returns after the event.
 *          With two, the first is the same with the pressed usage up.
 */
struct keymap_reports {
    uint8_t count;
    struct keymap_held report[KEYMAP_MAX_REPORTS];
};

/**
 * What one position holds, decided when it went down.  Only weak_mods
 * changes before the release.  All zero while the position is up.
 *
 * @usage      Non-modifier keyboard usage, 0 for none.
 * @mods       Modifier bits held until the release, laid out as
 *             keymap_held.mods.  A modifier keycode sets its bit here.
 * @weak_mods  Modifier bits held only until the next press of any
 *             position, same layout.  A KM_S key sets its Shift here.
 *             At most one position has any: the latest one pressed.
 * @layers     Bit per layer this position keeps active.
 */
struct keymap_hold {
    uint8_t usage;
    uint8_t mods;
    uint8_t weak_mods;
    uint16_t layers;
};

/**
 * Keymap runtime state.  Initialise with keymap_init() before first
 * use.  Fields are private to keymap.c.
 *
 * @layers   Layer arrays, indexed [layer][position].
 * @holds    What each position holds.
 * @toggled  Bit per layer, flipped by each KM_TG press.
 */
struct keymap_state {
    const uint16_t (*layers)[KEYMAP_KEYS];
    struct keymap_hold holds[KEYMAP_KEYS];
    uint16_t toggled;
};

/* ---------------------------------------------------------------------
 * API
 * ------------------------------------------------------------------ */

/**
 * Initialise (or reset) the keymap: every position up, no layer
 * toggled, so only L_BASE is active.
 *
 * @layers  KEYMAP_LAYERS layer arrays of KEYMAP_KEYS actions each.
 *          The firmware passes keymap_layers.  Must outlive the state.
 */
void keymap_init(struct keymap_state *km, const uint16_t (*layers)[KEYMAP_KEYS]);

/**
 * A position went down.  Resolves it through the active layers: the
 * highest active layer whose entry is not KC_TRNS wins, and L_BASE is
 * always active.  A KM_TG action flips its layer here.
 *
 * Every press first ends the Shift of any KM_S key still down, whatever
 * the new position is bound to.  A KM_S key therefore shifts the keys
 * already down when it is pressed, and nothing pressed after it.
 *
 * POS_NONE is ignored, ends no Shift, and yields no report.
 *
 * Release a position before pressing it again.  A second press with no
 * release resolves the position again, and a KM_TG flips twice.  Rapid
 * trigger alternates the two.
 *
 * Returns the reports to send for this press.  If another position
 * already holds the usage the press resolves to, the first report
 * releases it so the second presses it again.
 */
struct keymap_reports keymap_press(struct keymap_state *km, enum keymap_pos pos);

/**
 * A position went up.  Releases whatever its press held.  POS_NONE is
 * ignored and yields no report.
 *
 * Returns the report to send for this release.
 */
struct keymap_reports keymap_release(struct keymap_state *km, enum keymap_pos pos);

/**
 * Keyboard usages and modifiers held now.  The modifiers are those of
 * every modifier key down, plus Shift while a KM_S key is the latest
 * press and still down.  The last report keymap_press or
 * keymap_release returned is the same.
 */
struct keymap_held keymap_get_held(const struct keymap_state *km);

#endif /* KEYMAP_H */
