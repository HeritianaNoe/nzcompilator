cmake_minimum_required(VERSION 3.16)
project(nzzip LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

add_library(nzzip SHARED
    src/nzzip.c
)

target_include_directories(nzzip
    PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/miniz
)

target_compile_definitions(nzzip PRIVATE NZZIP_EXPORTS)

if(NOT WIN32)
    target_link_libraries(nzzip PRIVATE m)
endif()

set_target_properties(nzzip PROPERTIES
    OUTPUT_NAME "nzzip"
    C_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

install(TARGETS nzzip
    RUNTIME DESTINATION bin
    LIBRARY DESTINATION lib
    ARCHIVE DESTINATION lib
)
install(FILES include/nz/nzzip.h DESTINATION include/nz)
