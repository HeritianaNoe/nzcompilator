# NZ UI SDK (Widgets)

Native multi-platform UI for NZ programs — **no Electron**.

NZ backend + OS-native WebView (WebView2 / WebKitGTK / WKWebView) + HTML5/CSS3/JS vanilla.

Inspired by Tauri, but the language runtime and IPC are pure NZ + C.

## Architecture

```
┌─────────────────────────────────────────────┐
│  NZ program  (lib/nz/ui.nz)                 │
│  Window, Button, Input, Table, Modal...     │
└──────────────────┬──────────────────────────┘
                   │  IPC (JSON messages)
┌──────────────────▼──────────────────────────┐
│  Bridge (C)                                 │
│  - message queue / callbacks                │
│  - assets:// protocol / embedded resources  │
│  - platform WebView host                    │
└──────────────────┬──────────────────────────┘
                   │
     ┌─────────────┼─────────────┐
     ▼             ▼             ▼
 WebView2      WebKitGTK     WKWebView
 (Windows)      (Linux)       (macOS)
```

## Directory layout

```
sdk/
  README.md
  css/           shared styles
  js/            nz-ui.js  (widget API + IPC client)
  widgets/       individual widget HTML snippets / templates
bridge/
  include/       nz_ui_bridge.h
  src/           common IPC + asset embedding
  platform/
    windows/     WebView2 host
    linux/       WebKitGTK host
    macos/       WKWebView host
lib/nz/ui.nz     NZ language bindings
examples/ui/     working demos
```

## Quick start (example)

```nz
import nz.ui;
import nz.system;

void main() {   // or top-level statements
    Window win = Window.create("Hello NZ", 800, 600);
    win.setHtml(UI.asset("index.html"));
    win.on("ready", () => {
        win.eval("document.getElementById('title').textContent = 'Ready';");
    });
    win.show();
    UI.run();   // event loop
}
```

## Build targets

```bash
nzc build . --target=windows
nzc build . --target=linux
nzc build . --target=macos-universal
```

Assets (HTML/CSS/JS) are embedded into the binary (or app bundle) so there are no fragile relative paths at runtime.

## Requirements / Constraints

- No Python in runtime or tooling.
- Fallback when WebView is missing (clear error or headless message).
- Basic CSP + sandboxing on the WebView.
- GitHub Actions produce the three platform artifacts.
