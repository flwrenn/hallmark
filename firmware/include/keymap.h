/*
 * Keymap -- turns key positions going down and up, and how deep each
 * is pressed, into the HID keyboard reports the host receives.
 *
 * Pure C module, no RTOS dependencies.  Runs on the central device
 * after rapid trigger.  Each scan feeds it in this order:
 *
 *   1. keymap_tick once, with the scan's time
 *   2. keymap_update for each position still down from an earlier scan
 *   3. keymap_release for each position that went up, in the order they
 *      went down
 *   4. keymap_press for each position that went down, with its first
 *      depth sample
 *
 * Depth first, so a tap-hold key that reaches its hold depth or its time
 * this scan has reached it before any edge of the same scan decides the
 * key or forces it to a tap (see KEYMAP_QUEUE_LEN below).  Releases
 * before presses, so a key let go this scan holds nothing, no usage,
 * Shift, or layer, when the new press applies.  Releases in the order of
 * the presses, so of two keys rolled and let go in one scan, neither was
 * tapped while the other was down.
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
 * Tap-hold keys.  A KM_HRM key holds its modifier, and a KM_TH key its
 * layer, once decided as a hold.  Decided as a tap, either presses its
 * tap key.  home_row_mod.h decides each press with the position's
 * keymap_hrm_table thresholds, or KEYMAP_TAP_HOLD_DEPTH_ADC and
 * KEYMAP_TAP_HOLD_TIME_MS where the table has none:
 *
 *   a key of the other hand, or a thumb  hold, if it is past its depth
 *   key, went down and up since          threshold by then
 *   down for the time threshold          hold
 *   a key of the same hand went down     tap, unless that key is a
 *                                        tap-hold key on some layer
 *   released before any of these         tap: a press, then a release
 *
 * Depth alone does not decide, because a letter pushed to the bottom
 * reads the same as a hold until it comes up.  A roll across the hands
 * types letters: the first key comes up before the second.  A roll on
 * one hand types letters in either order.  Tap-hold keys of one hand do
 * not decide each other, so they stack: a tap of the other hand makes
 * each of them that is past its depth a hold.  A thumb key is on neither
 * hand.
 *
 * Every press and release after an undecided tap-hold press waits, in
 * order, until it is decided, then applies as if the decision had been
 * known when it went down.  The host sees each key in the order it went
 * down and up, with the modifiers and layers held at that moment.
 * Releases wait too: a Shift key let go while a home row key is
 * undecided still shifts that key's tap.
 *
 * When KEYMAP_QUEUE_LEN events wait, the oldest press applies so the
 * next event fits.  Undecided, it becomes a tap: its usage goes down
 * then and stays held until the key's release, and later depth samples
 * no longer turn it into a hold.  Waiting on a combo, its chord closes
 * as it stands.
 *
 * Combos.  A combo is a chord: every position of one keymap_combos
 * entry going down no more than KEYMAP_COMBO_TIMEOUT_MS after the
 * first.  It presses the entry's output in place of its keys, which
 * hold nothing of their own.  The output goes up when the first of its
 * keys goes up.  The output is not resolved through the layers, and a
 * tap-hold action as an output is its tap.
 *
 * A combo applies on the layers its entry names.  It chords only
 * while the highest active layer is one of them, whatever layers are
 * active below it and whatever layer its positions resolve from.  The
 * layers are those held when the chord's first key went down, as for
 * a press behind a tap-hold key, and a layer key that goes up before
 * the chord closes does not change them.  The combos of other layers
 * do not exist for that chord: a press of a position in no combo of
 * the highest active layer does not wait.
 *
 * A press of a position in such a combo waits, like a key behind an
 * undecided tap-hold key, while a combo could still form.  The chord
 * is that press and the presses after it, as long as some combo has
 * all of them.  It closes at the first of:
 *
 *   a press that fits no combo with the chord, or of a position that
 *   went up since the chord began
 *   the release of one of the chord's keys
 *   the first sample more than KEYMAP_COMBO_TIMEOUT_MS after the
 *   chord's first press
 *   a complete chord that no longer combo contains
 *
 * A closed chord presses the longest combo its first keys complete.
 * If they complete none, its first press is a key of its own, and the
 * press after it starts a chord in turn.  Either way the host sees the
 * combo or the keys in the order they went down, where the chord's
 * first key was.
 *
 * Combos come before tap-hold: a chord takes its keys whatever has
 * decided them, and a tap-hold key that is not part of a combo is decided
 * as before, from the moment it went down.
 *
 * SOCD pairs.  A press at a position of a keymap_socd_pairs entry
 * joins that pair when it resolves from the layer the entry names.
 * While both keys of a pair are down, the one pressed first is left out
 * of the report, as socd.h resolves it.  It comes back when the later
 * key goes up.  A press of the same position that resolves from another
 * layer is not cleaned.
 *
 * Macros.  A KM_MACRO key does what keymap_macros says for its id.  A
 * KEYMAP_MACRO_KEY holds its usage and, as a KM_S key holds its Shift,
 * its modifiers until the next press.  A KEYMAP_MACRO_CONSUMER holds
 * one consumer usage (HID usage page 0x0C), which no keyboard report
 * can carry.  It is reported in keymap_held.consumer, and sending it
 * to the host belongs to the HID module.  The report has room for one
 * consumer usage: a consumer key takes over from one still down, which
 * does not come back when the later key goes up.
 *
 * One-shot modifiers.  A KM_OS key, or a KEYMAP_MACRO_ONE_SHOT macro
 * such as OS_HYPR, holds its modifiers while it is down, as a modifier
 * key does.  If it goes up before any key is pressed, its modifiers are
 * armed: they stay held, the next key takes them, and they end with
 * that key, at its release or at the next press, whichever comes
 * first.  A key here is a press that holds a keyboard or consumer
 * usage, or a KM_UC key, which uses them up unsent.  Layer keys,
 * modifier keys, and other one-shot keys do not use the modifiers
 * up, so one-shot keys stack and survive the release
 * of the layer key that reached them.  Pressing a one-shot key while
 * its modifiers are armed disarms them instead: a second tap cancels
 * the first.  Nothing else ends armed modifiers, and they do not time
 * out.
 *
 * Caps Word.  A KEYMAP_MACRO_CAPS_WORD macro, CW_TOGG, turns Caps Word
 * on, or off again.  While it is on, each key pressed is one of three:
 *
 *   a letter or -                         sent with Shift, as a KM_S
 *                                         key sends its Shift
 *   a digit without Shift, Backspace,     sent as it is
 *   or Delete
 *   any other key, and any key pressed    turns Caps Word off, then
 *   with Ctrl, Alt, or GUI held           sent as it is
 *
 * A key is a press that holds a keyboard usage, so modifier, layer,
 * and consumer keys leave Caps Word as it is.  _ is - with Shift, and
 * carries the word on.  Caps Word does not time out.
 *
 * Unicode.  A KM_UC key types its codepoint as key taps, the way
 * keymap_uc_inputs gives for the host chosen now (keymap_config.h):
 * its macOS shortcut, or an input method's sequence of hex digits.
 * UC_NEXT, a KEYMAP_MACRO_UC_NEXT macro, chooses the next host.
 *
 * The first tap goes out when the press applies, and each later one
 * at the first keymap_tick KEYMAP_UC_TAP_MS after the one before, so
 * the host's input method keeps up.  Each tap is two reports: its
 * modifiers and usage down, then up.  While the key types:
 *
 *   - Each tap carries only its own modifiers and keyboard usage.  A
 *     key still down when the press applies lets go of its keyboard
 *     usage and modifiers then, and holds neither until its release.
 *     Brought back after, its usage would type twice, and a modifier
 *     could go down and up alone, a lone tap that opens a menu or, on
 *     the compose key, starts a second compose.  If its usage is the
 *     one the first tap types, it goes up in a report of its own, so
 *     the host sees a fresh press.  A modifier the first tap taps
 *     alone, such as the compose key of WinCompose, gets no fresh
 *     press: the host saw it go down, and is already composing.  A
 *     held consumer usage stays: its report is a separate one, and it
 *     cannot type twice.
 *   - Every later event waits, in order, as behind an undecided
 *     tap-hold key.  If KEYMAP_QUEUE_LEN events wait, the rest of the
 *     sequence goes out at once so the next event fits.
 *
 * A KM_UC key is a key to the one-shot modifiers: it uses up the armed
 * ones without sending them.  It holds no usage, so it leaves Caps
 * Word as it is.  A codepoint a macOS host has no shortcut for types
 * nothing.
 *
 * Handled: basic and modifier keycodes, KM_S, KM_MO, KM_TG, KM_TH,
 * KM_HRM, KM_OS, KM_MACRO, KM_UC, KC_TRNS, the SOCD pairs, and combos.
 */

