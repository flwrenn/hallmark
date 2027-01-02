/*
 * Unit tests for the keymap core.
 *
 * The tests drive a small layer table built for them, so they do not
 * break when the real layout changes.  Unlisted entries are KC_TRNS.
 * Tests that reproduce a report from the real layout drive
 * keymap_layers instead.
 * Expected output follows the HID keyboard report layout documented in
 * keymap.h.
 *
 * Tap-hold tests drive the keymap the way the scan loop does, through
 * key_down, key_depth, key_up, and elapse_ms, and check every report
 * the host received, in order.
 *
 * Every test starts with no combos, so that no press waits on a chord.
 * Combo tests turn on test_combos or layer_combos, and SOCD tests
 * test_socd_pairs.  Real-layout tests start with keymap_init alone, so
 * they run with the real combos and SOCD pairs.
 */

#include "keymap.h"
#include "unity.h"

#include <stdbool.h>
#include <string.h>

/* HID modifier byte bits (HID Usage Tables, keyboard page 0x07). */
#define HID_MOD_LCTL 0x01
#define HID_MOD_LSFT 0x02
#define HID_MOD_LALT 0x04
#define HID_MOD_LGUI 0x08
#define HID_MOD_RCTL 0x10
#define HID_MOD_RSFT 0x20
#define HID_MOD_RALT 0x40
#define HID_MOD_RGUI 0x80

#define NO_KEY 0x00

/* Consumer usages (HID Usage Tables, consumer page 0x0C). */
#define HID_CONSUMER_BRIGHTNESS_UP   0x006F
#define HID_CONSUMER_BRIGHTNESS_DOWN 0x0070
#define HID_CONSUMER_NEXT_TRACK      0x00B5
#define HID_CONSUMER_PREVIOUS_TRACK  0x00B6
#define HID_CONSUMER_PLAY_PAUSE      0x00CD
#define HID_CONSUMER_MUTE            0x00E2
#define HID_CONSUMER_VOLUME_UP       0x00E9
#define HID_CONSUMER_VOLUME_DOWN     0x00EA
#define HID_CONSUMER_AC_BACK         0x0224
#define HID_CONSUMER_AC_FORWARD      0x0225

/* The highest non-modifier usage, on the last bit of the last bitmap byte. */
#define LAST_KEY (KC_LCTL - 1)

/* Depth of a light press, below every tap-hold depth threshold. */
#define LIGHT 100

/* Depth of a key pushed to the bottom: 3.4mm at ~147 counts/mm. */
#define BOTTOM 500

#define LEN(a) (sizeof(a) / sizeof((a)[0]))

/*
 *  base:  L01 a   L02 S(1)  L03 b  L04 c  L05 d
 *         L06-L09 LCtl LSft LAlt LGui   R06-R09 RCtl RSft RAlt RGui
 *         L11 e   L12 f   L13 g   L14 S(2)   L15 LAST_KEY
 *         R01 TH(g, NUM)  R03 HRM(e, LAlt), both unlisted in
 *         keymap_hrm_table.  R02 OS(LSft)
 *         R05 Unicode €  R10 Caps Word  L10 next Unicode host
 *         R04 previous tab  R14 next tab
 *         R12 volume up  R13 mute  R15 volume up again
 *         LT1 TG(NAV)  LT2 MO(SYM)  LT3 MO(SYM)
 *         RT1 Ent      RT2 Ent      RT3 MO(NAV)
 *         R11 TG(NUM)
 *  sym:   L01 1  L02 Unicode é, which macOS has no shortcut for
 *         L04 2  L05 3  L11 OS(LCtl)  L12 Unicode €
 *         L13 -  L14 _  L15 Bks  R12 Del
 *  nav:   L01 Left  L02 one-shot Hyper  L05 Up  LT2 Spc
 *  num:   L01 4, and the test_socd_pairs positions: L03 w  L08 s
 *         L07 a  L09 d
 *         L10 HRM(e, LAlt), unlisted in keymap_hrm_table  R06 a
 */
static const uint16_t test_layers[KEYMAP_LAYERS][KEYMAP_KEYS] = {
        [L_BASE] =
                {
                        [POS_L01] = KC_A,           [POS_L02] = KM_S(KC_1),
                        [POS_L03] = KC_B,           [POS_L04] = KC_C,
                        [POS_L05] = KC_D,           [POS_R01] = KM_TH(KC_G, L_NUM),
                        [POS_R02] = KM_OS(KC_LSFT), [POS_R03] = KM_HRM(KC_E, KC_LALT),
                        [POS_R04] = MC_PTAB,        [POS_R05] = KM_UC(0x20AC),
                        [POS_R10] = CW_TOGG,        [POS_R12] = MC_VOLU,
                        [POS_R13] = MC_MUTE,        [POS_R14] = MC_NTAB,
                        [POS_R15] = MC_VOLU,        [POS_L06] = KC_LCTL,
                        [POS_L07] = KC_LSFT,        [POS_L08] = KC_LALT,
                        [POS_L09] = KC_LGUI,        [POS_R06] = KC_RCTL,
                        [POS_R07] = KC_RSFT,        [POS_R08] = KC_RALT,
                        [POS_R09] = KC_RGUI,        [POS_L11] = KC_E,
                        [POS_L12] = KC_F,           [POS_L13] = KC_G,
                        [POS_L14] = KM_S(KC_2),     [POS_L15] = LAST_KEY,
                        [POS_LT1] = KM_TG(L_NAV),   [POS_LT2] = KM_MO(L_SYM),
                        [POS_LT3] = KM_MO(L_SYM),   [POS_RT1] = KC_ENT,
                        [POS_RT2] = KC_ENT,         [POS_RT3] = KM_MO(L_NAV),
                        [POS_R11] = KM_TG(L_NUM),   [POS_L10] = UC_NEXT,
                },
        [L_SYM] =
                {
                        [POS_L01] = KC_1,
                        [POS_L02] = KM_UC(0x00E9),
                        [POS_L04] = KC_2,
                        [POS_L05] = KC_3,
                        [POS_L11] = KM_OS(KC_LCTL),
                        [POS_L12] = KM_UC(0x20AC),
                        [POS_L13] = KC_MINS,
                        [POS_L14] = KC_UNDS,
                        [POS_L15] = KC_BSPC,
                        [POS_R12] = KC_DEL,
                },
        [L_NAV] =
                {
                        [POS_L01] = KC_LEFT,
                        [POS_L02] = OS_HYPR,
                        [POS_L05] = KC_UP,
                        [POS_LT2] = KC_SPC,
                },
        [L_NUM] =
                {
                        [POS_L01] = KC_4,
                        [POS_L03] = KC_W,
                        [POS_L08] = KC_S,
                        [POS_L07] = KC_A,
                        [POS_L09] = KC_D,
                        [POS_L10] = KM_HRM(KC_E, KC_LALT),
                        [POS_R06] = KC_A,
                },
};

/*
 *  c+d    Esc, part of no longer combo
 *  a+b    Tab, part of a+b+e
 *  a+b+e  Del
 *  f+R03  (, with the home row mod key
 */
static const struct keymap_combo test_combos[] = {
        {{POS_L04, POS_L05, POS_NONE}, KC_ESC, KM_ALL_LAYERS},
        {{POS_L01, POS_L03, POS_NONE}, KC_TAB, KM_ALL_LAYERS},
        {{POS_L01, POS_L03, POS_L11, POS_NONE}, KC_DEL, KM_ALL_LAYERS},
        {{POS_L12, POS_R03, POS_NONE}, KC_LPRN, KM_ALL_LAYERS},
};

/*
 *  c+d  Esc on the base layer only
 *  a+b  Tab on the Symbols layer only
 *  e+f  Del on every layer
 */
static const struct keymap_combo layer_combos[] = {
        {{POS_L04, POS_L05, POS_NONE}, KC_ESC, KM_LAYER_BIT(L_BASE)},
        {{POS_L01, POS_L03, POS_NONE}, KC_TAB, KM_LAYER_BIT(L_SYM)},
        {{POS_L11, POS_L12, POS_NONE}, KC_DEL, KM_ALL_LAYERS},
};

/* w / s and a / d on the Numeric layer. */
static const struct keymap_socd_pair test_socd_pairs[] = {
        {POS_L03, POS_L08, L_NUM},
        {POS_L07, POS_L09, L_NUM},
};

static struct keymap_state km;

/* What the scan loop knows: the clock, and each position's depth, 0 while up. */
static uint32_t now_ms;
static uint16_t depth[KEYMAP_KEYS];

/* Every report the tap-hold helpers passed on to the host, in order. */
static struct keymap_held sent[64];
static size_t sent_count;

/* One report as a test writes it: modifier bits, keys, NO_KEY terminated, and a consumer usage. */
struct report_spec {
    uint8_t mods;
    uint8_t keys[5];
    uint16_t consumer;
};

/* Starts the keymap over with no combos, so that no press waits on a chord. */
static void init_without_combos(const uint16_t (*layers)[KEYMAP_KEYS])
{
    keymap_init(&km, layers);
    keymap_set_combos(&km, NULL, 0);
}

void setUp(void)
{
    init_without_combos(test_layers);
    now_ms = 0;
    memset(depth, 0, sizeof(depth));
    sent_count = 0;
}

void tearDown(void)
{
}

/* --------------------------------------------------------------------- */
/* Helpers                                                               */
/* --------------------------------------------------------------------- */

/* Asserts actual holds exactly these modifier bits, keys, NO_KEY terminated, and consumer usage. */
static void assert_report_is(struct keymap_held actual, uint8_t mods, const uint8_t *keys,
                             uint16_t consumer)
{
    struct keymap_held expected = {0};

    expected.mods = mods;
    for (; *keys != NO_KEY; keys++) {
        expected.keys[*keys / 8] |= (uint8_t)(1u << (*keys % 8));
    }
    TEST_ASSERT_EQUAL_HEX8(expected.mods, actual.mods);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected.keys, actual.keys, KEYMAP_USAGE_BYTES);
    TEST_ASSERT_EQUAL_HEX16(consumer, actual.consumer);
}

/* Asserts actual holds exactly these modifier bits and keys, and no consumer usage. */
static void assert_report_keys(struct keymap_held actual, uint8_t mods, const uint8_t *keys)
{
    assert_report_is(actual, mods, keys, 0);
}

/* Asserts actual holds exactly these modifier bits and at most one key. */
static void assert_report(struct keymap_held actual, uint8_t mods, uint8_t key)
{
    const uint8_t keys[] = {key, NO_KEY};

    assert_report_keys(actual, mods, keys);
}

/* Asserts exactly these modifier bits and these keys, NO_KEY terminated, are held. */
static void assert_held_keys(uint8_t mods, const uint8_t *keys)
{
    assert_report_keys(keymap_get_held(&km), mods, keys);
}

/* Asserts exactly these modifier bits and at most one key are held. */
static void assert_held(uint8_t mods, uint8_t key)
{
    assert_report(keymap_get_held(&km), mods, key);
}

static void assert_nothing_held(void)
{
    assert_held(0, NO_KEY);
}

static void tap(enum keymap_pos pos)
{
    keymap_press(&km, pos, LIGHT, now_ms);
    keymap_release(&km, pos);
}

/* Presses pos alone, checks what it holds, and checks its release. */
static void assert_press_holds(enum keymap_pos pos, uint8_t mods, uint8_t key)
{
    keymap_press(&km, pos, LIGHT, now_ms);
    assert_held(mods, key);
    keymap_release(&km, pos);
    assert_nothing_held();
}

/* Passes the reports one call returned on to the host. */
static void send(struct keymap_reports out)
{
    TEST_ASSERT_LESS_OR_EQUAL_UINT8(KEYMAP_MAX_REPORTS, out.count);
    for (uint8_t i = 0; i < out.count; i++) {
        TEST_ASSERT_TRUE(sent_count < LEN(sent));
        sent[sent_count++] = out.report[i];
    }
}

/* A scan sees pos go down, already at depth d. */
static void key_down(enum keymap_pos pos, uint16_t d)
{
    depth[pos] = d;
    send(keymap_press(&km, pos, d, now_ms));
}

/* A scan sees pos, still down, at depth d. */
static void key_depth(enum keymap_pos pos, uint16_t d)
{
    depth[pos] = d;
    send(keymap_update(&km, pos, d, now_ms));
}

/* A scan sees pos go up. */
static void key_up(enum keymap_pos pos)
{
    depth[pos] = 0;
    send(keymap_release(&km, pos));
}

/*
 * Runs one scan a millisecond for ms milliseconds: a tick, then a
 * sample of every position, up ones too.
 */
static void elapse_ms(uint32_t ms)
{
    for (uint32_t i = 0; i < ms; i++) {
        now_ms++;
        send(keymap_tick(&km, now_ms));
        for (int pos = 0; pos < KEYMAP_KEYS; pos++) {
            send(keymap_update(&km, (enum keymap_pos)pos, depth[pos], now_ms));
        }
    }
}

/* Asserts the host received exactly these reports, in order, since setUp. */
static void assert_received(const struct report_spec *expected, size_t count)
{
    TEST_ASSERT_EQUAL_size_t(count, sent_count);
    for (size_t i = 0; i < count; i++) {
        assert_report_is(sent[i], expected[i].mods, expected[i].keys, expected[i].consumer);
    }
}

static void assert_nothing_received(void)
{
    TEST_ASSERT_EQUAL_size_t(0, sent_count);
}

/* Toggles the Numeric layer on and forgets the reports that took. */
static void enter_num(void)
{
    key_down(POS_R11, LIGHT);
    key_up(POS_R11);
    sent_count = 0;
}

/* Turns Caps Word on and forgets the reports that took. */
static void caps_word_on(void)
{
    key_down(POS_R10, LIGHT);
    key_up(POS_R10);
    sent_count = 0;
}

/* A scan sees pos go down, and a later one sees it go up. */
static void key_tap(enum keymap_pos pos)
{
    key_down(pos, LIGHT);
    key_up(pos);
}

/* Starts the keymap over on the test layers with test_combos. */
static void init_with_test_combos(void)
{
    keymap_init(&km, test_layers);
    keymap_set_combos(&km, test_combos, LEN(test_combos));
}

/* Starts the keymap over on the test layers with layer_combos. */
static void init_with_layer_combos(void)
{
    keymap_init(&km, test_layers);
    keymap_set_combos(&km, layer_combos, LEN(layer_combos));
}

/* Starts the keymap over on the test layers with test_socd_pairs. */
static void init_with_test_socd(void)
{
    init_without_combos(test_layers);
    keymap_set_socd(&km, test_socd_pairs, LEN(test_socd_pairs));
}

/* A scan sees a and b go down together, and a later one sees them go up. */
static void chord_tap(enum keymap_pos a, enum keymap_pos b)
{
    key_down(a, LIGHT);
    key_down(b, LIGHT);
    key_up(a);
    key_up(b);
}

/* The keymap_hrm_table entry for pos. */
static const struct keymap_hrm *hrm_entry(enum keymap_pos pos)
{
    for (size_t i = 0; i < KEYMAP_HRM_COUNT; i++) {
        if (keymap_hrm_table[i].position == pos) {
            return &keymap_hrm_table[i];
        }
    }
    TEST_FAIL_MESSAGE("position missing from keymap_hrm_table");
    return NULL;
}

