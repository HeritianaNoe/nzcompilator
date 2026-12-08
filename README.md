# nz-compiler

Compiler for the **`.nz`** language — C++ frontend + LLVM backend + C runtime.

**Status: Step 5+ (interpolation, vtables slot, string[], refcount GC)**

---

## Quick start

### Windows (nzc.exe)

Two downloads from GitHub Actions (artifacts):

| Zip | Content |
|-----|---------|
| `nzc-windows-x64` | `nzc.exe`, `runtime\`, `lib\`, `examples\` (small) |
| `nzc-toolchain-windows-x64` | `toolchain\` = clang + lld + Windows CRT (llvm-mingw) |

Unzip both into the **same folder** (so that `toolchain\` sits next to `nzc.exe`). No LLVM or
Visual Studio installation is required.

```bat
nzc.exe examples\hello -o hello.exe
nzc.exe examples\arrays -o arrays.exe
nzc.exe examples\loops -o loops.exe
nzc.exe examples\conditions -o conditions.exe
nzc.exe examples\class -o class.exe
nzc.exe examples\interface -o interface.exe
nzc.exe examples\struct -o struct.exe
nzc.exe examples\import -o import.exe
nzc.exe examples\showcase -o showcase.exe
nzc.exe examples\break_continue -o break_continue.exe
nzc.exe examples\exceptions -o exceptions.exe
nzc.exe examples\strings -o strings.exe
nzc.exe examples\math_demo -o math_demo.exe
nzc.exe examples\demo -o demo.exe
nzc.exe examples\file -o file.exe
hello.exe
```

The toolchain zip is downloaded once and can be shared by several versions of `nzc.exe`
(`NZ_TOOLCHAIN=<dir>`). Generated programs only depend on Windows 10/11 system DLLs.
Cross-compile from any OS with `--target x86_64-w64-windows-gnu`.

Build from source (needs LLVM 18.1.x with CMake files, e.g. the
`clang+llvm-18.1.8-x86_64-pc-windows-msvc` archive extracted to `C:\llvm`):

```bat
cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl -DLLVM_DIR=C:/llvm/lib/cmake/llvm
cmake --build build
```

### Linux

```bash
sudo apt install llvm-18-dev clang-18 cmake libzstd-dev
cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j
./build/nzc examples/hello -o hello
./hello
```

Environment: `NZ_CLANG` (path to clang), `NZ_RUNTIME` (path to `nz_runtime.c`).

---

Output:
```
Hello from .nz language!
42
sum = 42
sum is big
3
Done.
```

---

## New in this iteration

| Feature | Description |
|---------|-------------|
| **String interpolation** | `"sum = {sum}"` → runtime concat (`nz_str_concat` + `nz_str_from_int`) |
| **string[]** | Dynamic string arrays in runtime (`nz_str_array_*`) |
| **Refcount GC** | `NzObject` header + `nz_retain` / `nz_release` on arrays |
| **Vtable slot** | Every class struct starts with a vtable pointer field |
| **Runtime** | Unified helpers for write, arrays, strings |

---

## Language notes

**Entry point.** A program always starts from `main.nz` (`void main()`).
`nzc` with no argument compiles `./main.nz`; `nzc <dir>` compiles `<dir>/main.nz`.
Any other entry file name is accepted with a warning.

**Arrays.** `{}` is *not* an array literal (`int[] nums = {};` is a syntax error).
Declare the array, then assign `[]` (or `[1, 2, 3]`):

```
int[] nums;
nums = [];          // empty array
int[] odd = [1, 3, 5];
```

**Strings.** `"..."` and `'...'` are equivalent (`""` and `''` are the empty string).

**Types.** `class` (fields, constructor, methods, `extends`, `implements`, `abstract`),
`interface` (method signatures), `struct` (plain data fields).
A class can be assigned to a variable of its base class or interface type.
`override` may target a base-class method or an interface method.

Each example is a folder with its own `main.nz`:


| Example | Topic |
|---------|-------|
| `hello` | first program |
| `arrays` | `int[]`, `string[]`, `push`, `remove` |
| `loops` / `break_continue` | `for`, `while`, `do-while`, `break`, `continue` |
| `conditions` | `if`, `switch` |
| `class` / `interface` / `struct` | types |
| `import` | several `.nz` files |
| `exceptions` | `try` / `catch` / `throw` |
| `strings` | string methods, `toString`, parsing |
| `math_demo` | `lib/math.nz` |
| **`file`** | **`lib/io.nz`: `File`, `FileMode`** |
| `demo` / `showcase` | overview |

**Loops.** `for`, `while`, `do-while` support `break` and `continue`.

**Exceptions.** `try` / `catch` / `throw` (messages as `string`, runtime setjmp/longjmp):
```
try {
    throw "boom";
} catch (string e) {
    write(e);
}
// catch (e)  → type string implicite
```
Uncaught → message on stderr + `exit(1)`. Helper: `lib/exception.nz` (`Err.ensure`, `Err.fail`).

**String / Int / Double builtins.**
```
s.startsWith("He"); s.endsWith("lo"); s.substring(1,3); s.indexOf("x");
s.toLowerCase(); s.toUpperCase(); s.length;
toString(42); toString(3.14);   // replaces String.valueOf (toString(true) also works)
toString(9873);               // "9873"  (base 10 by default)
toString(10, Base.Bin);       // "1010"
toString(742, Base.Oct);      // "1346"
toString(61562, Base.Hex);    // "F07A"
toString(9873, Base.Dec);     // "9873"
toString(-10, Base.Bin);      // "-1010" (signed; int only)
parseInt("123"); Int.toHexString(255); parseDouble("3.14");
```

**Instantiation.** No `new` keyword required: `Dog d = Dog("Rex");` (optional `new` is still accepted).

**Files (`lib/io.nz`).**
```
import "lib/io.nz";

