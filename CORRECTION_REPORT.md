# NZ Compiler – correction report

## Changes applied

1. `runtime/nz_runtime.c`
   - Fixed a memory leak in `nz_str_array_set`: the previous string is now freed after the replacement value has been duplicated. This also preserves safe self-aliasing (`set(i, array[i])`).
   - Added capacity-overflow guards to integer and string array growth to prevent signed overflow and invalid allocation-size calculations.

2. `tests/test_runtime.c`
   - Added checks for string-array replacement and self-aliasing.

3. `tests/e2e_examples.sh`
   - Runtime stderr is now captured and printed when an example fails. Previously stderr was discarded, hiding the diagnostic for aborts in CI.

## Verification performed in this environment

- Native runtime test build with Clang 17: PASS (144 checks).
- AddressSanitizer + UndefinedBehaviorSanitizer runtime test build: PASS (144 checks).

## Known issue not yet verified/fixed

The supplied CI logs show macOS ARM64 end-to-end programs aborting (`Abort trap: 6`) across exception examples and runtime-behaviour examples. The prior script discarded stderr, so the logs do not contain the underlying abort diagnostic. The updated script now preserves that diagnostic for the next CI run.

This environment does not contain LLVM 18 or the macOS ARM64 runner, so I could not reproduce or validate a fix for that platform-specific Boehm-GC/runtime startup failure. Therefore this ZIP contains the confirmed runtime fixes above, but it should not be described as having all CI platforms green yet.
