add_executable(test_halves test_halves.c)
target_link_libraries(test_halves PRIVATE unity hallmark_algorithms)

add_test(NAME halves COMMAND $<TARGET_FILE:test_halves>)
