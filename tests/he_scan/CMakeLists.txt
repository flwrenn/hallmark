add_executable(test_he_scan test_he_scan.c)
target_link_libraries(test_he_scan PRIVATE unity hallmark_algorithms)

add_test(NAME he_scan COMMAND $<TARGET_FILE:test_he_scan>)
