cmake_minimum_required(VERSION 3.24)

# Let editor analyzers use the same compiler, include paths and flags as the build.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

project(FETOR LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(FETOR_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(FETOR_LIBFUZZER "Build a Clang libFuzzer parser target" OFF)

if(FETOR_SANITIZERS)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()

if(MSVC)
    set(FETOR_WARNING_FLAGS /W4)
elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    set(FETOR_WARNING_FLAGS -Wall -Wextra -Wpedantic)
endif()

function(fetor_warnings target)
    target_compile_options(${target} PRIVATE ${FETOR_WARNING_FLAGS})
endfunction()

add_subdirectory(lib)
add_subdirectory(bin)

include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
elseif(FETOR_LIBFUZZER)
    message(FATAL_ERROR "FETOR_LIBFUZZER requires BUILD_TESTING")
endif()
