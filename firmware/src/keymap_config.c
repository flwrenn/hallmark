/*
 * Keymap configuration tables for Hallmark.
 *
 * Layer arrays, home row mod thresholds, hand sets, combos, SOCD
 * pairs, macros, and Unicode input.  Types, keycodes, and dimensions live in
 * keymap_config.h.
 */

#include "keymap_config.h"

#define KEYMAP_LEN(a) (sizeof(a) / sizeof((a)[0]))

/* -------------------------------------------------------------------
 * Layer arrays
 *
 * Each layer is a flat array of KEYMAP_KEYS entries in position order:
 *
 *   L01  L02  L03  L04  L05    R01  R02  R03  R04  R05
 *   L06  L07  L08  L09  L10    R06  R07  R08  R09  R10
 *   L11  L12  L13  L14  L15    R11  R12  R13  R14  R15
 *              LT1  LT2  LT3    RT1  RT2  RT3
 *
 * ___ in the per-layer diagrams is KC_TRNS.
 *
 * Hold the middle left thumb (LT2) for Navigation, the middle right
 * thumb (RT2) for Symbols, and both for Numeric.  The thumb pressed
 * second resolves on the first one's layer, where it is NUM.  Each
 * thumb holds the layer it pressed until it goes up, so the order the
 * thumbs go up decides the layer left:
 *
 *   second thumb up first    the first thumb's layer
 *   first thumb up first     Numeric, until the second goes up too
 * ---------------------------------------------------------------- */

const uint16_t keymap_layers[KEYMAP_LAYERS][KEYMAP_KEYS] = {

        /* Layer 0: Base (Colemak-DH)
         *
         *   q     w     f     p     b          j     l     u     y     '
         *   a/S   r/C   s/A   t/G   g          m     n/G   e/A   i/C   o/S
         *   z     x     c     d     v          k     h     ,     .     ;
         *               Esc   NAV   Spc        Ent   SYM   Bks
         */
        [L_BASE] = {KC_Q,    KC_W,   KC_F,    KC_P,   KC_B,   KC_J,   KC_L,   KC_U,   KC_Y,
                    KC_QUOT, HM_A,   HM_R,    HM_S,   HM_T,   KC_G,   KC_M,   HM_N,   HM_E,
                    HM_I,    HM_O,   KC_Z,    KC_X,   KC_C,   KC_D,   KC_V,   KC_K,   KC_H,
                    KC_COMM, KC_DOT, KC_SCLN, KC_ESC, MO_NAV, KC_SPC, KC_ENT, MO_SYM, KC_BSPC},

        /* Layer 1: Symbols  (hold RT2)
         *
         *   Esc   [     {     (     ~          ^     )     }     ]     `
         *   -     *     =     _     $          EUR   Gos   Aos   Cos   Sos
         *   +     |     @     /     %          #     \     &     ?     !
         *               ___   NUM   ___        ___   ___   ___
         */
        [L_SYM] = {KC_ESC,  KC_LBRC, KC_LCBR, KC_LPRN, KC_TILD, KC_CIRC, KC_RPRN, KC_RCBR, KC_RBRC,
                   KC_GRV,  KC_MINS, KC_ASTR, KC_EQL,  KC_UNDS, KC_DLR,  KC_EUR,  OS_RGUI, OS_RALT,
                   OS_RCTL, OS_RSFT, KC_PLUS, KC_PIPE, KC_AT,   KC_SLSH, KC_PERC, KC_HASH, KC_BSLS,
                   KC_AMPR, KC_QUES, KC_EXLM, KC_TRNS, MO_NUM,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS},

        /* Layer 2: Navigation  (hold LT2)
         *
         *   Tab   PTb   NTb   Vo-   Vo+        Bck   Fwd   Hom   End   Del
         *   Sos   Cos   Aos   Gos   Mut        <     v     ^     >     Bks
         *   Br-   Br+   Prv   Nxt   Ply        Cap   PgD   PgU   Ins   Ent
         *               ___   ___   ___        ___   NUM   ___
         */
        [L_NAV] = {KC_TAB,  MC_PTAB, MC_NTAB, MC_VOLD, MC_VOLU, MC_BACK, MC_FWD,  KC_HOME, KC_END,
                   KC_DEL,  OS_LSFT, OS_LCTL, OS_RALT, OS_LGUI, MC_MUTE, KC_LEFT, KC_DOWN, KC_UP,
                   KC_RGHT, KC_BSPC, MC_BRDN, MC_BRUP, MC_PREV, MC_NEXT, MC_PLAY, KC_CAPS, KC_PGDN,
                   KC_PGUP, KC_INS,  KC_ENT,  KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, MO_NUM,  KC_TRNS},

        /* Layer 3: Numeric  (hold LT2 and RT2)
         *
         *   F10   F11   ___   ___   ___        ___   ___   ___   ___   UCn
         *   7/S   5/C   3/A   1/G   9          8     0/G   2/A   4/C   6/S
         *   F7    F5    F3    F1    F9         F8    F12   F2    F4    F6
         *               ___   ___   ___        ___   ___   ___
         */
        [L_NUM] = {KC_F10,  KC_F11, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,
                   UC_NEXT, HM_7,   HM_5,    HM_3,    HM_1,    KC_9,    KC_8,    HM_0,    HM_2,
                   HM_4,    HM_6,   KC_F7,   KC_F5,   KC_F3,   KC_F1,   KC_F9,   KC_F8,   KC_F12,
                   KC_F2,   KC_F4,  KC_F6,   KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS},
};

