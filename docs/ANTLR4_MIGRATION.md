# NZ compiler: ANTLR4 migration

## Status (2026-12-18)

The ANTLR4 frontend is now a **complete AST path**, not only a shadow parse.

| Component | Status |
|-----------|--------|
| `grammar/NZLexer.g4` / `NZParser.g4` | Full language surface: generics, nullable `T?`, arrays, classes (`extends`/`implements`), interfaces, structs, enums, foreach, switch/default, try/catch/finally |
| `NZAstBuilder` | Maps **all** grammar productions → `AST.hpp` nodes (types, expressions, statements, declarations, class members, constructors) |
| Syntax diagnostics | Clear NZ-style messages (`file:line:col: error: …` + caret) via `NZErrorListener` |
| Semantic analyzer | Unchanged production path; receives the same AST shapes as the legacy parser |
| Compilation speed | ANTLR generated tables + single-pass visitor; legacy dual-parse removed when `NZ_USE_ANTLR_AST=ON` |

### Build without ANTLR (default, unchanged)

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build --output-on-failure
```

### Build with full ANTLR AST path

```sh
cmake -S . -B build-antlr \
  -DNZ_ENABLE_ANTLR_FRONTEND=ON \
  -DNZ_USE_ANTLR_AST=ON \
  -DANTLR4_JAR="$PWD/tools/antlr-4.13.2-complete.jar" \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-antlr --parallel
ctest --test-dir build-antlr --output-on-failure
```

Shadow-only (grammar exercise, legacy AST):

```sh
cmake -S . -B build-shadow \
  -DNZ_ENABLE_ANTLR_FRONTEND=ON \
  -DNZ_USE_ANTLR_AST=OFF \
  -DANTLR4_JAR="$PWD/tools/antlr-4.13.2-complete.jar"
```

## What NZAstBuilder covers

1. **Types** — primitives, qualified names, `typeArguments` (`List<int>`), array dimensions (`T[][]`), nullable (`T?`).
2. **Expressions** — literals, `this`, identifiers, constructors with generic args, calls, member/index, unary/binary/assignment/ternary, array & map literals.
3. **Statements** — block, var, if/else, while, do-while, C-style for, foreach (`for (T x : coll)`), switch/case/default, return, try/catch/finally, throw, break, continue, expression & empty.
4. **Declarations** — package, import, function (with type parameters), class (`abstract`, `extends`, `implements`, type params), interface, struct, enum, global variables.
5. **Class members** — fields (`static`/`const`/access), methods (`override`/`static`), constructors, abstract signatures (`;`).

## Syntax error messages

ANTLR’s default English messages are rewritten for common cases:

- missing `;` → `expected ';' after statement or declaration`
- mismatched input → `unexpected token '…' — check brackets, parentheses, or keywords`
- no viable alternative → `cannot parse this construct — check syntax near here`
- extraneous input → `extraneous token '…' — remove it or fix the surrounding syntax`

All messages use `Diagnostics::format` (source line + caret).

## Semantic analysis (early errors)

The existing `SemanticAnalyzer` already:

- reports each diagnostic once (dedup key),
- suggests close identifier names (edit distance),
- resolves generics, nullable types, inheritance and interfaces.

No change to the semantic pipeline was required once the AST shapes matched.

## Performance notes

- With `NZ_USE_ANTLR_AST=ON` the legacy `Lexer`/`Parser` are **not** invoked for the main path → one parse instead of two.
- Generated predictive tables avoid hand-written recursive-descent backtracking on large files.
- Visitor is a single linear walk over the parse tree.

## Remaining optional work

- String interpolation metadata on `LiteralExpr` (lexer currently yields plain strings).
- Richer encoding of nullable types (dedicated Type flag vs name suffix).
- After full regression on `examples/**/*.nz`, `src/Lexer.cpp` / `src/Parser.cpp` can be removed.
