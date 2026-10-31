add_executable(fetor main.cpp)
target_link_libraries(fetor PRIVATE fetor_frontend fetor_analysis fetor_dot fetor_backend)
