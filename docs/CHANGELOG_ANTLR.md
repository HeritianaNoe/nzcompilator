# Fanatsarana ny Compiler nzc — 2026-12-18

## Lexer & Parser (ANTLR4)

- `grammar/NZLexer.g4` : nanampiana `KW_DEFAULT`, `KW_FINALLY`; keywords feno.
- `grammar/NZParser.g4` : fanohanana feno amin'ny
  - generic types (`List<T>`, nested `>>`)
  - nullable types (`T?`)
  - inheritance (`extends`) sy interfaces (`implements`)
  - foreach (`for (Type x : coll)`)
  - switch / case / default
  - try / catch / finally

## ASTBuilder feno

- `include/NZAstBuilder.hpp` + `src/NZAstBuilder.cpp` (~700 andalana)
- Mamadika mivantana ny ANTLR parse tree → AST C++ (`AST.hpp`)
- Sarona: expressions, statements, declarations, class members, constructors,
  package/import, GlobalDecl, type parameters/arguments, array & map literals.

## Syntax error mazava

- `NZErrorListener` ao amin'ny `ANTLRFrontend` manome hafatra:
  - `expected ';' after statement or declaration`
  - `unexpected token '…' — check brackets, parentheses, or keywords`
  - `cannot parse this construct — check syntax near here`
  - endrika `file:line:col: error: …` + source line + caret (`Diagnostics`)

## Semantic Analyzer

- Tsy nisy fanovana ilaina: ny AST avy amin'ny builder dia mitovy endrika
  amin'ny legacy parser, ka ny fanamarinana generics / nullable / inheritance /
  interfaces efa misy dia miasa mivantana. Dedup diagnostic + typo suggestion
  dia mijanona.

## Hafainganam-pandeha

- `-DNZ_USE_ANTLR_AST=ON` (default rehefa `NZ_ENABLE_ANTLR_FRONTEND=ON`):
  parse iray ihany (tsy dual-parse legacy + ANTLR).
- Generated predictive tables — tsy misy hand-written backtracking.

## Build

```sh
cmake -S . -B build-antlr \
  -DNZ_ENABLE_ANTLR_FRONTEND=ON \
  -DNZ_USE_ANTLR_AST=ON \
  -DANTLR4_JAR="$PWD/tools/antlr-4.13.2-complete.jar" \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-antlr --parallel
```
