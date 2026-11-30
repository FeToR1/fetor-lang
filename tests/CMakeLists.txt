function(add_fetor_test name)
    add_executable(${name}_test ${name}.cpp)
    target_link_libraries(${name}_test PRIVATE ${ARGN})
    add_test(NAME ${name} COMMAND ${name}_test)
endfunction()

set(compiler_libs fetor_frontend fetor_analysis fetor_backend)
add_fetor_test(compiler ${compiler_libs} fetor_dot)
add_fetor_test(debug_section ${compiler_libs} fetor_inspector)
add_fetor_test(inspector fetor_inspector)
add_fetor_test(source_inspector fetor_inspector)

foreach(test IN ITEMS compiler debug_section source_inspector)
    target_compile_definitions(
        ${test}_test PRIVATE FETOR_TEST_ROOT="${PROJECT_SOURCE_DIR}"
    )
endforeach()
set_tests_properties(inspector source_inspector PROPERTIES TIMEOUT 20)
