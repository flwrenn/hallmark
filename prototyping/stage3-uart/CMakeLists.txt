cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(stage3_uart)

set(FIRMWARE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../firmware)

target_include_directories(app PRIVATE ${FIRMWARE_DIR}/include)
target_sources(app PRIVATE
  src/main.c
  ${FIRMWARE_DIR}/src/packet.c
  ${FIRMWARE_DIR}/src/transport.c
)
if(CONFIG_STAGE3_CENTRAL AND NOT CONFIG_STAGE3_PERIPHERAL)
  target_sources(app PRIVATE src/central.c)
elseif(CONFIG_STAGE3_PERIPHERAL AND NOT CONFIG_STAGE3_CENTRAL)
  target_sources(app PRIVATE src/peripheral.c)
else()
  message(FATAL_ERROR
    "Pick one role: add -DEXTRA_CONF_FILE=central.conf or "
    "-DEXTRA_CONF_FILE=peripheral.conf to the build command.")
endif()
