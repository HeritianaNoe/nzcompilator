# NZ Programming Language (`nzc`)

**NZ** (`.nz`) is a statically-typed, garbage-collected, compiled programming language powered by **C++** and **LLVM**, featuring a C runtime (`nz_runtime`) and a modular standard library (`nz.*`).

---

## Features

- **Static Typing & Generics**: Primitive types, arrays (1D & 2D, nested/dynamic), nullable types (`?`), `struct` map-like structures, and generic types/classes (`<T>`).
- **Object-Oriented Programming**: `class`, `abstract class`, `interface`, single inheritance (`extends`), interface implementation (`implements`), `static` members, visibility modifiers (`public`, `private`, `protected`), and method overriding.
- **Error Handling**: Structured `try` / `catch` / `finally` exception handling with custom exceptions.
- **Concurrency** (`import nz.system;`): native multithreading (`Thread`), synchronization (`Lock`) and `Future<T>` (a thread that returns a value: `Future<int> f = Future<int>(fn, 5); int r = f.get();`).
- **Standard Library (`lib/nz/`)**:
  - `nz.io` — File system, console I/O, and processes\n  - `nz.net` — HTTP client/server, request/response and status
  - `nz.collections` — Dynamic lists, maps, sets, and generic collections
  - `nz.math` — Mathematical functions and constants
  - `nz.datetime` — Date, time, and duration utilities
  - `nz.json` & `nz.xml` — Serialization and parsing
  - `nz.security` — Hashing and cryptographic helpers
  - `nz.system` — `Thread`, `Lock`, `Future<T>` (concurrency, needs `import nz.system;`), Date/Time, Regex (literal, ., anchors, character classes, *, +, ?, find/split/replace), process exit (`exit`, `EXIT_SUCCESS`, `EXIT_FAILURE`), command line (`System.args()`), OS utilities
  - `nz.exception` — Base exception definitions

---

## Function syntax (block bodies only)

NZ functions and methods use a block body enclosed in braces. Expression-bodied
shorthand using `=>` is not supported:

```nz
class Shape {
    string name() {
        return "Square";
    }

    double area() {
        return 25.0;
    }
}

int square(int value) {
    return value * value;
}

void setName(string value) {
    this.name = value;
}
```

A non-`void` function returns a value with `return`; a `void` function places
its statements directly inside the block. Interface and abstract method
signatures may still end with `;` and have no body.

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

- Top-level variables are global (visible in functions) and are initialized where they are written.
- `return;` ends the program; for an exit code use `exit(code)` (`nz.system`).
- Imported files may only contain declarations; statements are allowed only in `main.nz`.
- `void main()` / `int main(string[] args)` are no longer accepted (the compiler explains how to migrate).

---

## Project Structure

```text
├── include/          # Compiler headers (Lexer, Parser, AST, SemanticAnalyzer, Codegen)
├── src/              # C++ compiler implementation (LLVM IR generation)
├── runtime/          # C runtime library (GC, strings, I/O, threading, HTTP)
├── lib/              # Standard library entry points & lib/nz/ modules
├── tools/            # CLI compiler driver (tools/nzc.cpp)
├── tests/            # C++ & C unit test suite (CTest)
├── examples/         # Sample .nz programs covering language features
├── scripts/          # Packaging scripts (Windows PowerShell & Unix shell)
├── docs/             # Language documentation & syntax reference
└── CMakeLists.txt    # CMake build configuration
```

---

### Array API (Python-style where practical)

NZ arrays are statically typed. A 2D array is an array of rows, for example
`int[][] grid = [[1, 2], [3, 4]];`. Use `append(value)` (or the `push(value)`
alias) to add at the end; `add()` is not an Array method. Use
`remove(value)` to remove the first matching element and `removeAt(index)` to
remove by position. These methods work on 1D arrays and on individual rows of
2D arrays (`grid[row].remove(value)`, `grid[row].removeAt(index)`). To remove
a whole row from a 2D array, use `grid.removeAt(rowIndex)`. Use
`grid[row][column]` to read or assign a cell. `pop()` removes and returns the
last element. See `examples/arrays/main.nz` and `examples/arrays2d/main.nz`.

## Building from Source

### Prerequisites
- C++17 compatible compiler (MSVC, GCC, or Clang)
- **LLVM** (development headers & libraries)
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

# 3. Run a .nz source file directly
nzc run main.nz

# 4. Or compile into a standalone native binary
nzc build main.nz -o main
```

Explore `examples/` for demonstrations of OOP, generics, enums, 2D arrays, JSON/XML parsing, HTTP networking, regex, bitwise operations, and multithreading.

---

## License

MIT

## Recent additions (2026-12-17)

### Function overloading
- Multiple functions/methods with the same name and different parameter lists are supported.
- Semantic resolution picks the best match (exact types preferred, then numeric promotions).
- Codegen mangles LLVM names as `name__type__type` when several overloads exist.
- See `examples/overload/main.nz`.

### Thread lifecycle
- Runtime states: NEW, RUNNABLE, BLOCKED, WAITING, TERMINATED.
- API: `nz_thread_get_state(t)`, `nz_thread_state_name(state)`.
- See `examples/thread_lifecycle/main.nz`.

### Memory management monitoring
- `nz_alloc` / `nz_free` with live/peak byte tracking.
- Stats: `nz_gc_alloc_count`, `nz_gc_free_count`, `nz_gc_live_bytes`, `nz_gc_peak_bytes`.
- `nz_gc_collect()` stub for a future mark-sweep collector (refcount is still the primary reclaim path).
