add_executable(test_boot_report test_boot_report.c)
target_link_libraries(test_boot_report PRIVATE unity hallmark_algorithms)

add_test(NAME boot_report COMMAND $<TARGET_FILE:test_boot_report>)
