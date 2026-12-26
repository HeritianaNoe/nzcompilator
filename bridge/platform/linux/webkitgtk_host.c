/**
 * Linux WebKitGTK host (stub skeleton).
 *
 * Real implementation needs:
 *   - webkit2gtk-4.1 (or 4.0)
 *   - GtkApplication + WebKitWebView
 *   - custom URI scheme "assets" registered via webkit_web_context_register_uri_scheme
 *   - script message handlers for IPC
 *
 * Compile with: -DNZ_UI_HAS_WEBVIEW and pkg-config webkit2gtk-4.1
 */
#include "../../include/nz_ui_bridge.h"

#if defined(__linux__) && defined(NZ_UI_HAS_WEBVIEW)

/* TODO: full WebKitGTK integration. */

#endif
