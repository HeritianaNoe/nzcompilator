# Repair 2026-12-13 — Nested generics + structure split

## 1. Critical bugfix: nested generics infinite recursion

### Symptom
- Linux / macOS: Segmentation fault while running examples (stack overflow).
- Windows: `compile failed: generics`.

### Root cause
In `Codegen::getOrSpecializeClass`, after specializing a nested argument
(e.g. inner `List<int>` of `List<List<int>>`), the code still copied the
original `typeArgs` onto the concrete Class type:

```cpp
Type ct(TypeKind::Class, nested->name);  // "List_int"
ct.typeArgs = a.typeArgs;                // still [int]
```

Later passes saw `List_int<int>` and produced `List_int_int`, then
`List_int_int_int`, … until stack overflow.

### Fix (structure, not a patch)
Only keep `typeArgs` when specialization failed:

```cpp
if (!nested) ct.typeArgs = a.typeArgs;
```

Same change for array element types. Applied in `src/CodegenGenerics.cpp`
(extracted from the former monolithic Codegen.cpp).

## 2. File structure split (maintainability)

`src/Codegen.cpp` was ~2913 lines. It is now split into focused units:

| File                    | Responsibility                          | ~lines |
|-------------------------|-----------------------------------------|--------|
| `Codegen.cpp`           | Core: types, helpers, emitIR/Object     | ~410   |
| `CodegenGenerics.cpp`   | Monomorphization / specialization       | ~305   |
| `CodegenClass.cpp`      | Class layout, generate(), ctors, methods| ~475   |
| `CodegenStmt.cpp`       | Statement generation                    | ~375   |
| `CodegenExpr.cpp`       | Expression generation                   | ~1450  |

`CMakeLists.txt` updated: all five files are listed in `nz_core`.

Shared helpers `elemKindOf` / `arrayElemIsString` are now static members of
`Codegen` (declared in `Codegen.hpp`, defined in `Codegen.cpp`).

## 3. Not yet split (next steps)

- `SemanticAnalyzer.cpp` (~1830 lines) — candidate for SemanticTypes /
  SemanticGenerics / SemanticCheck.
- `runtime/nz_runtime.c` (~2020 lines) — candidate for runtime_file.c,
  runtime_string.c, runtime_array.c, etc.

## Validation
Rebuild with the usual CI matrix (Windows / Linux / macOS Intel+ARM).
The generics example and nested `List<List<int>>` must pass without
segfault or "cannot infer" diagnostics.
