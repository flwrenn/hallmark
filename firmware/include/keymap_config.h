/*
 * Keymap configuration for Hallmark.
 *
 * 36-key Chocofi split keyboard. Colemak-DH base, SCAG home row mods,
 * 4 layers, no combos, no SOCD pairs.
 *
 * This header holds the vocabulary: layers, positions, keycodes,
 * action encoding, and the table types.  The tables themselves are
 * defined in firmware/src/keymap_config.c and checked by
 * tests/keymap_config.  The Keymap module (keymap.h) resolves keys
 * through the layer arrays, decides tap-hold keys with
 * keymap_hrm_table, cleans keymap_socd_pairs, looks macros up in
 * keymap_macros, chords keymap_combos, and types KM_UC keys the way
 * keymap_uc_inputs and keymap_uc_shortcuts say.  Nothing reads the
 * hand sets.
 */

#ifndef KEYMAP_CONFIG_H
#define KEYMAP_CONFIG_H

#include <stdint.h>

/* -------------------------------------------------------------------
 * Layers
 * ---------------------------------------------------------------- */

enum keymap_layer {
    L_BASE,
    L_SYM,
    L_NAV,
    L_NUM,
    KEYMAP_LAYERS,
};

/* -------------------------------------------------------------------
 * Key positions
 *
 * Index into layer arrays.  Enumerator order is the layer array
 * order: one row at a time, left half then right half, thumbs last.
 *
 *  L01  L02  L03  L04  L05    R01  R02  R03  R04  R05
 *  L06  L07  L08  L09  L10    R06  R07  R08  R09  R10
 *  L11  L12  L13  L14  L15    R11  R12  R13  R14  R15
 *            LT1  LT2  LT3    RT1  RT2  RT3
 *
 * POS_NONE terminates position lists.
 * ---------------------------------------------------------------- */

enum keymap_pos {
    POS_L01,
    POS_L02,
    POS_L03,
    POS_L04,
    POS_L05,
    POS_R01,
    POS_R02,
    POS_R03,
    POS_R04,
    POS_R05,

    POS_L06,
    POS_L07,
    POS_L08,
    POS_L09,
    POS_L10,
    POS_R06,
    POS_R07,
    POS_R08,
    POS_R09,
    POS_R10,

    POS_L11,
    POS_L12,
    POS_L13,
    POS_L14,
    POS_L15,
    POS_R11,
    POS_R12,
    POS_R13,
    POS_R14,
    POS_R15,

    POS_LT1,
    POS_LT2,
    POS_LT3,
    POS_RT1,
    POS_RT2,
    POS_RT3,

    KEYMAP_KEYS,
    POS_NONE = KEYMAP_KEYS,
};

/* -------------------------------------------------------------------
 * Keycodes
 * ---------------------------------------------------------------- */

/* Special */
#define KC_TRNS 0x0000 /* Transparent: falls through to layer below */

/* Alphas (USB HID usage page 0x07) */
#define KC_A 0x04
#define KC_B 0x05
#define KC_C 0x06
#define KC_D 0x07
#define KC_E 0x08
#define KC_F 0x09
#define KC_G 0x0A
#define KC_H 0x0B
#define KC_I 0x0C
#define KC_J 0x0D
#define KC_K 0x0E
#define KC_L 0x0F
#define KC_M 0x10
#define KC_N 0x11
#define KC_O 0x12
#define KC_P 0x13
#define KC_Q 0x14
#define KC_R 0x15
#define KC_S 0x16
#define KC_T 0x17
#define KC_U 0x18
#define KC_V 0x19
#define KC_W 0x1A
#define KC_X 0x1B
#define KC_Y 0x1C
#define KC_Z 0x1D

/* Numbers */
#define KC_1 0x1E
#define KC_2 0x1F
#define KC_3 0x20
#define KC_4 0x21
#define KC_5 0x22
#define KC_6 0x23
#define KC_7 0x24
#define KC_8 0x25
#define KC_9 0x26
#define KC_0 0x27

