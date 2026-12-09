/*
 * Structural checks for the keymap configuration tables.
 *
 * The tables are data, so the tests pin the invariants a consumer
 * relies on: position indices address the layer arrays, every
 * position-typed entry points at the key its comment names, and
 * the hand sets partition the board.
 */

#include "keymap_config.h"
#include "unity.h"

void setUp(void)
{
}

void tearDown(void)
{
}

static uint16_t base_key(int pos)
{
    return keymap_layers[L_BASE][pos];
}

void test_positions_index_layers_row_major(void)
{
    TEST_ASSERT_EQUAL_HEX16(KC_Q, base_key(POS_L01));
    TEST_ASSERT_EQUAL_HEX16(KC_B, base_key(POS_L05));
    TEST_ASSERT_EQUAL_HEX16(KC_J, base_key(POS_R01));
    TEST_ASSERT_EQUAL_HEX16(KC_QUOT, base_key(POS_R05));
    TEST_ASSERT_EQUAL_HEX16(HM_A, base_key(POS_L06));
    TEST_ASSERT_EQUAL_HEX16(KC_G, base_key(POS_L10));
    TEST_ASSERT_EQUAL_HEX16(KC_M, base_key(POS_R06));
    TEST_ASSERT_EQUAL_HEX16(HM_O, base_key(POS_R10));
    TEST_ASSERT_EQUAL_HEX16(KC_Z, base_key(POS_L11));
    TEST_ASSERT_EQUAL_HEX16(KC_SCLN, base_key(POS_R15));
    TEST_ASSERT_EQUAL_HEX16(KC_ESC, base_key(POS_LT1));
    TEST_ASSERT_EQUAL_HEX16(MO_NAV, base_key(POS_LT2));
    TEST_ASSERT_EQUAL_HEX16(MO_SYM, base_key(POS_RT2));
    TEST_ASSERT_EQUAL_HEX16(KC_BSPC, base_key(POS_RT3));
}

void test_hrm_table_targets_home_row_keys(void)
{
    static const uint16_t expected[] = {HM_A, HM_R, HM_S, HM_T, HM_N, HM_E, HM_I, HM_O};

    TEST_ASSERT_EQUAL_size_t(8, KEYMAP_HRM_COUNT);
    for (size_t i = 0; i < KEYMAP_HRM_COUNT; i++) {
        TEST_ASSERT_EQUAL_HEX16(expected[i], base_key(keymap_hrm_table[i].position));
    }
}

/* A home row mod missing from the table would decide at the thumb defaults. */
void test_every_home_row_mod_has_table_thresholds(void)
{
    for (int layer = 0; layer < KEYMAP_LAYERS; layer++) {
        for (int pos = 0; pos < KEYMAP_KEYS; pos++) {
            size_t listed = 0;

            if (KM_KIND(keymap_layers[layer][pos]) != KM_KIND_HRM) {
                continue;
            }
            for (size_t i = 0; i < KEYMAP_HRM_COUNT; i++) {
                listed += keymap_hrm_table[i].position == (enum keymap_pos)pos;
            }
            TEST_ASSERT_EQUAL_size_t(1, listed);
        }
    }
}

void test_hrm_table_splits_evenly_across_hands(void)
{
    size_t left = 0;

    for (size_t i = 0; i < KEYMAP_HRM_COUNT; i++) {
        for (size_t j = 0; j < KEYMAP_HAND_KEYS; j++) {
            if (keymap_left_hand[j] == keymap_hrm_table[i].position) {
                left++;
            }
        }
    }
    TEST_ASSERT_EQUAL_size_t(KEYMAP_HRM_COUNT / 2, left);
}

/*
 * A host binds shortcuts to Left Alt and types characters with Right
 * Alt, so every home row Alt is Left Alt and every one-shot Alt Right
 * Alt, on both hands and every layer.
 */
