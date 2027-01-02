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

### System and platform information

`nz.system` provides `System.version`, `System.username`, `System.userhome`,
`System.userdir`, and the `Platform` operating-system properties. Date/time and
regex support are separate packages: `nz.system.datetime` and `nz.system.regex`.
On Windows, a console window is created only when `write()` or `readLine()` needs
one; redirected standard streams continue to be used.

`nz.system` also provides `ThreadPool` with a fixed number of workers. Submit
top-level `void` functions, call `wait()` to wait until the queue is idle, and
call `shutdown()` to drain queued work and release the workers. Unhandled task
exceptions are reported by `wait()`/`shutdown()`; pools are also drained before
the program exits.

```nz
import nz.system;
import nz.system.datetime;
import nz.system.regex;

write("OS: {Platform.operatingSystem} {Platform.operatingSystemVersion}");
write("User: {System.username} ({System.userhome})");
write("Date: {Date.now()}");
Regex digits = Regex("\\d+");
bool matched = digits.matches("123");
write("Digits match: {matched}");
```

```nz
import nz.system;

int total = 0;
Lock guard = Lock();
void add(int value) {
    guard.lock();
    total += value;
    guard.unlock();
}

ThreadPool pool = ThreadPool(4);
for (int i = 0; i < 100; i++) pool.submit(add, 1);
pool.wait();
write("total: {total}"); // 100
pool.shutdown();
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

Every `.nz` file (including `main.nz` and `*_test.nz`) must declare its package, e.g. `package app;`.
A file without one is an error.

In `build.json`, each entry of `packages` maps a package name to a file under `root`. Files of
`defaultPackage` are visible to `main.nz` without an import; other packages need `import`.
Package and dotted package-import names contain only lowercase ASCII letters `a`–`z`, with dots separating components.
They must match the directory below `root`: for `defaultPackage` `app`, package `app.utils`
must be stored under `src/utils`. A package declaration that does not match the configured
package name is an error.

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

---

## UI SDK (experimental)

Native multi-platform windows via OS WebView (WebView2 / WebKitGTK / WKWebView) — **no Electron**.

```bash
# Enable the bridge (stub mode works without OS WebView SDKs)
cmake -S . -B build -DNZ_ENABLE_UI=ON

# Optional: real WebView (requires platform SDKs)
cmake -S . -B build -DNZ_ENABLE_UI=ON -DNZ_UI_HAS_WEBVIEW=ON
```

See `sdk/README.md` for architecture, widgets, IPC protocol and examples under `examples/ui/`.

Build targets for distribution:

- `--target=windows` → `.exe` / `.zip`
- `--target=linux` → `.tar.gz`
- `--target=macos-universal` → `.app` / `.zip` (arm64 + x86_64 via `lipo`)

Assets are embedded (see `scripts/embed_assets.sh`) so the binary does not depend on external HTML/CSS/JS paths.

## Fenêtre (nz.ui)

`UI.run()` ouvre une fenêtre « application » d’Edge, Chrome ou Chromium (`NZ_UI_BROWSER` pour en choisir un autre)
et attend sa fermeture. Limites : une seule fenêtre, et pas encore d’appel de JavaScript vers NZ.

## Fonctions de tableau

```nz
import nz.collections;                 // seulement pour toList()

string[] fruits = ["paoma", "akondro", "manga"];
fruits.insert(1, "paiso");             // index de 0 à length()
fruits.reverse();                      // modifie le tableau
fruits.sort();                         // croissant : int, double, string, bool
List<string> list = fruits.toList();   // copie

int[] a = [1, 2, 3];
a.max(); a.min(); a.sum();             // int[] et double[]
```

`max()` et `min()` d’un tableau vide lèvent une exception ; `sum()` vaut 0.
Exemple complet : `examples/array_functions/main.nz`.

## HTML / CSS / JS ao anatin'ny `.nz`

`r"""..."""` (na `r'''...'''`): string maromaro andalana, raisina araka ny nanoratana azy (tsy misy escape, tsy misy interpolation).

```nz
import nz.assets;

string PEJY = r"""
<!doctype html><html><head><style>body { color: red; }</style></head>
<body><img src="images/logo.png"><script>console.log(`ok`);</script></body></html>
""";

