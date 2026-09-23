add_library(fetor_utils STATIC src/dot.cpp)
target_include_directories(fetor_utils PUBLIC "${PROJECT_SOURCE_DIR}/include")
target_link_libraries(fetor_utils PUBLIC fetor_frontend)
