# NexusNative inside NZ

NexusNative is a shared runtime: `NexusNative.dll` on Windows, `libNexusNative.so` on Linux, and `libNexusNative.dylib` on macOS. The C ABI is the stable boundary for NZ native calls.

## Direct NZ FFI

The default NZ recursive-descent frontend supports top-level native C declarations. (The optional experimental ANTLR frontend still needs matching grammar/AST support before it can parse `extern` declarations.) Example:

```nz
extern int nexus_webview_available();
extern int nexus_app_create_handle();
extern int nexus_window_create_handle(int app, string title, int width, int height, string html, string url);
extern void nexus_window_show_handle(int window);
extern int nexus_app_run_handle(int app);
```

`extern` declarations preserve the exact native symbol name and use C linkage; normal NZ functions keep their existing internal linkage and name mangling. NexusNative provides an integer-handle ABI (`int64_t`) so opaque native objects can be held in NZ `int` values without exposing C++ object layout. String parameters are UTF-8 C strings.

See `examples/ui/nexusnative_ffi.nz` for a complete example. When `nzc` is built with `NZ_ENABLE_NEXUSNATIVE=ON`, it links the adjacent NexusNative library automatically and copies the runtime beside generated applications. For a separately installed library, pass `--link <native-library>`; Linux and macOS builds receive an executable-relative runtime search path. Windows builds use the import library for linking and deploy `NexusNative.dll` beside the NZ executable.

## Native WebView backends

- **Windows:** WebView2 host (`platform_windows_webview2.cpp`), selected when `WebView2.h` and the WebView2 loader library are found. Set `WEBVIEW2_SDK_DIR` if the SDK is installed outside standard paths.
- **Linux:** WebKitGTK 4.1 host (`platform_linux_webkit.cpp`), selected when `webkit2gtk-4.1` development files are available through pkg-config.
- **macOS:** WKWebView host (`platform_macos_wkwebview.mm`), linked with Cocoa and WebKit frameworks.

CMake falls back to an explicit unavailable backend if the SDK for the build host is missing. `nexus_webview_available()` reports whether a backend was compiled in, and window creation returns a null handle when native initialization fails. The platform-specific backend can only be compiled and runtime-tested on its respective OS with its SDK installed.

## Build and verification

```sh
cmake -S nexusnative -B build-nexusnative -DCMAKE_BUILD_TYPE=Release
cmake --build build-nexusnative -j2
ctest --test-dir build-nexusnative --output-on-failure
```

In the current Linux environment the shared library and C ABI build and the core test passes. WebKitGTK 4.1 development files are not installed here, so this build uses the explicit unavailable backend. The full NZ compiler also requires LLVM 18 development files; they are not installed in this environment, so a complete `.nz` → executable FFI run could not be verified here.
