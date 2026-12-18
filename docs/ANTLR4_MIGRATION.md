# NZ compiler: ANTLR4 migration bridge

## Status (important)

This archive contains the first safe migration increment, not a completed replacement of the production parser.

- `grammar/NZLexer.g4` and `grammar/NZParser.g4` define the ANTLR4 grammar baseline.
- `NZ_ENABLE_ANTLR_FRONTEND=ON` generates and compiles the ANTLR4 C++ lexer/parser and enables an ANTLR shadow parse in `nzc`.
- `ANTLRFrontend` then delegates AST construction and authoritative diagnostics to the existing NZ `Lexer`/`Parser`.
- Existing `AST.hpp`, semantic analysis, symbol handling, LLVM IR generation, optimisation, native code generation, runtime, CLI, and examples are preserved.

This bridge is intentional: it avoids silently changing language semantics before the grammar and AST visitor have complete parity. It is not yet correct to delete `src/Lexer.cpp` or `src/Parser.cpp`.

## Build without ANTLR (unchanged default)

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build --output-on-failure
```

## Build with ANTLR4 bridge

Requirements:
- Java runtime
- ANTLR 4.13.2 complete JAR
- ANTLR4 C++ runtime development package built from the matching 4.13.2 release
- Existing LLVM 18.1 development package

Place `antlr-4.13.2-complete.jar` in `tools/`, or pass its path explicitly.

Linux example (package target names depend on distribution):

```sh
cmake -S . -B build-antlr \
  -DNZ_ENABLE_ANTLR_FRONTEND=ON \
  -DANTLR4_JAR="$PWD/tools/antlr-4.13.2-complete.jar" \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-antlr --parallel
ctest --test-dir build-antlr --output-on-failure
```

Windows PowerShell example:

```powershell
cmake -S . -B build-antlr -DNZ_ENABLE_ANTLR_FRONTEND=ON `
  -DANTLR4_JAR="$PWD/tools/antlr-4.13.2-complete.jar" `
  -DLLVM_DIR="C:/Program Files/LLVM/lib/cmake/llvm"
cmake --build build-antlr --config Release
ctest --test-dir build-antlr -C Release --output-on-failure
```

## Next required increment: real AST visitor

Implement `NZAstBuilder : NZParserBaseVisitor` and map all grammar constructs to the existing nodes in `include/AST.hpp`. Preserve `Token` source locations and `file` IDs. Required coverage includes:

1. package/import and top-level statement ordering;
2. function, class, interface, struct, enum and member declarations;
3. all statement nodes, including foreach, switch, try/catch and global initialisation ordering;
4. all expression nodes, assignment associativity, postfix calls/member/index and map/array literals;
5. generic types, nested `>>` closing delimiters and string interpolation metadata;
6. the parser's current error recovery and NZ diagnostic formatting.

Only after visitor parity and regression tests should `nzc.cpp` stop using the legacy parser, and only then should `src/Lexer.cpp`, `src/Parser.cpp`, and their headers be removed.

## Known grammar parity work

The grammar is a migration baseline and needs tests against every existing `.nz` example. In particular, NZ's parser supports identifier-led type declarations, foreach syntax, map literals, constructors, generic type closers, interpolation, and nuanced top-level initialisation order. ANTLR grammar acceptance alone is not a replacement for semantic checks.


## AST builder implementation status

`include/NZAstBuilder.hpp` and `src/NZAstBuilder.cpp` add a real visitor for
NZ expressions: literals, identifiers, `this`, unary/binary/assignment/ternary
expressions, calls, member access, indexing and array literals. Binary folding
uses the grammar's precedence layers and preserves left associativity.

This is deliberately **not yet the production parser**. Map literals, generic
constructor type arguments, declarations, statements, class members, imports,
package metadata, top-level statement ordering/GlobalInit markers, and string
interpolation metadata still require AST mappings and parity tests. Therefore
`ANTLRFrontend` continues to use the legacy parser for the authoritative AST.
Do not remove `Lexer.cpp` or `Parser.cpp` until those mappings are complete and
all existing test targets plus the `.nz` example corpus pass through ANTLR.

The visitor uses raw AST pointers only as the copyable transport type of
`antlrcpp::Any`; every parent immediately adopts them into `unique_ptr`. A
visitor exception aborts AST construction. Production integration must convert
these exceptions into the compiler's existing diagnostic format.
