cmake_minimum_required(VERSION 3.16)
project(nzaudio LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

add_library(nzaudio SHARED
    src/nzaudio.c
)

target_include_directories(nzaudio
    PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/stb
            ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/miniaudio
)

target_compile_definitions(nzaudio PRIVATE NZAUDIO_EXPORTS)

# Platform audio backends used by miniaudio
if(WIN32)
    target_link_libraries(nzaudio PRIVATE ole32 winmm)
elseif(APPLE)
    target_link_libraries(nzaudio PRIVATE "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
else()
    # Linux: try ALSA / Pulse; miniaudio falls back gracefully
    find_library(ALSA_LIB asound)
    if(ALSA_LIB)
        target_link_libraries(nzaudio PRIVATE ${ALSA_LIB})
    endif()
    target_link_libraries(nzaudio PRIVATE m pthread dl)
endif()

set_target_properties(nzaudio PROPERTIES
    OUTPUT_NAME "nzaudio"
    C_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

install(TARGETS nzaudio
    RUNTIME DESTINATION bin
    LIBRARY DESTINATION lib
    ARCHIVE DESTINATION lib
)
install(FILES include/nz/nzaudio.h DESTINATION include/nz)
