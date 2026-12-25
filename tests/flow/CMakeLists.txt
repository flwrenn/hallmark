add_executable(test_flow test_flow.c)
target_link_libraries(test_flow PRIVATE unity hallmark_algorithms)

add_test(NAME flow COMMAND $<TARGET_FILE:test_flow>)
