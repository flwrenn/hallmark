/*
 * Unit tests for the boot report: the 8 bytes a host receives for a set
 * of held usages.
 */

#include "boot_report.h"
#include "unity.h"

#include <string.h>

/* HID modifier byte bits (HID Usage Tables, keyboard page 0x07). */
#define HID_MOD_LSFT 0x02
#define HID_MOD_RGUI 0x80

/* The highest non-modifier usage, on the last bit of the last bitmap byte. */
#define LAST_KEY (KC_LCTL - 1)

#define STALE 0xEE

static struct keymap_held held;
static uint8_t report[BOOT_REPORT_SIZE];

void setUp(void)
{
    memset(&held, 0, sizeof(held));
    memset(report, STALE, sizeof(report));
}

void tearDown(void)
{
}

/* --------------------------------------------------------------------- */
/* Helpers                                                               */
/* --------------------------------------------------------------------- */

static void hold(uint8_t usage)
{
    held.keys[usage / 8] |= (uint8_t)(1u << (usage % 8));
}

static void assert_packs_to(const uint8_t expected[BOOT_REPORT_SIZE])
{
    boot_report_pack(&held, report);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, report, BOOT_REPORT_SIZE);
}

/* --------------------------------------------------------------------- */
/* Tests                                                                 */
/* --------------------------------------------------------------------- */

void test_nothing_held_is_all_zero(void)
{
    const uint8_t expected[BOOT_REPORT_SIZE] = {0};

    assert_packs_to(expected);
}

void test_modifiers_fill_the_first_byte(void)
{
    const uint8_t expected[BOOT_REPORT_SIZE] = {HID_MOD_LSFT | HID_MOD_RGUI};

    held.mods = HID_MOD_LSFT | HID_MOD_RGUI;
    assert_packs_to(expected);
}

void test_one_key_takes_the_first_key_slot(void)
{
    const uint8_t expected[BOOT_REPORT_SIZE] = {0, 0, KC_A};

    hold(KC_A);
    assert_packs_to(expected);
}

void test_keys_are_listed_lowest_usage_first(void)
{
    const uint8_t expected[BOOT_REPORT_SIZE] = {0, 0, KC_A, KC_Z, KC_SPC};

    hold(KC_SPC);
    hold(KC_A);
    hold(KC_Z);
    assert_packs_to(expected);
}

void test_modifiers_and_keys_share_a_report(void)
{
    const uint8_t expected[BOOT_REPORT_SIZE] = {HID_MOD_LSFT, 0, KC_1};

    held.mods = HID_MOD_LSFT;
    hold(KC_1);
    assert_packs_to(expected);
}

void test_the_highest_usage_is_reported(void)
{
    const uint8_t expected[BOOT_REPORT_SIZE] = {0, 0, LAST_KEY};

    hold(LAST_KEY);
    assert_packs_to(expected);
}

void test_six_keys_fill_every_slot(void)
{
    const uint8_t expected[BOOT_REPORT_SIZE] = {0, 0, KC_A, KC_B, KC_C, KC_D, KC_E, KC_F};

    for (uint8_t usage = KC_A; usage <= KC_F; usage++) {
        hold(usage);
    }
    assert_packs_to(expected);
}

void test_seven_keys_report_rollover_and_keep_the_modifiers(void)
{
    const uint8_t expected[BOOT_REPORT_SIZE] = {
            HID_MOD_LSFT,         0,
            BOOT_REPORT_ROLLOVER, BOOT_REPORT_ROLLOVER,
            BOOT_REPORT_ROLLOVER, BOOT_REPORT_ROLLOVER,
            BOOT_REPORT_ROLLOVER, BOOT_REPORT_ROLLOVER,
    };

    held.mods = HID_MOD_LSFT;
    for (uint8_t usage = KC_A; usage <= KC_G; usage++) {
        hold(usage);
    }
    assert_packs_to(expected);
}

void test_every_usage_held_reports_rollover(void)
{
    const uint8_t expected[BOOT_REPORT_SIZE] = {
            0,
            0,
            BOOT_REPORT_ROLLOVER,
            BOOT_REPORT_ROLLOVER,
            BOOT_REPORT_ROLLOVER,
            BOOT_REPORT_ROLLOVER,
            BOOT_REPORT_ROLLOVER,
            BOOT_REPORT_ROLLOVER,
    };

    for (unsigned int usage = KC_A; usage <= LAST_KEY; usage++) {
        hold((uint8_t)usage);
    }
    assert_packs_to(expected);
}

void test_the_report_follows_keys_back_under_the_limit(void)
{
    const uint8_t expected[BOOT_REPORT_SIZE] = {0, 0, KC_B, KC_C, KC_D, KC_E, KC_F, KC_G};

    for (uint8_t usage = KC_A; usage <= KC_G; usage++) {
        hold(usage);
    }
    boot_report_pack(&held, report);
    held.keys[KC_A / 8] &= (uint8_t)~(1u << (KC_A % 8));
    assert_packs_to(expected);
}

/* --------------------------------------------------------------------- */

int main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_nothing_held_is_all_zero);
    RUN_TEST(test_modifiers_fill_the_first_byte);
    RUN_TEST(test_one_key_takes_the_first_key_slot);
    RUN_TEST(test_keys_are_listed_lowest_usage_first);
    RUN_TEST(test_modifiers_and_keys_share_a_report);
    RUN_TEST(test_the_highest_usage_is_reported);

    RUN_TEST(test_six_keys_fill_every_slot);
    RUN_TEST(test_seven_keys_report_rollover_and_keep_the_modifiers);
    RUN_TEST(test_every_usage_held_reports_rollover);
    RUN_TEST(test_the_report_follows_keys_back_under_the_limit);

    return UNITY_END();
}
