# Repair 2026-12-13 — Nested generics + full structure split

## 1. Critical bugfix: nested generics infinite recursion

### Symptom
- Linux / macOS: Segmentation fault (stack overflow).
- Windows: `compile failed: generics`.

### Root cause
In `Codegen::getOrSpecializeClass`, after specializing a nested argument
(e.g. inner `List<int>` of `List<List<int>>`), the original `typeArgs` were
still copied onto the concrete Class type, causing infinite re-specialization
(`List_int` → `List_int_int` → …).

### Fix
```cpp
if (!nested) ct.typeArgs = a.typeArgs;   // only when specialization failed
```
Same for array element types. Lives in `src/CodegenGenerics.cpp`.

## 2. Codegen split (was ~2913 lines)

| File | Role | ~lines |
|------|------|--------|
| `Codegen.cpp` | Core types, helpers, emitIR/Object | ~410 |
| `CodegenGenerics.cpp` | Monomorphization | ~305 |
| `CodegenClass.cpp` | Class layout, generate(), ctors | ~475 |
| `CodegenStmt.cpp` | Statements | ~375 |
| `CodegenExpr.cpp` | Expressions | ~1450 |

Shared helpers `elemKindOf` / `arrayElemIsString` are static members of `Codegen`.

## 3. SemanticAnalyzer split (was ~1829 lines)

| File | Role | ~lines |
|------|------|--------|
| `SemanticAnalyzer.cpp` | Core, types, analyze entry, collectTypes, analyzeDecl | ~610 |
| `SemanticDecl.cpp` | Class / interface / struct / field / ctor / function + override | ~360 |
| `SemanticStmt.cpp` | Statement analysis | ~230 |
| `SemanticExpr.cpp` | Expression analysis, typeOf, generic inference | ~670 |

## 4. Runtime split (was ~2019 lines)

| File | Role | ~lines |
|------|------|--------|
| `nz_runtime_core.c` | Objects, arrays, try/throw, rand, null, wide arrays | ~450 |
| `nz_runtime_string.c` | String methods, parse, regex | ~530 |
| `nz_runtime_io.c` | File I/O + Path API | ~490 |
| `nz_runtime_sys.c` | Threads, locks, time, process, HTTP | ~630 |
| `nz_runtime.c` | **Amalgamation** (full original) for nzc driver & packaging | ~2020 |

- CMake `nz_runtime` static library links the **four modules**.
- Packaging scripts and the nzc driver still use the single amalgamation
  `runtime/nz_runtime.c` (no change required to CI packaging paths).

## 5. CMakeLists.txt

`nz_core` lists all Codegen + SemanticAnalyzer units.  
`nz_runtime` lists the four runtime modules.  
Install ships both the amalgamation and the split sources.

## Validation

Rebuild the usual CI matrix. Required green:
- unit tests (`test_generics`, `test_semantic`, `test_runtime`, …)
- examples including `generics` and `file` (no segfault)