/* Punctuation */
#define KC_QUOT 0x34 /* '  */
#define KC_GRV  0x35 /* `  */
#define KC_COMM 0x36 /* ,  */
#define KC_DOT  0x37 /* .  */
#define KC_SCLN 0x33 /* ;  */
#define KC_SLSH 0x38 /* /  */
#define KC_BSLS 0x31 /* \  */
#define KC_MINS 0x2D /* -  */
#define KC_EQL  0x2E /* =  */
#define KC_LBRC 0x2F /* [  */
#define KC_RBRC 0x30 /* ]  */

/* Editing */
#define KC_ESC  0x29
#define KC_TAB  0x2B
#define KC_SPC  0x2C
#define KC_ENT  0x28
#define KC_BSPC 0x2A
#define KC_DEL  0x4C
#define KC_INS  0x49
#define KC_CAPS 0x39

/* Navigation */
#define KC_LEFT 0x50
#define KC_DOWN 0x51
#define KC_UP   0x52
#define KC_RGHT 0x4F
#define KC_HOME 0x4A
#define KC_END  0x4D
#define KC_PGUP 0x4B
#define KC_PGDN 0x4E

/* Function keys */
#define KC_F1  0x3A
#define KC_F2  0x3B
#define KC_F3  0x3C
#define KC_F4  0x3D
#define KC_F5  0x3E
#define KC_F6  0x3F
#define KC_F7  0x40
#define KC_F8  0x41
#define KC_F9  0x42
#define KC_F10 0x43
#define KC_F11 0x44
#define KC_F12 0x45

/* Modifiers */
#define KC_LSFT 0xE1
#define KC_LCTL 0xE0
#define KC_LALT 0xE2
#define KC_LGUI 0xE3
#define KC_RSFT 0xE5
#define KC_RCTL 0xE4
#define KC_RALT 0xE6
#define KC_RGUI 0xE7

/* The bit of a modifier keycode in the modifier byte of a HID keyboard report. */
#define KM_MOD_BIT(kc) ((uint8_t)(1u << ((kc) - KC_LCTL)))

/*
 * Actions
 *
 * Provisional 16-bit encoding.  The high nibble names the kind, so
 * KM_KIND() recovers it from any alias.  KM_UC uses the top bit alone
 * to leave 15 bits for the codepoint.  The Keymap module owns the
 * final encoding.
 *
 *   0x00xx   basic keycode (HID usage page 0x07)
 *   0x1xxx   KM_MO(layer)      Momentary layer hold
 *   0x2xxx   KM_TG(layer)      Toggle layer on/off
 *   0x3lxx   KM_TH(tap, l)     Tap for key, hold for layer l (l < 16)
 *   0x4xxx   KM_OS(mod)        One-shot modifier
 *   0x5mxx   KM_HRM(tap, mod)  Tap for key, hold for modifier (m = mod & 7)
 *   0x60xx   KM_S(kc)          Shifted keycode
 *   0x7xxx   KM_MACRO(id)      Predefined macro
 *   0x8000+  KM_UC(cp)         Unicode codepoint (cp < 0x8000)
 */
#define KM_KIND_BASIC 0x0000
#define KM_KIND_MO    0x1000
#define KM_KIND_TG    0x2000
#define KM_KIND_TH    0x3000
#define KM_KIND_OS    0x4000
#define KM_KIND_HRM   0x5000
#define KM_KIND_S     0x6000
#define KM_KIND_MACRO 0x7000
#define KM_KIND_UC    0x8000

#define KM_KIND(kc) (((kc) & KM_KIND_UC) ? KM_KIND_UC : ((kc) & 0xF000))

#define KM_MO(l)     (KM_KIND_MO | (l))
#define KM_TG(l)     (KM_KIND_TG | (l))
#define KM_TH(t, l)  (KM_KIND_TH | ((l) << 8) | (t))
#define KM_OS(m)     (KM_KIND_OS | (m))
#define KM_HRM(t, m) (KM_KIND_HRM | (((m) & 0x7) << 8) | (t))
#define KM_S(kc)     (KM_KIND_S | (kc))
#define KM_MACRO(id) (KM_KIND_MACRO | (id))
#define KM_UC(cp)    (KM_KIND_UC | (cp))

