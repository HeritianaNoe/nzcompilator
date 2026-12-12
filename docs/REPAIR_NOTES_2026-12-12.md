# Repair notes 2026-12-12 — generics inference (CI failure)

## Symptom (all platforms)

`generics_unit_test` failed with:

- `cannot infer generic type parameter 'T' for function 'identity'`
- `cannot infer consistent generic type arguments for function 'first'`

## Root cause

1. `Parser::parseType()` stores type-parameter names (`T`) as `TypeKind::Class`.
2. `SemanticAnalyzer::analyzeFunction` resolved them to `TypeKind::TypeParam` for
   symbols and for `fn->returnType`, but **did not write the resolved type back
   into `fn->params[i].type`**.
3. `Codegen` free-function specialization therefore saw formal parameter types as
   `Class "T"` (not `TypeParam`), so the inference lambda never bound `T` from
   `identity(42)` / `identity("NZ")`, and nested forms such as `first(List<T>)`
   also failed to unify.

## Fixes applied

### `src/SemanticAnalyzer.cpp`
- After `resolveDeclaredType(p.type)`, assign `p.type = pt` so the AST carries
  `TypeParam` (and nested substitutions) into codegen.

### `src/Codegen.cpp`
- `substituteType`: also substitute when the node is `Class`/`Generic` with empty
  `typeArgs` whose name appears in the active substitution map (defensive if any
  path still leaves Class-shaped type params).
- Free-function call inference: treat a formal type as a type-parameter reference
  when its name is in `gfn->typeParams` and it has no type arguments (same rule as
  `isTypeParamRef` in the semantic analyzer). Nested `List<T>` / arrays recurse
  correctly.
- `typeOf` for generic free functions: same TypeParam-or-Class-named-in-typeParams
  recognition when inferring the result type from arguments.
- Added `#include <algorithm>` for `std::find`.

## Expected result

`identity.nz`, `identity_inside_branch.nz`, and `generic_function_nested_parameter.nz`
should monomorphize and pass LLVM module verification under `generics_unit_test`.

LLVM is not available in this repair environment, so the suite was not re-run here.
