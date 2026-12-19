# NZ Programming Language (`nzc`)

**NZ** (`.nz`) is a statically-typed, garbage-collected, compiled programming language powered by **C++** and **LLVM**, featuring a C runtime (`nz_runtime`) and a modular standard library (`nz.*`).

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


## Variables, defaults and `null`

| Kind of variable | `int` / `double` / `bool` | `string` | objects, arrays |
|---|---|---|---|
| global, `static`, field | `0` / `0.0` / `false` | `""` (length 0) | `null` |
| local without initializer | **garbage value** (neither 0 nor null) | `""` | `null` |

- `int`, `double` and `bool` are never `null`: there is no nullable type `T?`, and `int a = null;` or `a == null` is a compile error. Only strings, arrays and objects can be `null`.
- `static` also works for a variable inside a function: it is shared by all calls and starts at `0` / `""`.

```nz
int calls() {
    static int n;      // 0 the first time, then kept between calls
    int tmp;           // garbage value: assign it before reading it
    n = n + 1;
    return n;
}
```

## Arrays, `List<T>`, `struct`

- Arrays (`int[]`, `int[][]`, ...): `add(value)`, `remove(value)`, `removeAt(i)`, `length`, `isEmpty`. There is no `push()` / `pop()` (read `a[a.length - 1]`, then `removeAt(a.length - 1)`).
- `List<T>`: `add`, `get`, `set`, `insert`, `removeAt`, `remove`, ... (no `push()` / `pop()`). `Stack<T>` keeps `push()` / `pop()`.
- `struct` holds fields only: a method or a constructor inside a `struct` is a compile error. Use a `class` for behaviour.
- `nz.json`: `JSON.stringifyString` writes non-ASCII characters as `\uXXXX`; `JSON.stringifyStringUtf8` keeps them as UTF-8.

---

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