#ifndef KEYMAP_H
#define KEYMAP_H

#include "home_row_mod.h"
#include "keymap_config.h"
#include "socd.h"

#include <stdbool.h>
#include <stdint.h>

/* ---------------------------------------------------------------------
 * Types
 * ------------------------------------------------------------------ */

/* Bytes in the bitmap of non-modifier keyboard usages, 0x00 to 0xDF. */
#define KEYMAP_USAGE_BYTES (KC_LCTL / 8)

/* Most key events, the undecided tap-hold press included, that wait. */
#define KEYMAP_QUEUE_LEN 8

/*
 * Most combos and SOCD pairs the keymap takes, from keymap_combos and
 * keymap_socd_pairs or from a table keymap_set_combos or
 * keymap_set_socd passes.
 */
#define KEYMAP_COMBO_SLOTS 32
#define KEYMAP_SOCD_SLOTS  4

/* Hold slots: one per position, then one per combo. */
#define KEYMAP_HOLDS (KEYMAP_KEYS + KEYMAP_COMBO_SLOTS)

/*
 * Most taps of one KM_UC sequence: an input method's open and close
 * taps around four hex digits, all a codepoint below 0x8000 needs.
 */
#define KEYMAP_UC_TAPS (KEYMAP_UC_OPEN_TAPS + 4 + KEYMAP_UC_CLOSE_TAPS)

