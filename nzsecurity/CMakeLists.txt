cmake_minimum_required(VERSION 3.16)
project(nzsecurity LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

add_library(nzsecurity SHARED
    src/nzsecurity.c
)

target_include_directories(nzsecurity
    PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/include
)

# Prefer a system / already-built libsodium.
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(SODIUM QUIET libsodium)
endif()

option(NZ_REQUIRE_SODIUM "Fail the configure step when libsodium is missing" OFF)

if(SODIUM_LIBRARY AND SODIUM_INCLUDE_DIR)
    # Explicit library (release builds pass the static one, so users need nothing installed).
    target_compile_definitions(nzsecurity PRIVATE NZSEC_HAVE_SODIUM=1)
    if(WIN32)
        target_compile_definitions(nzsecurity PRIVATE SODIUM_STATIC)
        target_link_libraries(nzsecurity PRIVATE advapi32)
    else()
        find_package(Threads REQUIRED)
        target_link_libraries(nzsecurity PRIVATE Threads::Threads)
    endif()
    target_include_directories(nzsecurity PRIVATE ${SODIUM_INCLUDE_DIR})
    target_link_libraries(nzsecurity PRIVATE ${SODIUM_LIBRARY})
    message(STATUS "nzsecurity: linking ${SODIUM_LIBRARY}")
elseif(SODIUM_FOUND)
    target_compile_definitions(nzsecurity PRIVATE NZSEC_HAVE_SODIUM=1)
    target_include_directories(nzsecurity PRIVATE ${SODIUM_INCLUDE_DIRS})
    target_link_libraries(nzsecurity PRIVATE ${SODIUM_LIBRARIES})
    message(STATUS "nzsecurity: linking system libsodium")
else()
    # Optional vendored path (user can set SODIUM_ROOT)
    if(DEFINED SODIUM_ROOT)
        target_compile_definitions(nzsecurity PRIVATE NZSEC_HAVE_SODIUM=1)
        target_include_directories(nzsecurity PRIVATE
            ${SODIUM_ROOT}/include
            ${SODIUM_ROOT}/src/libsodium/include)
        target_link_directories(nzsecurity PRIVATE ${SODIUM_ROOT}/lib ${SODIUM_ROOT}/.libs)
        target_link_libraries(nzsecurity PRIVATE sodium)
        message(STATUS "nzsecurity: linking SODIUM_ROOT=${SODIUM_ROOT}")
    elseif(NZ_REQUIRE_SODIUM)
        message(FATAL_ERROR "nzsecurity: libsodium not found")
    else()
        message(WARNING "nzsecurity: libsodium not found — library will report available()=0. "
                        "Install libsodium-dev or set -DSODIUM_ROOT=...")
    endif()
endif()

target_compile_definitions(nzsecurity PRIVATE NZSECURITY_EXPORTS)

if(WIN32)
    # nothing extra
else()
    target_link_libraries(nzsecurity PRIVATE m)
endif()

set_target_properties(nzsecurity PROPERTIES
    OUTPUT_NAME "nzsecurity"
    C_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

install(TARGETS nzsecurity
    RUNTIME DESTINATION bin
    LIBRARY DESTINATION lib
    ARCHIVE DESTINATION lib
)
install(FILES include/nz/nzsecurity.h DESTINATION include/nz)
