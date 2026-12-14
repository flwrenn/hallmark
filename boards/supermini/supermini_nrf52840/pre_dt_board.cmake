# Copyright (c) 2022 Nordic Semiconductor
# SPDX-License-Identifier: Apache-2.0
#
# Modified from Zephyr's Pro Micro nRF52840 board definition
# (boards/others/promicro_nrf52840) for the SuperMini nRF52840.

# Suppress overlapping address warnings for nRF52840:
# - power@40000000 & clock@40000000 & bprot@40000000
# - acl@4001e000 & flash-controller@4001e000
list(APPEND EXTRA_DTC_FLAGS "-Wno-unique_unit_address_if_enabled")
