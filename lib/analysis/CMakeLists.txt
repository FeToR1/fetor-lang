add_library(
    fetor_analysis STATIC src/ast_validation.cpp src/calls.cpp src/classes.cpp src/cfg.cpp src/initialization.cpp
                          src/ops.cpp src/types.cpp
)
target_include_directories(fetor_analysis PUBLIC "${FETOR_PUBLIC_INCLUDE_DIR}")
target_link_libraries(fetor_analysis PUBLIC fetor_types)
fetor_warnings(fetor_analysis)