/* Shifted key aliases */
#define KC_EXLM KM_S(KC_1)    /* ! */
#define KC_AT   KM_S(KC_2)    /* @ */
#define KC_HASH KM_S(KC_3)    /* # */
#define KC_DLR  KM_S(KC_4)    /* $ */
#define KC_PERC KM_S(KC_5)    /* % */
#define KC_CIRC KM_S(KC_6)    /* ^ */
#define KC_AMPR KM_S(KC_7)    /* & */
#define KC_ASTR KM_S(KC_8)    /* * */
#define KC_LPRN KM_S(KC_9)    /* ( */
#define KC_RPRN KM_S(KC_0)    /* ) */
#define KC_UNDS KM_S(KC_MINS) /* _ */
#define KC_PLUS KM_S(KC_EQL)  /* + */
#define KC_LCBR KM_S(KC_LBRC) /* { */
#define KC_RCBR KM_S(KC_RBRC) /* } */
#define KC_PIPE KM_S(KC_BSLS) /* | */
#define KC_TILD KM_S(KC_GRV)  /* ~ */
#define KC_QUES KM_S(KC_SLSH) /* ? */

/*
 * Consumer usages (USB HID usage page 0x0C).  A keyboard report cannot
 * carry them, so the Keymap module reports them apart from the keys
 * (keymap_held.consumer in keymap.h).
 */
#define CC_BRUP 0x006F /* Display Brightness Increment */
#define CC_BRDN 0x0070 /* Display Brightness Decrement */
#define CC_NEXT 0x00B5 /* Scan Next Track */
#define CC_PREV 0x00B6 /* Scan Previous Track */
#define CC_PLAY 0x00CD /* Play/Pause */
#define CC_MUTE 0x00E2 /* Mute */
#define CC_VOLU 0x00E9 /* Volume Increment */
#define CC_VOLD 0x00EA /* Volume Decrement */
#define CC_BACK 0x0224 /* AC Back */
#define CC_FWD  0x0225 /* AC Forward */

/* Unicode aliases */
#define KC_EUR KM_UC(0x20AC) /* Euro sign */

/* The id of a KM_MACRO action: its index into keymap_macros. */
#define KM_MACRO_ID(kc) ((kc) & ~KM_KIND_MACRO)

/* Macro aliases */
#define MC_PTAB KM_MACRO(0)  /* Ctrl+Shift+Tab (previous tab) */
#define MC_NTAB KM_MACRO(1)  /* Ctrl+Tab (next tab)           */
#define MC_BACK KM_MACRO(2)  /* Browser back                  */
#define MC_FWD  KM_MACRO(3)  /* Browser forward               */
#define MC_PREV KM_MACRO(4)  /* Media previous track          */
#define MC_NEXT KM_MACRO(5)  /* Media next track              */
#define MC_PLAY KM_MACRO(6)  /* Media play/pause              */
#define MC_BRUP KM_MACRO(7)  /* Brightness up                 */
#define MC_BRDN KM_MACRO(8)  /* Brightness down               */
#define MC_VOLU KM_MACRO(9)  /* Volume up                     */
#define MC_VOLD KM_MACRO(10) /* Volume down                   */
#define MC_MUTE KM_MACRO(11) /* Mute                          */

/*
 * One-shot modifier aliases.  A one-shot Alt is Right Alt, on either
 * half: Right Alt types characters (macOS Option characters, AltGr),
 * and Left Alt, the home row's, is left to shortcuts.
 */
#define OS_LSFT KM_OS(KC_LSFT)
#define OS_LCTL KM_OS(KC_LCTL)
#define OS_LALT KM_OS(KC_LALT)
#define OS_LGUI KM_OS(KC_LGUI)
#define OS_RSFT KM_OS(KC_RSFT)
#define OS_RCTL KM_OS(KC_RCTL)
#define OS_RALT KM_OS(KC_RALT)
#define OS_RGUI KM_OS(KC_RGUI)

/* One-shot hyper (Shift+Ctrl+Alt+GUI) */
#define OS_HYPR KM_MACRO(12)

/* Caps Word toggle (keymap.h lists the keys that end the word) */
#define CW_TOGG KM_MACRO(13)

