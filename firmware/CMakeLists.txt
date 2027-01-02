cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(hallmark)

target_include_directories(app PRIVATE include)

# What both roles compile.
target_sources(app PRIVATE
  src/packet.c
  src/flow.c
  src/calibration.c
  src/he_scan.c
  src/power.c
  src/power_hw.c
)

# CONFIG_ROLE_CENTRAL or CONFIG_ROLE_PERIPHERAL (firmware/Kconfig) picks the
# rest.  Each role has a wiring file of its own, and only the central has the
# merge, the keymap, and USB HID.
target_sources_ifdef(CONFIG_ROLE_CENTRAL app PRIVATE
  src/main.c
  src/rapid_trigger.c
  src/home_row_mod.c
  src/socd.c
  src/keymap_config.c
  src/keymap.c
  src/boot_report.c
  src/consumer_report.c
  src/pipeline.c
  src/merge.c
  src/handoff.c
  src/central.c
  src/arrivals.c
  src/fake_scan.c
  src/hid.c
)

target_sources_ifdef(CONFIG_ROLE_PERIPHERAL app PRIVATE
  src/main_peripheral.c
  src/peripheral.c
)

# CONFIG_FAKE_HALF puts made-up samples in place of the SAADC.
if(CONFIG_FAKE_HALF)
  target_sources(app PRIVATE src/he_scan_fake.c)
  target_sources_ifdef(CONFIG_ROLE_PERIPHERAL app PRIVATE src/fake_scan.c src/merge.c)
else()
  target_sources(app PRIVATE src/he_scan_hw.c)
endif()

# CONFIG_LINK_UART or CONFIG_LINK_RADIO picks what is behind link.h.  The
# radio has an end for each role.
target_sources_ifdef(CONFIG_LINK_UART app PRIVATE
  src/transport.c
  src/link_uart.c
)

if(CONFIG_LINK_RADIO)
  target_sources(app PRIVATE src/link_radio.c)
  target_sources_ifdef(CONFIG_ROLE_CENTRAL app PRIVATE src/link_radio_central.c)
  target_sources_ifdef(CONFIG_ROLE_PERIPHERAL app PRIVATE src/link_radio_peripheral.c)
endif()

# CONFIG_LINK_TEST numbers the packets on the peripheral, and counts them on
# the central.
if(CONFIG_LINK_TEST)
  target_sources(app PRIVATE src/link_test.c)
  target_sources_ifdef(CONFIG_ROLE_CENTRAL app PRIVATE src/link_test_hw.c)
endif()
