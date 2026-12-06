/*
 * Shared by both roles of the Stage 3 UART instrument: the stream's rate
 * and what each role file gives main.c.
 */

#ifndef STAGE3_H
#define STAGE3_H

#include "stage3_pattern.h"

#include <zephyr/device.h>
#include <zephyr/sys/util.h>
#include <stdbool.h>

#define STAGE3_RATE_HZ   1000
#define STAGE3_PERIOD_US (USEC_PER_SEC / STAGE3_RATE_HZ)

extern const char stage3_role_name[];

/* Starts the transport on uart and then the role. Returns transport_init()'s result. */
int stage3_role_start(const struct device *uart);

/* Runs the role's command name with arg. Returns false when the role has no such command. */
bool stage3_role_command(const char *name, const char *arg);

/* Prints the role's ",key=value" fields of the INFO line, without a newline. */
void stage3_role_info(void);

/* Whether the LED should be lit now. */
bool stage3_role_led(void);

#endif
