# NZ Compiler – correction report

## Changes applied (this iteration – 2026-12-21)

### 1. OOM silent return on array growth (fixed)

**Root cause:** `nz_int_array_push`, `nz_str_array_push` (and previously wide) did `if (!nd) return;` after `realloc` failure. The array was left unchanged and the caller continued, producing inconsistent state or later crashes.

**Fix:** All growth paths now call `nz_throw_kind("OutOfMemoryException", "out of memory")` (or a more specific capacity message). Wide-array growth also gained the same overflow / size checks as int/str arrays.

### 2. Exception kind no longer depends on string matching for primary paths

**Root cause:** Many call sites used bare messages (`"array index out of bounds"`, `"division by zero"`, …). Kind was recovered only by `nz_kind_of_message` string matching. A small change in wording broke `catch (ArrayOutOfBoundsException)`.

**Fix:**
- Hot paths (array bounds, null arrays/objects, OOM, division by zero, “value not found”) now call `nz_throw_kind("Kind", "message")` explicitly.
- Legacy unprefixed messages are still recognised in `nz_kind_of_message` for compatibility; `"out of memory"` was added to the map.
- Messages that already use the form `"XxxException: …"` continue to work via the existing colon parser.

### 3. GC + refcount hybrid – documented decision + strengthened roots

**Decision:** Keep the hybrid.
- Primary ownership = atomic refcounting; `destroy` always runs on last release and frees buffers.
- Boehm GC is only the allocator backend (`GC_MALLOC` / `GC_FREE`). `nz_gc_collect()` remains a no-op.
- TLS / try-frame storage stays on `GC_MALLOC_UNCOLLECTABLE` (or `calloc`).

A detailed comment block was added at the top of the memory section explaining the model and the requirement for stress tests under threads + allocation + exceptions.

### 4. Internal asserts + message consistency

- Added `NZ_ASSERT(cond, msg)` macro (always-on, aborts with file/line).
- Null / OOM / bounds messages standardised to the kind + short message form used by `nz_throw_kind`.

### 5. E2E + sanitizers

- CMake comments expanded with the recommended stress matrix:
  - `cmake -B build-asan -DNZ_SANITIZE="address,undefined"`
  - `cmake -B build-tsan -DNZ_SANITIZE=thread`
  - then `ctest -R 'runtime|exceptions|threads'`
- Existing `NZ_SANITIZE` support (PUBLIC on `nz_runtime`, inherited by `test_runtime`) is unchanged; documentation only.

## Previous fixes still present

- macOS arm64 “Cannot allocate executable pages” (`NO_EXECUTE_PERMISSION` + `GC_set_pages_executable(0)`).
- String-array self-aliasing / replacement leak fix.
- Capacity-overflow guards on integer / string array growth.
- e2e_examples.sh captures stderr on failure.

## Files touched this iteration

- `runtime/nz_runtime.c` — OOM throws, `nz_throw_kind` on hot paths, GC hybrid comment, `NZ_ASSERT`, wide-array overflow checks
- `CMakeLists.txt` — sanitizer / stress-test documentation
- `CORRECTION_REPORT.md` — this document

## Verification notes

- This environment cannot run the full GC + thread stress suite; after the next CI push, run the sanitizer builds and the existing `exceptions_e2e` / `runtime_behaviour_e2e` / `threads_gc` tests.
- Unit tests that only exercise the non-GC `nz_runtime` should still pass; behaviour for successful allocation paths is unchanged.
