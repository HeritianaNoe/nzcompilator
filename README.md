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

---

## License

MIT

