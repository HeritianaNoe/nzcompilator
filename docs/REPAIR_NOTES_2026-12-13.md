# Repair 2026-12-13 — Nested generics + structure split + CI fix

## 1. Critical: nested generics infinite recursion
In `Codegen::getOrSpecializeClass` (now in `CodegenGenerics.cpp`):
```cpp
if (!nested) ct.typeArgs = a.typeArgs;  // do not keep args on concrete specializations
```
Prevents `List_int` → `List_int_int` → stack overflow / segfault.

## 2. Codegen split (~2913 → 5 files)
`Codegen.cpp`, `CodegenGenerics.cpp`, `CodegenClass.cpp`, `CodegenStmt.cpp`, `CodegenExpr.cpp`.

## 3. SemanticAnalyzer split (~1829 → 4 files)
`SemanticAnalyzer.cpp`, `SemanticDecl.cpp`, `SemanticStmt.cpp`, `SemanticExpr.cpp`.

Shared helpers `editDistance` / `closest` declared in `SemanticAnalyzer.hpp`
and defined in `SemanticAnalyzer.cpp` (no longer file-static) so
`SemanticExpr.cpp` can use them.

## 4. Runtime
Split sources kept for readability:
`nz_runtime_core.c`, `_string.c`, `_io.c`, `_sys.c`.

**Build uses the amalgamation** `runtime/nz_runtime.c` only (single translation
unit). Compiling the split modules separately left broken section comments and
missing cross-module includes/statics; amalgamation avoids that while the
logical split remains in the tree for maintenance.

## 5. CMake
- `nz_core`: all Codegen + Semantic units
- `nz_runtime`: `runtime/nz_runtime.c` (amalgamation)
