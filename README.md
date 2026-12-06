# nz-compiler

**Compiler for the `.nz` programming language** — C++20 frontend + LLVM backend.

**Status: Step 5 – Runtime, dynamic arrays, executable**

---

## Quick start

```bash
# Dependencies (Ubuntu)
sudo apt install llvm-18-dev clang-18 cmake

# Build
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j

# Compile & run a program
./build/nzc examples/hello.nz -o hello -run
```

Expected output of `hello.nz`:

```
Hello from .nz language!
42
sum is big
3
Done.
```

---

## Pipeline

```
.nz source
   ↓ Lexer
   ↓ Parser → AST
   ↓ Semantic Analyzer (types, scopes, override, implements…)
   ↓ LLVM IR Codegen
   ↓ clang + nz_runtime
   → native executable
```

---

## Language features supported

| Feature | Status |
|---------|--------|
| `int`, `bool`, `double`, `string` | ✅ |
| `int[]` dynamic arrays (`.push`, `.length`, `.isEmpty`) | ✅ |
| `write(...)` | ✅ (via runtime) |
| `if` / `else`, `while`, `for` | ✅ |
| Classes, constructors, methods | ✅ (basic layout + ctor) |
| `extends` / `implements` / `override` (semantic checks) | ✅ |
| Expression-bodied members (`=>`) | ✅ (parser + semantic) |
| String interpolation `{expr}` | 🔶 marked by lexer; full lowering in progress |
| Vtables / virtual dispatch | 🔶 structure ready, full impl next |
| Modules (`import`) | 🔶 circular detection done |

---

## Project layout

```
nz-compiler/
├── include/          Token, Lexer, AST, Parser, Symbol, Semantic, Codegen
├── src/
├── runtime/          nz_runtime.c / .h  (arrays, write, strings)
├── tools/nzc.cpp     Compiler driver
├── examples/hello.nz
├── tests/
└── CMakeLists.txt
```

---

## Driver options

```
nzc input.nz [-o out] [--emit-ir] [--emit-obj] [-run]
```

---

## Roadmap completed

| Step | Component | Status |
|------|-----------|--------|
| 1 | Lexer + Tokens | ✅ |
| 2 | AST + Recursive-descent Parser | ✅ |
| 3 | Semantic Analyzer / Type Checker | ✅ |
| 4 | LLVM IR Codegen | ✅ |
| 5 | Runtime + arrays + executable | ✅ |

---

## License

MIT
