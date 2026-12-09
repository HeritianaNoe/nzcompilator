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
nzc.exe examples\numbers -o numbers.exe


nzc.exe examples\hello -run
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

`import nz.json;` provides a JavaScript-inspired dynamic JSON API. `JSON.parse(text)`
returns `JsonValue`, which can represent any JSON value: object, array, string, number,
boolean, or null. Use `get(key)` for object properties and `at(index)` for array items;
these return another `JsonValue`, so nested objects and arrays can be traversed.

```nz
JsonValue data = JSON.parse("{\"user\":{\"name\":\"Aina\"},\"scores\":[10,20]}");
string name = data.get("user").get("name").asString();
int second = data.get("scores").at(1).asInt();
string compact = JSON.stringify(data);
```

Typed accessors are `asString`, `asInt`, `asDouble`, and `asBool`. Type predicates are
`isObject`, `isArray`, `isString`, `isNumber`, `isBool`, and `isNull`; `type()` returns
the JSON kind. `length()` returns array item count or decoded string length. Missing
properties, wrong types, and invalid array indices throw `JsonException` rather than
silently returning zero/empty values.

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