/* --------------------------------------------------------------------- */
/* Tests: keycodes                                                       */
/* --------------------------------------------------------------------- */

void test_basic_key_held_only_while_pressed(void)
{
    assert_nothing_held();
    keymap_press(&km, POS_L01, LIGHT, now_ms);
    assert_held(0, KC_A);
    keymap_release(&km, POS_L01);
    assert_nothing_held();
}

void test_press_yields_one_report_of_everything_held(void)
{
    static const uint8_t both[] = {KC_A, KC_1, NO_KEY};
    struct keymap_reports out;

    out = keymap_press(&km, POS_L01, LIGHT, now_ms);
    TEST_ASSERT_EQUAL_UINT8(1, out.count);
    assert_report(out.report[0], 0, KC_A);

    out = keymap_press(&km, POS_L02, LIGHT, now_ms);
    TEST_ASSERT_EQUAL_UINT8(1, out.count);
    assert_report_keys(out.report[0], HID_MOD_LSFT, both);

    out = keymap_press(&km, POS_LT2, LIGHT, now_ms);
    TEST_ASSERT_EQUAL_UINT8(1, out.count);
    assert_report_keys(out.report[0], 0, both);
}

void test_pos_none_press_yields_no_report(void)
{
    TEST_ASSERT_EQUAL_UINT8(0, keymap_press(&km, POS_NONE, LIGHT, now_ms).count);
}

void test_release_yields_one_report_of_everything_still_held(void)
{
    struct keymap_reports out;

    keymap_press(&km, POS_L07, LIGHT, now_ms);
    keymap_press(&km, POS_L01, LIGHT, now_ms);

    out = keymap_release(&km, POS_L01);
    TEST_ASSERT_EQUAL_UINT8(1, out.count);
    assert_report(out.report[0], HID_MOD_LSFT, NO_KEY);

    out = keymap_release(&km, POS_L07);
    TEST_ASSERT_EQUAL_UINT8(1, out.count);
    assert_report(out.report[0], 0, NO_KEY);
}

void test_pos_none_release_yields_no_report(void)
{
    TEST_ASSERT_EQUAL_UINT8(0, keymap_release(&km, POS_NONE).count);
}

void test_each_modifier_key_sets_its_report_bit(void)
{
    static const struct {
        enum keymap_pos pos;
        uint8_t mod;
    } cases[] = {
            {POS_L06, HID_MOD_LCTL}, {POS_L07, HID_MOD_LSFT}, {POS_L08, HID_MOD_LALT},
            {POS_L09, HID_MOD_LGUI}, {POS_R06, HID_MOD_RCTL}, {POS_R07, HID_MOD_RSFT},
            {POS_R08, HID_MOD_RALT}, {POS_R09, HID_MOD_RGUI},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        assert_press_holds(cases[i].pos, cases[i].mod, NO_KEY);
    }
}

void test_shifted_key_holds_shift_with_its_key(void)
{
    assert_press_holds(POS_L02, HID_MOD_LSFT, KC_1);
}

/* Rolling from a shifted key into a plain one must not shift the plain one. */
void test_shifted_key_does_not_shift_the_next_key(void)
{
    static const uint8_t both[] = {KC_1, KC_B, NO_KEY};

    keymap_press(&km, POS_L02, LIGHT, now_ms);
    keymap_press(&km, POS_L03, LIGHT, now_ms);
    assert_held_keys(0, both);
}

void test_shift_does_not_come_back_when_the_next_key_releases(void)
{
    keymap_press(&km, POS_L02, LIGHT, now_ms);
    keymap_press(&km, POS_L03, LIGHT, now_ms);
    keymap_release(&km, POS_L03);
    assert_held(0, KC_1);
}

void test_shifted_key_shifts_a_key_already_down(void)
{
    static const uint8_t both[] = {KC_A, KC_1, NO_KEY};

    keymap_press(&km, POS_L01, LIGHT, now_ms);
    keymap_press(&km, POS_L02, LIGHT, now_ms);
    assert_held_keys(HID_MOD_LSFT, both);
}

void test_second_shifted_key_takes_over_the_shift(void)
{
    static const uint8_t both[] = {KC_1, KC_2, NO_KEY};

    keymap_press(&km, POS_L02, LIGHT, now_ms);
    keymap_press(&km, POS_L14, LIGHT, now_ms);
    assert_held_keys(HID_MOD_LSFT, both);
    keymap_release(&km, POS_L14);
    assert_held(0, KC_1);
}

void test_shift_key_stays_held_through_later_presses(void)
{
    static const uint8_t both[] = {KC_1, KC_B, NO_KEY};

    keymap_press(&km, POS_L07, LIGHT, now_ms);
    keymap_press(&km, POS_L02, LIGHT, now_ms);
    keymap_press(&km, POS_L03, LIGHT, now_ms);
    assert_held_keys(HID_MOD_LSFT, both);
    keymap_release(&km, POS_L07);
    assert_held_keys(0, both);
}

/* MO(SYM), TG(NAV), LCtl, and a later slice's kind hold no usage.  Each still ends the Shift. */
void test_any_press_ends_the_shift_of_a_shifted_key(void)
{
    static const struct {
        enum keymap_pos pos;
        uint8_t mods;
    } cases[] = {
            {POS_LT2, 0},
            {POS_LT1, 0},
            {POS_L06, HID_MOD_LCTL},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        init_without_combos(test_layers);
        keymap_press(&km, POS_L02, LIGHT, now_ms);
        keymap_press(&km, cases[i].pos, LIGHT, now_ms);
        assert_held(cases[i].mods, KC_1);
    }
}

void test_pos_none_press_does_not_end_the_shift_of_a_shifted_key(void)
{
    keymap_press(&km, POS_L02, LIGHT, now_ms);
    keymap_press(&km, POS_NONE, LIGHT, now_ms);
    assert_held(HID_MOD_LSFT, KC_1);
}

void test_usage_stays_held_until_its_last_holder_releases(void)
{
    keymap_press(&km, POS_RT1, LIGHT, now_ms);
    keymap_press(&km, POS_RT2, LIGHT, now_ms);
    assert_held(0, KC_ENT);
    keymap_release(&km, POS_RT1);
    assert_held(0, KC_ENT);
    keymap_release(&km, POS_RT2);
    assert_nothing_held();

    keymap_press(&km, POS_L07, LIGHT, now_ms);
    keymap_press(&km, POS_L02, LIGHT, now_ms);
    assert_held(HID_MOD_LSFT, KC_1);
    keymap_release(&km, POS_L02);
    assert_held(HID_MOD_LSFT, NO_KEY);
}

/* Shift comes from the latest shifted key, then from the Shift key. */
void test_shift_outlasts_the_release_of_a_key_that_no_longer_holds_it(void)
{
    static const uint8_t both[] = {KC_1, KC_2, NO_KEY};

    keymap_press(&km, POS_L02, LIGHT, now_ms);
    keymap_press(&km, POS_L14, LIGHT, now_ms);
    assert_held_keys(HID_MOD_LSFT, both);
    keymap_release(&km, POS_L02);
    assert_held(HID_MOD_LSFT, KC_2);

    keymap_press(&km, POS_L07, LIGHT, now_ms);
    keymap_release(&km, POS_L14);
    assert_held(HID_MOD_LSFT, NO_KEY);
    keymap_release(&km, POS_L07);
    assert_nothing_held();
}

void test_last_usage_sets_the_last_bitmap_bit(void)
{
    struct keymap_held held;

    TEST_ASSERT_EQUAL_UINT(28, sizeof(held.keys));
    keymap_press(&km, POS_L15, LIGHT, now_ms);
    held = keymap_get_held(&km);
    TEST_ASSERT_EQUAL_HEX8(0x80, held.keys[27]);
    TEST_ASSERT_EQUAL_HEX8(0, held.mods);
    keymap_release(&km, POS_L15);
    assert_nothing_held();
}

void test_seven_keys_are_held_together(void)
{
    static const enum keymap_pos chord[] = {POS_L01, POS_L03, POS_L04, POS_L05,
                                            POS_L11, POS_L12, POS_L13};
    static const uint8_t all[] = {KC_A, KC_B, KC_C, KC_D, KC_E, KC_F, KC_G, NO_KEY};
    static const uint8_t without_c[] = {KC_A, KC_B, KC_D, KC_E, KC_F, KC_G, NO_KEY};

    for (size_t i = 0; i < sizeof(chord) / sizeof(chord[0]); i++) {
        keymap_press(&km, chord[i], LIGHT, now_ms);
    }
    assert_held_keys(0, all);
    keymap_release(&km, POS_L04);
    assert_held_keys(0, without_c);
}

void test_unicode_key_holds_nothing(void)
{
    keymap_press(&km, POS_R05, LIGHT, now_ms);
    assert_nothing_held();
    assert_press_holds(POS_L01, 0, KC_A);
}

/* SYM's L12 is Unicode.  It hides base's f instead of falling through. */
void test_unicode_key_is_not_transparent(void)
{
    keymap_press(&km, POS_LT2, LIGHT, now_ms);
    assert_press_holds(POS_L12, 0, NO_KEY);
    keymap_release(&km, POS_LT2);
    assert_press_holds(POS_L12, 0, KC_F);
}

/* NAV is toggled on first, so a POS_NONE edge that disturbed the layers would show. */
void test_pos_none_is_ignored(void)
{
    tap(POS_LT1);
    keymap_press(&km, POS_NONE, LIGHT, now_ms);
    assert_nothing_held();
    keymap_press(&km, POS_L01, LIGHT, now_ms);
    keymap_release(&km, POS_NONE);
    assert_held(0, KC_LEFT);
    keymap_release(&km, POS_L01);
    assert_press_holds(POS_L01, 0, KC_LEFT);
}

/* --------------------------------------------------------------------- */
/* Tests: a press of a usage already held                                */
/* --------------------------------------------------------------------- */

/* The host sees a new key-down only if the usage goes up in between. */
void test_second_key_of_a_held_usage_releases_it_then_presses_it(void)
{
    struct keymap_reports out;

    keymap_press(&km, POS_RT1, LIGHT, now_ms);
    out = keymap_press(&km, POS_RT2, LIGHT, now_ms);
    TEST_ASSERT_EQUAL_UINT8(2, out.count);
    assert_report(out.report[0], 0, NO_KEY);
    assert_report(out.report[1], 0, KC_ENT);
}

/* On the real SYM layer, [ is KC_LBRC and { is KM_S(KC_LBRC). */
void test_bracket_rolled_into_brace_presses_the_bracket_usage_again(void)
{
    struct keymap_reports out;

    init_without_combos(keymap_layers);
    keymap_press(&km, POS_RT2, LIGHT, now_ms);
    keymap_press(&km, POS_L02, LIGHT, now_ms);
    out = keymap_press(&km, POS_L03, LIGHT, now_ms);
    TEST_ASSERT_EQUAL_UINT8(2, out.count);
    assert_report(out.report[0], HID_MOD_LSFT, NO_KEY);
    assert_report(out.report[1], HID_MOD_LSFT, KC_LBRC);
}

void test_brace_rolled_into_bracket_presses_the_bracket_usage_again(void)
{
    struct keymap_reports out;

    init_without_combos(keymap_layers);
    keymap_press(&km, POS_RT2, LIGHT, now_ms);
    keymap_press(&km, POS_L03, LIGHT, now_ms);
    out = keymap_press(&km, POS_L02, LIGHT, now_ms);
    TEST_ASSERT_EQUAL_UINT8(2, out.count);
    assert_report(out.report[0], 0, NO_KEY);
    assert_report(out.report[1], 0, KC_LBRC);
}

/* --------------------------------------------------------------------- */
/* Tests: layers                                                         */
/* --------------------------------------------------------------------- */

void test_momentary_layer_active_only_while_held(void)
{
    keymap_press(&km, POS_LT2, LIGHT, now_ms);
    assert_nothing_held();
    assert_press_holds(POS_L01, 0, KC_1);
    keymap_release(&km, POS_LT2);
    assert_press_holds(POS_L01, 0, KC_A);
}

void test_toggle_flips_layer_on_each_press(void)
{
    keymap_press(&km, POS_LT1, LIGHT, now_ms);
    assert_nothing_held();
    assert_press_holds(POS_L01, 0, KC_LEFT);
    keymap_release(&km, POS_LT1);
    assert_press_holds(POS_L01, 0, KC_LEFT);

    keymap_press(&km, POS_LT1, LIGHT, now_ms);
    assert_press_holds(POS_L01, 0, KC_A);
    keymap_release(&km, POS_LT1);
    assert_press_holds(POS_L01, 0, KC_A);
}

void test_transparent_falls_through_active_layers_to_base(void)
{
    keymap_press(&km, POS_LT2, LIGHT, now_ms);
    tap(POS_LT1);

    assert_press_holds(POS_L05, 0, KC_UP);
    assert_press_holds(POS_L04, 0, KC_2);
    assert_press_holds(POS_L03, 0, KC_B);
    assert_press_holds(POS_L10, 0, NO_KEY);

    keymap_release(&km, POS_LT2);
    assert_press_holds(POS_L04, 0, KC_C);
}

void test_layer_stays_active_while_any_source_holds_it(void)
{
    keymap_press(&km, POS_LT2, LIGHT, now_ms);
    keymap_press(&km, POS_LT3, LIGHT, now_ms);
    assert_press_holds(POS_L01, 0, KC_1);
    keymap_release(&km, POS_LT2);
    assert_press_holds(POS_L01, 0, KC_1);
    keymap_release(&km, POS_LT3);
    assert_press_holds(POS_L01, 0, KC_A);

    tap(POS_LT1);
    keymap_press(&km, POS_RT3, LIGHT, now_ms);
    assert_press_holds(POS_L01, 0, KC_LEFT);
    keymap_release(&km, POS_RT3);
    assert_press_holds(POS_L01, 0, KC_LEFT);
}

/* --------------------------------------------------------------------- */
/* Tests: release after a layer change                                   */
/* --------------------------------------------------------------------- */

void test_key_keeps_its_layer_output_after_layer_released(void)
{
    keymap_press(&km, POS_LT2, LIGHT, now_ms);
    keymap_press(&km, POS_L01, LIGHT, now_ms);
    keymap_release(&km, POS_LT2);
    assert_held(0, KC_1);
    keymap_release(&km, POS_L01);
    assert_nothing_held();
}

void test_key_pressed_before_layer_releases_its_base_output(void)
{
    keymap_press(&km, POS_L01, LIGHT, now_ms);
    keymap_press(&km, POS_LT2, LIGHT, now_ms);
    assert_held(0, KC_A);
    keymap_release(&km, POS_L01);
    assert_nothing_held();
}

/* On NAV, the MO(SYM) position is Spc.  Its release still ends SYM. */
void test_layer_key_releases_its_layer_after_layers_change(void)
{
    keymap_press(&km, POS_LT2, LIGHT, now_ms);
    tap(POS_LT1);
    keymap_release(&km, POS_LT2);
    assert_nothing_held();
    assert_press_holds(POS_L04, 0, KC_C);
}

/* --------------------------------------------------------------------- */
/* Tests: SOCD pairs                                                     */
/* --------------------------------------------------------------------- */

