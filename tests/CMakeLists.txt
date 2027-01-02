cmake_minimum_required(VERSION 3.20)
project(hallmark_tests C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

# -------------------------------------------------------------------
# Unity test framework (embedded C standard)
# -------------------------------------------------------------------
# After the initial clone, skip network access on reconfigure.
# For fully offline or vendored builds, configure with:
#   -DFETCHCONTENT_SOURCE_DIR_UNITY=/path/to/unity
include(FetchContent)
set(FETCHCONTENT_UPDATES_DISCONNECTED_UNITY ON)
FetchContent_Declare(
    unity
    GIT_REPOSITORY https://github.com/ThrowTheSwitch/Unity.git
    GIT_TAG        cbcd08fa7de711053a3deec6339ee89cad5d2697 # v2.6.1
)
FetchContent_MakeAvailable(unity)

# -------------------------------------------------------------------
# Shared algorithm library -- pure C, no RTOS dependencies
# -------------------------------------------------------------------
set(FIRMWARE_SRC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../firmware/src)
set(FIRMWARE_INC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../firmware/include)

# Algorithm sources -- list new modules here explicitly
set(ALGO_SOURCES
    ${FIRMWARE_SRC_DIR}/rapid_trigger.c
    ${FIRMWARE_SRC_DIR}/home_row_mod.c
    ${FIRMWARE_SRC_DIR}/socd.c
    ${FIRMWARE_SRC_DIR}/keymap_config.c
    ${FIRMWARE_SRC_DIR}/keymap.c
    ${FIRMWARE_SRC_DIR}/packet.c
    ${FIRMWARE_SRC_DIR}/calibration.c
    ${FIRMWARE_SRC_DIR}/he_scan.c
    ${FIRMWARE_SRC_DIR}/power.c
    ${FIRMWARE_SRC_DIR}/boot_report.c
    ${FIRMWARE_SRC_DIR}/consumer_report.c
    ${FIRMWARE_SRC_DIR}/pipeline.c
    ${FIRMWARE_SRC_DIR}/merge.c
    ${FIRMWARE_SRC_DIR}/handoff.c
    ${FIRMWARE_SRC_DIR}/flow.c
    ${FIRMWARE_SRC_DIR}/arrivals.c
    ${FIRMWARE_SRC_DIR}/link_test.c
)

if(ALGO_SOURCES)
    add_library(hallmark_algorithms STATIC ${ALGO_SOURCES})
    target_include_directories(hallmark_algorithms PUBLIC ${FIRMWARE_INC_DIR})
else()
    # No algorithm sources yet -- create an interface-only target
    add_library(hallmark_algorithms INTERFACE)
    target_include_directories(hallmark_algorithms INTERFACE ${FIRMWARE_INC_DIR})
endif()

# -------------------------------------------------------------------
# Test suites
# -------------------------------------------------------------------
enable_testing()

add_subdirectory(smoke)
add_subdirectory(rapid_trigger)
add_subdirectory(home_row_mod)
add_subdirectory(socd)
add_subdirectory(keymap_config)
add_subdirectory(keymap)
add_subdirectory(packet)
add_subdirectory(calibration)
add_subdirectory(stage3_pattern)
add_subdirectory(he_scan)
add_subdirectory(power)
add_subdirectory(boot_report)
add_subdirectory(consumer_report)
add_subdirectory(pipeline)
add_subdirectory(merge)
add_subdirectory(handoff)
add_subdirectory(flow)
add_subdirectory(arrivals)
add_subdirectory(link_test)
add_subdirectory(halves)
add_subdirectory(fake_scan)

set(STAGE6_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../prototyping/stage6-llpm)
foreach(module channels window)
    add_executable(test_stage6_${module}
        ${STAGE6_DIR}/src/${module}.c ${STAGE6_DIR}/test_${module}.c)
    target_include_directories(test_stage6_${module} PRIVATE ${STAGE6_DIR}/src)
    add_test(NAME stage6_${module} COMMAND test_stage6_${module})
endforeach()

# stage4.py compiles the firmware modules it replays through, so these tests need no target.
find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter)
add_test(NAME stage4_replay COMMAND ${Python3_EXECUTABLE} -m unittest discover
    -s ${CMAKE_CURRENT_SOURCE_DIR}/../prototyping/stage4-replay)

add_test(NAME link_test_script COMMAND ${Python3_EXECUTABLE} -m unittest discover
    -s ${CMAKE_CURRENT_SOURCE_DIR}/../prototyping/link-test)