void test_alt_side_follows_how_the_key_holds_it(void)
{
    size_t home_row_alts = 0;
    size_t one_shot_alts = 0;

    for (int layer = 0; layer < KEYMAP_LAYERS; layer++) {
        for (int pos = 0; pos < KEYMAP_KEYS; pos++) {
            uint16_t action = keymap_layers[layer][pos];
            uint8_t hrm_mod = (uint8_t)(KC_LCTL + ((action >> 8) & 0x07));
            uint8_t os_mod = (uint8_t)action;

            if (KM_KIND(action) == KM_KIND_HRM && (hrm_mod == KC_LALT || hrm_mod == KC_RALT)) {
                TEST_ASSERT_EQUAL_HEX8(KC_LALT, hrm_mod);
                home_row_alts++;
            }
            if (KM_KIND(action) == KM_KIND_OS && (os_mod == KC_LALT || os_mod == KC_RALT)) {
                TEST_ASSERT_EQUAL_HEX8(KC_RALT, os_mod);
                one_shot_alts++;
            }
        }
    }
    TEST_ASSERT_EQUAL_size_t(4, home_row_alts);
    TEST_ASSERT_EQUAL_size_t(2, one_shot_alts);
}

void test_hand_sets_partition_all_keys(void)
{
    uint8_t seen[KEYMAP_KEYS] = {0};

    for (size_t i = 0; i < KEYMAP_HAND_KEYS; i++) {
        seen[keymap_left_hand[i]]++;
    }
    for (size_t i = 0; i < KEYMAP_HAND_KEYS; i++) {
        seen[keymap_right_hand[i]]++;
    }
    for (size_t p = 0; p < KEYMAP_KEYS; p++) {
        TEST_ASSERT_EQUAL_UINT8(1, seen[p]);
    }
}

/* A combo is a chord: two or more distinct positions, POS_NONE terminated. */
void test_combos_chord_two_or_more_distinct_positions(void)
{
    for (size_t i = 0; i < KEYMAP_COMBOS; i++) {
        const enum keymap_pos *pos = keymap_combos[i].positions;
        uint64_t seen = 0;
        size_t len = 0;

        while (len < KEYMAP_COMBO_MAX_KEYS && pos[len] != POS_NONE) {
            TEST_ASSERT_LESS_THAN_INT(KEYMAP_KEYS, pos[len]);
            TEST_ASSERT_BITS_LOW(1ull << pos[len], seen);
            seen |= 1ull << pos[len];
            len++;
        }
        TEST_ASSERT_EQUAL_INT(POS_NONE, pos[len]);
        TEST_ASSERT_GREATER_OR_EQUAL_size_t(2, len);
    }
}

void test_combos_apply_on_layers_that_exist(void)
{
    for (size_t i = 0; i < KEYMAP_COMBOS; i++) {
        TEST_ASSERT_NOT_EQUAL_HEX16(0, keymap_combos[i].layers);
        TEST_ASSERT_EQUAL_HEX16(0, keymap_combos[i].layers & ~KM_ALL_LAYERS);
    }
}

/* A toggle that did not chord on its own layer would leave no way out of that layer. */
void test_layer_toggle_combos_apply_on_the_layer_they_toggle(void)
{
    for (size_t i = 0; i < KEYMAP_COMBOS; i++) {
        uint16_t output = keymap_combos[i].output;

        if (KM_KIND(output) == KM_KIND_TG) {
            TEST_ASSERT_BITS_HIGH(KM_LAYER_BIT(output & ~KM_KIND_TG), keymap_combos[i].layers);
        }
    }
}

/* A SOCD key that waited on a chord, or went into one, would not reach its pair in time. */
void test_no_combo_of_a_socd_layer_has_a_key_of_its_pairs(void)
{
    for (size_t pair = 0; pair < KEYMAP_SOCD_PAIRS; pair++) {
        const struct keymap_socd_pair *keys = &keymap_socd_pairs[pair];

        for (size_t i = 0; i < KEYMAP_COMBOS; i++) {
            if (!(keymap_combos[i].layers & KM_LAYER_BIT(keys->layer))) {
                continue;
            }
            for (const enum keymap_pos *pos = keymap_combos[i].positions; *pos != POS_NONE; pos++) {
                TEST_ASSERT_NOT_EQUAL_INT(keys->pos_a, *pos);
                TEST_ASSERT_NOT_EQUAL_INT(keys->pos_b, *pos);
            }
        }
    }
}