void test_socd_later_key_of_a_pair_replaces_the_earlier_one(void)
{
    static const struct report_spec expected[] = {{0, {KC_A}}, {0, {KC_D}}};

    init_with_test_socd();
    enter_num();
    key_down(POS_L07, LIGHT);
    key_down(POS_L09, LIGHT);
    assert_received(expected, LEN(expected));
}

void test_socd_earlier_key_comes_back_when_the_later_one_goes_up(void)
{
    static const struct report_spec expected[] = {
            {0, {KC_D}}, {0, {KC_A}}, {0, {KC_D}}, {0, {NO_KEY}}};

    init_with_test_socd();
    enter_num();
    key_down(POS_L09, LIGHT);
    key_down(POS_L07, LIGHT);
    key_up(POS_L07);
    key_up(POS_L09);
    assert_received(expected, LEN(expected));
}

void test_socd_earlier_key_released_while_replaced_stays_up(void)
{
    static const struct report_spec expected[] = {
            {0, {KC_W}}, {0, {KC_S}}, {0, {KC_S}}, {0, {NO_KEY}}};

    init_with_test_socd();
    enter_num();
    key_down(POS_L03, LIGHT);
    key_down(POS_L08, LIGHT);
    key_up(POS_L03);
    key_up(POS_L08);
    assert_received(expected, LEN(expected));
}

void test_socd_pairs_are_cleaned_apart(void)
{
    static const uint8_t forward_left[] = {KC_W, KC_A, NO_KEY};
    static const uint8_t forward_right[] = {KC_W, KC_D, NO_KEY};
    static const uint8_t back_right[] = {KC_S, KC_D, NO_KEY};

    init_with_test_socd();
    enter_num();
    key_down(POS_L03, LIGHT);
    key_down(POS_L07, LIGHT);
    assert_held_keys(0, forward_left);
    key_down(POS_L09, LIGHT);
    assert_held_keys(0, forward_right);
    key_down(POS_L08, LIGHT);
    assert_held_keys(0, back_right);
}

/* One pair on Symbols, one on Numeric: 2 replaces 1 under Symbols, d replaces a under Numeric. */
void test_each_socd_pair_is_cleaned_on_the_layer_it_names(void)
{
    static const struct keymap_socd_pair pairs[] = {
            {POS_L01, POS_L04, L_SYM},
            {POS_L07, POS_L09, L_NUM},
    };
    static const struct report_spec on_sym[] = {{0, {NO_KEY}}, {0, {KC_1}}, {0, {KC_2}}};
    static const struct report_spec on_num[] = {{0, {KC_A}}, {0, {KC_D}}};

    init_without_combos(test_layers);
    keymap_set_socd(&km, pairs, LEN(pairs));
    key_down(POS_LT2, LIGHT);
    key_down(POS_L01, LIGHT);
    key_down(POS_L04, LIGHT);
    assert_received(on_sym, LEN(on_sym));
    key_up(POS_L04);
    key_up(POS_L01);
    key_up(POS_LT2);

    enter_num();
    key_down(POS_L07, LIGHT);
    key_down(POS_L09, LIGHT);
    assert_received(on_num, LEN(on_num));
}

/* Off the Numeric layer the pair positions are b, Shift, Alt, and GUI. */
void test_socd_leaves_other_layers_alone(void)
{
    init_with_test_socd();
    key_down(POS_L07, LIGHT);
    key_down(POS_L09, LIGHT);
    key_down(POS_L03, LIGHT);
    key_down(POS_L08, LIGHT);
    assert_held(HID_MOD_LSFT | HID_MOD_LGUI | HID_MOD_LALT, KC_B);
}

/* b went down on base, so the s that the Numeric layer puts opposite it does not replace it. */
void test_socd_ignores_a_key_pressed_from_another_layer(void)
{
    static const uint8_t both[] = {KC_B, KC_S, NO_KEY};

    init_with_test_socd();
    key_down(POS_L03, LIGHT);
    enter_num();
    key_down(POS_L08, LIGHT);
    assert_held_keys(0, both);
    key_up(POS_L08);
    assert_held(0, KC_B);
}

void test_socd_keys_waiting_on_a_tap_hold_key_are_cleaned_in_order(void)
{
    static const struct report_spec expected[] = {
            {0, {KC_G}}, {0, {KC_G, KC_A}}, {0, {KC_G, KC_D}}, {0, {KC_D}}};

    init_with_test_socd();
    enter_num();
    key_down(POS_R01, LIGHT);
    key_down(POS_L07, LIGHT);
    key_down(POS_L09, LIGHT);
    assert_nothing_received();

    key_up(POS_R01);
    assert_received(expected, LEN(expected));
}

/* --------------------------------------------------------------------- */
/* Tests: macros and consumer keys                                       */
/* --------------------------------------------------------------------- */

void test_key_macro_holds_its_modifiers_with_its_key(void)
{
    assert_press_holds(POS_R04, HID_MOD_LCTL | HID_MOD_LSFT, KC_TAB);
    assert_press_holds(POS_R14, HID_MOD_LCTL, KC_TAB);
}

/* Rolling from next tab into a must not send Ctrl+a. */
void test_key_macro_modifiers_end_at_the_next_press(void)
{
    static const struct report_spec expected[] = {
            {HID_MOD_LCTL, {KC_TAB}}, {0, {KC_TAB, KC_A}}, {0, {KC_A}}, {0, {NO_KEY}}};

    key_down(POS_R14, LIGHT);
    key_down(POS_L01, LIGHT);
    key_up(POS_R14);
    key_up(POS_L01);
    assert_received(expected, LEN(expected));
}

void test_consumer_key_holds_its_usage_and_no_keyboard_key(void)
{
    static const struct report_spec expected[] = {{0, {NO_KEY}, HID_CONSUMER_VOLUME_UP},
                                                  {0, {NO_KEY}, 0}};

    key_down(POS_R12, LIGHT);
    key_up(POS_R12);
    assert_received(expected, LEN(expected));
}

void test_consumer_key_is_held_together_with_keyboard_keys(void)
{
    static const struct report_spec expected[] = {
            {HID_MOD_LSFT, {NO_KEY}, 0},
            {HID_MOD_LSFT, {NO_KEY}, HID_CONSUMER_VOLUME_UP},
            {HID_MOD_LSFT, {KC_A}, HID_CONSUMER_VOLUME_UP},
            {HID_MOD_LSFT, {KC_A}, 0},
    };

    key_down(POS_L07, LIGHT);
    key_down(POS_R12, LIGHT);
    key_down(POS_L01, LIGHT);
    key_up(POS_R12);
    assert_received(expected, LEN(expected));
}

/* The report carries one consumer usage.  Volume up does not come back when mute goes up. */
void test_later_consumer_key_takes_over_for_good(void)
{
    static const struct report_spec expected[] = {
            {0, {NO_KEY}, HID_CONSUMER_VOLUME_UP},
            {0, {NO_KEY}, HID_CONSUMER_MUTE},
            {0, {NO_KEY}, 0},
            {0, {NO_KEY}, 0},
    };

    key_down(POS_R12, LIGHT);
    key_down(POS_R13, LIGHT);
    key_up(POS_R13);
    key_up(POS_R12);
    assert_received(expected, LEN(expected));
}

void test_second_key_of_a_held_consumer_usage_releases_it_then_presses_it(void)
{
    static const struct report_spec expected[] = {
            {0, {NO_KEY}, HID_CONSUMER_VOLUME_UP},
            {0, {NO_KEY}, 0},
            {0, {NO_KEY}, HID_CONSUMER_VOLUME_UP},
    };

    key_down(POS_R12, LIGHT);
    key_down(POS_R15, LIGHT);
    assert_received(expected, LEN(expected));
}

void test_consumer_key_waiting_on_a_tap_hold_key_reaches_the_host_in_order(void)
{
    static const struct report_spec expected[] = {
            {0, {KC_E}, 0},
            {0, {KC_E}, HID_CONSUMER_VOLUME_UP},
            {0, {KC_E}, 0},
            {0, {NO_KEY}, 0},
    };

    enter_num();
    key_down(POS_L10, LIGHT);
    key_down(POS_R12, LIGHT);
    key_up(POS_R12);
    assert_nothing_received();

    key_up(POS_L10);
    assert_received(expected, LEN(expected));
}

/* The Navigation layer of the real layout: every macro key, under the NAV thumb. */
void test_real_layout_macro_keys_send_what_their_names_say(void)
{
    static const struct {
        enum keymap_pos pos;
        struct report_spec sends;
    } cases[] = {
            {POS_L02, {HID_MOD_LCTL | HID_MOD_LSFT, {KC_TAB}, 0}},
            {POS_L03, {HID_MOD_LCTL, {KC_TAB}, 0}},
            {POS_L04, {0, {NO_KEY}, HID_CONSUMER_VOLUME_DOWN}},
            {POS_L05, {0, {NO_KEY}, HID_CONSUMER_VOLUME_UP}},
            {POS_R01, {0, {NO_KEY}, HID_CONSUMER_AC_BACK}},
            {POS_R02, {0, {NO_KEY}, HID_CONSUMER_AC_FORWARD}},
            {POS_L10, {0, {NO_KEY}, HID_CONSUMER_MUTE}},
            {POS_L11, {0, {NO_KEY}, HID_CONSUMER_BRIGHTNESS_DOWN}},
            {POS_L12, {0, {NO_KEY}, HID_CONSUMER_BRIGHTNESS_UP}},
            {POS_L13, {0, {NO_KEY}, HID_CONSUMER_PREVIOUS_TRACK}},
            {POS_L14, {0, {NO_KEY}, HID_CONSUMER_NEXT_TRACK}},
            {POS_L15, {0, {NO_KEY}, HID_CONSUMER_PLAY_PAUSE}},
    };

    init_without_combos(keymap_layers);
    keymap_press(&km, POS_LT2, LIGHT, now_ms);
    for (size_t i = 0; i < LEN(cases); i++) {
        keymap_press(&km, cases[i].pos, LIGHT, now_ms);
        assert_report_is(keymap_get_held(&km), cases[i].sends.mods, cases[i].sends.keys,
                         cases[i].sends.consumer);
        keymap_release(&km, cases[i].pos);
        assert_nothing_held();
    }
}

/* --------------------------------------------------------------------- */
/* Tests: one-shot modifiers                                             */
/* --------------------------------------------------------------------- */

void test_one_shot_tapped_modifies_the_next_key_only(void)
{
    static const struct report_spec expected[] = {
            {HID_MOD_LSFT, {NO_KEY}},
            {HID_MOD_LSFT, {NO_KEY}},
            {HID_MOD_LSFT, {KC_A}},
            {0, {NO_KEY}},
            {0, {KC_B}},
            {0, {NO_KEY}},
    };

    key_down(POS_R02, LIGHT);
    key_up(POS_R02);
    key_down(POS_L01, LIGHT);
    key_up(POS_L01);
    key_down(POS_L03, LIGHT);
    key_up(POS_L03);
    assert_received(expected, LEN(expected));
}

/* Rolling from the modified key into the next one must not modify that one too. */
void test_one_shot_ends_at_the_press_after_its_key(void)
{
    static const struct report_spec expected[] = {
            {HID_MOD_LSFT, {NO_KEY}},
            {HID_MOD_LSFT, {NO_KEY}},
            {HID_MOD_LSFT, {KC_A}},
            {0, {KC_A, KC_B}},
    };

    key_down(POS_R02, LIGHT);
    key_up(POS_R02);
    key_down(POS_L01, LIGHT);
    key_down(POS_L03, LIGHT);
    assert_received(expected, LEN(expected));
}

void test_one_shot_held_is_a_plain_modifier_and_arms_nothing(void)
{
    static const struct report_spec expected[] = {
            {HID_MOD_LSFT, {NO_KEY}},
            {HID_MOD_LSFT, {KC_A}},
            {HID_MOD_LSFT, {NO_KEY}},
            {HID_MOD_LSFT, {KC_B}},
            {HID_MOD_LSFT, {NO_KEY}},
            {0, {NO_KEY}},
            {0, {KC_C}},
    };

    key_down(POS_R02, LIGHT);
    key_down(POS_L01, LIGHT);
    key_up(POS_L01);
    key_down(POS_L03, LIGHT);
    key_up(POS_L03);
    key_up(POS_R02);
    key_down(POS_L04, LIGHT);
    assert_received(expected, LEN(expected));
}

/* Ctrl is tapped on SYM.  Neither the SYM key nor its release uses up Shift or Ctrl. */
void test_one_shots_stack_and_survive_layer_keys(void)
{
    key_down(POS_R02, LIGHT);
    key_up(POS_R02);
    key_down(POS_LT2, LIGHT);
    key_down(POS_L11, LIGHT);
    key_up(POS_L11);
    key_up(POS_LT2);
    assert_held(HID_MOD_LSFT | HID_MOD_LCTL, NO_KEY);

    key_down(POS_L01, LIGHT);
    assert_held(HID_MOD_LSFT | HID_MOD_LCTL, KC_A);
    key_up(POS_L01);
    assert_nothing_held();
}

/*
 * On the real layout, Right Alt and Right Shift tapped on SYM still
 * modify the NUM digit typed 3 s later, once the second thumb is down.
 * This is Right Alt+Shift+8, the macOS shortcut for the degree sign.
 */
void test_real_layout_sym_one_shots_modify_a_num_digit_3_s_later(void)
{
    static const struct report_spec expected[] = {
            {HID_MOD_RALT | HID_MOD_RSFT, {KC_8}},
    };

    init_without_combos(keymap_layers);
    key_down(POS_RT2, LIGHT);
    key_down(POS_R08, LIGHT);
    key_up(POS_R08);
    key_down(POS_R10, LIGHT);
    key_up(POS_R10);
    elapse_ms(3000);
    key_down(POS_LT2, LIGHT);
    sent_count = 0;
    key_down(POS_R06, LIGHT);
    assert_received(expected, LEN(expected));
}

void test_one_shot_survives_a_modifier_key(void)
{
    key_down(POS_R02, LIGHT);
    key_up(POS_R02);
    key_down(POS_L08, LIGHT);
    assert_held(HID_MOD_LSFT | HID_MOD_LALT, NO_KEY);

    key_down(POS_L01, LIGHT);
    assert_held(HID_MOD_LSFT | HID_MOD_LALT, KC_A);
    key_up(POS_L01);
    assert_held(HID_MOD_LALT, NO_KEY);
}

void test_one_shot_tapped_again_is_cancelled(void)
{
    static const struct report_spec expected[] = {
            {HID_MOD_LSFT, {NO_KEY}},
            {HID_MOD_LSFT, {NO_KEY}},
            {HID_MOD_LSFT, {NO_KEY}},
            {0, {NO_KEY}},
            {0, {KC_A}},
    };

    key_down(POS_R02, LIGHT);
    key_up(POS_R02);
    key_down(POS_R02, LIGHT);
    key_up(POS_R02);
    key_down(POS_L01, LIGHT);
    assert_received(expected, LEN(expected));
}

void test_one_shot_hyper_holds_four_modifiers_for_the_next_key(void)
{
    const uint8_t hyper = HID_MOD_LSFT | HID_MOD_LCTL | HID_MOD_LALT | HID_MOD_LGUI;

    key_down(POS_RT3, LIGHT);
    key_down(POS_L02, LIGHT);
    key_up(POS_L02);
    key_up(POS_RT3);
    assert_held(hyper, NO_KEY);
    key_down(POS_L01, LIGHT);
    assert_held(hyper, KC_A);
    key_up(POS_L01);
    assert_nothing_held();
}

