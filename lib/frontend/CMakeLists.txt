set(FETOR_GEN_DIR "${CMAKE_CURRENT_SOURCE_DIR}/gen")
set(FETOR_GEN_SOURCES "${FETOR_GEN_DIR}/FETORLexer.cpp"
                      "${FETOR_GEN_DIR}/FETORParser.cpp"
)

if(NOT EXISTS "${FETOR_GEN_DIR}/FETORParser.cpp")
    message(
        FATAL_ERROR
            "Generated parser is missing. Run 'make gen' before configuring CMake."
    )
endif()

include(FetchContent)

# Keep this version in sync with ANTLR_VERSION in Makefile.
set(ANTLR_BUILD_CPP_TESTS
    OFF
    CACHE BOOL "" FORCE
)
set(ANTLR_BUILD_SHARED
    OFF
    CACHE BOOL "" FORCE
)
set(ANTLR_BUILD_STATIC
    ON
    CACHE BOOL "" FORCE
)
set(WITH_DEMO
    OFF
    CACHE BOOL "" FORCE
)
set(ANTLR4_INSTALL
    OFF
    CACHE BOOL "" FORCE
)

FetchContent_Declare(
    antlr4
    GIT_REPOSITORY https://github.com/antlr/antlr4.git
    GIT_TAG 4.13.2
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR runtime/Cpp
)
FetchContent_MakeAvailable(antlr4)

set_source_files_properties(
    src/parse.cpp src/tree_builder.cpp PROPERTIES COMPILE_OPTIONS "${FETOR_WARNING_FLAGS}"
)

function(add_fetor_frontend target)
    add_library(${target} STATIC ${FETOR_GEN_SOURCES} src/parse.cpp src/tree_builder.cpp)
    target_include_directories(
        ${target}
        PUBLIC "${FETOR_PUBLIC_INCLUDE_DIR}"
        PRIVATE "${FETOR_GEN_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/src"
    )
    target_link_libraries(${target} PUBLIC fetor_types PRIVATE antlr4_static)
    target_include_directories(
        ${target} SYSTEM PRIVATE "$<TARGET_PROPERTY:antlr4_static,INTERFACE_INCLUDE_DIRECTORIES>"
    )
endfunction()

add_fetor_frontend(fetor_frontend)
if(FETOR_LIBFUZZER)
    add_fetor_frontend(fetor_frontend_fuzz)
    target_compile_options(fetor_frontend_fuzz PRIVATE -fsanitize=fuzzer-no-link)
endif()