void main() {
    const rakitra = File('soratra.txt');
    rakitra.writeAsString('Salama Tompoko!');                  // FileMode.Write by default
    rakitra.writeAsString('\nAndalana vaovao.', FileMode.Append);
    if (rakitra.isExists()) {
        string votoatiny = rakitra.readAsString();
        write(votoatiny);
    }
}
```
| Member | Behaviour |
|--------|-----------|
| `File(path)` | does not touch the disk; relative paths start from the current directory; UTF-8 paths |
| `writeAsString(text, mode)` | `FileMode.Write` (default) overwrites, `FileMode.Append` appends; creates the file, not the folders |
| `readAsString()` | whole file as text (not for binary files: stops at the first NUL byte when used as a string) |
| `isExists()` | `true` only for an existing file (not a directory) |

Errors throw a string starting with `FileException:`. `import "lib/..."` is searched next to the
importing file first, then next to `nzc`.

**Runtime errors.** Integer division by zero and array index out of bounds throw a catchable exception.
Semantic errors (e.g. assigning to a `const`) now stop the compilation. `==` on strings compares content.
Escapes: `\n \t \r \\ \" \' \{ \}`. `const x = expr;` infers the type.

**Known limitations.** Calling a method on a `null` object crashes; strings are never freed;
`catch` receives a `string` only (no exception classes yet); max 64 nested `try`.

**Math library.** `lib/math.nz` — class `Math` with static helpers (`abs`, `min`, `max`, `pow`, `fact`, `fib`, `gcd`, `lcm`, `isPrime`, `sin`, `cos`, `sqrt`, `exp`, `ln`, …). Import with:
```
import "lib/math.nz";          // from examples/import/
import "../../lib/math.nz";    // from examples/math_demo/
```
Then call `Math.square(7)`, `Math.isPrime(17)`, etc.

---

## Pipeline

```
.nz → Lexer → Parser → Semantic → LLVM IR → clang + nz_runtime → executable
```

Driver: `nzc input.nz [-o out] [--emit-ir] [-run]`

---

## Layout

```
include/   AST, Lexer, Parser, Semantic, Codegen, Symbol, Token
src/
runtime/   nz_runtime.c / .h
tools/nzc.cpp
examples/<name>/main.nz
tests/
```

---

## Roadmap

| Step | Status |
|------|--------|
| 1 Lexer | ✅ |
| 2 AST + Parser | ✅ |
| 3 Semantic Analyzer | ✅ |
| 4 LLVM IR Codegen | ✅ |
| 5 Runtime + executable | ✅ |
| 5+ Interpolation, vtable slot, string[], refcount | ✅ |

---

## License

MIT


---

## Classes (fixed in this iteration)

| Topic | Behaviour |
|-------|-----------|
| **Abstract methods** | `void speak();` has no body and no symbol; calls go through the vtable (the old direct call to `Animal_speak` caused `ld.lld: undefined symbol`) |
| **Virtual dispatch** | one vtable per class (slot 0 of every object), one slot per method name; works through base classes and interfaces |
| **Inheritance** | derived objects contain the base fields first; `Base(args);` in a constructor calls the parent constructor |
| **Fields** | implicit `this.` inside methods (`{name}`, `value += 1`), default value `null`/`0`, field initialisers (`int value = 0;`) |
| **Operators** | `+ - * / %`, `+= -= *= /= %=`, prefix/postfix `++` `--`, `a[i]`, `a[i] = v`, string `+`, `do { } while`, `switch` (no fall-through), `break`, `continue` |

## Import

```
import "lib/mathx.nz";     // relative to the file containing the import
import "lib/animals";      // ".nz" is optional
```

* a file imported several times is loaded once; circular imports are an error
* a top-level name defined twice (class / struct / interface / function) is an error
* only the entry file (`main.nz`) has `main()`

See `examples/import/`.
