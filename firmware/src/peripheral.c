/*
 * Peripheral -- implementation.
 */

#include "peripheral.h"

#include "he_scan.h"
#include "he_scan_hw.h"
#include "link.h"
#include "packet.h"
#include "transport.h"

int peripheral_init(void)
{
    int err = he_scan_hw_init(&he_scan_default_config);

    if (err != 0) {
        return err;
    }
    return link_init(NULL);
}

void peripheral_scan(void)
{
    struct he_scan_result scanned;
    struct pkt_frame frame;

    (void)he_scan_hw_run(&scanned);
    he_scan_frame(&scanned, LINK_HALF_OWN, &frame);
    (void)transport_send(&frame);
}
