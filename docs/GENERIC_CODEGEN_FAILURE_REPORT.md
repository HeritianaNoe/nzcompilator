# NZ Compiler — Generic code-generation failure report

Status: **partially repaired (monomorphization for free functions + typeArgs preservation)**.

## Original failure

The `collections` example failed LLVM module verification: calls whose function-pointer
signature used `ptr` for generic `TypeParam` parameters while the generated call
passed `i32` / concrete values (e.g. `List<int>.add(10)`, `identity(42)`).

## Changes made

1. **Free generic functions** (`identity<T>` etc.):
   - Unspecialized declaration is no longer emitted.
   - On call, type arguments are inferred from argument types and a specialized
     LLVM function is created on demand (`identity_int`, `identity_string`, …)
     with a matching `FunctionType`, parameter types and return type.
   - Body is generated under the specialized signature.

2. **ConstructExpr / typeOf**:
   - `List<int>()` now yields a `Type` that keeps `typeArgs = [int]` so later
     method lookup and substitution can see the concrete instantiation.

3. **Helpers** (in `Codegen`):
   - `mangleType`, `substituteType`, `buildSubst`
   - `getOrSpecializeFreeFn`, `getOrSpecializeMethod` (method body specialization
     still incomplete; call-site signature matching for methods relies on the
     existing erased ABI + improved coercion paths where applicable).

4. **Tests**:
   - `tests/test_generics.cpp` — regression tests that run the frontend + codegen
     and call `llvm::verifyModule` so signature mismatches cannot regress silently.

## Remaining work

- Full monomorphization of generic class methods (clone body under substituted
  `localTypes_` / field types) so `List_int_add` etc. exist as real specialized
  functions rather than relying on the type-erased vtable slots.
- Nested generics and arrays of type parameters (`T[]`, `List<List<int>>`).
- Correct boxing/unboxing if a hybrid erased ABI is kept for some cases.

## Verification

Run the new test (requires LLVM development headers matching the build):

```bash
# after normal project build
./tests/test_generics   # or via CTest once wired
```

The original `examples/collections/main.nz` should now pass verification for the
`identity` calls; List/Map method calls still need the remaining method
monomorphization for a complete fix on all platforms.
