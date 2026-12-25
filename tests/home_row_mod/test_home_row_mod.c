/*
 * Unit tests for the home row mod decision.
 *
 * Synthetic ADC parameters match the rapid trigger test suite:
 *   - Rest ADC:      200
 *   - Bottom-out ADC: 900
 *   - Usable range:   700 counts over 3.4mm travel
 */

#include "home_row_mod.h"
#include "unity.h"

/* --------------------------------------------------------------------- */
/* Synthetic parameters                                                  */
/* --------------------------------------------------------------------- */

#define REST_ADC   200
#define BOTTOM_ADC 900

/*
 * Depth threshold: ~1.5mm of travel -> ~309 counts above rest.
 * Time threshold: 200ms (standard HRM timeout).
 */
#define DEPTH_THRESHOLD 309
#define TIME_THRESHOLD  200

/* --------------------------------------------------------------------- */
/* Helpers                                                               */
/* --------------------------------------------------------------------- */

static struct hrm_key_state key;

static const struct hrm_config default_cfg = {
        .depth_threshold_adc = DEPTH_THRESHOLD,
        .time_threshold_ms = TIME_THRESHOLD,
        .rest_adc = REST_ADC,
};

/* Pinky config: deeper threshold, longer timeout. */
static const struct hrm_config pinky_cfg = {
        .depth_threshold_adc = 400,
        .time_threshold_ms = 250,
        .rest_adc = REST_ADC,
};

void setUp(void)
{
    hrm_init(&key);
}

void tearDown(void)
{
}

/* --------------------------------------------------------------------- */
/* Tests: initialisation                                                 */
/* --------------------------------------------------------------------- */

void test_init_state(void)
{
    TEST_ASSERT_EQUAL_INT(HRM_PENDING, key.action);
    TEST_ASSERT_FALSE(key.pressed);
}

/* --------------------------------------------------------------------- */
/* Tests: a release or the caller resolves as TAP                        */
/* --------------------------------------------------------------------- */

void test_fast_shallow_tap(void)
{
    hrm_press(&key, 0);

    /* Shallow press -- stays below depth threshold */
    enum hrm_action a;
    a = hrm_update(&key, REST_ADC + 100, 10, &default_cfg);
    TEST_ASSERT_EQUAL_INT(HRM_PENDING, a);

    a = hrm_update(&key, REST_ADC + 50, 30, &default_cfg);
    TEST_ASSERT_EQUAL_INT(HRM_PENDING, a);

    /* Release before time threshold -> TAP */
    a = hrm_release(&key);
    TEST_ASSERT_EQUAL_INT(HRM_TAP, a);
}

void test_immediate_release_is_tap(void)
{
    hrm_press(&key, 0);

    /* Release immediately without any update -> TAP */
    enum hrm_action a = hrm_release(&key);
    TEST_ASSERT_EQUAL_INT(HRM_TAP, a);
}

void test_made_a_tap_while_down_stays_a_tap(void)
{
    hrm_press(&key, 0);
    hrm_update(&key, BOTTOM_ADC, 5, &default_cfg);
    hrm_make_tap(&key);
    hrm_other_tapped(&key, &default_cfg);
    TEST_ASSERT_EQUAL_INT(HRM_TAP, hrm_update(&key, BOTTOM_ADC, TIME_THRESHOLD, &default_cfg));
    TEST_ASSERT_EQUAL_INT(HRM_TAP, hrm_release(&key));
}

/* --------------------------------------------------------------------- */
/* Tests: a tap of another key past the depth threshold resolves as HOLD */
/* --------------------------------------------------------------------- */

void test_deep_press_alone_is_undecided(void)
{
    hrm_press(&key, 0);
    TEST_ASSERT_EQUAL_INT(HRM_PENDING, hrm_update(&key, BOTTOM_ADC, 5, &default_cfg));
    TEST_ASSERT_EQUAL_INT(HRM_TAP, hrm_release(&key));
}

void test_other_key_tapped_past_the_depth_is_a_hold(void)
{
    hrm_press(&key, 0);
    hrm_update(&key, REST_ADC + DEPTH_THRESHOLD, 5, &default_cfg);
    hrm_other_tapped(&key, &default_cfg);
    TEST_ASSERT_EQUAL_INT(HRM_HOLD, key.action);
}

