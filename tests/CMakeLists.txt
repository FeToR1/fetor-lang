add_executable(frontend_types_test frontend_types.cpp)
target_link_libraries(frontend_types_test PRIVATE fetor_frontend)
add_test(NAME frontend_types COMMAND frontend_types_test)

add_executable(results_test results.cpp)
target_link_libraries(results_test PRIVATE fetor_frontend fetor_analysis fetor_dot)
add_test(NAME results COMMAND results_test)

add_executable(return_paths_test return_paths.cpp)
target_link_libraries(return_paths_test PRIVATE fetor_frontend fetor_analysis)
add_test(NAME return_paths COMMAND return_paths_test)

add_executable(type_analysis_test type_analysis.cpp)
target_link_libraries(type_analysis_test PRIVATE fetor_frontend fetor_analysis)
add_test(NAME type_analysis COMMAND type_analysis_test)

add_executable(scopes_test scopes.cpp)
target_link_libraries(scopes_test PRIVATE fetor_frontend fetor_analysis)
add_test(NAME scopes COMMAND scopes_test)

add_executable(initialization_test initialization.cpp)
target_include_directories(initialization_test PRIVATE "${PROJECT_SOURCE_DIR}/lib/analysis")
target_link_libraries(initialization_test PRIVATE fetor_frontend fetor_analysis)
add_test(NAME initialization COMMAND initialization_test)

add_executable(codegen_test codegen.cpp)
target_link_libraries(codegen_test PRIVATE fetor_frontend fetor_analysis fetor_backend)
add_test(NAME codegen COMMAND codegen_test)

add_executable(optimizer_test optimizer.cpp)
target_link_libraries(optimizer_test PRIVATE fetor_frontend fetor_analysis fetor_backend)
add_test(NAME optimizer COMMAND optimizer_test)

add_executable(debug_info_test debug_info.cpp)
target_link_libraries(debug_info_test PRIVATE fetor_frontend fetor_analysis fetor_backend)
add_test(NAME debug_info COMMAND debug_info_test)

add_executable(debug_section_test debug_section.cpp)
target_link_libraries(debug_section_test PRIVATE fetor_frontend fetor_analysis fetor_backend fetor_inspector)
add_test(NAME debug_section COMMAND debug_section_test)

add_executable(inspector_test inspector.cpp)
target_link_libraries(inspector_test PRIVATE fetor_inspector)
add_test(NAME inspector COMMAND inspector_test)
set_tests_properties(inspector PROPERTIES TIMEOUT 20)

add_executable(binary_info_test binary_info.cpp)
target_link_libraries(binary_info_test PRIVATE fetor_inspector)
add_test(NAME binary_info COMMAND binary_info_test)

add_executable(source_inspector_test source_inspector.cpp)
target_link_libraries(source_inspector_test PRIVATE fetor_inspector)
target_compile_definitions(source_inspector_test PRIVATE FETOR_TEST_ROOT="${PROJECT_SOURCE_DIR}")
add_test(NAME source_inspector COMMAND source_inspector_test)
set_tests_properties(source_inspector PROPERTIES TIMEOUT 20)

find_program(FETOR_NODE_EXECUTABLE node)
if(FETOR_NODE_EXECUTABLE)
    add_test(NAME vscode_debug COMMAND "${FETOR_NODE_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/vscode_debug.js" "$<TARGET_FILE:source_inspector_test>")
    set_tests_properties(vscode_debug PROPERTIES TIMEOUT 30)
endif()
