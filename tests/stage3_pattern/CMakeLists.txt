add_executable(test_stage3_pattern test_stage3_pattern.c)
target_include_directories(test_stage3_pattern PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../prototyping/stage3-uart/src)
target_link_libraries(test_stage3_pattern PRIVATE unity hallmark_algorithms)

add_test(NAME stage3_pattern COMMAND $<TARGET_FILE:test_stage3_pattern>)
