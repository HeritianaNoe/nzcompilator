# NZ Compiler – correction report

## Changes applied (this iteration)

### 1. macOS arm64 abort: "Cannot allocate executable pages"

**Root cause:** Boehm GC (`bdwgc`) defaults to `GC_pages_executable = TRUE`, so `mmap` requests `PROT_EXEC`. On modern macOS (especially Apple Silicon with hardened runtime) allocating RWX pages fails → process aborts with `Abort trap: 6` and the message `Cannot allocate executable pages`.

**Why it is safe to disable:** NZ programs are AOT-compiled by `nzc` (LLVM → native object → link). The GC heap is only used for ordinary data (objects, arrays, strings). No JIT or runtime code generation occurs.

**Fix:**
- `CMakeLists.txt`: add compile definition `NO_EXECUTE_PERMISSION` when building `nz_runtime_gc`.
- `runtime/nz_runtime.c`: call `GC_set_pages_executable(0)` immediately before `GC_INIT()` as a second line of defence.

### 2. Previous fixes already present in this tree

- `runtime/nz_runtime.c`: memory leak fixed in `nz_str_array_set` (previous string freed after replacement; self-aliasing safe).
- Capacity-overflow guards on integer / string array growth.
- `tests/test_runtime.c`: checks for string-array replacement and self-aliasing.
- `tests/e2e_examples.sh`: stderr is now captured and printed on failure (previously discarded, hiding the macOS diagnostic).

## Verification notes

- Linux unit tests and example runs were already green in the supplied CI logs.
- macOS x64 (Intel) package step succeeded in the logs; the failure was isolated to the arm64 runner’s e2e / runtime-behaviour tests.
- This environment cannot run macOS arm64, so the fix is based on the exact abort message and Boehm GC source (`os_dep.c`). After the next CI push the arm64 `exceptions_e2e` and `runtime_behaviour_e2e` tests should pass.

## Files touched

- `CMakeLists.txt` — `NO_EXECUTE_PERMISSION`
- `runtime/nz_runtime.c` — `GC_set_pages_executable(0)` before `GC_INIT()`
- `CORRECTION_REPORT.md` — this document
