# NZ Compiler — Generic code-generation

Status: **monomorphization implemented for free functions and generic classes**.

## What was fixed

### Free generic functions (`identity<T>`)
- No unspecialized LLVM declaration.
- On call, type args inferred from arguments → specialized functions
  (`identity_int`, `identity_string`, …) with matching `FunctionType`.

### Generic classes (`List<T>`, `Map<K,V>`, …)
- Templates (`isTemplate`) are registered but do not emit bodies/vtables.
- First use with concrete type args (`List<int>()`, `Map<string,int>()`)
  triggers `getOrSpecializeClass`:
  - Mangled name: `List_int`, `Map_string_int`, `List_List_int`, …
  - Field types substituted recursively (`T[]` → `int[]`, nested generics)
  - Method LLVM functions with specialized signatures
  - Bodies generated under `currentSubst_` (TypeParam → concrete)
  - ctor / init / fieldInit specialized similarly
- Method calls on specialized receivers use **direct calls** into the
  specialized methods (no vtable mismatch).

### Nested generics
- `List<List<int>>` → specializes inner `List_int` then outer `List_List_int`.
- `T[]` fields resolve to concrete array element types via recursive
  `substituteType` / `mangleType`.

### Helpers
- `mangleType`, `substituteType`, `buildSubst`, `resolveType`
- `getOrSpecializeFreeFn`, `getOrSpecializeClass`, `specializeClassBodies`
- `methodTypeSubst`

### Tests
`tests/test_generics.cpp` covers:
- `identity<T>`
- `List<int>` / `List<string>`
- `Map<string,int>`
- `List<List<int>>` (nested)
- `Box<T>` with `T[]` field

Each test runs parse → semantic → codegen → `llvm::verifyModule`.

## Remaining / known limits
- Generic inheritance (`class Foo<T> extends Bar<T>`) not fully exercised.
- Interface methods on generic types still use the shared vtable path.
- Very deep nesting or mutual recursive generics untested.
