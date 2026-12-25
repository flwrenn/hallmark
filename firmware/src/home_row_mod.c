/*
 * Home Row Mod implementation.
 */

#include "home_row_mod.h"

/* --------------------------------------------------------------------- */

void hrm_init(struct hrm_key_state *key)
{
    key->action = HRM_PENDING;
    key->press_start_ms = 0;
    key->max_depth_adc = 0;
    key->pressed = false;
}

/* --------------------------------------------------------------------- */

void hrm_press(struct hrm_key_state *key, uint32_t timestamp_ms)
{
    key->action = HRM_PENDING;
    key->press_start_ms = timestamp_ms;
    key->max_depth_adc = 0;
    key->pressed = true;
}

/* --------------------------------------------------------------------- */

/* Depth is the peak travel since hrm_press(), so a key that eases back is still past it. */
enum hrm_action hrm_update(struct hrm_key_state *key, uint16_t adc, uint32_t timestamp_ms,
                           const struct hrm_config *cfg)
{
    if (key->action != HRM_PENDING) {
        return key->action;
    }

    if (!key->pressed) {
        return HRM_PENDING;
    }

    uint16_t depth = (adc > cfg->rest_adc) ? (adc - cfg->rest_adc) : 0;
    if (depth > key->max_depth_adc) {
        key->max_depth_adc = depth;
    }

    uint32_t elapsed = timestamp_ms - key->press_start_ms;
    if (elapsed >= cfg->time_threshold_ms) {
        key->action = HRM_HOLD;
        return HRM_HOLD;
    }

    return HRM_PENDING;
}

/* --------------------------------------------------------------------- */

bool hrm_may_hold(const struct hrm_key_state *key, const struct hrm_config *cfg)
{
    return key->action == HRM_HOLD || (key->action == HRM_PENDING && key->pressed &&
                                       key->max_depth_adc >= cfg->depth_threshold_adc);
}

/* --------------------------------------------------------------------- */

void hrm_other_tapped(struct hrm_key_state *key, const struct hrm_config *cfg)
{
    if (hrm_may_hold(key, cfg)) {
        key->action = HRM_HOLD;
    }
}

/* --------------------------------------------------------------------- */

void hrm_make_tap(struct hrm_key_state *key)
{
    if (key->action == HRM_PENDING) {
        key->action = HRM_TAP;
    }
}

/* --------------------------------------------------------------------- */

enum hrm_action hrm_release(struct hrm_key_state *key)
{
    hrm_make_tap(key);
    key->pressed = false;

    return key->action;
}
