## CI workflow fixes — 2026-12-10 (v4)

- Windows clean-PATH verification now creates `usertest/nz-windows-x64` before extraction.
- The application archive is extracted directly into that directory, so `bin/nzc.exe`,
  `examples/`, and the toolchain's top-level `toolchain/` directory share the expected root.
- Added explicit checks for the packaged compiler and bundled clang before running examples.
- macOS installation no longer runs a separate `brew update`; it uses the runner's
  existing Homebrew metadata with `HOMEBREW_NO_AUTO_UPDATE=1`, avoiding a fragile
  network-only update step that failed in the supplied Intel runner log.

Validation against supplied CI logs:
- Windows CTest: 6/6 tests passed.
- Windows package verification failed because the target extraction directory did not exist.
- macOS Intel failed during `brew update` metadata download, before LLVM installation.
- Linux and macOS ARM logs show successful example/package verification stages; their
  informational runtime exception messages are expected output from exception examples.
- Full Windows/macOS CI must be rerun on GitHub Actions; it was not executable in this environment.

## Windows packaging CI fix

- Fixed native-tool argument handling in `scripts/package-windows.ps1`.
- The Windows packaging script now passes compiler and archiver arguments through
  `.NET ProcessStartInfo.ArgumentList`, preserving options such as `-O2` as a
  single argument instead of allowing PowerShell native-command argument
  re-parsing to split them.
- Applied the same invocation path to release/debug runtime compilation,
  static-library creation, shared-library creation, and the runtime test build/run.
- Verified the runtime C source and `test_runtime.c` locally with Clang on the
  host toolchain. The Windows `llvm-mingw` packaging job still needs to be
  confirmed by running GitHub Actions on Windows.

# Audit and correction log

## 2026-12-10

### Lexer
- Token locations now point to the beginning of each token, including tokens after
  multiline whitespace/comments and multiline string literals.
- Malformed numeric exponents such as `12e` and `4.2e+` now return lexer errors
  instead of being accepted as floating-point literals.
- Unterminated `/* ...` comments now return a clear lexer error instead of silently
  reaching end-of-file.

### Control flow
- `break` is now valid inside `switch` as well as loops.
- Semantic analysis tracks switch nesting independently from loop nesting.
- Code generation maintains a dedicated break-target stack, so `break` exits the
  nearest nested loop or switch while `continue` still targets the nearest loop.
- Switch case code generation stops emitting statements after a terminating `break`
  branch, preventing instructions from being appended to a terminated basic block.

### Documentation and release workflow
- Added three substantial guided `.nz` projects and a syntax reference.
- Windows and Unix release packaging now include the `docs/` directory.

### Verification performed in this environment
- Lexer unit tests: passed.
- Parser unit tests: passed.
- Semantic analyzer unit tests: passed.
- Audit regression tests: passed.
- Runtime C tests: passed.
- Three new examples: parsed successfully; examples 01 and 02 passed standalone
  semantic analysis; example 03 passed semantic analysis together with its imported
  `nz.io`, `nz.json`, and `nz.system` (ex-`nz.datetime`) library sources.

### Verification limitation
A complete LLVM Codegen build and end-to-end executable run could not be performed
in this environment because LLVM 18.1 development files (`LLVMConfig.cmake`) are
not installed. Run the repository's CMake/CTest and CI workflow with LLVM 18.1.x
to complete that final verification.

## CI follow-up — Windows packaging argument binding

- Fixed the remaining Windows CI failure in `Invoke-NativeTool`.
- PowerShell rejected the empty `-Arguments @()` value used to run `test_runtime.exe`.
- Added `[AllowEmptyCollection()]` to the mandatory string-array parameter. Empty argument lists are now accepted while non-empty compiler/linker arguments remain passed as individual .NET `ArgumentList` tokens.
- Evidence: the supplied GitHub Actions log reached the `test_runtime` execution call and failed with `Cannot bind argument to parameter 'Arguments' because it is an empty array.` This was a PowerShell parameter-binding failure, not a Clang compile failure.
- Required verification after commit: rerun the Windows job through packaging and clean-PATH archive verification. This environment cannot execute the Windows PowerShell/llvm-mingw workflow.

## Diagnostics & bug-fix pass

Package rename: `nz.datetime` -> `nz.system` (`lib/nz/system.nz`, `lib/system.nz`, `nzc.json`).
`import nz.datetime;` now fails with a message telling to use `import nz.system;`.