/* Reaching the depth after the tap does not make that tap count. */
void test_other_key_tapped_short_of_the_depth_decides_nothing(void)
{
    hrm_press(&key, 0);
    hrm_update(&key, REST_ADC + DEPTH_THRESHOLD - 1, 5, &default_cfg);
    hrm_other_tapped(&key, &default_cfg);
    TEST_ASSERT_EQUAL_INT(HRM_PENDING, key.action);
    TEST_ASSERT_EQUAL_INT(HRM_PENDING, hrm_update(&key, BOTTOM_ADC, 10, &default_cfg));
}

void test_other_key_tapped_after_the_key_eased_back_is_a_hold(void)
{
    hrm_press(&key, 0);
    hrm_update(&key, BOTTOM_ADC, 5, &default_cfg);
    hrm_update(&key, REST_ADC + 150, 40, &default_cfg);
    hrm_other_tapped(&key, &default_cfg);
    TEST_ASSERT_EQUAL_INT(HRM_HOLD, key.action);
}

/* --------------------------------------------------------------------- */
/* Tests: the time threshold resolves as HOLD                            */
/* --------------------------------------------------------------------- */

void test_time_threshold_hold(void)
{
    hrm_press(&key, 100);

    /* Hold shallow for a long time */
    enum hrm_action a;
    a = hrm_update(&key, REST_ADC + 50, 150, &default_cfg);
    TEST_ASSERT_EQUAL_INT(HRM_PENDING, a);

    a = hrm_update(&key, REST_ADC + 50, 299, &default_cfg);
    TEST_ASSERT_EQUAL_INT(HRM_PENDING, a);

    /* At exactly time threshold -> HOLD */
    a = hrm_update(&key, REST_ADC + 50, 300, &default_cfg);
    TEST_ASSERT_EQUAL_INT(HRM_HOLD, a);
}

void test_time_threshold_just_under(void)
{
    hrm_press(&key, 0);

    enum hrm_action a;
    a = hrm_update(&key, REST_ADC + 50, TIME_THRESHOLD - 1, &default_cfg);
    TEST_ASSERT_EQUAL_INT(HRM_PENDING, a);

    /* Release just before timeout -> TAP */
    a = hrm_release(&key);
    TEST_ASSERT_EQUAL_INT(HRM_TAP, a);
}

/* --------------------------------------------------------------------- */
/* Tests: latched result                                                 */
/* --------------------------------------------------------------------- */

void test_hold_latches(void)
{
    hrm_press(&key, 0);

    hrm_update(&key, REST_ADC + DEPTH_THRESHOLD, 5, &default_cfg);
    hrm_other_tapped(&key, &default_cfg);

    /* Subsequent updates still return HOLD */
    enum hrm_action a;
    a = hrm_update(&key, REST_ADC + 50, 10, &default_cfg);
    TEST_ASSERT_EQUAL_INT(HRM_HOLD, a);

    /* Release also returns HOLD (not TAP) */
    a = hrm_release(&key);
    TEST_ASSERT_EQUAL_INT(HRM_HOLD, a);
}

void test_reset_on_new_press(void)
{
    hrm_press(&key, 0);
    hrm_update(&key, REST_ADC + DEPTH_THRESHOLD, 5, &default_cfg);
    hrm_other_tapped(&key, &default_cfg);
    TEST_ASSERT_EQUAL_INT(HRM_HOLD, key.action);

    /* New press resets to PENDING, and forgets the depth of the last one */
    hrm_press(&key, 100);
    hrm_other_tapped(&key, &default_cfg);
    TEST_ASSERT_EQUAL_INT(HRM_PENDING, key.action);
}

/* --------------------------------------------------------------------- */
/* Tests: per-finger configuration                                       */
/* --------------------------------------------------------------------- */

void test_pinky_deeper_threshold(void)
{
    hrm_press(&key, 0);

    /* At default depth threshold -- not enough for pinky */
    hrm_update(&key, REST_ADC + DEPTH_THRESHOLD, 5, &pinky_cfg);
    hrm_other_tapped(&key, &pinky_cfg);
    TEST_ASSERT_EQUAL_INT(HRM_PENDING, key.action);

    /* At pinky threshold -> HOLD */
    hrm_update(&key, REST_ADC + 400, 10, &pinky_cfg);
    hrm_other_tapped(&key, &pinky_cfg);
    TEST_ASSERT_EQUAL_INT(HRM_HOLD, key.action);
}