/* -------------------------------------------------------------------
 * Home row mod configuration
 *
 * Per-finger depth and time thresholds.  ADC estimates assume
 * ~147 counts/mm (500-count range over 3.4mm Owlab Ti HE travel).
 * Actual values calibrated during Stage 1, tuned during Stage 4.
 * ---------------------------------------------------------------- */

const struct keymap_hrm keymap_hrm_table[] = {
        /* Left hand: SCAG (Shift-Ctrl-Alt-GUI, pinky to index) */
        {POS_L06, 265, 250}, /* a -> LShift  (pinky, 1.8mm) */
        {POS_L07, 235, 220}, /* r -> LCtrl   (ring,  1.6mm) */
        {POS_L08, 206, 200}, /* s -> LAlt    (mid,   1.4mm) */
        {POS_L09, 176, 180}, /* t -> LGUI    (index, 1.2mm) */

        /* Right hand: mirrors left, but its Alt is LAlt too (keymap_config.h) */
        {POS_R07, 176, 180}, /* n -> RGUI    (index, 1.2mm) */
        {POS_R08, 206, 200}, /* e -> LAlt    (mid,   1.4mm) */
        {POS_R09, 235, 220}, /* i -> RCtrl   (ring,  1.6mm) */
        {POS_R10, 265, 250}, /* o -> RShift  (pinky, 1.8mm) */
};

_Static_assert(KEYMAP_LEN(keymap_hrm_table) == KEYMAP_HRM_COUNT, "KEYMAP_HRM_COUNT");

/* -------------------------------------------------------------------
 * Bilateral key sets
 *
 * Which half each position is on.  A tap-hold key is decided by the
 * hand of the key pressed after it (keymap.h).
 * ---------------------------------------------------------------- */

const enum keymap_pos keymap_left_hand[] = {
        POS_L01, POS_L02, POS_L03, POS_L04, POS_L05, POS_L06, POS_L07, POS_L08, POS_L09,
        POS_L10, POS_L11, POS_L12, POS_L13, POS_L14, POS_L15, POS_LT1, POS_LT2, POS_LT3,
};

const enum keymap_pos keymap_right_hand[] = {
        POS_R01, POS_R02, POS_R03, POS_R04, POS_R05, POS_R06, POS_R07, POS_R08, POS_R09,
        POS_R10, POS_R11, POS_R12, POS_R13, POS_R14, POS_R15, POS_RT1, POS_RT2, POS_RT3,
};

_Static_assert(KEYMAP_LEN(keymap_left_hand) == KEYMAP_HAND_KEYS, "KEYMAP_HAND_KEYS");
_Static_assert(KEYMAP_LEN(keymap_right_hand) == KEYMAP_HAND_KEYS, "KEYMAP_HAND_KEYS");

/* -------------------------------------------------------------------
 * Combos
 *
 * None by default.  A row is
 *
 *   {{positions..., POS_NONE}, output, layers},
 *
 * with up to KEYMAP_COMBO_MAX_KEYS positions.  layers is the set of
 * layers the combo applies on, as KM_LAYER_BIT bits: it chords only
 * while the highest active layer is one of them (keymap.h).  Chord
 * timeout: KEYMAP_COMBO_TIMEOUT_MS.  KEYMAP_COMBOS counts the rows.
 * ---------------------------------------------------------------- */

const struct keymap_combo keymap_combos[] = {};

_Static_assert(KEYMAP_LEN(keymap_combos) == KEYMAP_COMBOS, "KEYMAP_COMBOS");

/* -------------------------------------------------------------------
 * SOCD pairs
 *
 * None by default.  A row is {pos_a, pos_b, layer}: a key joins its
 * pair only when its press resolves from layer (keymap.h).
 * Resolution: last-input-wins.  KEYMAP_SOCD_PAIRS counts the rows.
 * ---------------------------------------------------------------- */

const struct keymap_socd_pair keymap_socd_pairs[] = {};

_Static_assert(KEYMAP_LEN(keymap_socd_pairs) == KEYMAP_SOCD_PAIRS, "KEYMAP_SOCD_PAIRS");

