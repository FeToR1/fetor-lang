add_library(fetor_types STATIC src/type.cpp)
target_include_directories(fetor_types PUBLIC "${FETOR_PUBLIC_INCLUDE_DIR}")
fetor_warnings(fetor_types)