/*
 * Most reports one call yields: every waiting event and the new one,
 * two reports each, and the rest of one KM_UC sequence, two a tap.
 */
#define KEYMAP_MAX_REPORTS (2 * (KEYMAP_QUEUE_LEN + 1) + 2 * KEYMAP_UC_TAPS)

/**
 * What the host should see held now: keyboard usages (HID usage page
 * 0x07) and one consumer usage (page 0x0C).  The keyboard part is
 * shaped so the HID module can build either a 6KRO boot report or an
 * NKRO bitmap.  The consumer usage needs a report of its own.
 *
 * @mods      Bit n set: modifier usage 0xE0 + n is held.  Same layout
 *            as the modifier byte of a HID keyboard report.
 * @keys      Bit (u % 8) of keys[u / 8] set: usage u is held.  Usage 0
 *            (no event) is never set.
 * @consumer  Consumer usage held, 0 for none.
 */
struct keymap_held {
    uint8_t mods;
    uint8_t keys[KEYMAP_USAGE_BYTES];
    uint16_t consumer;
};

/**
 * The reports one call yields, to send to the host in order.
 *
 * @count   Reports in report[].  0 when nothing reached the host: the
 *          event was ignored, or it waits, or no KM_UC tap was due.
 * @report  Oldest first: one per event applied, and two for a press of
 *          a keyboard or consumer usage already held: the first is the
 *          second with that usage up.  A KM_UC tap is two, down then
 *          up.  Unless a KM_UC sequence is still typing, the last one
 *          is what keymap_get_held returns after the call.
 */
struct keymap_reports {
    uint8_t count;
    struct keymap_held report[KEYMAP_MAX_REPORTS];
};

/**
 * What one position, or the output of one combo, holds, decided when
 * its press applied.  All zero while it is up, and for a position
 * whose press a combo took.
 *
 * @usage      Non-modifier keyboard usage, 0 for none.
 * @mods       Modifier bits held until the release, laid out as
 *             keymap_held.mods.  A modifier keycode sets its bit here.
 * @weak_mods  Modifier bits held only until the next press of any
 *             position, same layout.  A KM_S key sets its Shift here,
 *             a key macro its modifiers, a key the armed one-shot
 *             modifiers it takes, and Caps Word the Shift of a letter.
 *             At most one position has any: the latest one pressed.
 * @layers     Bit per layer this position keeps active.
 * @consumer   Consumer usage, 0 for none.  Held only until the next
 *             press of a consumer key, so at most one position has one.
 * @one_shot   Modifier bits a one-shot key arms when it goes up.
 *             Cleared when a key is pressed first.
 */
struct keymap_hold {
    uint8_t usage;
    uint8_t mods;
    uint8_t weak_mods;
    uint8_t one_shot;
    uint16_t layers;
    uint16_t consumer;
};

/**
 * A press or release not applied yet.
 *
 * @pos   Position that went down or up.
 * @down  true for a press.
 * @hrm   A press's tap-hold decision so far, from its own depth and
 *        time, and the time it went down.  Kept for every press,
 *        because its action is resolved only when it applies.  Unused
 *        for a release.
 */