/* -------------------------------------------------------------------
 * Macros
 *
 * Indexed by KM_MACRO id.
 * ---------------------------------------------------------------- */

#define KEYMAP_HYPER                                                                               \
    (KM_MOD_BIT(KC_LSFT) | KM_MOD_BIT(KC_LCTL) | KM_MOD_BIT(KC_LALT) | KM_MOD_BIT(KC_LGUI))

const struct keymap_macro keymap_macros[] = {
        [KM_MACRO_ID(MC_PTAB)] = {KEYMAP_MACRO_KEY, KM_MOD_BIT(KC_LCTL) | KM_MOD_BIT(KC_LSFT),
                                  KC_TAB},
        [KM_MACRO_ID(MC_NTAB)] = {KEYMAP_MACRO_KEY, KM_MOD_BIT(KC_LCTL), KC_TAB},
        [KM_MACRO_ID(MC_BACK)] = {KEYMAP_MACRO_CONSUMER, 0, CC_BACK},
        [KM_MACRO_ID(MC_FWD)] = {KEYMAP_MACRO_CONSUMER, 0, CC_FWD},
        [KM_MACRO_ID(MC_PREV)] = {KEYMAP_MACRO_CONSUMER, 0, CC_PREV},
        [KM_MACRO_ID(MC_NEXT)] = {KEYMAP_MACRO_CONSUMER, 0, CC_NEXT},
        [KM_MACRO_ID(MC_PLAY)] = {KEYMAP_MACRO_CONSUMER, 0, CC_PLAY},
        [KM_MACRO_ID(MC_BRUP)] = {KEYMAP_MACRO_CONSUMER, 0, CC_BRUP},
        [KM_MACRO_ID(MC_BRDN)] = {KEYMAP_MACRO_CONSUMER, 0, CC_BRDN},
        [KM_MACRO_ID(MC_VOLU)] = {KEYMAP_MACRO_CONSUMER, 0, CC_VOLU},
        [KM_MACRO_ID(MC_VOLD)] = {KEYMAP_MACRO_CONSUMER, 0, CC_VOLD},
        [KM_MACRO_ID(MC_MUTE)] = {KEYMAP_MACRO_CONSUMER, 0, CC_MUTE},
        [KM_MACRO_ID(OS_HYPR)] = {KEYMAP_MACRO_ONE_SHOT, KEYMAP_HYPER, 0},
        [KM_MACRO_ID(CW_TOGG)] = {KEYMAP_MACRO_CAPS_WORD, 0, 0},
        [KM_MACRO_ID(UC_NEXT)] = {KEYMAP_MACRO_UC_NEXT, 0, 0},
};

_Static_assert(KEYMAP_LEN(keymap_macros) == KEYMAP_MACROS, "KEYMAP_MACROS");

/* -------------------------------------------------------------------
 * Unicode input
 *
 * How each host types a KM_UC key, indexed by enum keymap_uc_host.
 * Each one needs the host set up to match:
 *
 *   macOS       an ABC or U.S. layout: keymap_uc_shortcuts holds its
 *               Option shortcuts, with Right Option, which
 *               keymap_config.h leaves to typed characters
 *   Linux       an IBus or GTK input method, which reads
 *               Ctrl+Shift+U, hex digits, and Space
 *   WinCompose  WinCompose running with Right Alt as its compose key
 *               (its default), which reads compose, U, hex digits,
 *               and Enter
 * ---------------------------------------------------------------- */

const struct keymap_uc_input keymap_uc_inputs[] = {
        [KEYMAP_UC_MACOS] = {KEYMAP_UC_SHORTCUT, {{0}}, {{0}}},
        [KEYMAP_UC_LINUX] = {KEYMAP_UC_HEX,
                             {{KM_MOD_BIT(KC_LCTL) | KM_MOD_BIT(KC_LSFT), KC_U}},
                             {{0, KC_SPC}}},
        [KEYMAP_UC_WINCOMPOSE] = {KEYMAP_UC_HEX,
                                  {{KM_MOD_BIT(KC_RALT), 0}, {0, KC_U}},
                                  {{0, KC_ENT}}},
};

_Static_assert(KEYMAP_LEN(keymap_uc_inputs) == KEYMAP_UC_HOSTS, "KEYMAP_UC_HOSTS");

const struct keymap_uc_shortcut keymap_uc_shortcuts[] = {
        {0x20AC, {KM_MOD_BIT(KC_RALT) | KM_MOD_BIT(KC_LSFT), KC_2}}, /* Euro sign */
};

_Static_assert(KEYMAP_LEN(keymap_uc_shortcuts) == KEYMAP_UC_SHORTCUTS, "KEYMAP_UC_SHORTCUTS");
