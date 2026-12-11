/*
 * Unit tests for the consumer report: the 2 bytes a host receives for
 * the consumer usage held, whether a change between two of them presses
 * a key, and whether every consumer key of the keymap fits in them.
 */

#include "consumer_report.h"
#include "unity.h"

#include <stdbool.h>
#include <string.h>

/* Consumer usages (HID Usage Tables, consumer page 0x0C). */
#define HID_CONSUMER_MUTE    0x00E2
#define HID_CONSUMER_AC_BACK 0x0224

#define STALE 0xEE

static struct keymap_held held;
static uint8_t report[CONSUMER_REPORT_SIZE];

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

/* Whether going from holding usage before to holding usage after presses a key. */
static bool presses(uint16_t before, uint16_t after)
{
    uint8_t from[CONSUMER_REPORT_SIZE];

    held.consumer = before;
    consumer_report_pack(&held, from);
    held.consumer = after;
    consumer_report_pack(&held, report);
    return consumer_report_presses(from, report);
}

static void assert_packs_to(uint8_t low, uint8_t high)
{
    const uint8_t expected[CONSUMER_REPORT_SIZE] = {low, high};

    consumer_report_pack(&held, report);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, report, CONSUMER_REPORT_SIZE);
}

/* --------------------------------------------------------------------- */
/* Tests                                                                 */
/* --------------------------------------------------------------------- */

void test_no_usage_is_all_zero(void)
{
    assert_packs_to(0x00, 0x00);
}

void test_a_one_byte_usage_fills_the_low_byte(void)
{
    held.consumer = HID_CONSUMER_MUTE;
    assert_packs_to(0xE2, 0x00);
}

void test_a_usage_above_one_byte_is_little_endian(void)
{
    held.consumer = HID_CONSUMER_AC_BACK;
    assert_packs_to(0x24, 0x02);
}

void test_keyboard_usages_stay_out_of_the_report(void)
{
    held.mods = 0xFF;
    memset(held.keys, 0xFF, sizeof(held.keys));
    assert_packs_to(0x00, 0x00);

    held.consumer = HID_CONSUMER_MUTE;
    assert_packs_to(0xE2, 0x00);
}

void test_the_highest_usage_packs_as_itself(void)
{
    held.consumer = CONSUMER_REPORT_USAGE_MAX;
    assert_packs_to(CONSUMER_REPORT_USAGE_MAX & 0xFF, CONSUMER_REPORT_USAGE_MAX >> 8);
}

void test_a_usage_above_the_highest_packs_as_none(void)
{
    held.consumer = CONSUMER_REPORT_USAGE_MAX + 1;
    assert_packs_to(0x00, 0x00);

    held.consumer = UINT16_MAX;
    assert_packs_to(0x00, 0x00);
}

void test_a_usage_going_down_presses(void)
{
    TEST_ASSERT_TRUE(presses(0, HID_CONSUMER_MUTE));
}

void test_a_usage_going_up_does_not_press(void)
{
    TEST_ASSERT_FALSE(presses(HID_CONSUMER_MUTE, 0));
}

void test_the_same_usage_does_not_press(void)
{
    TEST_ASSERT_FALSE(presses(HID_CONSUMER_MUTE, HID_CONSUMER_MUTE));
}

void test_one_usage_replacing_another_presses(void)
{
    TEST_ASSERT_TRUE(presses(HID_CONSUMER_MUTE, HID_CONSUMER_AC_BACK));
}

/* A consumer key the report cannot carry would reach the host as no key. */
void test_every_consumer_key_of_the_keymap_fits_the_report(void)
{
    for (int id = 0; id < KEYMAP_MACROS; id++) {
        if (keymap_macros[id].kind != KEYMAP_MACRO_CONSUMER) {
            continue;
        }
        TEST_ASSERT_NOT_EQUAL_HEX16_MESSAGE(0, keymap_macros[id].usage, "macro holds no usage");
        TEST_ASSERT_LESS_OR_EQUAL_HEX16_MESSAGE(CONSUMER_REPORT_USAGE_MAX, keymap_macros[id].usage,
                                                "macro usage is above the report's highest");
    }
}

/* --------------------------------------------------------------------- */

int main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_no_usage_is_all_zero);
    RUN_TEST(test_a_one_byte_usage_fills_the_low_byte);
    RUN_TEST(test_a_usage_above_one_byte_is_little_endian);
    RUN_TEST(test_keyboard_usages_stay_out_of_the_report);
    RUN_TEST(test_the_highest_usage_packs_as_itself);
    RUN_TEST(test_a_usage_above_the_highest_packs_as_none);

    RUN_TEST(test_a_usage_going_down_presses);
    RUN_TEST(test_a_usage_going_up_does_not_press);
    RUN_TEST(test_the_same_usage_does_not_press);
    RUN_TEST(test_one_usage_replacing_another_presses);

    RUN_TEST(test_every_consumer_key_of_the_keymap_fits_the_report);

    return UNITY_END();
}
