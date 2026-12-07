add_executable(test_merge test_merge.c)
target_link_libraries(test_merge PRIVATE unity hallmark_algorithms)

add_test(NAME merge COMMAND $<TARGET_FILE:test_merge>)
