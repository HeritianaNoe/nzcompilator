# NZ source update notes

## Changes
- Standardized `List<T>.remove(value)` and kept `removeValue(value)` as a backward-compatible alias.
- Expanded the collections example to exercise the requested List and Map API.
- Moved `HttpStatus`, `HttpRequest`, `HttpResponse`, `HttpServer`, and `HttpClient` from `nz.io` into `nz.net` (`lib/nz/net.nz`). Added `lib/net.nz` compatibility shim and updated the HTTP example to `import nz.net;`.
- Expanded `nz.system.Regex` with common regular-expression constructs: literals, `.`, `^`, `$`, character classes/ranges, `\d`, `\w`, `\s`, `*`, `+`, `?`, `find`, `split`, `replace`, and `replaceAll`.
- Updated README documentation.

## Compatibility notes
- Array `length()` and `isEmpty()` are supported by the compiler as methods; `length` is also used as a property throughout the existing NZ sources.
- Array `append` and `push` both append. `pop()` removes and returns the last value. `remove(value)` removes the first matching value; `removeAt(index)` removes by index.
- Regex is currently byte-oriented for UTF-8 and does not yet implement every PCRE feature (for example groups, alternation, lookarounds, and backreferences).
- HTTP transport remains plain HTTP; HTTPS/TLS is not implemented by the existing runtime.

## Verification performed
- `runtime/nz_runtime.c` compiled with GCC.
- `tests/test_runtime.c` compiled and ran successfully: `NZ runtime tests passed`.
- Full CMake configuration could not proceed because LLVM 18.1 development files are not installed in the verification environment. Consequently, the NZ compiler and `.nz` examples have not been compiled here.
