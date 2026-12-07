add_executable(test_consumer_report test_consumer_report.c)
target_link_libraries(test_consumer_report PRIVATE unity hallmark_algorithms)

add_test(NAME consumer_report COMMAND $<TARGET_FILE:test_consumer_report>)
