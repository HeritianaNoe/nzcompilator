cmake_minimum_required(VERSION 3.16)
project(nzc C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)

find_package(LLVM REQUIRED CONFIG)
message(STATUS "Found LLVM ${LLVM_PACKAGE_VERSION}")

include_directories(${LLVM_INCLUDE_DIRS})
add_definitions(${LLVM_DEFINITIONS})

add_executable(nzc
    main.c
    nz_lexer.c
    nz_ast.c
    nz_parser.c
    nz_sema.c
    nz_codegen.c
)

llvm_map_components_to_libnames(llvm_libs core bitwriter analysis)
target_link_libraries(nzc ${llvm_libs})

add_library(nz_runtime STATIC nz_runtime.c)