/* A pair cleans two keys its layer has, not keys that fall through to a lower layer. */
void test_socd_pairs_name_two_keys_of_their_layer(void)
{
    for (size_t i = 0; i < KEYMAP_SOCD_PAIRS; i++) {
        const struct keymap_socd_pair *keys = &keymap_socd_pairs[i];

        TEST_ASSERT_LESS_THAN_INT(KEYMAP_LAYERS, keys->layer);
        TEST_ASSERT_LESS_THAN_INT(KEYMAP_KEYS, keys->pos_a);
        TEST_ASSERT_LESS_THAN_INT(KEYMAP_KEYS, keys->pos_b);
        TEST_ASSERT_NOT_EQUAL_INT(keys->pos_a, keys->pos_b);
        TEST_ASSERT_NOT_EQUAL_HEX16(KC_TRNS, keymap_layers[keys->layer][keys->pos_a]);
        TEST_ASSERT_NOT_EQUAL_HEX16(KC_TRNS, keymap_layers[keys->layer][keys->pos_b]);
    }
}

void test_macros_do_what_their_aliases_name(void)
{
    static const struct {
        uint16_t alias;
        struct keymap_macro does;
    } expected[] = {
            {MC_PTAB, {KEYMAP_MACRO_KEY, KM_MOD_BIT(KC_LCTL) | KM_MOD_BIT(KC_LSFT), KC_TAB}},
            {MC_NTAB, {KEYMAP_MACRO_KEY, KM_MOD_BIT(KC_LCTL), KC_TAB}},
            {MC_BACK, {KEYMAP_MACRO_CONSUMER, 0, CC_BACK}},
            {MC_FWD, {KEYMAP_MACRO_CONSUMER, 0, CC_FWD}},
            {MC_PREV, {KEYMAP_MACRO_CONSUMER, 0, CC_PREV}},
            {MC_NEXT, {KEYMAP_MACRO_CONSUMER, 0, CC_NEXT}},
            {MC_PLAY, {KEYMAP_MACRO_CONSUMER, 0, CC_PLAY}},
            {MC_BRUP, {KEYMAP_MACRO_CONSUMER, 0, CC_BRUP}},
            {MC_BRDN, {KEYMAP_MACRO_CONSUMER, 0, CC_BRDN}},
            {MC_VOLU, {KEYMAP_MACRO_CONSUMER, 0, CC_VOLU}},
            {MC_VOLD, {KEYMAP_MACRO_CONSUMER, 0, CC_VOLD}},
            {MC_MUTE, {KEYMAP_MACRO_CONSUMER, 0, CC_MUTE}},
            {OS_HYPR,
             {KEYMAP_MACRO_ONE_SHOT,
              KM_MOD_BIT(KC_LSFT) | KM_MOD_BIT(KC_LCTL) | KM_MOD_BIT(KC_LALT) | KM_MOD_BIT(KC_LGUI),
              0}},
            {CW_TOGG, {KEYMAP_MACRO_CAPS_WORD, 0, 0}},
            {UC_NEXT, {KEYMAP_MACRO_UC_NEXT, 0, 0}},
    };

    TEST_ASSERT_EQUAL_size_t(KEYMAP_MACROS, sizeof(expected) / sizeof(expected[0]));
    for (size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); i++) {
        const struct keymap_macro *macro = &keymap_macros[KM_MACRO_ID(expected[i].alias)];

        TEST_ASSERT_EQUAL_HEX16(KM_KIND_MACRO, KM_KIND(expected[i].alias));
        TEST_ASSERT_TRUE(KM_MACRO_ID(expected[i].alias) < KEYMAP_MACROS);
        TEST_ASSERT_EQUAL_INT(expected[i].does.kind, macro->kind);
        TEST_ASSERT_EQUAL_HEX8(expected[i].does.mods, macro->mods);
        TEST_ASSERT_EQUAL_HEX16(expected[i].does.usage, macro->usage);
    }
}

