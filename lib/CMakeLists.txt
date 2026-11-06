set(FETOR_PUBLIC_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/include")

add_subdirectory(frontend)
add_subdirectory(dot)

add_library(fetor_analysis STATIC analysis/cfg.cpp analysis/ops.cpp analysis/calls.cpp analysis/types.cpp analysis/initialization.cpp)
target_include_directories(fetor_analysis PUBLIC "${FETOR_PUBLIC_INCLUDE_DIR}")

add_library(fetor_backend STATIC
    backend/codegen.cpp
    backend/ir.cpp
    backend/optimize.cpp
    backend/target.cpp
    backend/assembly.cpp
    backend/debug.cpp
)
target_include_directories(fetor_backend PUBLIC "${FETOR_PUBLIC_INCLUDE_DIR}")

add_library(fetor_inspector STATIC
    inspector/mi.cpp
    inspector/debug_info.cpp
    inspector/machine.cpp
    inspector/source_debugger.cpp
    inspector/values.cpp
    inspector/child_process.cpp
    inspector/session.cpp
    inspector/console.cpp
    inspector/ide.cpp
)
target_include_directories(fetor_inspector PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/inspector")
find_package(Threads REQUIRED)
target_link_libraries(fetor_inspector PUBLIC Threads::Threads)