struct keymap_event {
    enum keymap_pos pos;
    bool down;
    struct hrm_key_state hrm;
};

/**
 * The taps of the KM_UC sequence being typed.  Typing while next is
 * below count.
 *
 * @taps     The sequence, first tap first.
 * @count    Taps in taps[].
 * @next     The tap to send next.
 * @last_ms  When the latest tap went out.
 */
struct keymap_typing {
    struct keymap_tap taps[KEYMAP_UC_TAPS];
    uint8_t count;
    uint8_t next;
    uint32_t last_ms;
};

/**
 * Keymap runtime state.  Initialise with keymap_init() before first
 * use.  Fields are private to keymap.c.
 *
 * @layers   Layer arrays, indexed [layer][position].
 * @hrm      Tap-hold thresholds of hrm_count positions.
 * @combos   combo_count chords, KEYMAP_COMBO_SLOTS at most.
 * @socd_pairs  socd_count pairs, KEYMAP_SOCD_SLOTS at most.
 * @holds    What each position holds, then what each combo's output
 *           holds: combo i is slot KEYMAP_KEYS + i.
 * @combo_of For a position whose press a combo took, that combo's
 *           index plus 1, until the position goes up.  Else 0.
 * @queue    Events not applied yet, oldest first.  Whenever any wait,
 *           the oldest is a press that is undecided or could still
 *           start a combo.
 * @queued   Events in queue.
 * @now_ms   Latest timestamp any call passed.
 * @toggled  Bit per layer, flipped by each KM_TG press.
 * @socd     One per entry of socd_pairs: which of its keys are down
 *           from a press that resolved from the entry's layer.
 * @one_shot Armed one-shot modifier bits, held until the next key.
 * @caps_word  true while Caps Word is on.
 * @uc_host  How KM_UC keys type, which UC_NEXT changes.
 * @typing   The KM_UC sequence going out, if any.
 */
struct keymap_state {
    const uint16_t (*layers)[KEYMAP_KEYS];
    const struct keymap_hrm *hrm;
    uint8_t hrm_count;
    const struct keymap_combo *combos;
    uint8_t combo_count;
    const struct keymap_socd_pair *socd_pairs;
    uint8_t socd_count;
    struct keymap_hold holds[KEYMAP_HOLDS];
    uint8_t combo_of[KEYMAP_KEYS];
    struct keymap_event queue[KEYMAP_QUEUE_LEN];
    uint8_t queued;
    uint32_t now_ms;
    uint16_t toggled;
    struct socd_pair socd[KEYMAP_SOCD_SLOTS];
    uint8_t one_shot;
    bool caps_word;
    enum keymap_uc_host uc_host;
    struct keymap_typing typing;
};

/* ---------------------------------------------------------------------
 * API
 * ------------------------------------------------------------------ */

/**
 * Initialise (or reset) the keymap: every position up, no layer
 * toggled, so only L_BASE is active, no event waiting, nothing being
 * typed, KM_UC keys typing for KEYMAP_UC_DEFAULT_HOST, the tap-hold
 * thresholds of keymap_hrm_table, the combos of keymap_combos, and the
 * SOCD pairs of keymap_socd_pairs.
 *
 * @layers  KEYMAP_LAYERS layer arrays of KEYMAP_KEYS actions each.
 *          The firmware passes keymap_layers.  Must outlive the state.
 */
void keymap_init(struct keymap_state *km, const uint16_t (*layers)[KEYMAP_KEYS]);

/**
 * Replace the tap-hold thresholds keymap_init set.  Call it right after
 * keymap_init, before any key event.  The firmware does not call it: it
 * is for a replay that tries other thresholds
 * (prototyping/stage4-replay/).
 *
 * @table  count entries, each position at most once.  Must outlive the
 *         state.  A position with no entry takes the KEYMAP_TAP_HOLD_
 *         defaults.
 */
void keymap_set_hrm(struct keymap_state *km, const struct keymap_hrm *table, uint8_t count);

/**
 * Replace the combos keymap_init set.  Call it right after
 * keymap_init, before any key event.  The firmware does not call it:
 * it is for a layer table whose positions keymap_combos was not
 * written for, such as a test's.
 *
 * @combos  count chords, no two with the same positions on a shared
 *          layer.  Must outlive the state.  Ignored when count is 0.
 * @count   Chords to use.  Those past KEYMAP_COMBO_SLOTS are ignored.
 */
