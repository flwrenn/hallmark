cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(hallmark)

target_include_directories(app PRIVATE include)

target_sources(app PRIVATE
  src/main.c
  src/rapid_trigger.c
  src/home_row_mod.c
  src/socd.c
  src/keymap_config.c
  src/keymap.c
  src/packet.c
  src/calibration.c
  src/transport.c
  src/link.c
  src/he_scan.c
  src/he_scan_hw.c
  src/power.c
  src/power_hw.c
  src/boot_report.c
  src/consumer_report.c
  src/pipeline.c
  src/merge.c
  src/handoff.c
  src/central.c
  src/fake_scan.c
  src/hid.c
)
