add_library(fetor_dot STATIC src/dot.cpp)
target_include_directories(fetor_dot PUBLIC "${FETOR_PUBLIC_INCLUDE_DIR}")
target_link_libraries(fetor_dot PUBLIC fetor_types)
fetor_warnings(fetor_dot)
