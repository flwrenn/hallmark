add_executable(test_handoff test_handoff.c)
target_link_libraries(test_handoff PRIVATE unity hallmark_algorithms)

add_test(NAME handoff COMMAND $<TARGET_FILE:test_handoff>)
