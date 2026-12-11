# NZ syntax reference (based on the current parser and lexer)

This document describes syntax currently recognized by this source tree. A syntax
construct being parsed does not automatically mean every type combination or runtime
operation is fully implemented; see **Known boundaries** below.

## 1. Source files and comments

```nz
// Single-line comment
/* Multi-line
   comment */
package nz.samples;
import "relative/path/module.nz";
import nz.json;
```

Imports must appear as top-level declarations. String-path imports resolve relative to
the importing file; dotted package imports resolve through the compiler's `lib` roots.
The compiler loads imported declarations before declarations in the entry file.

## 2. Names, types and declarations

Identifiers begin with an ASCII letter or `_`, followed by letters, digits or `_`.
The parser supports built-in `int`, `bool`, `double`, `string`, `void`, user-defined
class/interface/struct names, and one-dimensional array types such as `int[]`.

```nz
int count = 3;
double ratio = 2.5;
bool enabled = true;
string title = "NZ";
int[] values = [1, 2, 3];
const int LIMIT = 100;

int add(int a, int b) { return a + b; }
void logMessage(string message) => write(message);
```

Top-level functions and global variables are supported. Function parameters may have
default values. Expression-bodied functions use `=> expression;`. A normal function
body uses braces.

## 3. Literals and strings

Supported literal forms include decimal integers, hexadecimal `2Ah`, binary `101010b`,
octal `52o`, decimal floating-point numbers (including exponent notation), `true`,
`false`, `null`, and single- or double-quoted strings.

Strings can interpolate expressions using `{...}`:

```nz
string user = "Aina";
int score = 18;
write("Hello {user}; score={score}");
```

Backslash escapes are lexed inside strings. The standard library determines the exact
runtime conversion and escape behavior.

## 4. Operators

The lexer recognizes the following operators and punctuation:

| Group | Operators |
|---|---|
| Arithmetic | `+ - * / %` |
| Compound assignment | `+= -= *= /= %= |= &= ^= <<= >>=` |
| Increment/decrement | `++ --` |
| Bitwise | `| & ^ ~ << >>` |
| Logical | `|| && !` |
| Comparison | `== != < <= > >=` |
| Assignment | `=` |
| Conditional | `? :` |
| Function expression body | `=>` |
| Member/index access | `. []` |
| Delimiters | `( ) { } , ;` |

Expression parsing uses precedence levels: assignment, ternary, logical OR/AND,
bitwise OR/XOR/AND, equality, comparison, shifts, addition/subtraction,
multiplication/division/modulo, unary, then postfix calls/member/index/increment.

## 5. Statements and control flow

```nz
if (condition) { ... } else if (other) { ... } else { ... }

switch (choice) {
    case 1: write("one"); break;
    default: write("other");
}

for (int i = 0; i < 10; i++) { ... }
while (condition) { ... }
do { ... } while (condition);

for (int value : values) { ... }

break;
continue;
return;
return expression;
```

The parser also supports empty statements (`;`), nested blocks, `try/catch`, and
`throw expression;`. `break` exits the nearest loop or switch; `continue` targets the
nearest loop. Switch cases do not fall through: the selected case body exits the switch
automatically unless it contains a terminating statement.

## 6. Arrays and map literals

Integer literals: the base is a **lowercase** suffix after the digits: `1010b` (binary), `1234o` (octal),
`FA21h` (hexadecimal; start with `0` when it would begin with a letter and have no digit, e.g. `0ABCh`).
`1010B`, `FA21H` and `1234O` are errors.

Arrays may have several dimensions: `int[][] grid = [[1, 2], [3, 4]];`, `grid[1][0]`, `for (int[] row : grid)`.
Every array (and every row) supports the same members: `length`, `isEmpty`, `push(x)` / `add(x)`, `pop()`,
`remove(index)`. Any other member is a compile error.

Array literals use square brackets; an empty array is `[]`. Arrays support indexed
access and are used by the standard library examples with `.length`, `.push(...)`,
and `.remove(index)`.

```nz
int[] values = [4, 8, 15];
values.push(16);
values[0] = 5;
for (int value : values) write(value);
```

The parser recognizes map-literal syntax such as `{"name": "Aina"}`. Map type inference,
semantic checking, and backend/runtime support are not equivalent to the mature
one-dimensional array path; treat maps as experimental unless a test covers the
specific operation you need.

## 7. Object-oriented declarations

The grammar includes:

