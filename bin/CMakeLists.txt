add_executable(fetor main.cpp)
fetor_warnings(fetor)
target_link_libraries(
    fetor PRIVATE fetor_frontend fetor_analysis fetor_dot fetor_backend
)

add_executable(fetor-inspect inspect.cpp)
fetor_warnings(fetor-inspect)
target_link_libraries(fetor-inspect PRIVATE fetor_inspector)
target_compile_definitions(
    fetor-inspect
    PRIVATE FETOR_BRIDGE_PATH="${PROJECT_SOURCE_DIR}/.vscode/vm.py"
)
