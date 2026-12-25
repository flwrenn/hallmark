/*
 * HE Scan driver -- made-up samples in place of the SAADC.
 *
 * A build with CONFIG_FAKE_HALF=y compiles this file in place of
 * he_scan_hw.c.  The samples go through the same calibration, and every
 * caller of he_scan_hw.h stays as it is.  The board reads no sensor and
 * drives no MUX.
 */

#include "fake_scan.h"
#include "he_scan.h"
#include "he_scan_hw.h"
#include "link.h"

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>
#include <stdint.h>

/* The central rests, so that whatever the host receives has crossed the link. */
#define SCRIPT                                                                                     \
    (IS_ENABLED(CONFIG_ROLE_CENTRAL) ? FAKE_SCAN_AT_REST                                           \
     : IS_ENABLED(CONFIG_HALF_RIGHT) ? FAKE_SCAN_TYPING_RIGHT                                      \
                                     : FAKE_SCAN_TYPING_LEFT)

static struct he_scan scan;

int he_scan_hw_init(const struct he_scan_config *cfg)
{
    he_scan_init(&scan, cfg);
    return 0;
}

/* Returns 0, because nothing is converted. */
uint32_t he_scan_hw_run(struct he_scan_result *out)
{
    static int16_t samples[HE_SCAN_FRAME_SAMPLES_MAX];

    fake_scan_samples(SCRIPT, k_uptime_get_32(), LINK_HALF_OWN, &scan.plan, samples);
    he_scan_update(&scan, samples, out);
    return 0;
}

void he_scan_hw_calibrate_offset(void)
{
}

/* A battery reading of 0 mV says that this build does not take one. */
int16_t he_scan_hw_read_vddh(void)
{
    return 0;
}