string html = Assets.page(Assets.dir("assets"), PEJY);
```

`assets/` dia ho an'ny sary, feo sns. ihany: `images/x.png`, `audio/y.mp3`.

## `=>` sy `filter`

```nz
int ampiana(int a, int b) => a + b;
void ampiana(string s) => write('Salama daholo {s}');

int[] kely = array.filter(n => n < 3);
List<int> list = array.toList();          // import nz.collections;
List<int> ankasa = list.filter(n => n % 2 == 0);
```

`n => fepetra` dia eo amin'ny `filter()` ihany no azo soratana; mahazo mampiasa ny variable manodidina azy izy.

## nz.video

Lecture et écriture de vidéos via FFmpeg. Voir `nzvideo/README.md` et `examples/video/main.nz`.

## Interface graphique : nz.ui.widgets et nz.ui.paint

Bootstrap 5.3.9 et Konva 9.3.18 sont intégrés dans `nz_native` ; tout s'écrit en NZ.

| Sujet | API principale |
|---|---|
| Widgets | `button`, `textField`, `radio`, `checkbox`, `label`, `heading`, `panel`, `row`, `column` |
| Menu / barre | `menu`, `menuItem`, `menuSeparator`, `toolButton`, `toolSeparator` |
| Dialogues | `alert`, `confirm`, `prompt`, `toast` (réponse : événement `dialog`) |
| Événements | `waitEvent()`, `pollEvent()`, `listen(id, "mouseenter")` |
| Modification | `setText`, `setValue`, `setChecked`, `setEnabled`, `setVisible`, `setClass`, `setStyle`, `remove`, `clear`, `value`, `isChecked` |
| JavaScript ↔ NZ | NZ : `js`, `send`, `call`. JS : `nz.register`, `nz.listen`, `nz.emit` |
| Dessin | `Paint.create`, formes, `set...`, `draggable`, `moveTo`, `pen`, `toDataUrl` |

Exemples : `examples/ui_widgets`, `ui_paint`, `ui_js_bridge`, `ui_audio_images`, `ui_video`.
Médias : `assets/{images,audio,video}`. Le WebView lit la vidéo H.264 / WebM ; il ne lit pas le
MPEG-4 Part 2 produit par `VideoWriter`.

## nz.io.csv, nz.io.json, nz.io.xml

- `import nz.io.csv;` : `Csv.parse`, `Csv.stringify`, `Csv.readFile`, `Csv.writeFile` (RFC 4180, `examples/csv`).
- **Breaking change:** `nz.json` is now `nz.io.json`, and `nz.xml` is now `nz.io.xml`.

## HTTPS, nz.test, nz.system.encoding

- `nz.net` speaks `https://` with certificate verification (WinHTTP on Windows, system libcurl elsewhere; `NZ_CA_BUNDLE` adds a private CA on Linux and macOS).
- `nzc test [dir]` runs every `*_test.nz`; `nz.test` gives `assertEquals`, `assertTrue`, `assertThrows` (`examples/testing`).
- `nz.system.encoding` : `Encoding.base64Encode`, `hexEncode`, `urlEncode` and their decoders.

## nz.ui : layouts et widgets (Bootstrap)

`import nz.ui.layouts;` : `HBox`, `VBox`, `GridBox(lignes, colonnes, espace)`, `FlowBox`, `StackBox`, `BorderBox`.
`import nz.ui.widgets;` : `Label`, `Button`, `TextField`, `CheckBox`, `RadioButton`, `ImageView`, `ComboBox`, `ListView`, `AudioPlayer`, `VideoView`, `Panel`, `Menu`, `MenuItem`, `ToolButton`, `ToolSeparator`.
`import nz.ui.paint;` : `PaintBox` (puis `paint()` après `ui.setLayout`).

Tous ont `setStyle(css)`, `setPadding(n)`, `setMargin(n)`, `setMargin(haut, droite, bas, gauche)`, `setVisible(bool)`.
Événements : `bouton.clicked(e)`, `liste.changed(e)`. Exemples : `examples/ui_layouts`, `examples/ui_widget_state`.