void test_one_shot_modifies_a_consumer_key(void)
{
    static const struct report_spec expected[] = {
            {HID_MOD_LSFT, {NO_KEY}, 0},
            {HID_MOD_LSFT, {NO_KEY}, 0},
            {HID_MOD_LSFT, {NO_KEY}, HID_CONSUMER_VOLUME_UP},
            {0, {NO_KEY}, 0},
    };

    key_down(POS_R02, LIGHT);
    key_up(POS_R02);
    key_down(POS_R12, LIGHT);
    key_up(POS_R12);
    assert_received(expected, LEN(expected));
}

void test_one_shot_modifies_the_tap_of_a_home_row_mod(void)
{
    static const struct report_spec expected[] = {
            {HID_MOD_LSFT, {NO_KEY}},
            {HID_MOD_LSFT, {NO_KEY}},
            {HID_MOD_LSFT, {KC_E}},
            {0, {NO_KEY}},
    };

    key_down(POS_R02, LIGHT);
    key_up(POS_R02);
    key_down(POS_R03, LIGHT);
    key_up(POS_R03);
    assert_received(expected, LEN(expected));
}

/* A home row mod that holds is a modifier, so the one-shot waits for the key after it. */
void test_one_shot_survives_a_home_row_mod_that_holds(void)
{
    static const struct report_spec expected[] = {
            {HID_MOD_LSFT, {NO_KEY}},
            {HID_MOD_LSFT, {NO_KEY}},
            {HID_MOD_LSFT | HID_MOD_LALT, {NO_KEY}},
            {HID_MOD_LSFT | HID_MOD_LALT, {KC_A}},
            {HID_MOD_LALT, {NO_KEY}},
    };

    key_tap(POS_R02);
    key_down(POS_R03, BOTTOM);
    key_tap(POS_L01);
    assert_received(expected, LEN(expected));
}

void test_one_shot_waiting_on_a_tap_hold_key_modifies_the_key_after_it(void)
{
    static const struct report_spec expected[] = {
            {0, {KC_E}},
            {HID_MOD_LSFT, {KC_E}},
            {HID_MOD_LSFT, {KC_E}},
            {HID_MOD_LSFT, {KC_E, KC_A}},
            {HID_MOD_LSFT, {KC_A}},
            {0, {NO_KEY}},
    };

    enter_num();
    key_down(POS_L10, LIGHT);
    key_down(POS_R02, LIGHT);
    key_up(POS_R02);
    key_down(POS_R06, LIGHT);
    assert_nothing_received();

    key_up(POS_L10);
    key_up(POS_R06);
    assert_received(expected, LEN(expected));
}

/* --------------------------------------------------------------------- */
/* Tests: Caps Word                                                      */
/* --------------------------------------------------------------------- */

void test_caps_word_shifts_letters(void)
{
    static const struct report_spec expected[] = {
            {HID_MOD_LSFT, {KC_A}}, {0, {NO_KEY}}, {HID_MOD_LSFT, {KC_B}}, {0, {NO_KEY}}};

    caps_word_on();
    key_tap(POS_L01);
    key_tap(POS_L03);
    assert_received(expected, LEN(expected));
}

void test_caps_word_shifts_each_letter_of_a_roll(void)
{
    static const struct report_spec expected[] = {
            {HID_MOD_LSFT, {KC_A}},
            {HID_MOD_LSFT, {KC_A, KC_B}},
            {HID_MOD_LSFT, {KC_B}},
            {0, {NO_KEY}},
    };

    caps_word_on();
    key_down(POS_L01, LIGHT);
    key_down(POS_L03, LIGHT);
    key_up(POS_L01);
    key_up(POS_L03);
    assert_received(expected, LEN(expected));
}

/* Enter ends the word.  Rolled into from a, it is not shifted itself. */
void test_caps_word_ends_at_a_key_outside_a_word(void)
{
    static const struct report_spec expected[] = {
            {HID_MOD_LSFT, {KC_A}}, {0, {KC_A, KC_ENT}}, {0, {KC_ENT}},
            {0, {NO_KEY}},          {0, {KC_B}},         {0, {NO_KEY}},
    };

    caps_word_on();
    key_down(POS_L01, LIGHT);
    key_down(POS_RT1, LIGHT);
    key_up(POS_L01);
    key_up(POS_RT1);
    key_tap(POS_L03);
    assert_received(expected, LEN(expected));
}

/* - and _ are on SYM.  Neither they nor the SYM key end the word. */
void test_caps_word_sends_minus_as_underscore_and_goes_on(void)
{
    caps_word_on();
    key_down(POS_LT2, LIGHT);
    key_down(POS_L13, LIGHT);
    assert_held(HID_MOD_LSFT, KC_MINS);
    key_up(POS_L13);
    key_down(POS_L14, LIGHT);
    assert_held(HID_MOD_LSFT, KC_MINS);
    key_up(POS_L14);
    key_up(POS_LT2);

    key_down(POS_L01, LIGHT);
    assert_held(HID_MOD_LSFT, KC_A);
}

void test_caps_word_goes_on_through_digits_backspace_and_delete(void)
{
    static const struct {
        enum keymap_pos pos;
        uint8_t key;
    } cases[] = {{POS_L01, KC_1}, {POS_L15, KC_BSPC}, {POS_R12, KC_DEL}};

    caps_word_on();
    key_down(POS_LT2, LIGHT);
    for (size_t i = 0; i < LEN(cases); i++) {
        key_down(cases[i].pos, LIGHT);
        assert_held(0, cases[i].key);
        key_up(cases[i].pos);
    }
    key_up(POS_LT2);

    key_down(POS_L01, LIGHT);
    assert_held(HID_MOD_LSFT, KC_A);
}

/* L02 is !, a digit sent with Shift. */
void test_caps_word_ends_at_a_shifted_digit(void)
{
    caps_word_on();
    key_down(POS_L02, LIGHT);
    assert_held(HID_MOD_LSFT, KC_1);
    key_up(POS_L02);

    key_down(POS_L01, LIGHT);
    assert_held(0, KC_A);
}

void test_caps_word_toggled_again_is_off(void)
{
    caps_word_on();
    key_tap(POS_R10);

    key_down(POS_L01, LIGHT);
    assert_held(0, KC_A);
}

/* Ctrl+a must reach the host as Ctrl+a, not Ctrl+Shift+a. */
void test_caps_word_ends_at_a_key_pressed_with_ctrl_held(void)
{
    caps_word_on();
    key_down(POS_L06, LIGHT);
    key_down(POS_L01, LIGHT);
    assert_held(HID_MOD_LCTL, KC_A);
    key_up(POS_L01);
    key_up(POS_L06);

    key_down(POS_L03, LIGHT);
    assert_held(0, KC_B);
}

void test_caps_word_stays_on_through_shift_and_consumer_keys(void)
{
    caps_word_on();
    key_tap(POS_L07);
    key_tap(POS_R12);

    key_down(POS_L01, LIGHT);
    assert_held(HID_MOD_LSFT, KC_A);
}

void test_caps_word_shifts_the_tap_of_a_home_row_mod(void)
{
    static const struct report_spec expected[] = {{HID_MOD_LSFT, {KC_E}}, {0, {NO_KEY}}};

    caps_word_on();
    key_tap(POS_R03);
    assert_received(expected, LEN(expected));
}

/* e went down before Caps Word came on, so only a is shifted. */
void test_caps_word_toggled_behind_a_tap_hold_key_shifts_only_keys_after_it(void)
{
    static const struct report_spec expected[] = {
            {0, {KC_E}},
            {0, {KC_E}},
            {0, {KC_E}},
            {HID_MOD_LSFT, {KC_E, KC_A}},
            {HID_MOD_LSFT, {KC_A}},
    };

    enter_num();
    key_down(POS_L10, LIGHT);
    key_tap(POS_R10);
    key_down(POS_R06, LIGHT);
    assert_nothing_received();

    key_up(POS_L10);
    assert_received(expected, LEN(expected));
}

/* --------------------------------------------------------------------- */
/* Tests: Unicode                                                        */
/* --------------------------------------------------------------------- */

#define CTRL_SHIFT (HID_MOD_LCTL | HID_MOD_LSFT)

/* Taps UC_NEXT hosts times and forgets the reports that took. */
static void next_unicode_host(int hosts)
{
    for (int i = 0; i < hosts; i++) {
        key_tap(POS_L10);
    }
    sent_count = 0;
}

void test_unicode_key_types_the_macos_shortcut(void)
{
    static const struct report_spec expected[] = {
            {HID_MOD_RALT | HID_MOD_LSFT, {KC_2}},
            {0, {NO_KEY}},
            {0, {NO_KEY}},
    };

    key_tap(POS_R05);
    assert_received(expected, LEN(expected));
}

/* The release of the key waits behind its sequence like any other event. */
void test_unicode_key_types_hex_on_linux(void)
{
    static const struct report_spec expected[] = {
            {CTRL_SHIFT, {KC_U}}, {0, {NO_KEY}}, {0, {KC_2}},   {0, {NO_KEY}}, {0, {KC_0}},
            {0, {NO_KEY}},        {0, {KC_A}},   {0, {NO_KEY}}, {0, {KC_C}},   {0, {NO_KEY}},
            {0, {KC_SPC}},        {0, {NO_KEY}}, {0, {NO_KEY}},
    };

    next_unicode_host(1);
    key_tap(POS_R05);
    elapse_ms(5 * KEYMAP_UC_TAP_MS);
    assert_received(expected, LEN(expected));
}

void test_unicode_key_types_hex_through_wincompose(void)
{
    static const struct report_spec expected[] = {
            {HID_MOD_RALT, {NO_KEY}},
            {0, {NO_KEY}},
            {0, {KC_U}},
            {0, {NO_KEY}},
            {0, {KC_2}},
            {0, {NO_KEY}},
            {0, {KC_0}},
            {0, {NO_KEY}},
            {0, {KC_A}},
            {0, {NO_KEY}},
            {0, {KC_C}},
            {0, {NO_KEY}},
            {0, {KC_ENT}},
            {0, {NO_KEY}},
            {0, {NO_KEY}},
    };

    next_unicode_host(2);
    key_tap(POS_R05);
    elapse_ms(6 * KEYMAP_UC_TAP_MS);
    assert_received(expected, LEN(expected));
}

void test_unicode_host_wraps_back_to_macos(void)
{
    static const struct report_spec expected[] = {
            {HID_MOD_RALT | HID_MOD_LSFT, {KC_2}},
            {0, {NO_KEY}},
            {0, {NO_KEY}},
    };

    next_unicode_host(KEYMAP_UC_HOSTS);
    key_tap(POS_R05);
    assert_received(expected, LEN(expected));
}

/* é is U+00E9: two hex digits, no leading zeros.  macOS has no shortcut for it. */
void test_unicode_key_drops_leading_zeros_and_types_nothing_without_a_shortcut(void)
{
    static const struct report_spec on_macos[] = {
            {0, {NO_KEY}},
            {0, {NO_KEY}},
    };
    static const struct report_spec on_linux[] = {
            {CTRL_SHIFT, {KC_U}}, {0, {NO_KEY}}, {0, {KC_E}},   {0, {NO_KEY}},
            {0, {KC_9}},          {0, {NO_KEY}}, {0, {KC_SPC}}, {0, {NO_KEY}},
    };

    key_down(POS_LT2, LIGHT);
    key_down(POS_L02, LIGHT);
    assert_received(on_macos, LEN(on_macos));

    setUp();
    next_unicode_host(1);
    key_down(POS_LT2, LIGHT);
    sent_count = 0;
    key_down(POS_L02, LIGHT);
    elapse_ms(3 * KEYMAP_UC_TAP_MS);
    assert_received(on_linux, LEN(on_linux));
}

void test_unicode_taps_wait_for_the_tap_time(void)
{
    next_unicode_host(1);
    key_down(POS_R05, LIGHT);
    sent_count = 0;
    elapse_ms(KEYMAP_UC_TAP_MS - 1);
    assert_nothing_received();
    elapse_ms(1);
    TEST_ASSERT_EQUAL_size_t(2, sent_count);
    assert_report(sent[0], 0, KC_2);
}

/* Ctrl, still down, stays out of the sequence and does not come back as it ends. */
void test_unicode_key_lets_go_of_a_held_modifier(void)
{
    static const struct report_spec expected[] = {
            {HID_MOD_LCTL, {NO_KEY}},
            {HID_MOD_RALT | HID_MOD_LSFT, {KC_2}},
            {0, {NO_KEY}},
    };

    key_down(POS_L06, LIGHT);
    key_down(POS_R05, LIGHT);
    assert_received(expected, LEN(expected));
}

/*
 * Right GUI goes up while € types, before or after the € key: it does
 * not come back at the end, so the host sees no lone tap of it.
 */
void test_unicode_sequence_brings_back_no_modifier_whose_key_went_up(void)
{
    static const enum keymap_pos first_up[] = {POS_R09, POS_R05};

    for (size_t order = 0; order < LEN(first_up); order++) {
        setUp();
        next_unicode_host(1);
        key_down(POS_R09, LIGHT);
        key_down(POS_R05, LIGHT);
        key_up(first_up[order]);
        key_up(first_up[order] == POS_R09 ? POS_R05 : POS_R09);
        elapse_ms(5 * KEYMAP_UC_TAP_MS);

        TEST_ASSERT_EQUAL_size_t(1 + 6 * 2 + 2, sent_count);
        for (size_t i = 1; i < sent_count; i++) {
            TEST_ASSERT_BITS_LOW(HID_MOD_RGUI, sent[i].mods);
        }
    }
}

/* a, still down, goes up as the sequence starts and does not come back to type again. */
void test_unicode_key_lets_go_of_a_key_still_down(void)
{
    static const struct report_spec expected[] = {
            {0, {KC_A}},   {HID_MOD_RALT | HID_MOD_LSFT, {KC_2}}, {0, {NO_KEY}}, {0, {NO_KEY}},
            {0, {NO_KEY}},
    };

    key_down(POS_L01, LIGHT);
    key_down(POS_R05, LIGHT);
    key_up(POS_R05);
    key_up(POS_L01);
    assert_received(expected, LEN(expected));
}

/* @, still down, holds the 2 the shortcut types: it goes up first, so the host sees a new 2. */
void test_unicode_key_sends_up_a_held_key_its_first_tap_types(void)
{
    static const struct report_spec expected[] = {
            {HID_MOD_LSFT, {KC_2}},
            {0, {NO_KEY}},
            {HID_MOD_RALT | HID_MOD_LSFT, {KC_2}},
            {0, {NO_KEY}},
    };

    key_down(POS_L14, LIGHT);
    key_down(POS_R05, LIGHT);
    assert_received(expected, LEN(expected));
}

/*
 * Right Alt, still down, is the compose key, so WinCompose is already
 * composing.  A second compose tap would land in the sequence, so the
 * first tap only lets it go.  It does not come back after, which would
 * start a second compose when the key goes up.
 */
