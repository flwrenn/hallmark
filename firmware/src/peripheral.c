/*
 * Peripheral -- implementation.
 */

#include "peripheral.h"

#include "he_scan.h"
#include "he_scan_hw.h"
#include "link.h"
#include "packet.h"
#include "power_hw.h"
#include "transport.h"

#include <stdint.h>

int peripheral_init(void)
{
    int err = he_scan_hw_init(&he_scan_default_config);

    if (err != 0) {
        return err;
    }
    power_hw_init();
    return link_init(NULL);
}

/*
 * The send starts before the power step, so a battery reading does not
 * delay the packet.
 */
uint32_t peripheral_scan(uint32_t now_ms)
{
    struct he_scan_result scanned;
    struct pkt_frame frame;

    (void)he_scan_hw_run(&scanned);
    he_scan_frame(&scanned, LINK_HALF_OWN, &frame);
    (void)transport_send(&frame);
    return power_hw_scan(scanned.depth, now_ms);
}
