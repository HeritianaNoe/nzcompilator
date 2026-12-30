cmake_minimum_required(VERSION 3.20)
project(NZNative LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_OBJCXX_STANDARD 20)
set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
option(NZ_NATIVE_ENABLE_WEBVIEW "Enable OS-native WebView backend when its SDK is available" ON)
set(NATIVE_PLATFORM_SOURCE src/platform_stub.cpp)
set(NATIVE_PLATFORM_LIBS "")
set(NATIVE_PLATFORM_INCLUDES "")
if(NZ_NATIVE_ENABLE_WEBVIEW)
  if(WIN32)
    find_path(WEBVIEW2_INCLUDE_DIR WebView2.h HINTS "$ENV{WEBVIEW2_SDK_DIR}/build/native/include")
    find_library(WEBVIEW2_LOADER_LIBRARY NAMES WebView2LoaderStatic WebView2Loader
      HINTS "$ENV{WEBVIEW2_SDK_DIR}/build/native/x64" "$ENV{WEBVIEW2_SDK_DIR}/build/native/x86" "$ENV{WEBVIEW2_SDK_DIR}/build/native/arm64")
    if(WEBVIEW2_INCLUDE_DIR AND WEBVIEW2_LOADER_LIBRARY)
      set(NATIVE_PLATFORM_SOURCE src/platform_windows_webview2.cpp)
      set(NATIVE_PLATFORM_LIBS ${WEBVIEW2_LOADER_LIBRARY} ole32 shlwapi version advapi32 shell32 user32)
      set(NATIVE_PLATFORM_INCLUDES ${WEBVIEW2_INCLUDE_DIR})
    else()
      message(WARNING "WebView2 SDK not found: building NZNative without a Windows WebView backend")
    endif()
  elseif(APPLE)
    enable_language(OBJCXX)
    set(NATIVE_PLATFORM_SOURCE src/platform_macos_wkwebview.mm)
    set(NATIVE_PLATFORM_LIBS "-framework Cocoa" "-framework WebKit")
  elseif(UNIX)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
      pkg_check_modules(WEBKIT2 QUIET IMPORTED_TARGET webkit2gtk-4.1)
      if(WEBKIT2_FOUND)
        set(NATIVE_PLATFORM_SOURCE src/platform_linux_webkit.cpp)
        set(NATIVE_PLATFORM_LIBS PkgConfig::WEBKIT2)
      else()
        message(WARNING "WebKitGTK 4.1 not found: building NZNative without a Linux WebView backend")
      endif()
    endif()
  endif()
endif()

# Release builds must not silently ship the "unavailable" backend.
option(NZ_NATIVE_REQUIRE_WEBVIEW "Fail if no native WebView backend can be built" OFF)
if(NZ_NATIVE_REQUIRE_WEBVIEW AND NATIVE_PLATFORM_SOURCE STREQUAL "src/platform_stub.cpp")
  message(FATAL_ERROR "No native WebView backend: set WEBVIEW2_SDK_DIR (Windows) or install webkit2gtk-4.1 (Linux)")
endif()

set(NZ_BOOTSTRAP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/bootstrap")
set(NZ_KONVA_JS "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/konva/konva.min.js")
set(NZ_WIDGETS_JS "${CMAKE_CURRENT_SOURCE_DIR}/web/nz_widgets.js")
set(NZ_PAINT_JS "${CMAKE_CURRENT_SOURCE_DIR}/web/nz_paint.js")
set(NZ_BOOTSTRAP_HEADER "${CMAKE_CURRENT_BINARY_DIR}/bootstrap_assets.h")
add_custom_command(OUTPUT "${NZ_BOOTSTRAP_HEADER}"
  COMMAND ${CMAKE_COMMAND} "-DCSS=${NZ_BOOTSTRAP_DIR}/css/bootstrap.min.css"
          "-DJS=${NZ_BOOTSTRAP_DIR}/js/bootstrap.bundle.min.js" "-DOUT=${NZ_BOOTSTRAP_HEADER}"
          "-DKONVA=${NZ_KONVA_JS}" "-DWIDGETS=${NZ_WIDGETS_JS}" "-DPAINT=${NZ_PAINT_JS}"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake"
  DEPENDS "${NZ_KONVA_JS}" "${NZ_WIDGETS_JS}" "${NZ_PAINT_JS}" "${NZ_BOOTSTRAP_DIR}/css/bootstrap.min.css" "${NZ_BOOTSTRAP_DIR}/js/bootstrap.bundle.min.js"
          "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake"
  VERBATIM)

add_library(nznative SHARED
  src/page.cpp
  "${NZ_BOOTSTRAP_HEADER}"
  src/nznative.cpp
  src/nz_compat.cpp
  ${NATIVE_PLATFORM_SOURCE}
)
target_include_directories(nznative PUBLIC include PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}" ${NATIVE_PLATFORM_INCLUDES})
target_link_libraries(nznative PRIVATE ${NATIVE_PLATFORM_LIBS})
target_compile_definitions(nznative PRIVATE NZ_NATIVE=1 NZ_NATIVE_BUILD=1)
set_target_properties(nznative PROPERTIES
  OUTPUT_NAME nz_native
  WINDOWS_EXPORT_ALL_SYMBOLS ON
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN YES
)

if(MSVC)
  target_compile_options(nznative PRIVATE /W4 /permissive- /EHsc)
else()
  target_compile_options(nznative PRIVATE -Wall -Wextra -Wpedantic)
endif()

include(GNUInstallDirs)
install(TARGETS nznative
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
  LIBRARY DESTINATION ${CMAKE_INSTALL_BINDIR}
  ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
)
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

include(CTest)
if(BUILD_TESTING)
  add_executable(nznative_core_test tests/core_test.cpp)
  target_link_libraries(nznative_core_test PRIVATE nznative)
  if(MSVC)
    target_compile_options(nznative_core_test PRIVATE /UNDEBUG)
  else()
    target_compile_options(nznative_core_test PRIVATE -UNDEBUG)
  endif()
  add_test(NAME nznative_core_test COMMAND nznative_core_test)
endif()