void test_unicode_key_lets_go_of_a_held_modifier_its_first_tap_holds(void)
{
    static const struct report_spec expected[] = {
            {HID_MOD_RALT, {NO_KEY}},
            {HID_MOD_RALT, {NO_KEY}},
            {0, {NO_KEY}},
    };

    next_unicode_host(2);
    key_down(POS_R08, LIGHT);
    key_down(POS_R05, LIGHT);
    assert_received(expected, LEN(expected));

    elapse_ms(6 * KEYMAP_UC_TAP_MS);
    assert_report(sent[sent_count - 1], 0, NO_KEY);
}

void test_keys_pressed_while_unicode_types_wait_until_it_ends(void)
{
    static const struct report_spec expected[] = {
            {CTRL_SHIFT, {KC_U}}, {0, {NO_KEY}}, {0, {KC_2}},   {0, {NO_KEY}}, {0, {KC_0}},
            {0, {NO_KEY}},        {0, {KC_A}},   {0, {NO_KEY}}, {0, {KC_C}},   {0, {NO_KEY}},
            {0, {KC_SPC}},        {0, {NO_KEY}}, {0, {KC_B}},   {0, {NO_KEY}},
    };

    next_unicode_host(1);
    key_down(POS_R05, LIGHT);
    elapse_ms(1);
    key_tap(POS_L03);
    TEST_ASSERT_EQUAL_size_t(2, sent_count);
    elapse_ms(5 * KEYMAP_UC_TAP_MS);
    assert_received(expected, LEN(expected));
}

/* Eight events wait behind the sequence, so the ninth sends the rest of it at once. */
void test_full_queue_sends_the_rest_of_the_sequence_at_once(void)
{
    static const struct report_spec expected[] = {
            {CTRL_SHIFT, {KC_U}}, {0, {NO_KEY}}, {0, {KC_2}},   {0, {NO_KEY}}, {0, {KC_0}},
            {0, {NO_KEY}},        {0, {KC_A}},   {0, {NO_KEY}}, {0, {KC_C}},   {0, {NO_KEY}},
            {0, {KC_SPC}},        {0, {NO_KEY}}, {0, {KC_A}},   {0, {NO_KEY}}, {0, {KC_B}},
            {0, {NO_KEY}},        {0, {KC_C}},   {0, {NO_KEY}}, {0, {KC_D}},   {0, {NO_KEY}},
            {0, {KC_E}},
    };

    next_unicode_host(1);
    key_down(POS_R05, LIGHT);
    key_tap(POS_L01);
    key_tap(POS_L03);
    key_tap(POS_L04);
    key_tap(POS_L05);
    TEST_ASSERT_EQUAL_size_t(2, sent_count);
    key_down(POS_L11, LIGHT);
    assert_received(expected, LEN(expected));
}

/* Shift armed by a one-shot is used up by the Unicode key, not sent with the next key. */
void test_unicode_key_uses_up_an_armed_one_shot(void)
{
    static const struct report_spec expected[] = {
            {HID_MOD_RALT | HID_MOD_LSFT, {KC_2}},
            {0, {NO_KEY}},
            {0, {NO_KEY}},
            {0, {KC_A}},
    };

    key_tap(POS_R02);
    sent_count = 0;
    key_tap(POS_R05);
    key_down(POS_L01, LIGHT);
    assert_received(expected, LEN(expected));
}

void test_unicode_key_leaves_caps_word_on(void)
{
    caps_word_on();
    key_tap(POS_R05);
    sent_count = 0;
    key_down(POS_L01, LIGHT);
    assert_received((const struct report_spec[]){{HID_MOD_LSFT, {KC_A}}}, 1);
}

/* The real layout: € on the Symbols layer, and UC_NEXT on the Numeric layer. */
void test_real_layout_types_the_euro_sign_for_macos_then_linux(void)
{
    static const struct report_spec on_macos[] = {
            {HID_MOD_RALT | HID_MOD_LSFT, {KC_2}},
            {0, {NO_KEY}},
            {0, {NO_KEY}},
    };
    static const struct report_spec on_linux[] = {
            {CTRL_SHIFT, {KC_U}},
            {0, {NO_KEY}},
    };

    keymap_init(&km, keymap_layers);
    key_down(POS_RT2, LIGHT);
    sent_count = 0;
    key_tap(POS_R06);
    assert_received(on_macos, LEN(on_macos));

    key_down(POS_LT2, LIGHT);
    key_tap(POS_R05);
    key_up(POS_LT2);
    sent_count = 0;
    key_tap(POS_R06);
    assert_received(on_linux, LEN(on_linux));
}

/* --------------------------------------------------------------------- */
/* Tests: combos                                                         */
/* --------------------------------------------------------------------- */

void test_combo_keys_pressed_together_send_its_output_in_their_place(void)
{
    static const struct report_spec expected[] = {{0, {KC_ESC}}};

    init_with_test_combos();
    key_down(POS_L04, LIGHT);
    assert_nothing_received();
    key_down(POS_L05, LIGHT);
    assert_received(expected, LEN(expected));
}

void test_combo_output_goes_up_with_the_first_of_its_keys(void)
{
    static const struct report_spec expected[] = {{0, {KC_ESC}}, {0, {NO_KEY}}, {0, {NO_KEY}}};

    init_with_test_combos();
    key_down(POS_L04, LIGHT);
    key_down(POS_L05, LIGHT);
    key_up(POS_L05);
    key_up(POS_L04);
    assert_received(expected, LEN(expected));
}

void test_combo_takes_a_key_that_follows_within_the_timeout(void)
{
    static const struct report_spec expected[] = {{0, {KC_ESC}}};

    init_with_test_combos();
    key_down(POS_L04, LIGHT);
    elapse_ms(KEYMAP_COMBO_TIMEOUT_MS);
    assert_nothing_received();
    key_down(POS_L05, LIGHT);
    assert_received(expected, LEN(expected));
}

/* d comes a millisecond late.  It then waits out a chord of its own. */
void test_combo_key_alone_is_sent_when_the_timeout_passes(void)
{
    static const struct report_spec expected[] = {{0, {KC_C}}, {0, {KC_C, KC_D}}};

    init_with_test_combos();
    key_down(POS_L04, LIGHT);
    elapse_ms(KEYMAP_COMBO_TIMEOUT_MS + 1);
    assert_received(expected, 1);

    key_down(POS_L05, LIGHT);
    assert_received(expected, 1);
    elapse_ms(KEYMAP_COMBO_TIMEOUT_MS + 1);
    assert_received(expected, LEN(expected));
}

void test_combo_key_tapped_alone_is_sent_at_its_release(void)
{
    static const struct report_spec expected[] = {{0, {KC_C}}, {0, {NO_KEY}}};

    init_with_test_combos();
    key_tap(POS_L04);
    assert_received(expected, LEN(expected));
}

/* c and g make no combo, so c does not wait for the timeout. */
void test_key_that_fits_no_combo_closes_the_chord_at_once(void)
{
    static const struct report_spec expected[] = {{0, {KC_C}}, {0, {KC_C, KC_G}}};

    init_with_test_combos();
    key_down(POS_L04, LIGHT);
    key_down(POS_L13, LIGHT);
    assert_received(expected, LEN(expected));
}

void test_shorter_combo_waits_for_the_longer_one(void)
{
    static const struct report_spec expected[] = {{0, {KC_TAB}}};

    init_with_test_combos();
    key_down(POS_L01, LIGHT);
    key_down(POS_L03, LIGHT);
    elapse_ms(KEYMAP_COMBO_TIMEOUT_MS);
    assert_nothing_received();
    elapse_ms(1);
    assert_received(expected, LEN(expected));
}

void test_longer_combo_is_sent_at_its_last_key(void)
{
    static const struct report_spec expected[] = {{0, {KC_DEL}}};

    init_with_test_combos();
    key_down(POS_L01, LIGHT);
    key_down(POS_L03, LIGHT);
    key_down(POS_L11, LIGHT);
    assert_received(expected, LEN(expected));
}

void test_shorter_combo_is_sent_when_a_key_outside_it_closes_the_chord(void)
{
    static const struct report_spec expected[] = {{0, {KC_TAB}}, {0, {KC_TAB, KC_G}}};

    init_with_test_combos();
    key_down(POS_L01, LIGHT);
    key_down(POS_L03, LIGHT);
    key_down(POS_L13, LIGHT);
    assert_received(expected, LEN(expected));
}

void test_shorter_combo_is_sent_when_one_of_its_keys_goes_up(void)
{
    static const struct report_spec expected[] = {{0, {KC_TAB}}, {0, {NO_KEY}}};

    init_with_test_combos();
    key_down(POS_L01, LIGHT);
    key_down(POS_L03, LIGHT);
    key_up(POS_L01);
    assert_received(expected, LEN(expected));
}

void test_key_released_before_its_chord_completes_is_a_key_of_its_own(void)
{
    static const struct report_spec expected[] = {{0, {KC_A}}, {0, {NO_KEY}}, {0, {KC_B}}};

    init_with_test_combos();
    key_tap(POS_L01);
    key_down(POS_L03, LIGHT);
    elapse_ms(KEYMAP_COMBO_TIMEOUT_MS + 1);
    assert_received(expected, LEN(expected));
}

/* d is let go and pressed again while c waits.  Its release must not land after a combo. */
void test_position_that_went_up_does_not_join_the_chord(void)
{
    static const struct report_spec expected[] = {
            {0, {KC_D}}, {0, {KC_D, KC_C}}, {0, {KC_C}}, {0, {KC_C, KC_D}}};

    init_with_test_combos();
    key_down(POS_L05, LIGHT);
    elapse_ms(KEYMAP_COMBO_TIMEOUT_MS + 1);
    key_down(POS_L04, LIGHT);
    key_up(POS_L05);
    key_down(POS_L05, LIGHT);
    elapse_ms(KEYMAP_COMBO_TIMEOUT_MS + 1);
    assert_received(expected, LEN(expected));
}

/* The home row mod key is pushed to the bottom, so a tap of f outside the combo would make it Alt.
 */
void test_combo_takes_a_home_row_mod_key_whatever_its_depth(void)
{
    static const struct report_spec expected[] = {{HID_MOD_LSFT, {KC_9}}};

    init_with_test_combos();
    key_down(POS_R03, BOTTOM);
    key_down(POS_L12, LIGHT);
    assert_received(expected, LEN(expected));
}

void test_home_row_mod_in_a_combo_taps_at_its_release(void)
{
    static const struct report_spec expected[] = {{0, {KC_E}}, {0, {NO_KEY}}};

    init_with_test_combos();
    key_tap(POS_R03);
    assert_received(expected, LEN(expected));
}

/* Past the timeout f is no longer part of a chord with the home row mod key, so its tap is Alt+f.
 */
void test_home_row_mod_in_a_combo_is_decided_once_the_timeout_passes(void)
{
    static const struct report_spec expected[] = {
            {HID_MOD_LALT, {NO_KEY}}, {HID_MOD_LALT, {KC_F}}, {HID_MOD_LALT, {NO_KEY}}};

    init_with_test_combos();
    key_down(POS_R03, BOTTOM);
    elapse_ms(KEYMAP_COMBO_TIMEOUT_MS + 1);
    assert_nothing_received();
    key_tap(POS_L12);
    assert_received(expected, LEN(expected));
}

/* Alt+g: g fits no combo with the home row mod key, so g's release decides without a timeout. */
void test_home_row_mod_in_a_combo_holds_for_a_tapped_key_outside_it(void)
{
    static const struct report_spec expected[] = {
            {HID_MOD_LALT, {NO_KEY}}, {HID_MOD_LALT, {KC_G}}, {HID_MOD_LALT, {NO_KEY}}};

    init_with_test_combos();
    key_down(POS_R03, BOTTOM);
    key_tap(POS_L13);
    assert_received(expected, LEN(expected));
}

void test_combo_gets_the_modifier_of_a_home_row_mod_held_before_it(void)
{
    static const struct report_spec expected[] = {
            {HID_MOD_LALT, {NO_KEY}}, {HID_MOD_LALT, {KC_ESC}}, {HID_MOD_LALT, {NO_KEY}}};

    init_with_test_combos();
    key_down(POS_R03, BOTTOM);
    key_down(POS_L04, LIGHT);
    key_down(POS_L05, LIGHT);
    assert_nothing_received();
    key_up(POS_L04);
    assert_received(expected, LEN(expected));
}

void test_combo_waiting_on_a_tap_hold_key_reaches_the_host_in_order(void)
{
    static const struct report_spec expected[] = {
            {0, {KC_G}}, {0, {KC_G, KC_ESC}}, {0, {KC_G}}, {0, {KC_G}}, {0, {NO_KEY}},
    };

    init_with_test_combos();
    key_down(POS_R01, LIGHT);
    chord_tap(POS_L04, POS_L05);
    assert_nothing_received();

    key_up(POS_R01);
    assert_received(expected, LEN(expected));
}

/* c and d wait behind g for longer than the timeout, but went down further apart than it. */
void test_keys_waiting_on_a_tap_hold_key_chord_by_when_they_went_down(void)
{
    static const struct report_spec expected[] = {
            {0, {KC_G}}, {0, {KC_G, KC_C}}, {0, {KC_G, KC_C, KC_D}}, {0, {KC_C, KC_D}}};

    init_with_test_combos();
    key_down(POS_R01, LIGHT);
    key_down(POS_L04, LIGHT);
    elapse_ms(KEYMAP_COMBO_TIMEOUT_MS + 1);
    key_down(POS_L05, LIGHT);
    assert_nothing_received();

    key_up(POS_R01);
    elapse_ms(KEYMAP_COMBO_TIMEOUT_MS + 1);
    assert_received(expected, LEN(expected));
}

/* Eight modifiers go up while c waits.  The eighth release finds the queue full. */
void test_full_queue_makes_a_key_waiting_on_a_combo_a_key_of_its_own(void)
{
    static const enum keymap_pos mods[] = {POS_L06, POS_L07, POS_L08, POS_L09,
                                           POS_R06, POS_R07, POS_R08, POS_R09};

    init_with_test_combos();
    for (size_t i = 0; i < LEN(mods); i++) {
        key_down(mods[i], LIGHT);
    }
    key_down(POS_L04, LIGHT);
    for (size_t i = 0; i < LEN(mods) - 1; i++) {
        key_up(mods[i]);
    }
    TEST_ASSERT_EQUAL_size_t(LEN(mods), sent_count);

    key_up(mods[LEN(mods) - 1]);
    TEST_ASSERT_EQUAL_size_t(2 * LEN(mods) + 1, sent_count);
    assert_report(sent[LEN(mods)], 0xFF, KC_C);
    assert_report(sent[sent_count - 1], 0, KC_C);
}

/*
 * a+b is complete and waits for e.  Six modifiers go up meanwhile, so
 * the release of a finds the queue full.  The chord closes as a+b.
 */
