add_library(fetor_utils STATIC src/dot.cpp)
target_include_directories(fetor_utils PUBLIC "${FETOR_PUBLIC_INCLUDE_DIR}")
target_link_libraries(fetor_utils PUBLIC fetor_frontend)
