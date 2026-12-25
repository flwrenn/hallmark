/*
 * Home Row Mods -- tap/hold decision from the keys pressed around a key,
 * how deep it goes, and how long it is down.
 *
 * Pure C module, no RTOS dependencies.  The caller knows the other keys
 * and tells this module about them.
 *
 * Resolution paths, the first one reached:
 *   1. Another key tapped while past the depth threshold  ->  HOLD (modifier)
 *   2. Held past the time threshold, at any depth         ->  HOLD
 *   3. The caller says it is a letter                     ->  TAP  (letter)
 *   4. Released                                           ->  TAP
 *
 * Depth alone never decides.  A letter pushed to the bottom reads the
 * same as a hold until it comes up.
 */

#ifndef HOME_ROW_MOD_H
#define HOME_ROW_MOD_H

#include <stdbool.h>
#include <stdint.h>

/* ---------------------------------------------------------------------
 * Types
 * ------------------------------------------------------------------ */

enum hrm_action {
    HRM_PENDING, /* decision not yet made */
    HRM_TAP,     /* resolved as tap (letter) */
    HRM_HOLD,    /* resolved as hold (modifier) */
};

/**
 * Per-key configuration.  Supports per-finger tuning -- pinkies may
 * need a deeper depth threshold or longer time window than index fingers.
 *
 * @depth_threshold_adc  How deep the key must have gone for a tap of
 *                       another key to make it a HOLD.  Relative to rest
 *                       (rest_adc + depth_threshold_adc gives the
 *                       absolute point).
 * @time_threshold_ms    Milliseconds after which a sustained press
 *                       resolves as HOLD on its own.
 * @rest_adc             ADC reading at rest (key fully released).
 */
struct hrm_config {
    uint16_t depth_threshold_adc;
    uint32_t time_threshold_ms;
    uint16_t rest_adc;
};

/**
 * Per-key runtime state.  Call hrm_init() once at startup to
 * zero-initialise; hrm_press() resets the decision state on each
 * key-down.
 */
struct hrm_key_state {
    enum hrm_action action;
    uint32_t press_start_ms;
    uint16_t max_depth_adc; /* peak depth relative to rest */
    bool pressed;           /* whether the key is currently down */
};

/* ---------------------------------------------------------------------
 * API
 * ------------------------------------------------------------------ */

/**
 * Initialise a key state.  Call once at startup.
 */
void hrm_init(struct hrm_key_state *key);

/**
 * Signal that the key has been pressed.  Resets the HRM decision state.
 *
 * @timestamp_ms  Current time in milliseconds.
 */
void hrm_press(struct hrm_key_state *key, uint32_t timestamp_ms);

/**
 * Feed a new ADC sample while the key is held.
 *
 * @adc           Current ADC reading for this key.
 * @timestamp_ms  Current time in milliseconds.
 * @cfg           Per-key HRM configuration.
 *
 * Returns the current action (PENDING, TAP, or HOLD).  Once resolved
 * to TAP or HOLD the result is latched until the next hrm_press().
 */
enum hrm_action hrm_update(struct hrm_key_state *key, uint16_t adc, uint32_t timestamp_ms,
                           const struct hrm_config *cfg);

/**
 * Signal that another key went down and up again while this one was down.
 *
 * An undecided key past its depth threshold resolves as HOLD.  A shallower
 * one stays undecided: going deep later does not bring the tap back.
 */
void hrm_other_tapped(struct hrm_key_state *key, const struct hrm_config *cfg);

/**
 * Whether the key is a HOLD, or is undecided and would become one if
 * another key were tapped now.
 */
bool hrm_may_hold(const struct hrm_key_state *key, const struct hrm_config *cfg);

/**
 * Resolve an undecided key as TAP while it is still down.
 */
void hrm_make_tap(struct hrm_key_state *key);

/**
 * Signal that the key has been released.
 *
 * If the action is still PENDING at release, it resolves as TAP.
 * Elapsed time is not checked here.  A release seen on a scan means the
 * key came up before that scan's timestamp, so the time threshold is
 * decided by the last hrm_update() alone.
 *
 * Returns the final resolved action.
 */
enum hrm_action hrm_release(struct hrm_key_state *key);

#endif /* HOME_ROW_MOD_H */
