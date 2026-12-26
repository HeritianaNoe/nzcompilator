# Quality, security & error handling (NZ UI)

## WebView availability

- `nz_ui_webview_available()` returns false when the binary was built without a platform host or the OS component is missing.
- In that case the C bridge logs a clear error and `UI.run()` returns a non-zero exit code. Applications should check `UI.webviewAvailable()` early.

## Sandboxing & CSP

Recommended defaults applied by platform hosts (when fully implemented):

- **CSP**: `default-src 'self' assets:; script-src 'self' assets: 'unsafe-inline'; style-src 'self' assets: 'unsafe-inline'; img-src 'self' assets: data:; connect-src 'none'`
- Disable remote navigation / file:// unless the application explicitly enables it.
- Disable developer tools in release builds.
- WebView process isolation (WebView2 / WebKit) is left at OS defaults.

## IPC

- All messages are JSON. Unparseable messages are dropped and logged.
- Method names are application-defined; the bridge does not execute arbitrary code from JS beyond the registered handlers on the NZ side.
- Large payloads should be avoided; prefer short commands + asset references.

## Asset embedding

- Use `scripts/embed_assets.sh` (bash + `od`, no Python) to produce `embedded_assets.h`.
- Register at startup with `nz_ui_register_embedded_assets()`.
- Runtime `assets://` scheme is served only from the registered table — no filesystem access.

## Fallbacks

| Situation                         | Behaviour                                      |
|-----------------------------------|------------------------------------------------|
| No WebView linked                 | Stub functions, log + non-zero exit            |
| WebView DLL/so missing at runtime | Detected by host, same as above                |
| Asset not found                   | `nz_ui_asset_get` returns NULL                 |
| JS exception in page              | Isolated to the WebView; does not crash NZ     |

## Testing

- Unit: asset register/get, IPC string helpers.
- Integration: examples under `examples/ui/` (once hosts are complete).
- CI: `.github/workflows/build-ui.yml` builds the bridge stub on Linux/macOS/Windows.
