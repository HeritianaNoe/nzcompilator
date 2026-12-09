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
nzc.exe examples\console_input -o console_input.exe
nzc.exe examples\threads -o threads.exe
nzc.exe examples\lock -o lock.exe
nzc.exe examples\datetime -o datetime.exe
nzc.exe examples\nullable -o nullable.exe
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
---

## Version 0.1.0.0 – packages, JSON / XML / security libs, access modifiers

```bat
nzc.exe --version
# → nzc 0.1.0.0
```

### Package system (Java-style)

```nz
package nz.math;          // optional declaration at top of a library file

import nz.math;           // resolves to lib/nz/math.nz or lib/math.nz
import nz.json;
import nz.security;
import "lib/io.nz";       // classic path form still supported
```

Config file `nzc.json` (optional, next to the entry or install dir) documents package roots and std libs.

### Access modifiers (class members only)

```nz
class Counter {
    public int value = 0;           // explicit
    private void secret() { ... }   // explicit
    void helper() { ... }           // default = protected
    Counter() { ... }               // constructor defaults to public
}
```

`public` / `private` / `protected` may appear before fields and methods.  
If omitted → **protected**. Constructors default to **public**.

### New standard libraries

| Package / path       | Features                                      |
|----------------------|-----------------------------------------------|
| `nz.json` / `lib/json.nz` | `Json.load/save/parse`, `JsonBuilder`     |
| `nz.xml`  / `lib/xml.nz`  | `Xml.load/parse`, `XmlDocument`, `XmlNode`|
| `nz.security` / `lib/security.nz` | `Hash.djb2`, `Base64`, `Cipher` (XOR demo), `Token.generate` |

Example: `examples/packages/main.nz`


## Packages (style Java)

Les bibliothèques standard déclarent un package et s'importent ainsi :

```nz
package nz.math;          // en tête de lib/nz/math.nz

import nz.math;           // dans un programme
import nz.io;
import nz.json;
import nz.security;
import nz.exception;
import nz.datetime;
import nz.xml;
```

Les chemins classiques restent acceptés pour compatibilité :

```nz
import "lib/math.nz";
import "lib/io.nz";
```

Exemples mis à jour : `examples/packages`, `examples/file`, `examples/math_demo`, `examples/showcase`.
