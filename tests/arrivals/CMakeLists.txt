add_executable(test_arrivals test_arrivals.c)
target_link_libraries(test_arrivals PRIVATE unity hallmark_algorithms)

add_test(NAME arrivals COMMAND $<TARGET_FILE:test_arrivals>)
