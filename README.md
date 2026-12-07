# nz-compiler

Compiler for the **`.nz`** language — C++ frontend + LLVM backend + C runtime.

**Status: Step 5+ (interpolation, vtables slot, string[], refcount GC)**

---

## Quick start

### Windows (nzc.exe)

Two downloads from GitHub Actions (artifacts):

| Zip | Content |
|-----|---------|
| `nzc-windows-x64` | `nzc.exe`, `runtime\`, `examples\` (small) |
| `nzc-toolchain-windows-x64` | `toolchain\` = clang + lld + Windows CRT (llvm-mingw) |

Unzip both into the **same folder** (so that `toolchain\` sits next to `nzc.exe`). No LLVM or
Visual Studio installation is required.

```bat
nzc.exe examples\hello -o hello.exe
nzc.exe examples\arrays -o arrays.exe
nzc.exe examples\loops -o loops.exe
nzc.exe examples\conditions -o conditions.exe
nzc.exe examples\class -o class.exe
nzc.exe examples\interface -o interface.exe
nzc.exe examples\struct -o struct.exe
hello.exe
```

The toolchain zip is downloaded once and can be shared by several versions of `nzc.exe`
(`NZ_TOOLCHAIN=<dir>`). Generated programs only depend on Windows 10/11 system DLLs.
Cross-compile from any OS with `--target x86_64-w64-windows-gnu`.

Build from source (needs LLVM 18.1.x with CMake files, e.g. the
`clang+llvm-18.1.8-x86_64-pc-windows-msvc` archive extracted to `C:\llvm`):

```bat
cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl -DLLVM_DIR=C:/llvm/lib/cmake/llvm
cmake --build build
```

### Linux

```bash
sudo apt install llvm-18-dev clang-18 cmake libzstd-dev
cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j
./build/nzc examples/hello -o hello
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

## Language notes

**Entry point.** A program always starts from `main.nz` (`void main()`).
`nzc` with no argument compiles `./main.nz`; `nzc <dir>` compiles `<dir>/main.nz`.
Any other entry file name is accepted with a warning.

**Arrays.** `{}` is *not* an array literal (`int[] nums = {};` is a syntax error).
Declare the array, then assign `[]` (or `[1, 2, 3]`):

```
int[] nums;
nums = [];          // empty array
int[] odd = [1, 3, 5];
```

**Strings.** `"..."` and `'...'` are equivalent (`""` and `''` are the empty string).

**Types.** `class` (fields, constructor, methods, `extends`, `implements`, `abstract`),
`interface` (method signatures), `struct` (plain data fields).
A class can be assigned to a variable of its base class or interface type.
`override` may target a base-class method or an interface method.

Each example is a folder with its own `main.nz`: `examples/{hello,arrays,loops,conditions,class,interface,struct}/main.nz`.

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
examples/<name>/main.nz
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
