cmake_minimum_required(VERSION 3.16)
project(nz-ui-bridge LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

option(NZ_UI_HAS_WEBVIEW "Link real platform WebView (requires OS SDKs)" OFF)

add_library(nz_ui_bridge STATIC
    src/nz_ui_common.c
)
target_include_directories(nz_ui_bridge PUBLIC include)
target_compile_definitions(nz_ui_bridge PUBLIC NZ_ENABLE_UI=1)

if(NZ_UI_HAS_WEBVIEW)
    target_compile_definitions(nz_ui_bridge PUBLIC NZ_UI_HAS_WEBVIEW=1)
    if(WIN32)
        target_sources(nz_ui_bridge PRIVATE platform/windows/webview2_host.c)
        # User must supply WebView2 SDK paths / link WebView2Loader.dll.lib
        message(STATUS "NZ UI: Windows WebView2 host enabled (link WebView2Loader)")
    elseif(APPLE)
        enable_language(OBJC)
        target_sources(nz_ui_bridge PRIVATE platform/macos/wkwebview_host.m)
        target_link_libraries(nz_ui_bridge PUBLIC "-framework WebKit" "-framework Cocoa")
        message(STATUS "NZ UI: macOS WKWebView host enabled")
    elseif(UNIX)
        target_sources(nz_ui_bridge PRIVATE platform/linux/webkitgtk_host.c)
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(WEBKIT2 REQUIRED webkit2gtk-4.1)
        target_include_directories(nz_ui_bridge PRIVATE ${WEBKIT2_INCLUDE_DIRS})
        target_link_libraries(nz_ui_bridge PUBLIC ${WEBKIT2_LIBRARIES})
        message(STATUS "NZ UI: Linux WebKitGTK host enabled")
    endif()
else()
    message(STATUS "NZ UI: bridge built in stub/fallback mode (no OS WebView)")
endif()

# Embed core SDK assets as C arrays at build time (no Python).
# A simple host tool or xxd-style generation can be added later;
# for now the JS/CSS are expected to be registered at runtime or
# via a generated header produced by scripts/embed_assets.sh.