/* A KM_UC key with no macOS shortcut would type nothing on macOS. */
void test_every_unicode_key_has_a_macos_shortcut(void)
{
    for (int layer = 0; layer < KEYMAP_LAYERS; layer++) {
        for (int pos = 0; pos < KEYMAP_KEYS; pos++) {
            uint16_t action = keymap_layers[layer][pos];
            size_t listed = 0;

            if (KM_KIND(action) != KM_KIND_UC) {
                continue;
            }
            for (size_t i = 0; i < KEYMAP_UC_SHORTCUTS; i++) {
                listed += keymap_uc_shortcuts[i].codepoint == (action & ~KM_KIND_UC);
            }
            TEST_ASSERT_EQUAL_size_t(1, listed);
        }
    }
}

/* A tap sends a plain usage, and never Left Alt, which the host keeps for shortcuts. */
static void assert_tap_types(struct keymap_tap tap)
{
    TEST_ASSERT_LESS_THAN_UINT8(KC_LCTL, tap.usage);
    TEST_ASSERT_EQUAL_HEX8(0, tap.mods & KM_MOD_BIT(KC_LALT));
}

void test_unicode_taps_use_right_alt_and_plain_usages(void)
{
    for (size_t i = 0; i < KEYMAP_UC_SHORTCUTS; i++) {
        TEST_ASSERT_LESS_THAN_UINT16(0x8000, keymap_uc_shortcuts[i].codepoint);
        TEST_ASSERT_NOT_EQUAL_HEX8(0, keymap_uc_shortcuts[i].tap.usage);
        assert_tap_types(keymap_uc_shortcuts[i].tap);
    }
    for (int host = 0; host < KEYMAP_UC_HOSTS; host++) {
        for (int i = 0; i < KEYMAP_UC_OPEN_TAPS; i++) {
            assert_tap_types(keymap_uc_inputs[host].open[i]);
        }
        for (int i = 0; i < KEYMAP_UC_CLOSE_TAPS; i++) {
            assert_tap_types(keymap_uc_inputs[host].close[i]);
        }
    }
}

/* An input method reads hex digits only between its opening and closing taps. */
void test_hex_inputs_open_and_close_the_digits(void)
{
    size_t hex_hosts = 0;

    for (int host = 0; host < KEYMAP_UC_HOSTS; host++) {
        const struct keymap_uc_input *input = &keymap_uc_inputs[host];

        if (input->method != KEYMAP_UC_HEX) {
            continue;
        }
        hex_hosts++;
        TEST_ASSERT_TRUE(input->open[0].mods != 0 || input->open[0].usage != 0);
        TEST_ASSERT_TRUE(input->close[0].mods != 0 || input->close[0].usage != 0);
    }
    TEST_ASSERT_EQUAL_size_t(2, hex_hosts);
    TEST_ASSERT_EQUAL_INT(KEYMAP_UC_SHORTCUT, keymap_uc_inputs[KEYMAP_UC_MACOS].method);
}

/* Without a key for UC_NEXT, KM_UC keys could type for the default host only. */
void test_uc_next_is_on_the_layout_once(void)
{
    size_t keys = 0;

    for (int layer = 0; layer < KEYMAP_LAYERS; layer++) {
        for (int pos = 0; pos < KEYMAP_KEYS; pos++) {
            keys += keymap_layers[layer][pos] == UC_NEXT;
        }
    }
    TEST_ASSERT_EQUAL_size_t(1, keys);
    TEST_ASSERT_EQUAL_HEX16(UC_NEXT, keymap_layers[L_NUM][POS_R05]);
}

