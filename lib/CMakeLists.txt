set(FETOR_PUBLIC_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/include")

add_subdirectory(frontend)
add_subdirectory(utils)

add_library(fetor_analysis STATIC analysis/cfg.cpp analysis/ops.cpp analysis/calls.cpp analysis/types.cpp analysis/initialization.cpp)
target_include_directories(fetor_analysis PUBLIC "${FETOR_PUBLIC_INCLUDE_DIR}")
