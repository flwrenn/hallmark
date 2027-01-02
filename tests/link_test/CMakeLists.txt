add_executable(test_link_test test_link_test.c)
target_link_libraries(test_link_test PRIVATE unity hallmark_algorithms)

add_test(NAME link_test COMMAND $<TARGET_FILE:test_link_test>)