void test_full_queue_closes_a_complete_combo_that_waits_for_a_longer_one(void)
{
    static const enum keymap_pos mods[] = {POS_L06, POS_L07, POS_L08, POS_L09, POS_R06, POS_R07};

    init_with_test_combos();
    for (size_t i = 0; i < LEN(mods); i++) {
        key_down(mods[i], LIGHT);
    }
    key_down(POS_L01, LIGHT);
    key_down(POS_L03, LIGHT);
    for (size_t i = 0; i < LEN(mods); i++) {
        key_up(mods[i]);
    }
    TEST_ASSERT_EQUAL_size_t(LEN(mods), sent_count);

    key_up(POS_L01);
    TEST_ASSERT_EQUAL_size_t(2 * LEN(mods) + 2, sent_count);
    assert_report(sent[LEN(mods)], 0x3F, KC_TAB);
    assert_report(sent[sent_count - 2], 0, KC_TAB);
    assert_report(sent[sent_count - 1], 0, NO_KEY);
}

/* --------------------------------------------------------------------- */
/* Tests: the layers a combo applies on                                  */
/* --------------------------------------------------------------------- */

/* With Symbols held, c and d are 2 and 3, each sent at its press. */
void test_combo_does_not_chord_off_its_layers(void)
{
    static const struct report_spec expected[] = {{0, {KC_2}}, {0, {KC_2, KC_3}}};

    init_with_layer_combos();
    key_down(POS_LT2, LIGHT);
    sent_count = 0;

    key_down(POS_L04, LIGHT);
    assert_received(expected, 1);
    key_down(POS_L05, LIGHT);
    assert_received(expected, LEN(expected));
}

void test_combo_chords_on_a_layer_above_base_that_it_names(void)
{
    static const struct report_spec expected[] = {{0, {KC_TAB}}};

    init_with_layer_combos();
    key_down(POS_LT2, LIGHT);
    sent_count = 0;

    key_down(POS_L01, LIGHT);
    assert_nothing_received();
    key_down(POS_L03, LIGHT);
    assert_received(expected, LEN(expected));
}

/* a+b chords on Symbols only, so on the base layer a does not wait for b. */
void test_key_of_a_combo_of_another_layer_is_sent_at_its_press(void)
{
    static const struct report_spec expected[] = {{0, {KC_A}}, {0, {KC_A, KC_B}}};

    init_with_layer_combos();
    key_down(POS_L01, LIGHT);
    assert_received(expected, 1);
    key_down(POS_L03, LIGHT);
    assert_received(expected, LEN(expected));
}

/* On the base layer, with Symbols held, then with Numeric toggled on. */
void test_combo_on_every_layer_chords_on_each(void)
{
    init_with_layer_combos();
    key_down(POS_L11, LIGHT);
    key_down(POS_L12, LIGHT);
    assert_held(0, KC_DEL);
    key_up(POS_L11);
    key_up(POS_L12);

    key_down(POS_LT2, LIGHT);
    key_down(POS_L11, LIGHT);
    key_down(POS_L12, LIGHT);
    assert_held(0, KC_DEL);
    key_up(POS_L11);
    key_up(POS_L12);
    key_up(POS_LT2);

    enter_num();
    key_down(POS_L11, LIGHT);
    key_down(POS_L12, LIGHT);
    assert_held(0, KC_DEL);
}

/*
 * Navigation is toggled on above Symbols, which LT3 holds.  a+b chords
 * on Symbols, an active layer, but not on Navigation, the highest one.
 */
void test_highest_active_layer_decides_which_combos_chord(void)
{
    static const struct report_spec expected[] = {{0, {KC_LEFT}}, {0, {KC_LEFT, KC_B}}};

    init_with_layer_combos();
    key_tap(POS_LT1);
    key_down(POS_LT3, LIGHT);
    sent_count = 0;

    key_down(POS_L01, LIGHT);
    assert_received(expected, 1);
    key_down(POS_L03, LIGHT);
    assert_received(expected, LEN(expected));
}

/* c+d went down behind the layer-tap key, which then holds Numeric. */
void test_chord_behind_a_layer_tap_that_holds_is_off_the_base_layer(void)
{
    static const struct report_spec expected[] = {
            {0, {NO_KEY}}, {0, {KC_C}}, {0, {KC_C, KC_D}}, {0, {KC_D}}};

    init_with_layer_combos();
    key_down(POS_R01, BOTTOM);
    key_down(POS_L04, LIGHT);
    key_down(POS_L05, LIGHT);
    assert_nothing_received();

    key_up(POS_L04);
    assert_received(expected, LEN(expected));
}

void test_chord_behind_a_layer_tap_that_taps_is_on_the_base_layer(void)
{
    static const struct report_spec expected[] = {{0, {KC_G}}, {0, {KC_G, KC_ESC}}, {0, {KC_ESC}}};

    init_with_layer_combos();
    key_down(POS_R01, LIGHT);
    key_down(POS_L04, LIGHT);
    key_down(POS_L05, LIGHT);
    assert_nothing_received();

    key_up(POS_R01);
    assert_received(expected, LEN(expected));
}

/* Symbols goes up between a and b.  The chord began on Symbols, so it is still Tab. */
void test_chord_keeps_the_layer_its_first_key_went_down_on(void)
{
    static const struct report_spec expected[] = {{0, {KC_TAB}}, {0, {KC_TAB}}};

    init_with_layer_combos();
    key_down(POS_LT2, LIGHT);
    sent_count = 0;

    key_down(POS_L01, LIGHT);
    key_up(POS_LT2);
    assert_nothing_received();
    key_down(POS_L03, LIGHT);
    assert_received(expected, LEN(expected));
}

/* --------------------------------------------------------------------- */
/* Tests: the real layout                                                */
/* --------------------------------------------------------------------- */

/*
 * Presses q's position alone, past any chord it could start, and checks
 * what it sends: q, Esc, Tab, or F10 by layer.
 */
static void assert_probe_sends(uint8_t key)
{
    key_down(POS_L01, LIGHT);
    elapse_ms(KEYMAP_COMBO_TIMEOUT_MS + 1);
    assert_held(0, key);
    key_up(POS_L01);
}

void test_real_layout_left_middle_thumb_holds_navigation(void)
{
    keymap_init(&km, keymap_layers);
    key_down(POS_LT2, LIGHT);
    assert_probe_sends(KC_TAB);
    key_up(POS_LT2);
    assert_probe_sends(KC_Q);
}

void test_real_layout_right_middle_thumb_holds_symbols(void)
{
    keymap_init(&km, keymap_layers);
    key_down(POS_RT2, LIGHT);
    assert_probe_sends(KC_ESC);
    key_up(POS_RT2);
    assert_probe_sends(KC_Q);
}

void test_real_layout_both_middle_thumbs_hold_numeric_in_either_order(void)
{
    static const enum keymap_pos orders[][2] = {{POS_LT2, POS_RT2}, {POS_RT2, POS_LT2}};

    for (size_t i = 0; i < LEN(orders); i++) {
        keymap_init(&km, keymap_layers);
        key_down(orders[i][0], LIGHT);
        key_down(orders[i][1], LIGHT);
        assert_probe_sends(KC_F10);
        key_up(orders[i][0]);
        key_up(orders[i][1]);
        assert_probe_sends(KC_Q);
    }
}

/*
 * Each thumb holds the layer it pressed.  The thumb pressed second
 * pressed Numeric, so letting it go first leaves the first thumb's
 * layer.  Letting the first thumb go first leaves Numeric until the
 * second goes up too.
 */
void test_real_layout_middle_thumb_released_first_decides_the_layer_left(void)
{
    static const struct {
        enum keymap_pos first;
        enum keymap_pos second;
        enum keymap_pos released;
        uint8_t probe_sends;
    } cases[] = {
            {POS_LT2, POS_RT2, POS_RT2, KC_TAB},
            {POS_LT2, POS_RT2, POS_LT2, KC_F10},
            {POS_RT2, POS_LT2, POS_LT2, KC_ESC},
            {POS_RT2, POS_LT2, POS_RT2, KC_F10},
    };

    for (size_t i = 0; i < LEN(cases); i++) {
        enum keymap_pos still_down =
                cases[i].released == cases[i].first ? cases[i].second : cases[i].first;

        keymap_init(&km, keymap_layers);
        key_down(cases[i].first, LIGHT);
        key_down(cases[i].second, LIGHT);
        key_up(cases[i].released);
        assert_probe_sends(cases[i].probe_sends);
        key_up(still_down);
        assert_probe_sends(KC_Q);
    }
}

/* Whether pos is a key of some keymap_combos chord that applies on layer. */
static bool in_combo_on(enum keymap_layer layer, int pos)
{
    for (size_t i = 0; i < KEYMAP_COMBOS; i++) {
        if (!(keymap_combos[i].layers & KM_LAYER_BIT(layer))) {
            continue;
        }
        for (const enum keymap_pos *p = keymap_combos[i].positions; *p != POS_NONE; p++) {
            if (*p == pos) {
                return true;
            }
        }
    }
    return false;
}

/*
 * A key in no combo of its layer waits for no chord: each one that is
 * not tap-hold is sent by the call that presses it.  The default combo
 * table is empty, so that is every such key.  The thumbs listed hold
 * the layer.
 */
void test_real_layout_keys_are_sent_at_their_press_on_every_layer(void)
{
    static const struct {
        enum keymap_layer layer;
        enum keymap_pos thumbs[3];
    } cases[] = {
            {L_BASE, {POS_NONE}},
            {L_SYM, {POS_RT2, POS_NONE}},
            {L_NAV, {POS_LT2, POS_NONE}},
            {L_NUM, {POS_LT2, POS_RT2, POS_NONE}},
    };

    for (size_t i = 0; i < LEN(cases); i++) {
        size_t keys = 0;

        keymap_init(&km, keymap_layers);
        for (const enum keymap_pos *thumb = cases[i].thumbs; *thumb != POS_NONE; thumb++) {
            key_down(*thumb, LIGHT);
        }
        for (int pos = 0; pos < KEYMAP_KEYS; pos++) {
            uint16_t action = keymap_layers[cases[i].layer][pos];

            if (action == KC_TRNS || depth[pos] != 0 || KM_KIND(action) == KM_KIND_HRM ||
                KM_KIND(action) == KM_KIND_TH || in_combo_on(cases[i].layer, pos)) {
                continue;
            }
            keys++;
            sent_count = 0;
            key_down((enum keymap_pos)pos, LIGHT);
            TEST_ASSERT_NOT_EQUAL_size_t(0, sent_count);
            key_up((enum keymap_pos)pos);
        }
        TEST_ASSERT_NOT_EQUAL_size_t(0, keys);
        for (const enum keymap_pos *thumb = cases[i].thumbs; *thumb != POS_NONE; thumb++) {
            key_up(*thumb);
        }
    }
}

/* --------------------------------------------------------------------- */
/* Tests: home row mods                                                  */
/* --------------------------------------------------------------------- */

void test_home_row_mod_released_before_its_thresholds_taps_its_key(void)
{
    static const struct report_spec expected[] = {{0, {KC_E}}, {0, {NO_KEY}}};

    key_down(POS_R03, LIGHT);
    elapse_ms(50);
    assert_nothing_received();
    key_up(POS_R03);
    assert_received(expected, LEN(expected));
}

/* Depth alone changes nothing.  The tap of a decides, and easing back afterwards keeps the Alt. */
void test_home_row_mod_past_its_depth_holds_its_modifier_for_a_key_tapped_by_the_other_hand(void)
{
    static const struct report_spec expected[] = {
            {HID_MOD_LALT, {NO_KEY}},
            {HID_MOD_LALT, {KC_A}},
            {HID_MOD_LALT, {NO_KEY}},
            {0, {NO_KEY}},
    };

    key_down(POS_R03, LIGHT);
    key_depth(POS_R03, KEYMAP_TAP_HOLD_DEPTH_ADC);
    elapse_ms(20);
    key_down(POS_L01, LIGHT);
    elapse_ms(20);
    assert_nothing_received();
    key_up(POS_L01);
    TEST_ASSERT_EQUAL_size_t(3, sent_count);
    key_depth(POS_R03, LIGHT);
    key_up(POS_R03);
    assert_received(expected, LEN(expected));
}

/* A scan that first sees the key already past its depth: the press sample counts. */
void test_home_row_mod_pressed_past_its_depth_needs_no_later_sample(void)
{
    key_down(POS_R03, BOTTOM);
    key_tap(POS_L01);
    assert_report(sent[0], HID_MOD_LALT, NO_KEY);
}

/* Shift+space: a thumb is on neither hand, so it decides a home row mod of either one. */
void test_home_row_mod_past_its_depth_holds_its_modifier_for_a_thumb_key(void)
{
    static const struct report_spec expected[] = {
            {HID_MOD_LSFT, {NO_KEY}}, {HID_MOD_LSFT, {KC_SPC}}, {HID_MOD_LSFT, {NO_KEY}}};

    init_without_combos(keymap_layers);
    key_down(POS_L06, BOTTOM);
    key_tap(POS_LT3);
    assert_received(expected, LEN(expected));
}

/* w is on t's hand.  t is a letter from w's press on, so neither waits, and time changes nothing.
 */
void test_letter_of_the_same_hand_makes_a_home_row_mod_a_tap_at_once(void)
{
    static const struct report_spec expected[] = {{0, {KC_T}}, {0, {KC_T, KC_W}}, {0, {KC_T}}};

    init_without_combos(keymap_layers);
    key_down(POS_L09, BOTTOM);
    elapse_ms(30);
    key_down(POS_L02, LIGHT);
    TEST_ASSERT_EQUAL_size_t(2, sent_count);
    key_up(POS_L02);
    elapse_ms(hrm_entry(POS_L09)->time_threshold_ms);
    assert_received(expected, LEN(expected));
}

/* "ta" pushed to the bottom, a up before t.  Home row mods of one hand do not decide each other. */
void test_nested_roll_of_one_hand_over_home_row_mods_types_letters(void)
{
    static const struct report_spec expected[] = {
            {0, {KC_T}}, {0, {KC_T, KC_A}}, {0, {KC_T}}, {0, {NO_KEY}}};

    init_without_combos(keymap_layers);
    key_down(POS_L09, BOTTOM);
    elapse_ms(40);
    key_down(POS_L06, BOTTOM);
    elapse_ms(40);
    key_up(POS_L06);
    elapse_ms(20);
    assert_nothing_received();
    key_up(POS_L09);
    assert_received(expected, LEN(expected));
}

/* "tn" pushed to the bottom.  t is up before n, so neither was tapped inside the other. */
void test_deep_roll_across_the_hands_types_letters(void)
{
    static const struct report_spec expected[] = {
            {0, {KC_T}}, {0, {KC_T, KC_N}}, {0, {KC_N}}, {0, {NO_KEY}}};

    init_without_combos(keymap_layers);
    key_down(POS_L09, BOTTOM);
    elapse_ms(80);
    key_down(POS_R07, BOTTOM);
    elapse_ms(30);
    key_up(POS_L09);
    elapse_ms(80);
    key_up(POS_R07);
    assert_received(expected, LEN(expected));
}

/* a went down before e, so its release is not a tap inside e. */
void test_release_of_a_key_pressed_before_a_home_row_mod_does_not_decide_it(void)
{
    static const struct report_spec expected[] = {
            {0, {KC_A}}, {0, {KC_A, KC_E}}, {0, {KC_E}}, {0, {NO_KEY}}};

    key_down(POS_L01, LIGHT);
    key_down(POS_R03, BOTTOM);
    key_up(POS_L01);
    key_up(POS_R03);
    assert_received(expected, LEN(expected));
}

