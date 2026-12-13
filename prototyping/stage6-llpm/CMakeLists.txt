cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(stage6_llpm)

target_sources(app PRIVATE src/main.c)
if(CONFIG_BT_CENTRAL AND NOT CONFIG_BT_PERIPHERAL)
  target_sources(app PRIVATE src/central.c src/channels.c src/window.c)
elseif(CONFIG_BT_PERIPHERAL AND NOT CONFIG_BT_CENTRAL)
  target_sources(app PRIVATE src/peripheral.c)
else()
  message(FATAL_ERROR
    "Pick one role: add -DEXTRA_CONF_FILE=central.conf or "
    "-DEXTRA_CONF_FILE=peripheral.conf to the build command.")
endif()
