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

## Exceptions: `try` / `catch` / `finally`

Every exception has a **kind** (its class name) and a **message**.

| Raised by | Kind |
|---|---|
| `x / 0`, `x % 0` | `DivisionByZeroException` |
| `a[i]` out of range, `remove` / `set` out of range | `ArrayOutOfBoundsException` |
| use of a null object / array | `NullPointerException` |
| `parseInt("12x")` ... | `NumberFormatException` |
| file / input / thread / lock errors | `FileException`, `InputException`, `ThreadException`, `LockException` |
| `throw "text"` | `Exception` |
| `Err.failKind("MyException", "text")` (`nz.exception`) | `MyException` (any name ending in `Exception`) |

```nz
import nz.exception;

try {
    write("{10 / zero}");
} catch (DivisionByZeroException e) {      // handles this kind only; other kinds go on to the next try
    write("{e.getName()}: {e.getMessage()}");
} finally {
    write("always runs");
}
```

* `catch (Kind e)` handles only that kind. `catch (Exception e)`, `catch (string e)` and `catch (e)` handle everything
  (`IOException` also handles `FileException` and `InputException`).
* In the catch block, `e` is the message (a `string`), `e.getMessage()` returns it and `e.getName()` returns the kind.
* `catch` and `finally` are each optional, but a `try` needs at least one of them (`try { ... } finally { ... }` is valid).
* `finally` runs on **every** way out of the `try` statement: normal end, end of the `catch`, an exception that is not caught
  here (it is thrown again afterwards), and `return` / `break` / `continue`. A `return` inside `finally` replaces the pending one.
  Typical use: `lock.unlock()`, closing a resource.
* Exceptions can be nested without limit (the old limit of 64 nested `try` blocks, which also counted recursive calls, is gone).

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

# 3. Run a .nz source file directly
nzc run main.nz

# 4. Or compile into a standalone native binary
nzc build main.nz -o main
```