void test_pinky_longer_timeout(void)
{
    hrm_press(&key, 0);

    /* At default time threshold -- not enough for pinky */
    enum hrm_action a;
    a = hrm_update(&key, REST_ADC + 50, TIME_THRESHOLD, &pinky_cfg);
    TEST_ASSERT_EQUAL_INT(HRM_PENDING, a);

    /* At pinky time threshold -> HOLD */
    a = hrm_update(&key, REST_ADC + 50, 250, &pinky_cfg);
    TEST_ASSERT_EQUAL_INT(HRM_HOLD, a);
}

/* --------------------------------------------------------------------- */
/* Tests: edge cases                                                     */
/* --------------------------------------------------------------------- */

void test_update_when_not_pressed(void)
{
    /* Not pressed -- update should be no-op */
    enum hrm_action a;
    a = hrm_update(&key, REST_ADC + 500, 100, &default_cfg);
    TEST_ASSERT_EQUAL_INT(HRM_PENDING, a);
}

void test_adc_below_rest(void)
{
    hrm_press(&key, 0);

    /* ADC below rest (noise) -- depth should be 0, not a huge unsigned one */
    hrm_update(&key, REST_ADC - 10, 5, &default_cfg);
    hrm_other_tapped(&key, &default_cfg);
    TEST_ASSERT_EQUAL_INT(HRM_PENDING, key.action);
}

void test_rapid_tap_hold_tap_alternation(void)
{
    /* Tap */
    hrm_press(&key, 0);
    hrm_update(&key, REST_ADC + 50, 10, &default_cfg);
    TEST_ASSERT_EQUAL_INT(HRM_TAP, hrm_release(&key));

    /* Hold */
    hrm_press(&key, 100);
    hrm_update(&key, REST_ADC + DEPTH_THRESHOLD, 105, &default_cfg);
    hrm_other_tapped(&key, &default_cfg);
    TEST_ASSERT_EQUAL_INT(HRM_HOLD, hrm_release(&key));

    /* Tap again */
    hrm_press(&key, 200);
    hrm_update(&key, REST_ADC + 50, 210, &default_cfg);
    TEST_ASSERT_EQUAL_INT(HRM_TAP, hrm_release(&key));
}

/* --------------------------------------------------------------------- */
/* Tests: false activation rate                                          */
/* --------------------------------------------------------------------- */

void test_no_false_holds_on_fast_typing(void)
{
    /*
     * Simulate 500 fast taps to the bottom, each held 70 ms.
     * S4 pass criterion: < 1/500 false activations.
     */
    int false_holds = 0;

    for (int i = 0; i < 500; i++) {
        uint32_t t = (uint32_t)(i * 80); /* ~150 WPM keystroke interval */
        hrm_press(&key, t);

        hrm_update(&key, BOTTOM_ADC, t + 10, &default_cfg);
        hrm_update(&key, BOTTOM_ADC, t + 70, &default_cfg);
        enum hrm_action a = hrm_release(&key);

        if (a == HRM_HOLD) {
            false_holds++;
        }
    }

    TEST_ASSERT_EQUAL_INT(0, false_holds);
}

/* --------------------------------------------------------------------- */
/* Runner                                                                */
/* --------------------------------------------------------------------- */

int main(void)
{
    UNITY_BEGIN();

    /* Initialisation */
    RUN_TEST(test_init_state);

    /* TAP */
    RUN_TEST(test_fast_shallow_tap);
    RUN_TEST(test_immediate_release_is_tap);
    RUN_TEST(test_made_a_tap_while_down_stays_a_tap);

    /* Another key's tap: HOLD */
    RUN_TEST(test_deep_press_alone_is_undecided);
    RUN_TEST(test_other_key_tapped_past_the_depth_is_a_hold);
    RUN_TEST(test_other_key_tapped_short_of_the_depth_decides_nothing);
    RUN_TEST(test_other_key_tapped_after_the_key_eased_back_is_a_hold);

    /* Time: HOLD */
    RUN_TEST(test_time_threshold_hold);
    RUN_TEST(test_time_threshold_just_under);

    /* Latching */
    RUN_TEST(test_hold_latches);
    RUN_TEST(test_reset_on_new_press);

    /* Per-finger config */
    RUN_TEST(test_pinky_deeper_threshold);
    RUN_TEST(test_pinky_longer_timeout);

    /* Edge cases */
    RUN_TEST(test_update_when_not_pressed);
    RUN_TEST(test_adc_below_rest);
    RUN_TEST(test_rapid_tap_hold_tap_alternation);

    /* False activation rate */
    RUN_TEST(test_no_false_holds_on_fast_typing);

    return UNITY_END();
}
