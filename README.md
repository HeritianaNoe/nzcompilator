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

Compile and run a `.nz` source file using `nzc`:

```bash
nzc examples/hello/main.nz -o hello
./hello
```

Explore `examples/` for demonstrations of OOP, generics, 2D arrays, JSON/XML parsing, HTTP networking, regex, bitwise operations, and multithreading.

---

## License

MIT
## Collections API

Import `nz.collections` to use `List<T>` and `Map<K,V>`.

- `List<T>`: `add`, `push`, `addArray`, `addAll`, `get`, `set`, `insert`, `first`, `last`, `pop`, `remove(value)`, `removeAt(index)`, `clear`, `size`, `isEmpty`, `contains`, `indexOf`, `toArray`.
- `Map<K,V>`: `put`, `get`, `getOrDefault`, `containsKey`, `containsValue`, `keyAt`, `valueAt`, `keySet`, `putAll`, `remove(key)`, `clear`, `size`, `isEmpty`.
- `List.first()`, `List.last()`, `List.pop()` and `Map.get()` throw when the requested element/key is unavailable. Invalid array/list indexes throw. `indexOf` returns `-1` when no matching value exists.

## Networking API

HTTP functionality is provided by `import nz.net;` (not `nz.io`). This module contains `HttpStatus`, `HttpRequest`, `HttpResponse`, `HttpServer`, and `HttpClient`. The runtime transport currently supports plain HTTP; HTTPS/TLS is not included.
