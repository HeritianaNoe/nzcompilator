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

Extract both archives so the `toolchain\` folder is beside the `bin\` folder.
From the `nz-windows-x64` folder, run `install.ps1` to add `bin\` to your user PATH,
or invoke `bin\nzc.exe` directly. No LLVM or Visual Studio installation is required.

```bat
bin\nzc.exe examples\hello -o hello.exe
bin\nzc.exe examples\arrays -o arrays.exe
bin\nzc.exe examples\loops -o loops.exe
bin\nzc.exe examples\conditions -o conditions.exe
bin\nzc.exe examples\class -o class.exe
bin\nzc.exe examples\interface -o interface.exe
bin\nzc.exe examples\struct -o struct.exe
bin\nzc.exe examples\import -o import.exe
bin\nzc.exe examples\showcase -o showcase.exe
bin\nzc.exe examples\break_continue -o break_continue.exe
bin\nzc.exe examples\exceptions -o exceptions.exe
bin\nzc.exe examples\strings -o strings.exe
bin\nzc.exe examples\math_demo -o math_demo.exe
bin\nzc.exe examples\demo -o demo.exe
bin\nzc.exe examples\file -o file.exe
bin\nzc.exe examples\console_input -o console_input.exe
bin\nzc.exe examples\threads -o threads.exe
bin\nzc.exe examples\lock -o lock.exe
bin\nzc.exe examples\datetime -o datetime.exe
bin\nzc.exe examples\nullable -o nullable.exe
bin\nzc.exe examples\numbers -o numbers.exe


bin\nzc.exe examples\01_language_fundamentals -o example01.exe -run
bin\nzc.exe examples\02_object_oriented -o example02.exe -run
bin\nzc.exe examples\03_real_world_project -o example03.exe -run
bin\nzc.exe examples\hello -run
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


## Standard library examples

The canonical standard-library sources are stored once under `lib/nz/`.
Legacy `lib/<name>.nz` paths are now tiny import shims; they contain no duplicate
class or function implementations. Prefer package imports:

```nz
import nz.json;
import nz.xml;
import nz.security;
```

Examples:

```bat
nzc.exe examples\\json -o json.exe
nzc.exe examples\\xml -o xml.exe
nzc.exe examples\\security -o security.exe
```

### JSON

NZCompiler/
│
├── nzc-compiler-windows-x64/
│
├── nz-windows-x64/
│   ├── bin/
│   │   └── nzc.exe
│   │
│   └── toolchain/
│       └── bin/
│           ├── clang.exe
│           └── ...
│
└── SHA256SUMS.txt

The parser validates the RFC 8259 JSON grammar: exactly one top-level value, object and
array separators, string escapes, four-hex-digit `\u` escapes, number grammar (no leading
zero, required fraction/exponent digits), literals, and no trailing non-whitespace data.
`JSON.isValid(text)` returns false on syntax errors. `JSON.stringify(value)` validates
and emits compact JSON; `stringifyString`, `stringifyInt`, `stringifyDouble`,
`stringifyBool`, and `stringifyNull` serialize scalar values. `JSON.save(path, text)`
validates before writing; `JSON.load(path)` reads and parses a UTF-8 file.

`JsonDocument` remains as a compatibility wrapper for older code (`getString`, `getInt`,
`getDouble`, `getBool`). `JSON.parse` now returns the more general `JsonValue` type.
The `\uXXXX` escape syntax is validated and preserved in raw JSON; conversion of Unicode
escape sequences into native UTF-8 characters by `asString()` is not yet implemented.
This library is JSON-focused and does not implement JavaScript's `undefined`, functions,
prototypes, cyclic references, or automatic object construction from arbitrary NZ classes.

### XML

The current XML library supports a single root element containing text.
Text is escaped when serialized and decoded when parsed. Attributes, nested
elements, namespaces, comments, CDATA, and DTDs are not implemented; use a full
XML parser when those features are required.

### Security

`Hash.checksum` is a non-cryptographic DJB2 checksum. It is **not** suitable for
password storage, authentication, digital signatures, encryption, or secrets.
`SecureToken.generateDeterministic` is deliberately deterministic and is only a
sample utility, not a secure random-token generator. NZ currently needs a
cryptographic runtime backend (for example SHA-256/HMAC and an operating-system
CSPRNG) before this package can offer production cryptography.

## Language notes (recent changes)

- **Number literals**: the base is a lowercase suffix after the digits: `1010b` (binary), `1234o` (octal),
  `FA21h` (hexadecimal, `0ABCh` when it would start with a letter and contain no digit). `0x2A`, `Bx0101`,
  `Cx52`, `1010B` and `FA21H` are errors.
- **Arrays** may have several dimensions (`int[][] grid = [[1, 2], [3, 4]];`) and all of them (rows included)
  support `length`, `isEmpty`, `push`/`add`, `pop`, `remove(index)`.
- **Package `nz.system`** (Date, Time, DateTime) replaces `nz.datetime`: `import nz.system;`
  (it is also imported automatically when `Date`, `Time` or `DateTime` is used).
- **Diagnostics**: `file:line:col: error: message` with the source line and a caret, plus warnings
  (constant index out of bounds, division by a literal 0, unreachable code, missing return).
  `nzc --check main.nz` only checks the program, without building it.

## Learning examples

Three guided, comprehensive projects are included:

| Example | Main topics |
|---------|-------------|
| `examples/01_language_fundamentals` | Types, literals, operators, conditions, switch, loops, arrays, functions |
| `examples/02_object_oriented` | Interfaces, abstract classes, inheritance, constructors, methods, structs, polymorphism |
| `examples/arrays2d` | Multi-dimensional arrays, push / add / pop / remove, nested for-each, lowercase base suffixes |
| `examples/numbers` | Binary `1010b`, octal `1234o` and hexadecimal `FA21h` literals |
| `examples/datetime` | `import nz.system;` Date, Time, DateTime |
| `examples/03_real_world_project` | Package imports, JSON, files, exceptions, strings, date/time, application workflow |

Compile and run them from the repository root:

```bash
nzc examples/01_language_fundamentals -o example01 -run
nzc examples/02_object_oriented -o example02 -run
nzc examples/03_real_world_project -o example03 -run
```

On Windows replace `nzc` with `nzc.exe` and use `.exe` output names if desired.
The third example writes `nz-project-report.txt` in the current working directory.

For the complete syntax inventory and the current implementation boundaries, see
[`docs/SYNTAX_REFERENCE.md`](docs/SYNTAX_REFERENCE.md).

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

### Generic types and collections (current status)

`nz.collections` provides `List<T>` and `Map<K,V>` source-level APIs. The frontend now
preserves generic type arguments and checks generic function signatures, including nested
array types such as `T[]`. The collections API includes indexed access, insertion/removal,
bulk operations, and key/value lookup helpers. Example declaration syntax:

```nz
import nz.collections;

void main() {
    List<int> scores = List<int>();
    scores.add(10);
    scores.insert(0, 5);

    Map<string, int> ages = Map<string, int>();
    ages.put("Aina", 18);
}
```

**Backend limitation:** LLVM generic monomorphization is not implemented yet. Generic class
instantiations currently share an erased backend representation, so mixed element types and
fully type-safe generic function calls are not guaranteed at runtime. Use concrete typed
arrays (`int[]`, `string[]`, etc.) for production-critical storage until specialization is
implemented and verified end-to-end. See `docs/CHANGELOG_AUDIT.md` for the exact scope and
verification performed.
