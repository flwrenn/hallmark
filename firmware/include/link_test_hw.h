/*
 * Link Test driver -- feeds the central's side of link_test.h, and logs it.
 *
 * Zephyr module, so the host tests do not compile it.  Only a central with
 * CONFIG_LINK_TEST=y has it.  link_radio_central.c hands it every packet.
 * It takes the report of each connection event from the controller itself.
 *
 * It logs one line for each finished window, and one with the channels for
 * every LINK_TEST_SETTINGS blocks.  prototyping/link-test/ reads them.
 */

#ifndef LINK_TEST_HW_H
#define LINK_TEST_HW_H

#include <stdint.h>

/**
 * Ask the controller for its reports.  Call once, after Bluetooth started
 * and before the first connection.
 */
void link_test_hw_init(void);

/**
 * Count one packet.  Call in the thread that receives for Bluetooth, which
 * also brings the reports of the connection events.
 */
void link_test_hw_receive(const uint8_t *payload, uint16_t len);

#endif /* LINK_TEST_HW_H */