```nz
interface Printable {
    string text();
}

abstract class Base {
    protected string name;
    Base(string name) { this.name = name; }
    void run();
}

class Child extends Base implements Printable {
    private int value;

    Child(string name) {
        Base(name);
        this.value = 1;
    }

    override void run() { write(this.name); }
    override string text() => this.name;
    static int version() { return 1; }
}

struct Point {
    int x = 0;
    int y = 0;
}
```

Access modifiers are `public`, `protected`, and `private`. Class members can include
fields, methods, constructors, and static members. `this`, `extends`, `implements`,
`abstract`, and `override` are recognized by the parser.

## 8. Exceptions

```nz
void validate(int value) {
    if (value < 0) throw "must be non-negative";
}

void main() {
    try {
        validate(-1);
    } catch (string message) {
        write("Error: {message}");
    }
}
```

A catch variable may omit its type; the parser uses the default string catch type.

## 9. Imports and compiler workflow

The compiler pipeline is:

1. Read the entry `.nz` file or directory (`main.nz`).
2. Lex and parse the entry unit.
3. Resolve imports recursively; detect circular imports and duplicate declarations.
4. Run semantic analysis.
5. Generate LLVM IR.
6. Use clang and the NZ C runtime to produce an executable.

Common commands:

```sh
nzc --version
nzc --help
nzc examples/01_language_fundamentals -o fundamentals --emit-ir
nzc examples/01_language_fundamentals -o fundamentals -run
```

`-o` selects the output executable. `--emit-ir` writes LLVM IR. `--emit-obj` retains
the object file. `--target <triple>` selects a target triple. `-run` executes the
compiled program.

Toolchain discovery order and configuration are described by `nzc --help`:
`NZ_CLANG`, `NZ_TOOLCHAIN`, `NZ_RUNTIME`, and `NZ_TARGET` can override defaults.
`nzc.json` supplies package roots and standard-library metadata.

## 10. Known boundaries and practical notes

- Array type syntax currently has one `[]` suffix; do not assume arbitrary nested arrays.
- XML support is intentionally limited; the README describes its current single-root/text
  scope.
- JSON supports the documented `JsonValue` accessors and RFC 8259 validation; it does not
  implement arbitrary JavaScript object semantics.
- Security helpers are demo utilities, not production cryptography.
- A feature token in the lexer is not proof that every semantic/backend path is complete.
  Prefer the regression tests and runnable examples as the executable specification.
- The CI workflow builds with LLVM 18.1.x, runs CTest, compiles/runs examples, and verifies
  packaged archives. A local build requires a compatible LLVM development installation.

## 11. Recent standard library additions (2026-12)

### String methods (additional)
- `contains(string)` → bool
- `replace(string from, string to)` → string (first occurrence)
- `replaceAll(string from, string to)` → string
- `split(string delim)` → string[]
- `padLeft(int width, string pad = " ")` → string
- `padRight(int width, string pad = " ")` → string
- `repeat(int times)` → string

### nz.collections
Concrete (non-generic) collections until language generics land:
- `ListInt` / `ListString` — add, get, set, removeAt, pop, contains, indexOf, toArray, toString, join (ListString)
- `MapStringInt` / `MapStringString` — put, get, getOrDefault, containsKey, remove, keySet, clear

Import: `import nz.collections;`

### nz.system enhancements
- `Date.format(string fmt)`, `Date.parse(string)`
- `DateTime.format(string fmt)`, `DateTime.parse(string)`
- Supported tokens: `yyyy`, `MM`, `dd`, `HH`, `mm`, `ss`
- `Regex(pattern)` with `matches`, `find`, `replace` (supports `*`, `?`, `.`)

Full `List<T>` / `Map<K,V>` and function generics remain on the roadmap (parser + semantic + codegen work).

## 12. Generics (type parameters) — MVP

### Class / struct / interface
```nz
class List<T> {
    T[] data;
    void add(T value) { this.data.push(value); }
    T get(int i) => this.data[i];
}

class Map<K, V> {
    void put(K key, V value) { ... }
    V get(K key) { ... }
}
```

### Function type parameters
```nz
T identity<T>(T value) => value;
```

### Instantiation
```nz
List<int> nums = List<int>();
Map<string, int> ages = Map<string, int>();
int x = identity(42);          // type inference for function type args (basic)
string s = identity("NZ");
```

### Notes
- Type parameters are registered in the class/function scope during semantic analysis.
- `List<int>`, `Map<string, int>` are represented as `TypeKind::Generic` with `typeArgs`.
- Codegen monomorphization (generating specialized `List_int`, …) is the next backend step;
  the frontend + stdlib surface is ready.
- Constraints (`T extends Comparable`) are not yet supported.
