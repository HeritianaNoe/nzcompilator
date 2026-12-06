cmake_minimum_required(VERSION 3.16)
project(nz-compiler VERSION 0.5.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# LLVM 18
set(LLVM_INCLUDE_DIR /usr/lib/llvm-18/include)
set(LLVM_LIB_DIR /usr/lib/llvm-18/lib)
include_directories(${LLVM_INCLUDE_DIR})
link_directories(${LLVM_LIB_DIR})
add_definitions(-D_GNU_SOURCE -D__STDC_CONSTANT_MACROS -D__STDC_FORMAT_MACROS -D__STDC_LIMIT_MACROS)

# Runtime (C)
add_library(nz_runtime STATIC runtime/nz_runtime.c)
target_include_directories(nz_runtime PUBLIC runtime)

# Core compiler library
add_library(nz_core
    src/Token.cpp
    src/Lexer.cpp
    src/Parser.cpp
    src/Symbol.cpp
    src/SemanticAnalyzer.cpp
    src/Codegen.cpp
)
target_include_directories(nz_core PUBLIC include)
target_link_libraries(nz_core PUBLIC LLVM-18)
target_compile_options(nz_core PRIVATE -fno-rtti)

# Driver
add_executable(nzc tools/nzc.cpp)
target_link_libraries(nzc PRIVATE nz_core)
target_compile_options(nzc PRIVATE -fno-rtti)

# Tests
enable_testing()

add_executable(test_lexer tests/test_lexer.cpp)
target_link_libraries(test_lexer PRIVATE nz_core)
add_test(NAME lexer_unit_test COMMAND test_lexer)

add_executable(test_parser tests/test_parser.cpp)
target_link_libraries(test_parser PRIVATE nz_core)
add_test(NAME parser_unit_test COMMAND test_parser)

add_executable(test_semantic tests/test_semantic.cpp)
target_link_libraries(test_semantic PRIVATE nz_core)
add_test(NAME semantic_unit_test COMMAND test_semantic)

add_executable(test_codegen tests/test_codegen.cpp)
target_link_libraries(test_codegen PRIVATE nz_core)
add_test(NAME codegen_unit_test COMMAND test_codegen)

install(TARGETS nz_core nz_runtime nzc
    ARCHIVE DESTINATION lib
    LIBRARY DESTINATION lib
    RUNTIME DESTINATION bin)
install(DIRECTORY include/ DESTINATION include)
install(FILES runtime/nz_runtime.h DESTINATION include)
