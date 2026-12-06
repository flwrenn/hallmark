add_executable(test_pipeline test_pipeline.c)
target_link_libraries(test_pipeline PRIVATE unity hallmark_algorithms)

add_test(NAME pipeline COMMAND $<TARGET_FILE:test_pipeline>)
