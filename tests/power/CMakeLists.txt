add_executable(test_power test_power.c)
target_link_libraries(test_power PRIVATE unity hallmark_algorithms)

add_test(NAME power COMMAND $<TARGET_FILE:test_power>)
