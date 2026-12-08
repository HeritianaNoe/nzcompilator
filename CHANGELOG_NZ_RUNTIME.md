# NZ runtime update

## Added
- `readLine()` console input, returning `null` only when EOF is reached before input.
- `string.trim()` and the `string.isEmpty` property (plus `isEmpty()` call support).
- `parseInt(string, Base)` for binary, octal, decimal and hexadecimal input.

## Error handling
- Invalid integer text, unsupported radix and signed 32-bit overflow now raise `NumberFormatException` through the existing NZ `throw` mechanism.
- File open/read/write failures continue to raise `FileException`, which can be handled with `try/catch`.
- Added standalone runtime regression tests for parsing, trimming and exception propagation.

## Validation
- The C runtime and `tests/test_runtime.c` compile and pass standalone.
- Full compiler build was not possible in this environment because LLVM 18 development files (`LLVMConfig.cmake`) are not installed. Build with the LLVM 18 SDK on the target Windows machine to validate the compiler frontend/codegen end-to-end.
