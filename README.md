# nz-compiler

Compiler for the **`.nz`** language — C++ frontend + LLVM backend + C runtime.

**Status: Step 5+ (interpolation, vtables slot, string[], refcount GC)**

---

## Quick start

### Windows (nzc.exe) - standalone

Download the `nzc-windows-x64` artifact from GitHub Actions and unzip it. It is self-contained:
`nzc.exe` + `toolchain\` (llvm-mingw: clang, lld, Windows CRT) + `runtime\`. No LLVM or
Visual Studio installation is required.

```bat
nzc.exe examples\hello.nz -o hello.exe
hello.exe
```

Generated programs only depend on Windows 10/11 system DLLs (KERNEL32, UCRT).
Cross-compile from any OS with `--target x86_64-w64-windows-gnu`.

Build from source (needs LLVM 18.1.x with CMake files, e.g. the
`clang+llvm-18.1.8-x86_64-pc-windows-msvc` archive extracted to `C:\llvm`):

```bat
cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=C:/llvm/bin/clang-cl.exe -DCMAKE_CXX_COMPILER=C:/llvm/bin/clang-cl.exe -DLLVM_DIR=C:/llvm/lib/cmake/llvm
cmake --build build
```

### Linux

```bash
sudo apt install llvm-18-dev clang-18 cmake libzstd-dev
cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j
./build/nzc examples/hello.nz -o hello
./hello
```

Environment: `NZ_CLANG` (path to clang), `NZ_RUNTIME` (path to `nz_runtime.c`).

---

Output:
```
Hello from .nz language!
42
sum = 42
sum is big
3
Done.
```

---

## New in this iteration

| Feature | Description |
|---------|-------------|
| **String interpolation** | `"sum = {sum}"` → runtime concat (`nz_str_concat` + `nz_str_from_int`) |
| **string[]** | Dynamic string arrays in runtime (`nz_str_array_*`) |
| **Refcount GC** | `NzObject` header + `nz_retain` / `nz_release` on arrays |
| **Vtable slot** | Every class struct starts with a vtable pointer field |
| **Runtime** | Unified helpers for write, arrays, strings |

---

## Pipeline

```
.nz → Lexer → Parser → Semantic → LLVM IR → clang + nz_runtime → executable
```

Driver: `nzc input.nz [-o out] [--emit-ir] [-run]`

---

## Layout

```
include/   AST, Lexer, Parser, Semantic, Codegen, Symbol, Token
src/
runtime/   nz_runtime.c / .h
tools/nzc.cpp
examples/hello.nz
tests/
```

---

## Roadmap

| Step | Status |
|------|--------|
| 1 Lexer | ✅ |
| 2 AST + Parser | ✅ |
| 3 Semantic Analyzer | ✅ |
| 4 LLVM IR Codegen | ✅ |
| 5 Runtime + executable | ✅ |
| 5+ Interpolation, vtable slot, string[], refcount | ✅ |

---

## License

MIT