void test_action_aliases_are_distinct(void)
{
    static const uint16_t aliases[] = {
            KC_TRNS, KC_A,    KC_1,    KC_QUOT, KC_ESC,  KC_LEFT, KC_F1,   KC_LSFT, KC_RGUI,
            KC_EXLM, KC_AT,   KC_HASH, KC_DLR,  KC_PERC, KC_CIRC, KC_AMPR, KC_ASTR, KC_LPRN,
            KC_RPRN, KC_UNDS, KC_PLUS, KC_LCBR, KC_RCBR, KC_PIPE, KC_TILD, KC_QUES, KC_EUR,
            MC_PTAB, MC_NTAB, MC_BACK, MC_FWD,  MC_PREV, MC_NEXT, MC_PLAY, MC_BRUP, MC_BRDN,
            MC_VOLU, MC_VOLD, MC_MUTE, OS_LSFT, OS_LCTL, OS_LALT, OS_LGUI, OS_RSFT, OS_RCTL,
            OS_RALT, OS_RGUI, OS_HYPR, CW_TOGG, UC_NEXT, HM_A,    HM_R,    HM_S,    HM_T,
            HM_N,    HM_E,    HM_I,    HM_O,    HM_7,    HM_5,    HM_3,    HM_1,    HM_0,
            HM_2,    HM_4,    HM_6,    MO_NAV,  MO_SYM,  MO_NUM,
    };
    const size_t n = sizeof(aliases) / sizeof(aliases[0]);

    for (size_t i = 0; i < n; i++) {
        for (size_t j = i + 1; j < n; j++) {
            TEST_ASSERT_NOT_EQUAL_HEX16(aliases[i], aliases[j]);
        }
    }
}

void test_action_kind_survives_encoding(void)
{
    TEST_ASSERT_EQUAL_HEX16(KM_KIND_BASIC, KM_KIND(KC_A));
    TEST_ASSERT_EQUAL_HEX16(KM_KIND_BASIC, KM_KIND(KC_RGUI));
    TEST_ASSERT_EQUAL_HEX16(KM_KIND_HRM, KM_KIND(HM_A));
    TEST_ASSERT_EQUAL_HEX16(KM_KIND_HRM, KM_KIND(HM_O));
    TEST_ASSERT_EQUAL_HEX16(KM_KIND_TH, KM_KIND(KM_TH(KC_G, L_NUM)));
    TEST_ASSERT_EQUAL_HEX16(KM_KIND_S, KM_KIND(KC_EXLM));
    TEST_ASSERT_EQUAL_HEX16(KM_KIND_UC, KM_KIND(KC_EUR));
    TEST_ASSERT_NOT_EQUAL_HEX16(KM_UC(0x00AC), KM_UC(0x20AC));
}

void test_each_action_constructor_has_its_own_kind(void)
{
    static const uint16_t one_per_kind[] = {
            KC_1, KC_EXLM, MO_NAV, KM_TG(L_NUM), KM_TH(KC_G, L_NUM), OS_LSFT, HM_A, MC_PTAB, KC_EUR,
    };
    const size_t n = sizeof(one_per_kind) / sizeof(one_per_kind[0]);

    for (size_t i = 0; i < n; i++) {
        for (size_t j = i + 1; j < n; j++) {
            TEST_ASSERT_NOT_EQUAL_HEX16(KM_KIND(one_per_kind[i]), KM_KIND(one_per_kind[j]));
        }
    }
}

int main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_positions_index_layers_row_major);
    RUN_TEST(test_hrm_table_targets_home_row_keys);
    RUN_TEST(test_every_home_row_mod_has_table_thresholds);
    RUN_TEST(test_hrm_table_splits_evenly_across_hands);
    RUN_TEST(test_alt_side_follows_how_the_key_holds_it);
    RUN_TEST(test_hand_sets_partition_all_keys);
    RUN_TEST(test_combos_chord_two_or_more_distinct_positions);
    RUN_TEST(test_combos_apply_on_layers_that_exist);
    RUN_TEST(test_layer_toggle_combos_apply_on_the_layer_they_toggle);
    RUN_TEST(test_no_combo_of_a_socd_layer_has_a_key_of_its_pairs);
    RUN_TEST(test_socd_pairs_name_two_keys_of_their_layer);
    RUN_TEST(test_macros_do_what_their_aliases_name);
    RUN_TEST(test_every_unicode_key_has_a_macos_shortcut);
    RUN_TEST(test_unicode_taps_use_right_alt_and_plain_usages);
    RUN_TEST(test_hex_inputs_open_and_close_the_digits);
    RUN_TEST(test_uc_next_is_on_the_layout_once);
    RUN_TEST(test_action_aliases_are_distinct);
    RUN_TEST(test_action_kind_survives_encoding);
    RUN_TEST(test_each_action_constructor_has_its_own_kind);

    return UNITY_END();
}