/* Unicode input: switch KM_UC keys to the next host (keymap_uc_inputs) */
#define UC_NEXT KM_MACRO(14)

/*
 * Home row mod aliases.  The Alt of either hand is Left Alt, so a
 * host can bind its shortcuts to Left Alt and both hands reach them.
 * Right Alt is the one-shot's.
 */
#define HM_A KM_HRM(KC_A, KC_LSFT)
#define HM_R KM_HRM(KC_R, KC_LCTL)
#define HM_S KM_HRM(KC_S, KC_LALT)
#define HM_T KM_HRM(KC_T, KC_LGUI)
#define HM_N KM_HRM(KC_N, KC_RGUI)
#define HM_E KM_HRM(KC_E, KC_LALT)
#define HM_I KM_HRM(KC_I, KC_RCTL)
#define HM_O KM_HRM(KC_O, KC_RSFT)

/* Numeric layer HRM aliases */
#define HM_7 KM_HRM(KC_7, KC_LSFT)
#define HM_5 KM_HRM(KC_5, KC_LCTL)
#define HM_3 KM_HRM(KC_3, KC_LALT)
#define HM_1 KM_HRM(KC_1, KC_LGUI)
#define HM_0 KM_HRM(KC_0, KC_RGUI)
#define HM_2 KM_HRM(KC_2, KC_LALT)
#define HM_4 KM_HRM(KC_4, KC_RCTL)
#define HM_6 KM_HRM(KC_6, KC_RSFT)

/* Layer action aliases */
#define MO_NAV KM_MO(L_NAV)
#define MO_SYM KM_MO(L_SYM)
#define MO_NUM KM_MO(L_NUM)

/* -------------------------------------------------------------------
 * Configuration tables  (defined in firmware/src/keymap_config.c)
 * ---------------------------------------------------------------- */

#define KEYMAP_HRM_COUNT      8
#define KEYMAP_HAND_KEYS      18
#define KEYMAP_COMBOS         0
#define KEYMAP_COMBO_MAX_KEYS 4
#define KEYMAP_SOCD_PAIRS     0
#define KEYMAP_MACROS         15
#define KEYMAP_UC_SHORTCUTS   1

/*
 * Home row mod thresholds for one position.  Field names mirror
 * struct hrm_config (home_row_mod.h); the Keymap module copies them
 * into one at runtime with rest_adc = 0, because calibration.h already
 * reports depth above rest.
 */
struct keymap_hrm {
    enum keymap_pos position;
    uint16_t depth_threshold_adc;
    uint32_t time_threshold_ms;
};

/*
 * Thresholds for a KM_TH or KM_HRM key at a position keymap_hrm_table
 * does not list.  2.0mm at the ~147 counts/mm keymap_config.c assumes;
 * tuned during Stage 4.
 */
#define KEYMAP_TAP_HOLD_DEPTH_ADC 294
#define KEYMAP_TAP_HOLD_TIME_MS   200

/*
 * What a KM_MACRO key does.
 */
enum keymap_macro_kind {
    KEYMAP_MACRO_KEY,       /* Holds a keyboard usage with modifiers */
    KEYMAP_MACRO_CONSUMER,  /* Holds a consumer usage */
    KEYMAP_MACRO_ONE_SHOT,  /* One-shot modifiers */
    KEYMAP_MACRO_CAPS_WORD, /* Toggles Caps Word */
    KEYMAP_MACRO_UC_NEXT,   /* Switches KM_UC keys to the next host */
};

/*
 * One KM_MACRO id.  mods holds KM_MOD_BIT bits: the modifiers sent
 * with the key of a KEYMAP_MACRO_KEY, or the modifiers of a
 * KEYMAP_MACRO_ONE_SHOT.  usage is a keyboard usage for a
 * KEYMAP_MACRO_KEY and a consumer usage for a KEYMAP_MACRO_CONSUMER.
 */
struct keymap_macro {
    enum keymap_macro_kind kind;
    uint8_t mods;
    uint16_t usage;
};

/* The bit of a layer in a set of layers, and the set of every layer. */
#define KM_LAYER_BIT(l) ((uint16_t)(1u << (l)))
#define KM_ALL_LAYERS   ((uint16_t)((1u << KEYMAP_LAYERS) - 1))

