# NZ → NexusNative migration report

## Shared runtime changes

- NexusNative is built as a shared library: `NexusNative.dll` (Windows), `libNexusNative.so` (Linux), or `libNexusNative.dylib` (macOS).
- The C ABI functions are explicitly exported and intended to be the stable NZ/native boundary.
- With `NZ_ENABLE_NEXUSNATIVE=ON`, CMake builds NexusNative before `nzc` and provides its build output directory to the compiler driver.
- `nzc` locates the platform shared library, compiles `runtime/nz_nexusnative_loader.c` into generated applications, and copies the library beside each generated executable.
- The loader attempts to load the sibling shared library automatically when the NZ executable starts.
- The old `sdk/` and `bridge/` were removed; `lib/nz/ui.nz` no longer launches Edge/Chrome/Chromium.

## Verification

- Isolated shared-library build passed with GCC 14.2 and CMake 3.31.6.
- The exported C ABI symbols were checked in the Linux `.so`.
- `nexusnative_core_test` passed (1/1).
- The Linux loader C source compiled successfully with Clang.
- Full root NZ compiler build could not be verified in this environment because LLVM 18 development files are unavailable.

## Platform verification limitations

- The source-level `extern` C FFI and integer-handle ABI are implemented; the sample is `examples/ui/nexusnative_ffi.nz`.
- Platform backend source files now exist for WebView2, WebKitGTK 4.1, and WKWebView, and CMake selects the backend when its SDK is available.
- This Linux build host does not have WebKitGTK 4.1 development files, so the runtime was built with the explicit unavailable backend. Windows and macOS backends cannot be built or runtime-tested from this Linux host.
- The full NZ compiler build still requires LLVM 18 development files, unavailable in this environment. Therefore the `.nz` FFI sample has been parser-checked but not fully linked and run here.
- Native dialogs, filesystem integration, and JavaScript Promise response routing remain future work.

## Direct NZ native FFI

The compiler accepts top-level native declarations using this grammar: `extern <return-type> <symbol>(<typed parameters>);`. The declaration is emitted as an external LLVM symbol with its exact C name (no NZ mangling). The stable NexusNative integer-handle API uses `int64_t` for opaque handles and integer dimensions because NZ `int` is 64-bit. See `examples/ui/nexusnative_ffi.nz`.

When `nzc` is built with `NZ_ENABLE_NEXUSNATIVE=ON`, it links the adjacent NexusNative library automatically and deploys the shared runtime beside the generated executable. For a separately installed runtime, use `--link <library-or-import-library>`. Windows links the import library and deploys `NexusNative.dll`; Linux/macOS link their shared library and set an executable-relative runtime search path.

## Platform WebView implementations

- Linux: WebKitGTK 4.1 backend is selected automatically when `webkit2gtk-4.1` development files are installed.
- Windows: WebView2 backend is selected when `WebView2.h` and the WebView2 loader library are found (set `WEBVIEW2_SDK_DIR` if needed).
- macOS: WKWebView backend is selected and links Cocoa + WebKit frameworks.
- If the platform SDK is missing, the shared library still builds with an explicit unavailable backend; `nexus_webview_available()` returns 0 and window creation does not claim success.

Only the backend available on the build host can be compiled and runtime-tested there. Cross-platform source files require their respective platform SDKs.