void test_home_row_mod_down_for_its_time_holds_its_modifier(void)
{
    static const struct report_spec expected[] = {{HID_MOD_LALT, {NO_KEY}}, {0, {NO_KEY}}};

    key_down(POS_R03, LIGHT);
    elapse_ms(KEYMAP_TAP_HOLD_TIME_MS - 1);
    assert_nothing_received();
    elapse_ms(1);
    TEST_ASSERT_EQUAL_size_t(1, sent_count);
    key_up(POS_R03);
    assert_received(expected, LEN(expected));
}

/* On the real layout, t needs its own depth and o its own time, not the defaults. */
void test_home_row_mod_holds_at_its_own_thresholds(void)
{
    const struct keymap_hrm *t = hrm_entry(POS_L09);
    const struct keymap_hrm *o = hrm_entry(POS_R10);
    static const struct report_spec expected[] = {
            {0, {KC_T}},
            {0, {KC_T, KC_M}},
            {0, {KC_T}},
            {0, {NO_KEY}},
            {HID_MOD_LGUI, {NO_KEY}},
            {HID_MOD_LGUI, {KC_M}},
            {HID_MOD_LGUI, {NO_KEY}},
            {0, {NO_KEY}},
            {HID_MOD_RSFT, {NO_KEY}},
            {0, {NO_KEY}},
    };

    init_without_combos(keymap_layers);
    key_down(POS_L09, (uint16_t)(t->depth_threshold_adc - 1));
    key_tap(POS_R06);
    key_up(POS_L09);
    key_down(POS_L09, t->depth_threshold_adc);
    key_tap(POS_R06);
    key_up(POS_L09);

    key_down(POS_R10, BOTTOM);
    elapse_ms(o->time_threshold_ms - 1);
    TEST_ASSERT_EQUAL_size_t(8, sent_count);
    elapse_ms(1);
    key_up(POS_R10);
    assert_received(expected, LEN(expected));
}

/* A table passed in decides e's hold by its own depth and its own time. */
void test_home_row_mod_holds_at_the_thresholds_of_a_table_passed_in(void)
{
    static const struct keymap_hrm table[] = {{POS_R03, 300, 30}};
    static const struct report_spec expected[] = {
            {0, {KC_E}},
            {0, {KC_E, KC_A}},
            {0, {KC_E}},
            {0, {NO_KEY}},
            {HID_MOD_LALT, {NO_KEY}},
            {HID_MOD_LALT, {KC_A}},
            {HID_MOD_LALT, {NO_KEY}},
            {0, {NO_KEY}},
            {HID_MOD_LALT, {NO_KEY}},
    };

    keymap_set_hrm(&km, table, LEN(table));
    key_down(POS_R03, 299);
    key_tap(POS_L01);
    key_up(POS_R03);
    key_down(POS_R03, 300);
    key_tap(POS_L01);
    key_up(POS_R03);

    key_down(POS_R03, LIGHT);
    elapse_ms(29);
    TEST_ASSERT_EQUAL_size_t(8, sent_count);
    elapse_ms(1);
    assert_received(expected, LEN(expected));
}

/*
 * "rest" rolled fast and light across both hands: each key goes down
 * before the one ahead of it comes up.  The host gets the letters in
 * order, overlapping as they did, and no modifier.
 */
void test_fast_roll_over_home_row_mods_types_letters(void)
{
    static const struct report_spec expected[] = {
            {0, {KC_R}}, {0, {KC_R, KC_E}}, {0, {KC_E}}, {0, {KC_E, KC_S}},
            {0, {KC_S}}, {0, {KC_S, KC_T}}, {0, {KC_T}}, {0, {NO_KEY}},
    };

    init_without_combos(keymap_layers);
    key_down(POS_L07, LIGHT);
    elapse_ms(25);
    key_down(POS_R08, LIGHT);
    elapse_ms(25);
    key_up(POS_L07);
    key_down(POS_L08, LIGHT);
    elapse_ms(25);
    key_up(POS_R08);
    key_down(POS_L09, LIGHT);
    elapse_ms(25);
    key_up(POS_L08);
    elapse_ms(25);
    key_up(POS_L09);
    assert_received(expected, LEN(expected));
}

/* Ctrl+Shift+M on the real layout: r and a pushed down, then m. */
void test_home_row_mods_pushed_down_together_modify_a_key(void)
{
    static const struct report_spec expected[] = {
            {HID_MOD_LCTL, {NO_KEY}},
            {HID_MOD_LCTL | HID_MOD_LSFT, {NO_KEY}},
            {HID_MOD_LCTL | HID_MOD_LSFT, {KC_M}},
            {HID_MOD_LCTL | HID_MOD_LSFT, {NO_KEY}},
            {HID_MOD_LCTL, {NO_KEY}},
            {0, {NO_KEY}},
    };

    init_without_combos(keymap_layers);
    key_down(POS_L07, LIGHT);
    key_depth(POS_L07, BOTTOM);
    key_down(POS_L06, LIGHT);
    key_depth(POS_L06, BOTTOM);
    key_down(POS_R06, LIGHT);
    key_up(POS_R06);
    key_up(POS_L06);
    key_up(POS_L07);
    assert_received(expected, LEN(expected));
}

/*
 * On the real NUM layer, home row mods of one hand pressed lightly 10 ms
 * apart stack.  The other mods of that hand do not decide a waiting mod,
 * and neither does a tap of 4 on the other hand, because no mod is past
 * its depth.  Nothing reaches the host until the mods hold by time.  This
 * is GUI+Ctrl+Shift+4, the macOS shortcut that captures a selected area
 * to the clipboard.
 */
void test_real_layout_num_mods_of_one_hand_stack_when_pressed_together(void)
{
    static const enum keymap_pos mods[] = {POS_L06, POS_L07, POS_L09};
    static const struct report_spec expected[] = {
            {HID_MOD_LSFT, {NO_KEY}},
            {HID_MOD_LSFT | HID_MOD_LCTL, {NO_KEY}},
            {HID_MOD_LSFT | HID_MOD_LCTL | HID_MOD_LGUI, {NO_KEY}},
            {HID_MOD_LSFT | HID_MOD_LCTL | HID_MOD_LGUI, {KC_4}},
            {HID_MOD_LSFT | HID_MOD_LCTL | HID_MOD_LGUI, {NO_KEY}},
    };
    uint32_t wait_ms = 0;

    init_without_combos(keymap_layers);
    key_down(POS_LT2, LIGHT);
    key_down(POS_RT2, LIGHT);
    sent_count = 0;
    for (size_t i = 0; i < LEN(mods); i++) {
        key_down(mods[i], LIGHT);
        elapse_ms(10);
        if (hrm_entry(mods[i])->time_threshold_ms > wait_ms) {
            wait_ms = hrm_entry(mods[i])->time_threshold_ms;
        }
    }
    key_down(POS_R09, LIGHT);
    key_up(POS_R09);
    assert_nothing_received();
    elapse_ms(wait_ms);
    assert_received(expected, LEN(expected));
}

/*
 * GUI+Shift+M pressed right after € on Linux.  The Symbols thumb is up,
 * but its release still waits behind the sequence, and on Symbols a is -.
 * a is a home row mod all the same, so it does not make t a letter.
 */
void test_home_row_mods_stack_while_a_layer_release_waits(void)
{
    init_without_combos(keymap_layers);
    km.uc_host = KEYMAP_UC_LINUX;
    key_down(POS_RT2, LIGHT);
    key_tap(POS_R06);
    key_up(POS_RT2);
    key_down(POS_L09, BOTTOM);
    key_down(POS_L06, BOTTOM);
    key_tap(POS_R06);
    elapse_ms(6 * KEYMAP_UC_TAP_MS);
    assert_report(sent[sent_count - 2], HID_MOD_LGUI | HID_MOD_LSFT, KC_M);
}

/* --------------------------------------------------------------------- */
/* Tests: keys going down or up while a tap-hold key is undecided        */
/* --------------------------------------------------------------------- */

/* A scan sees pos change: down, lightly, if it was up, else up. */
static void flip(enum keymap_pos pos)
{
    if (depth[pos] == 0) {
        key_down(pos, LIGHT);
    } else {
        key_up(pos);
    }
}

/* m goes down before r reaches its depth, and up after.  It waits, then gets the Ctrl. */
void test_key_down_before_home_row_mod_reaches_its_depth_gets_the_modifier(void)
{
    static const struct report_spec expected[] = {
            {HID_MOD_LCTL, {NO_KEY}},
            {HID_MOD_LCTL, {KC_M}},
            {HID_MOD_LCTL, {NO_KEY}},
            {0, {NO_KEY}},
    };

    init_without_combos(keymap_layers);
    key_down(POS_L07, LIGHT);
    elapse_ms(10);
    key_down(POS_R06, LIGHT);
    elapse_ms(10);
    assert_nothing_received();
    key_depth(POS_L07, BOTTOM);
    key_up(POS_R06);
    key_up(POS_L07);
    assert_received(expected, LEN(expected));
}

void test_key_down_during_undecided_home_row_mod_gets_its_time_hold(void)
{
    static const struct report_spec expected[] = {
            {HID_MOD_LALT, {NO_KEY}},
            {HID_MOD_LALT, {KC_A}},
            {HID_MOD_LALT, {NO_KEY}},
            {0, {NO_KEY}},
    };

    key_down(POS_R03, LIGHT);
    elapse_ms(50);
    key_down(POS_L01, LIGHT);
    elapse_ms(KEYMAP_TAP_HOLD_TIME_MS - 51);
    assert_nothing_received();
    elapse_ms(1);
    TEST_ASSERT_EQUAL_size_t(2, sent_count);
    key_up(POS_L01);
    key_up(POS_R03);
    assert_received(expected, LEN(expected));
}

/* a goes down and up while e is short of its depth, which does not decide e.  Both are letters. */
void test_key_tapped_inside_undecided_home_row_mod_types_both_letters(void)
{
    static const struct report_spec expected[] = {
            {0, {KC_E}},
            {0, {KC_E, KC_A}},
            {0, {KC_E}},
            {0, {NO_KEY}},
    };

    key_down(POS_R03, LIGHT);
    elapse_ms(20);
    key_down(POS_L01, LIGHT);
    elapse_ms(20);
    key_up(POS_L01);
    elapse_ms(20);
    assert_nothing_received();
    key_up(POS_R03);
    assert_received(expected, LEN(expected));
}

/* Shift goes up while e is undecided.  Its release waits too, so e's tap is still shifted. */
void test_release_waits_behind_undecided_home_row_mod(void)
{
    static const struct report_spec expected[] = {
            {HID_MOD_LSFT, {NO_KEY}},
            {HID_MOD_LSFT, {KC_E}},
            {0, {KC_E}},
            {0, {NO_KEY}},
    };

    key_down(POS_L07, LIGHT);
    key_down(POS_R03, LIGHT);
    key_up(POS_L07);
    TEST_ASSERT_EQUAL_size_t(1, sent_count);
    key_up(POS_R03);
    assert_received(expected, LEN(expected));
}

/*
 * e is tapped, then pushed down, while the layer tap g is undecided and
 * light.  a is tapped last.  Each press of e keeps its own decision: a
 * tap, then Alt.
 */
void test_each_waiting_press_keeps_its_own_decision(void)
{
    static const struct report_spec expected[] = {
            {0, {KC_G}},
            {0, {KC_G, KC_E}},
            {0, {KC_G}},
            {HID_MOD_LALT, {KC_G}},
            {HID_MOD_LALT, {KC_G, KC_A}},
            {HID_MOD_LALT, {KC_G}},
            {HID_MOD_LALT, {NO_KEY}},
            {0, {NO_KEY}},
    };

    key_down(POS_R01, LIGHT);
    key_down(POS_R03, LIGHT);
    key_up(POS_R03);
    key_down(POS_R03, LIGHT);
    key_depth(POS_R03, BOTTOM);
    key_tap(POS_L01);
    assert_nothing_received();
    key_up(POS_R01);
    key_up(POS_R03);
    assert_received(expected, LEN(expected));
}

void test_full_queue_makes_the_undecided_key_a_tap(void)
{
    static const uint8_t e_and_a[] = {KC_E, KC_A, NO_KEY};

    key_down(POS_R03, LIGHT);
    for (int i = 1; i < KEYMAP_QUEUE_LEN; i++) {
        flip(POS_L01);
    }
    assert_nothing_received();
    flip(POS_L01);
    TEST_ASSERT_EQUAL_size_t(KEYMAP_QUEUE_LEN + 1, sent_count);
    for (size_t i = 0; i < sent_count; i++) {
        if (i % 2 == 0) {
            assert_report(sent[i], 0, KC_E);
        } else {
            assert_report_keys(sent[i], 0, e_and_a);
        }
    }
}

/*
 * With the queue full, one scan sees e reach its depth and a go up.
 * Depth comes first in a scan, so e is a hold before a's edge needs
 * the room.
 */
void test_full_queue_takes_a_depth_sample_of_the_same_scan_first(void)
{
    key_down(POS_R03, LIGHT);
    for (int i = 1; i < KEYMAP_QUEUE_LEN; i++) {
        flip(POS_L01);
    }
    assert_nothing_received();
    key_depth(POS_R03, BOTTOM);
    flip(POS_L01);
    TEST_ASSERT_EQUAL_size_t(KEYMAP_QUEUE_LEN + 1, sent_count);
    for (size_t i = 0; i < sent_count; i++) {
        assert_report(sent[i], HID_MOD_LALT, i % 2 == 0 ? NO_KEY : KC_A);
    }
}

/*
 * e and Enter are held when the home row mod e and a second Enter go
 * down.  e's release yields one batch: e's tap and the waiting Enter
 * each press a held usage again, up then down, before e goes up.
 * L11 still holds e after that.
 */
void test_tap_and_waiting_press_each_press_a_held_usage_again(void)
{
    static const struct report_spec expected[] = {
            {0, {KC_E}}, {0, {KC_E, KC_ENT}}, {0, {KC_ENT}},       {0, {KC_E, KC_ENT}},
            {0, {KC_E}}, {0, {KC_E, KC_ENT}}, {0, {KC_E, KC_ENT}},
    };

    key_down(POS_L11, LIGHT);
    key_down(POS_RT1, LIGHT);
    key_down(POS_R03, LIGHT);
    key_down(POS_RT2, LIGHT);
    TEST_ASSERT_EQUAL_size_t(2, sent_count);
    key_up(POS_R03);
    assert_received(expected, LEN(expected));
}

/* --------------------------------------------------------------------- */
/* Tests: layer taps                                                     */
/* --------------------------------------------------------------------- */

void test_layer_tap_released_before_its_thresholds_taps_its_key(void)
{
    static const struct report_spec expected[] = {{0, {KC_G}}, {0, {NO_KEY}}};

    key_down(POS_R01, LIGHT);
    elapse_ms(50);
    key_up(POS_R01);
    assert_received(expected, LEN(expected));
}

/* While it holds NUM, a types 4.  Its release ends NUM. */
void test_layer_tap_past_its_depth_holds_its_layer_for_a_tapped_key(void)
{
    static const struct report_spec expected[] = {
            {0, {NO_KEY}}, {0, {KC_4}}, {0, {NO_KEY}}, {0, {NO_KEY}}, {0, {KC_A}}, {0, {NO_KEY}},
    };

    key_down(POS_R01, KEYMAP_TAP_HOLD_DEPTH_ADC);
    key_down(POS_L01, LIGHT);
    key_up(POS_L01);
    key_up(POS_R01);
    key_down(POS_L01, LIGHT);
    key_up(POS_L01);
    assert_received(expected, LEN(expected));
}

