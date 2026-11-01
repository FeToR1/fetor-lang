cmake_minimum_required(VERSION 3.24)

# Let editor analyzers use the same compiler, include paths and flags as the build.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

project(FETOR LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_subdirectory(lib)
add_subdirectory(bin)

include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
