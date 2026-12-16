add_library(
    fetor_inspector STATIC
    src/child_process.cpp
    src/console.cpp
    src/debug_info.cpp
    src/machine.cpp
    src/mi.cpp
    src/mi_symbols.cpp
    src/session.cpp
    src/source_debugger.cpp
    src/values.cpp
)
target_include_directories(
    fetor_inspector
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src"
    PRIVATE "${FETOR_PUBLIC_INCLUDE_DIR}"
)
fetor_warnings(fetor_inspector)
