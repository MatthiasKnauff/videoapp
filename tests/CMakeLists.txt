add_executable(test_core test_core.cpp)
target_link_libraries(test_core PRIVATE vacore Qt6::Test)
target_compile_definitions(test_core PRIVATE VA_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures" VA_SAMPLES="${VA_SAMPLES}")
add_test(NAME core COMMAND test_core)
