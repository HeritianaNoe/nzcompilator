# NZ Programming Language (`nzc`)

**NZ** is a statically-typed, garbage-collected, compiled programming language powered by **C++** and **LLVM** + **ANTLR4**, featuring a C runtime and a modular standard library (`nz.*`).

---


## Program entry (no `main()`)

A `.nz` program has no `main()` function: the statements written at the top level of `main.nz` **are** the program, run in source order. Functions, classes and imports can be declared before or after them.

```nz
import nz.system;

string[] args = System.args();   // args[0] = program name
int count = 0;

void hit() { count = count + 1; }

hit();
write("count = {count}, args = {args.length}");
if (count == 0) { exit(EXIT_FAILURE); }   // exit code; falling off the end exits with 0
```
---

### Prerequisites
- C++17 compatible compiler (MSVC, GCC, or Clang)
- **LLVM** (development headers & libraries)
- **ANTLR4** (development lexer & parser)
- **CMake** (3.16+)

### Build & Run Unit Tests
```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build --output-on-failure
```

---

## Usage

```bash
# 1. Verify the compiler is installed
nzc --version

# 2. Help
nzc --help

# 3. Projects (build.json)
nzc create hello      # hello/build.json, hello/src/main.nz, hello/build/
nzc run hello         # compile into hello/build/ and run
nzc build hello       # compile into hello/build/
nzc clear hello       # empty hello/build/

# 4. Single file
nzc run main.nz
nzc build main.nz -o main
```



A command is required: `nzc main.nz -o main` is now an error.

In `build.json`, each entry of `packages` maps a package name to a file under `root`. Files of
`defaultPackage` are visible to `main.nz` without an import; other packages need `import`.

## Logical operators (`&&` / `||`)

`&&` and `||` are lowered with short-circuit control flow (conditional branches and LLVM
basic blocks), so the right-hand expression is evaluated only when required. Static constants
used without a class qualifier inside their declaring class methods are resolved from the class
and its base classes. A code-generation regression test covers the `static const SIZE` pattern
used by bounds checks such as `r >= 0 && r < SIZE && c >= 0 && c < SIZE`.

## Strings

Strings are UTF-8. `length()`, indexes (`s[i]`, `substring`, `indexOf`, `left`, `right`) and pad widths count
Unicode code points: `'qwerty'.length()` is 6, `'é'.length()` is 1. `length` without `()` is an error on a string
(arrays keep the `length` property). For bytes (I/O, network, crypto) use `nzByteLength(s)`.
