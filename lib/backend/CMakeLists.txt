add_library(
    fetor_backend STATIC src/assembly.cpp src/codegen.cpp src/debug.cpp
                         src/ir.cpp src/optimize.cpp src/target.cpp
)
target_include_directories(fetor_backend PUBLIC "${FETOR_PUBLIC_INCLUDE_DIR}")
target_link_libraries(fetor_backend PUBLIC fetor_types)
fetor_warnings(fetor_backend)