Bugs fixed
- Lexer: identifiers `cx`, `bx`, `Cxyz`... were lexed as broken/odd Bx/Cx literals (error on `int cx = 5;`).
- Lexer: an unterminated string swallowed the rest of the file (now stops at end of line, error at the opening quote).
- Lexer: `12abc`, `3.5f`, `0xZZ` were split into number + identifier (confusing errors); now one clear error.
- Parser: `synchronize()` could throw out of the error handler; recovery is now statement/member/declaration based (fewer cascading errors, up to 20 reported).
- Parser: `5 = x;` was accepted; invalid assignment targets are rejected.
- Semantic: `int a = 1.5;` (double -> int) was silently accepted.
- Semantic: typeOf(1 + 2.5) was `int`, typeOf(1 + "a") was `int`; fixed.
- Semantic: `write()` / `write(a, b)` silently did nothing / ignored arguments; now an error.
- Semantic: unknown types (`String`, `boolean`, `Foo`), wrong argument counts/types, unknown fields/methods, bad operands (`"a" - 1`, `!5`), non-bool `while`/`for`/`?:` conditions, `const` without value, mixed-type array literals, non-int indexes: new errors with hints.
- Driver: on macOS `/proc/self/exe` does not exist, so `lib/` and `runtime/` were not found when nzc was run from PATH.
- Driver: no `main()` gave a cryptic link error; now a clear message.

Diagnostics: `file:line:col: error: message` + source line + caret; warnings (constant index out of bounds, division by a literal 0, unreachable code, missing return). New option `nzc --check`.

## Integer literal syntax (breaking change)
The base is now a suffix letter written after the digits: `1010b` (binary), `1234o` (octal), `FA21h` / `0FFh` (hexadecimal).
The old forms `0x2A`, `Bx0101`, `Cx52` are gone (`0x..` gives an error with the new spelling; `Bx0101` is now an ordinary identifier).
A hex literal that starts with a letter must contain at least one decimal digit (`FA21h`); otherwise write a leading 0 (`0ABCh`), because `beach` or `ah` are identifiers.

## Lowercase suffixes, multi-dimensional arrays
- Base suffixes must be lowercase: `1010b`, `1234o`, `FA21h`. `1010B` / `FA21H` / `1234O` are errors that show the corrected spelling.
- `int[][]` (any depth) is now a type: nested literals, `grid[i][j]`, `grid[i].push(x)`, `grid.push([..])`, `for (int[] row : grid)`.
- Array members are checked at compile time: `length`, `isEmpty`, `push`, `add`, `pop`, `remove` (argument count and element type); unknown members are errors with a suggestion.
- Codegen: `genArrayLiteral` takes the declared element type so empty/nested literals get the right storage kind.

## Libraries and examples brought in line
`lib/nz/*.nz` and every example use the new literal syntax and `nz.system`; `examples/datetime` imports `nz.system` explicitly;
`examples/arrays2d` and the README describe the new array and literal rules. All std libs and examples pass `nzc --check`.

## Generic type-checking and collections API — 2026-12-11

### Generic function semantic analysis
- Generic function type parameters (`<T, K, V>`) are now registered in the function's
  local scope before resolving the return and parameter types.
- Type resolution now preserves generic arguments and nested array element types instead
  of reducing declarations such as `T[]` or `List<int>` to a name-only type.
- Generic function type parameters do not leak into later declarations.
- Local declarations such as `List<int> items = List<int>();` are now recognized by
  the parser instead of being misread as comparison expressions.
- Added regression tests for valid generic identity/array signatures and invalid concrete
  return values from a generic function.

### `nz.collections`
- `List<T>`: added `addAll`, `first`, `last`, `insert`, and `removeValue`;
  `pop` now explicitly rejects an empty list and `insert` validates its index.
- `Map<K,V>`: added `containsValue`, `keyAt`, `valueAt`, `putAll`, and `tryRemove`.

### Verification and important limitation
- The audit regression executable built directly from the frontend sources and passed.
- The complete `nz.collections` library merged with its usage example parsed and passed
  semantic analysis (`errors=0`).
- The C runtime test executable passed when compiled with `_GNU_SOURCE`.
- A full CMake/LLVM build and executable-level collections run could not be performed:
  LLVM 18.1 development files (`LLVMConfig.cmake`) are not installed in this environment.
- Generic declarations now receive better frontend type checking, but this change does NOT
  implement LLVM monomorphization/specialization for generic classes and functions. The
  existing backend still erases generic type parameters to opaque pointers; mixed-type
  collection storage and fully type-safe generic calls therefore require a separate backend
  implementation and must not yet be treated as production-ready.