void keymap_set_combos(struct keymap_state *km, const struct keymap_combo *combos, uint8_t count);

/**
 * Replace the SOCD pairs keymap_init set.  Call it right after
 * keymap_init, before any key event.  The firmware does not call it:
 * it is for a layer table whose positions keymap_socd_pairs was not
 * written for, such as a test's.
 *
 * @pairs  count pairs.  Must outlive the state.  Ignored when count
 *         is 0.
 * @count  Pairs to use.  Those past KEYMAP_SOCD_SLOTS are ignored.
 */
void keymap_set_socd(struct keymap_state *km, const struct keymap_socd_pair *pairs, uint8_t count);

/**
 * A position went down at timestamp_ms, already depth ADC counts above
 * rest (calibration.h): the first depth sample of the press.  Later
 * samples come through keymap_update.
 *
 * Once no undecided tap-hold press is ahead of it, and no combo can
 * take it any more, the press resolves through the layers active then:
 * the highest active layer whose entry is not KC_TRNS wins, and L_BASE
 * is always active.  A KM_TG action
 * flips its layer then.  A KM_TH or KM_HRM action waits for its own
 * decision.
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
 * Returns the reports to send now.  If another position already holds
 * the keyboard or consumer usage the press resolves to, the press
 * yields two: the first releases the usage so the second presses it
 * again.
 */
struct keymap_reports keymap_press(struct keymap_state *km, enum keymap_pos pos, uint16_t depth,
                                   uint32_t timestamp_ms);

/**
 * A position went up.  Releases whatever its press held, once no
 * waiting press is ahead of it.  A tap-hold press still undecided at
 * its release is a tap.  The first key of a combo to go up releases the
 * combo's output, and its other keys then release nothing.  POS_NONE
 * is ignored and yields no report.
 *
 * Returns the reports to send now.
 */
struct keymap_reports keymap_release(struct keymap_state *km, enum keymap_pos pos);

/**
 * A depth sample for a position, in ADC counts above rest
 * (calibration.h), taken at timestamp_ms.  Call it once per scan for
 * each position still down from an earlier scan, before that scan's
 * releases and presses: it follows how deep a tap-hold key goes, decides
 * it by time, and closes a chord whose time is up.  Samples of a position
 * that is up are ignored.
 *
 * Returns the reports to send now: those of a press this sample
 * decided, as a hold or as no part of a combo, then those of the
 * events that waited behind it.
 */
struct keymap_reports keymap_update(struct keymap_state *km, enum keymap_pos pos, uint16_t depth,
                                    uint32_t timestamp_ms);

/**
 * Time passes: call it once per scan, before any other call, with the
 * scan's time.  It sends the next tap of a KM_UC sequence once
 * KEYMAP_UC_TAP_MS have passed since the one before, and when the
 * sequence ends, applies the events that waited behind it.
 *
 * Returns the reports to send now, none while nothing is typed.
 */
struct keymap_reports keymap_tick(struct keymap_state *km, uint32_t timestamp_ms);

/**
 * Keyboard usages, modifiers, and the consumer usage held now, as the
 * host last saw them: the last report any call returned.  While a
 * KM_UC sequence types, it is instead what the host sees when the
 * sequence ends.  The modifiers are those of every modifier key and
 * one-shot key down, plus the armed one-shot modifiers, plus those of
 * a KM_S key or a key macro, the one-shot modifiers a key took, and
 * the Shift Caps Word gave a key, while that key is the latest press
 * and still down.  Events still waiting are not in it, and neither is
 * a key that lost its SOCD pair.
 */
struct keymap_held keymap_get_held(const struct keymap_state *km);

/**
 * Whether the key down at pos must stay down while a finger eases on it,
 * so that a rapid trigger reversal seen at timestamp_ms does not release
 * it.  Asked before that scan's keymap_tick.  True for:
 *
 *   - a key that holds a modifier or a layer
 *   - a key whose press waits, because it may turn out to hold one, or
 *     its release may decide a tap-hold key ahead of it
 *
 * The exception is a press that is the oldest waiting event, while it is
 * an undecided tap-hold key short of its depth threshold and no combo can
 * still take it.  It is a letter so far, so a reversal taps it, and light
 * double letters stay quick.
 *
 * What it returns for a position that is up has no meaning.
 */
bool keymap_ignores_reversal(const struct keymap_state *km, enum keymap_pos pos,
                             uint32_t timestamp_ms);

#endif /* KEYMAP_H */
