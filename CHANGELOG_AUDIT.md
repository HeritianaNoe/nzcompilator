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
  `nz.io`, `nz.json`, and `nz.datetime` library sources.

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