/*
 * Chord of up to KEYMAP_COMBO_MAX_KEYS positions, POS_NONE terminated.
 * layers is the set of layers the combo applies on, as KM_LAYER_BIT
 * bits.  The Keymap module chords it only while the highest active
 * layer is one of them (keymap.h).
 */
struct keymap_combo {
    enum keymap_pos positions[KEYMAP_COMBO_MAX_KEYS + 1];
    uint16_t output;
    uint16_t layers;
};

/*
 * Chord timeout: every key of a combo must go down within this long of
 * the first one.  Until then a key of a combo pressed alone waits.
 */
#define KEYMAP_COMBO_TIMEOUT_MS 50

/*
 * Opposing key pair fed to one struct socd_pair (socd.h).  layer is the
 * layer the pair applies on: the Keymap module cleans a pair key only
 * when its press resolves from that layer (keymap.h).
 */
struct keymap_socd_pair {
    enum keymap_pos pos_a;
    enum keymap_pos pos_b;
    enum keymap_layer layer;
};

/*
 * Unicode.  A HID keyboard cannot send a codepoint, so a KM_UC key
 * types a sequence the host's input method turns into the character,
 * and each host wants another one.  The keyboard cannot tell which
 * host it is plugged into: it starts on KEYMAP_UC_DEFAULT_HOST, and
 * UC_NEXT moves to the next host, wrapping around.  The choice is not
 * stored, so it is KEYMAP_UC_DEFAULT_HOST again after a reset.
 */
enum keymap_uc_host {
    KEYMAP_UC_MACOS,      /* The layout's own Option shortcut */
    KEYMAP_UC_LINUX,      /* IBus or GTK: Ctrl+Shift+U, hex, Space */
    KEYMAP_UC_WINCOMPOSE, /* WinCompose: Right Alt, U, hex, Enter */
    KEYMAP_UC_HOSTS,
};

#define KEYMAP_UC_DEFAULT_HOST KEYMAP_UC_MACOS

/*
 * Time between two taps of a sequence, so the host's input method
 * keeps up.  QMK's UNICODE_TYPE_DELAY default; no host measured.
 */
#define KEYMAP_UC_TAP_MS 10

/* One key tap: modifiers (KM_MOD_BIT bits) and a keyboard usage pressed together, then released. */
struct keymap_tap {
    uint8_t mods;
    uint8_t usage;
};

/*
 * How a host types a codepoint:
 *
 *   KEYMAP_UC_SHORTCUT  the tap keymap_uc_shortcuts lists for it,
 *                       or nothing if it lists none
 *   KEYMAP_UC_HEX       open, the codepoint's hex digits with no
 *                       leading zeros, then close
 *
 * open and close are typed in order and end at the first tap with no
 * modifier and no usage.
 */
enum keymap_uc_method {
    KEYMAP_UC_SHORTCUT,
    KEYMAP_UC_HEX,
};

#define KEYMAP_UC_OPEN_TAPS  2
#define KEYMAP_UC_CLOSE_TAPS 1

struct keymap_uc_input {
    enum keymap_uc_method method;
    struct keymap_tap open[KEYMAP_UC_OPEN_TAPS];
    struct keymap_tap close[KEYMAP_UC_CLOSE_TAPS];
};

/* A codepoint a KEYMAP_UC_SHORTCUT host types as one tap of its layout. */
struct keymap_uc_shortcut {
    uint16_t codepoint;
    struct keymap_tap tap;
};

extern const uint16_t keymap_layers[KEYMAP_LAYERS][KEYMAP_KEYS];
extern const struct keymap_hrm keymap_hrm_table[];
extern const enum keymap_pos keymap_left_hand[];
extern const enum keymap_pos keymap_right_hand[];
extern const struct keymap_combo keymap_combos[];
extern const struct keymap_socd_pair keymap_socd_pairs[];
extern const struct keymap_macro keymap_macros[];
extern const struct keymap_uc_input keymap_uc_inputs[];
extern const struct keymap_uc_shortcut keymap_uc_shortcuts[];

#endif /* KEYMAP_CONFIG_H */