void test_layer_tap_down_for_its_time_holds_its_layer(void)
{
    static const struct report_spec expected[] = {{0, {NO_KEY}}, {0, {KC_4}}, {0, {NO_KEY}}};

    key_down(POS_R01, LIGHT);
    elapse_ms(KEYMAP_TAP_HOLD_TIME_MS - 1);
    assert_nothing_received();
    elapse_ms(1);
    key_down(POS_L01, LIGHT);
    key_up(POS_L01);
    assert_received(expected, LEN(expected));
}

void test_key_waiting_on_layer_tap_that_holds_resolves_through_its_layer(void)
{
    static const struct report_spec expected[] = {
            {0, {NO_KEY}},
            {0, {KC_4}},
            {0, {NO_KEY}},
            {0, {NO_KEY}},
    };

    key_down(POS_R01, LIGHT);
    key_down(POS_L01, LIGHT);
    assert_nothing_received();
    key_depth(POS_R01, KEYMAP_TAP_HOLD_DEPTH_ADC);
    key_up(POS_L01);
    key_up(POS_R01);
    assert_received(expected, LEN(expected));
}

void test_key_waiting_on_layer_tap_that_taps_resolves_through_base(void)
{
    static const struct report_spec expected[] = {
            {0, {KC_G}},
            {0, {KC_G, KC_A}},
            {0, {KC_A}},
            {0, {NO_KEY}},
    };

    key_down(POS_R01, LIGHT);
    key_down(POS_L01, LIGHT);
    key_up(POS_R01);
    key_up(POS_L01);
    assert_received(expected, LEN(expected));
}

void test_key_keeps_its_layer_tap_output_after_the_layer_releases(void)
{
    static const struct report_spec expected[] = {
            {0, {NO_KEY}},
            {0, {KC_4}},
            {0, {KC_4}},
            {0, {NO_KEY}},
    };

    key_down(POS_R01, LIGHT);
    elapse_ms(KEYMAP_TAP_HOLD_TIME_MS);
    key_down(POS_L01, LIGHT);
    key_up(POS_R01);
    key_up(POS_L01);
    assert_received(expected, LEN(expected));
}

int main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_basic_key_held_only_while_pressed);
    RUN_TEST(test_press_yields_one_report_of_everything_held);
    RUN_TEST(test_pos_none_press_yields_no_report);
    RUN_TEST(test_release_yields_one_report_of_everything_still_held);
    RUN_TEST(test_pos_none_release_yields_no_report);
    RUN_TEST(test_each_modifier_key_sets_its_report_bit);
    RUN_TEST(test_shifted_key_holds_shift_with_its_key);
    RUN_TEST(test_shifted_key_does_not_shift_the_next_key);
    RUN_TEST(test_shift_does_not_come_back_when_the_next_key_releases);
    RUN_TEST(test_shifted_key_shifts_a_key_already_down);
    RUN_TEST(test_second_shifted_key_takes_over_the_shift);
    RUN_TEST(test_shift_key_stays_held_through_later_presses);
    RUN_TEST(test_any_press_ends_the_shift_of_a_shifted_key);
    RUN_TEST(test_pos_none_press_does_not_end_the_shift_of_a_shifted_key);
    RUN_TEST(test_usage_stays_held_until_its_last_holder_releases);
    RUN_TEST(test_shift_outlasts_the_release_of_a_key_that_no_longer_holds_it);
    RUN_TEST(test_last_usage_sets_the_last_bitmap_bit);
    RUN_TEST(test_seven_keys_are_held_together);
    RUN_TEST(test_unicode_key_holds_nothing);
    RUN_TEST(test_unicode_key_is_not_transparent);
    RUN_TEST(test_pos_none_is_ignored);

    RUN_TEST(test_second_key_of_a_held_usage_releases_it_then_presses_it);
    RUN_TEST(test_bracket_rolled_into_brace_presses_the_bracket_usage_again);
    RUN_TEST(test_brace_rolled_into_bracket_presses_the_bracket_usage_again);

    RUN_TEST(test_momentary_layer_active_only_while_held);
    RUN_TEST(test_toggle_flips_layer_on_each_press);
    RUN_TEST(test_transparent_falls_through_active_layers_to_base);
    RUN_TEST(test_layer_stays_active_while_any_source_holds_it);

    RUN_TEST(test_key_keeps_its_layer_output_after_layer_released);
    RUN_TEST(test_key_pressed_before_layer_releases_its_base_output);
    RUN_TEST(test_layer_key_releases_its_layer_after_layers_change);

    RUN_TEST(test_socd_later_key_of_a_pair_replaces_the_earlier_one);
    RUN_TEST(test_socd_earlier_key_comes_back_when_the_later_one_goes_up);
    RUN_TEST(test_socd_earlier_key_released_while_replaced_stays_up);
    RUN_TEST(test_socd_pairs_are_cleaned_apart);
    RUN_TEST(test_each_socd_pair_is_cleaned_on_the_layer_it_names);
    RUN_TEST(test_socd_leaves_other_layers_alone);
    RUN_TEST(test_socd_ignores_a_key_pressed_from_another_layer);
    RUN_TEST(test_socd_keys_waiting_on_a_tap_hold_key_are_cleaned_in_order);

    RUN_TEST(test_key_macro_holds_its_modifiers_with_its_key);
    RUN_TEST(test_key_macro_modifiers_end_at_the_next_press);
    RUN_TEST(test_consumer_key_holds_its_usage_and_no_keyboard_key);
    RUN_TEST(test_consumer_key_is_held_together_with_keyboard_keys);
    RUN_TEST(test_later_consumer_key_takes_over_for_good);
    RUN_TEST(test_second_key_of_a_held_consumer_usage_releases_it_then_presses_it);
    RUN_TEST(test_consumer_key_waiting_on_a_tap_hold_key_reaches_the_host_in_order);
    RUN_TEST(test_real_layout_macro_keys_send_what_their_names_say);

    RUN_TEST(test_one_shot_tapped_modifies_the_next_key_only);
    RUN_TEST(test_one_shot_ends_at_the_press_after_its_key);
    RUN_TEST(test_one_shot_held_is_a_plain_modifier_and_arms_nothing);
    RUN_TEST(test_one_shots_stack_and_survive_layer_keys);
    RUN_TEST(test_real_layout_sym_one_shots_modify_a_num_digit_3_s_later);
    RUN_TEST(test_one_shot_survives_a_modifier_key);
    RUN_TEST(test_one_shot_tapped_again_is_cancelled);
    RUN_TEST(test_one_shot_hyper_holds_four_modifiers_for_the_next_key);
    RUN_TEST(test_one_shot_modifies_a_consumer_key);
    RUN_TEST(test_one_shot_modifies_the_tap_of_a_home_row_mod);
    RUN_TEST(test_one_shot_survives_a_home_row_mod_that_holds);
    RUN_TEST(test_one_shot_waiting_on_a_tap_hold_key_modifies_the_key_after_it);

    RUN_TEST(test_caps_word_shifts_letters);
    RUN_TEST(test_caps_word_shifts_each_letter_of_a_roll);
    RUN_TEST(test_caps_word_ends_at_a_key_outside_a_word);
    RUN_TEST(test_caps_word_sends_minus_as_underscore_and_goes_on);
    RUN_TEST(test_caps_word_goes_on_through_digits_backspace_and_delete);
    RUN_TEST(test_caps_word_ends_at_a_shifted_digit);
    RUN_TEST(test_caps_word_toggled_again_is_off);
    RUN_TEST(test_caps_word_ends_at_a_key_pressed_with_ctrl_held);
    RUN_TEST(test_caps_word_stays_on_through_shift_and_consumer_keys);
    RUN_TEST(test_caps_word_shifts_the_tap_of_a_home_row_mod);
    RUN_TEST(test_caps_word_toggled_behind_a_tap_hold_key_shifts_only_keys_after_it);
    RUN_TEST(test_unicode_key_types_the_macos_shortcut);
    RUN_TEST(test_unicode_key_types_hex_on_linux);
    RUN_TEST(test_unicode_key_types_hex_through_wincompose);
    RUN_TEST(test_unicode_host_wraps_back_to_macos);
    RUN_TEST(test_unicode_key_drops_leading_zeros_and_types_nothing_without_a_shortcut);
    RUN_TEST(test_unicode_taps_wait_for_the_tap_time);
    RUN_TEST(test_unicode_key_lets_go_of_a_held_modifier);
    RUN_TEST(test_unicode_sequence_brings_back_no_modifier_whose_key_went_up);
    RUN_TEST(test_unicode_key_lets_go_of_a_key_still_down);
    RUN_TEST(test_unicode_key_sends_up_a_held_key_its_first_tap_types);
    RUN_TEST(test_unicode_key_lets_go_of_a_held_modifier_its_first_tap_holds);
    RUN_TEST(test_keys_pressed_while_unicode_types_wait_until_it_ends);
    RUN_TEST(test_full_queue_sends_the_rest_of_the_sequence_at_once);
    RUN_TEST(test_unicode_key_uses_up_an_armed_one_shot);
    RUN_TEST(test_unicode_key_leaves_caps_word_on);
    RUN_TEST(test_real_layout_types_the_euro_sign_for_macos_then_linux);

    RUN_TEST(test_combo_keys_pressed_together_send_its_output_in_their_place);
    RUN_TEST(test_combo_output_goes_up_with_the_first_of_its_keys);
    RUN_TEST(test_combo_takes_a_key_that_follows_within_the_timeout);
    RUN_TEST(test_combo_key_alone_is_sent_when_the_timeout_passes);
    RUN_TEST(test_combo_key_tapped_alone_is_sent_at_its_release);
    RUN_TEST(test_key_that_fits_no_combo_closes_the_chord_at_once);
    RUN_TEST(test_shorter_combo_waits_for_the_longer_one);
    RUN_TEST(test_longer_combo_is_sent_at_its_last_key);
    RUN_TEST(test_shorter_combo_is_sent_when_a_key_outside_it_closes_the_chord);
    RUN_TEST(test_shorter_combo_is_sent_when_one_of_its_keys_goes_up);
    RUN_TEST(test_key_released_before_its_chord_completes_is_a_key_of_its_own);
    RUN_TEST(test_position_that_went_up_does_not_join_the_chord);
    RUN_TEST(test_combo_takes_a_home_row_mod_key_whatever_its_depth);
    RUN_TEST(test_home_row_mod_in_a_combo_taps_at_its_release);
    RUN_TEST(test_home_row_mod_in_a_combo_is_decided_once_the_timeout_passes);
    RUN_TEST(test_home_row_mod_in_a_combo_holds_for_a_tapped_key_outside_it);
    RUN_TEST(test_combo_gets_the_modifier_of_a_home_row_mod_held_before_it);
    RUN_TEST(test_combo_waiting_on_a_tap_hold_key_reaches_the_host_in_order);
    RUN_TEST(test_keys_waiting_on_a_tap_hold_key_chord_by_when_they_went_down);
    RUN_TEST(test_full_queue_makes_a_key_waiting_on_a_combo_a_key_of_its_own);
    RUN_TEST(test_full_queue_closes_a_complete_combo_that_waits_for_a_longer_one);
    RUN_TEST(test_combo_does_not_chord_off_its_layers);
    RUN_TEST(test_combo_chords_on_a_layer_above_base_that_it_names);
    RUN_TEST(test_key_of_a_combo_of_another_layer_is_sent_at_its_press);
    RUN_TEST(test_combo_on_every_layer_chords_on_each);
    RUN_TEST(test_highest_active_layer_decides_which_combos_chord);
    RUN_TEST(test_chord_behind_a_layer_tap_that_holds_is_off_the_base_layer);
    RUN_TEST(test_chord_behind_a_layer_tap_that_taps_is_on_the_base_layer);
    RUN_TEST(test_chord_keeps_the_layer_its_first_key_went_down_on);
    RUN_TEST(test_real_layout_left_middle_thumb_holds_navigation);
    RUN_TEST(test_real_layout_right_middle_thumb_holds_symbols);
    RUN_TEST(test_real_layout_both_middle_thumbs_hold_numeric_in_either_order);
    RUN_TEST(test_real_layout_middle_thumb_released_first_decides_the_layer_left);
    RUN_TEST(test_real_layout_keys_are_sent_at_their_press_on_every_layer);

    RUN_TEST(test_home_row_mod_released_before_its_thresholds_taps_its_key);
    RUN_TEST(
            test_home_row_mod_past_its_depth_holds_its_modifier_for_a_key_tapped_by_the_other_hand);
    RUN_TEST(test_home_row_mod_pressed_past_its_depth_needs_no_later_sample);
    RUN_TEST(test_home_row_mod_past_its_depth_holds_its_modifier_for_a_thumb_key);
    RUN_TEST(test_letter_of_the_same_hand_makes_a_home_row_mod_a_tap_at_once);
    RUN_TEST(test_nested_roll_of_one_hand_over_home_row_mods_types_letters);
    RUN_TEST(test_deep_roll_across_the_hands_types_letters);
    RUN_TEST(test_release_of_a_key_pressed_before_a_home_row_mod_does_not_decide_it);
    RUN_TEST(test_home_row_mod_down_for_its_time_holds_its_modifier);
    RUN_TEST(test_home_row_mod_holds_at_its_own_thresholds);
    RUN_TEST(test_home_row_mod_holds_at_the_thresholds_of_a_table_passed_in);
    RUN_TEST(test_fast_roll_over_home_row_mods_types_letters);
    RUN_TEST(test_home_row_mods_pushed_down_together_modify_a_key);
    RUN_TEST(test_real_layout_num_mods_of_one_hand_stack_when_pressed_together);
    RUN_TEST(test_home_row_mods_stack_while_a_layer_release_waits);

    RUN_TEST(test_key_down_before_home_row_mod_reaches_its_depth_gets_the_modifier);
    RUN_TEST(test_key_down_during_undecided_home_row_mod_gets_its_time_hold);
    RUN_TEST(test_key_tapped_inside_undecided_home_row_mod_types_both_letters);
    RUN_TEST(test_release_waits_behind_undecided_home_row_mod);
    RUN_TEST(test_each_waiting_press_keeps_its_own_decision);
    RUN_TEST(test_full_queue_makes_the_undecided_key_a_tap);
    RUN_TEST(test_full_queue_takes_a_depth_sample_of_the_same_scan_first);
    RUN_TEST(test_tap_and_waiting_press_each_press_a_held_usage_again);

    RUN_TEST(test_layer_tap_released_before_its_thresholds_taps_its_key);
    RUN_TEST(test_layer_tap_past_its_depth_holds_its_layer_for_a_tapped_key);
    RUN_TEST(test_layer_tap_down_for_its_time_holds_its_layer);
    RUN_TEST(test_key_waiting_on_layer_tap_that_holds_resolves_through_its_layer);
    RUN_TEST(test_key_waiting_on_layer_tap_that_taps_resolves_through_base);
    RUN_TEST(test_key_keeps_its_layer_tap_output_after_the_layer_releases);

    return UNITY_END();
}
