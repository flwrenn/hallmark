# The fake scan is not an algorithm module, so it is built into this suite alone.
add_executable(test_fake_scan test_fake_scan.c ${FIRMWARE_SRC_DIR}/fake_scan.c)
target_link_libraries(test_fake_scan PRIVATE unity hallmark_algorithms)

add_test(NAME fake_scan COMMAND $<TARGET_FILE:test_fake_scan>)
