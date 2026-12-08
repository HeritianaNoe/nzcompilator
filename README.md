# nz-compiler

Compiler for the **`.nz`** language — C++ frontend + LLVM backend + C runtime.

---

## Quick start

### Windows (nzc.exe)

Two downloads from GitHub Actions (artifacts):

| Zip | Content |
|-----|---------|
| `nzc-windows-x64` | `nzc.exe`, `runtime\`, `lib\`, `examples\` (small) |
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
nzc.exe examples\import -o import.exe
nzc.exe examples\showcase -o showcase.exe
nzc.exe examples\break_continue -o break_continue.exe
nzc.exe examples\exceptions -o exceptions.exe
nzc.exe examples\strings -o strings.exe
nzc.exe examples\math_demo -o math_demo.exe
nzc.exe examples\demo -o demo.exe
nzc.exe examples\file -o file.exe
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




## Console input and integer parsing

`readLine()` reads one complete line from standard input. It returns `null` when
EOF is reached before any characters are read. String values support `trim()`
and the `isEmpty` property:

```nz
string s = readLine();
if (s == null || s.trim().isEmpty) {
    write("Tsy nampiditra anarana ianao.");
} else {
    write(s);
}
```

`parseInt(string)` uses decimal (base 10). You can also specify
`Base.Bin`, `Base.Oct`, `Base.Dec`, or `Base.Hex`. Invalid digits, empty
input, unsupported bases, and 32-bit overflow raise `NumberFormatException`
that can be handled with `try/catch`.

```nz
int a = parseInt("1010", Base.Bin); // 10
int b = parseInt("17", Base.Oct);   // 15
int c = parseInt("FF", Base.Hex);   // 255
int d = parseInt("42", Base.Dec);   // 42
```

File read/write failures continue to raise `FileException`; catch them with
`catch (string e)`.
