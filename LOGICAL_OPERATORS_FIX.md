# NZ compiler fix: logical operators and unqualified static constants

## Root cause

The compiler already represented `&&` and `||` as binary AST expressions, checked their
boolean operands in semantic analysis, and emitted short-circuit control flow in LLVM codegen.
The Fanorona `inBounds` expression still failed because `SIZE` is a `static const` class field
referenced without a class qualifier inside a static method. `genIdent()` only resolved locals,
parameters, globals and instance fields, so the `SIZE` identifier produced a null LLVM value.
The enclosing logical-expression code then reported the generic NZ9999 right-operand error.

## Changes

- Added `staticConstIdent()` to resolve an unqualified static constant in the current class or
  its base classes.
- Updated codegen type inference for identifiers to return the static constant's declared type.
- Updated identifier code generation to lower the static constant from its initializer.
- Added a codegen regression test for `r >= 0 && r < SIZE && c >= 0 && c < SIZE` and
  `r < 0 || r >= SIZE`, verifying the corresponding short-circuit blocks are generated.
- Documented the behavior in README.

## Validation

The source-level changes and regression test are included. CMake configuration was attempted in
the current environment, but the build could not start because LLVM 18 development files
(`LLVMConfig.cmake`) are not installed here. Re-run the project's normal CMake build and CTest
suite on the Windows machine with the same LLVM 18 SDK used for `nzc`.
