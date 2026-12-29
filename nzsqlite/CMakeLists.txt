cmake_minimum_required(VERSION 3.16)
project(nzsqlite LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

add_library(nzsqlite SHARED
    src/nzsqlite.c
    ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/sqlite/sqlite3.c
)

target_include_directories(nzsqlite
    PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/sqlite
)

target_compile_definitions(nzsqlite PRIVATE
    NZSQLITE_EXPORTS
    SQLITE_THREADSAFE=1
    SQLITE_OMIT_LOAD_EXTENSION
    SQLITE_DEFAULT_FOREIGN_KEYS=1
)

# Silence common SQLite amalgamation warnings on some compilers
if(NOT MSVC)
    target_compile_options(nzsqlite PRIVATE -Wno-unused-parameter -Wno-unused-variable)
endif()

if(WIN32)
    # no extra system libs required for basic SQLite
elseif(APPLE)
    # nothing special
else()
    target_link_libraries(nzsqlite PRIVATE m pthread dl)
endif()

set_target_properties(nzsqlite PROPERTIES
    OUTPUT_NAME "nzsqlite"
    C_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

install(TARGETS nzsqlite
    RUNTIME DESTINATION bin
    LIBRARY DESTINATION lib
    ARCHIVE DESTINATION lib
)
install(FILES include/nz/nzsqlite.h DESTINATION include/nz)
