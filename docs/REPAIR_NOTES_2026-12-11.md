# NZ compiler repair notes — 2026-12-11

## Changes in this repair package

- Generic free-function type inference now recursively inspects parameter shapes. It can infer `T` from `T`, `T[]`, and nested generic parameters such as `List<T>` rather than treating every top-level argument as a separate type parameter.
- Inconsistent or uninferable generic type parameters now produce a code-generation diagnostic instead of silently substituting `int`.
- Added a regression case for `first<T>(List<T>)` to `tests/test_generics.cpp`.
- Registered `test_generics` in CTest so it is built and run with the other compiler tests.
- Hardened POSIX child-process status decoding in the `-run` driver path. `WTERMSIG` is now used only when the child was actually terminated by a signal, and a failed `system()` call returns 127.

## Validation limitation

The supplied CI logs show:
- Linux and both macOS runners terminate with exit code 139 while processing `examples/class/main.nz` with `-run`.
- Windows stops when compiling `examples/collections/main.nz`.

The repair container does not contain LLVM development headers, `LLVMConfig.cmake`, or `llvm-config`, so the LLVM-dependent compiler and CTest suite cannot be built here. The changes above are source-level repairs and test registration; they are **not claimed as a successful cross-platform build**. The class-path segmentation fault still requires a full LLVM-enabled run and debugger/ASan trace to isolate safely.
