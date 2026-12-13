# Repair 2026-12-13 — Nested generics infinite recursion (segfault)

## Root cause
In `Codegen::getOrSpecializeClass`, after specializing a nested generic
argument (e.g. the inner `List<int>` of `List<List<int>>`), the code still
copied the original `typeArgs` onto the concrete Class type:

    Type ct(TypeKind::Class, nested->name);  // name = "List_int"
    ct.typeArgs = a.typeArgs;                // still [int]

Later, `classOfType` / another specialization saw `List_int<int>` and
produced `List_int_int`, then `List_int_int_int`, ... until stack overflow
(segfault on Linux/macOS, compile failure on Windows for the generics example).

## Fix
Only retain `typeArgs` when specialization failed (`!nested`):

    if (!nested) ct.typeArgs = a.typeArgs;

Same change for array element types.

## Structure
Large files remain candidates for further modularization:
- src/Codegen.cpp (~2900 lines) → future CodegenExpr / CodegenStmt / CodegenClass / CodegenGenerics
- src/SemanticAnalyzer.cpp (~1800 lines)
- runtime/nz_runtime.c (~2000 lines)

The critical correctness fix above is applied; splitting can proceed incrementally
without changing behaviour.
