/**
 * Windows WebView2 host (stub skeleton).
 *
 * Real implementation needs:
 *   - WebView2 SDK (Microsoft.Web.WebView2)
 *   - CreateCoreWebView2Environment / Controller
 *   - NavigateToString or custom scheme for assets://
 *   - WebMessageReceived → IPC
 *
 * Compile with: -DNZ_UI_HAS_WEBVIEW and link WebView2Loader.
 */
#include "../../include/nz_ui_bridge.h"

#if defined(_WIN32) && defined(NZ_UI_HAS_WEBVIEW)

/* TODO: full WebView2 integration.
 * For the scaffold we keep the common fallback until the loader is present.
 */

#endif
