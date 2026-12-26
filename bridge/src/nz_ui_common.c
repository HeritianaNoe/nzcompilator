/**
 * Common NZ UI bridge logic (platform-agnostic).
 * Platform-specific WebView hosts live under bridge/platform/.
 */
#include "nz_ui_bridge.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>

/* ---------- Simple asset table (name -> {data, len, mime}) ---------- */
#define NZ_UI_MAX_ASSETS 256

typedef struct {
    char*   name;
    uint8_t* data;
    size_t  len;
    char*   mime;
} NzUiAsset;

static NzUiAsset g_assets[NZ_UI_MAX_ASSETS];
static int       g_asset_count = 0;
static NzUiLogFn g_logger = NULL;

static void log_msg(const char* level, const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (g_logger) g_logger(level, buf);
    else fprintf(stderr, "[nz-ui %s] %s\n", level, buf);
}

void nz_ui_set_logger(NzUiLogFn fn) { g_logger = fn; }

void nz_ui_asset_register(const char* name, const uint8_t* data, size_t len, const char* mime) {
    if (!name || g_asset_count >= NZ_UI_MAX_ASSETS) return;
    /* replace if exists */
    for (int i = 0; i < g_asset_count; i++) {
        if (strcmp(g_assets[i].name, name) == 0) {
            free(g_assets[i].data);
            free(g_assets[i].mime);
            g_assets[i].data = (uint8_t*)malloc(len);
            if (g_assets[i].data) memcpy(g_assets[i].data, data, len);
            g_assets[i].len  = len;
            g_assets[i].mime = mime ? strdup(mime) : NULL;
            return;
        }
    }
    NzUiAsset* a = &g_assets[g_asset_count++];
    a->name = strdup(name);
    a->data = (uint8_t*)malloc(len);
    if (a->data) memcpy(a->data, data, len);
    a->len  = len;
    a->mime = mime ? strdup(mime) : NULL;
}

void nz_ui_asset_register_str(const char* name, const char* content, const char* mime) {
    if (!content) return;
    nz_ui_asset_register(name, (const uint8_t*)content, strlen(content), mime ? mime : "text/plain; charset=utf-8");
}

const char* nz_ui_asset_get(const char* name, size_t* out_len) {
    if (!name) return NULL;
    for (int i = 0; i < g_asset_count; i++) {
        if (strcmp(g_assets[i].name, name) == 0) {
            if (out_len) *out_len = g_assets[i].len;
            return (const char*)g_assets[i].data;
        }
    }
    return NULL;
}

void nz_ui_asset_clear(void) {
    for (int i = 0; i < g_asset_count; i++) {
        free(g_assets[i].name);
        free(g_assets[i].data);
        free(g_assets[i].mime);
    }
    g_asset_count = 0;
}

/* ---------- Minimal JSON string helpers (no full parser) ---------- */
static char* dup_printf(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) return NULL;
    char* s = (char*)malloc((size_t)n + 1);
    if (!s) return NULL;
    va_start(ap, fmt);
    vsnprintf(s, (size_t)n + 1, fmt, ap);
    va_end(ap);
    return s;
}

char* nz_ui_ipc_make_request(int64_t id, const char* method, const char* params_json) {
    if (!method) method = "";
    if (!params_json) params_json = "null";
    return dup_printf("{\"id\":%lld,\"method\":\"%s\",\"params\":%s}",
                      (long long)id, method, params_json);
}

char* nz_ui_ipc_make_response(int64_t id, const char* result_json, const char* error) {
    if (error) {
        return dup_printf("{\"id\":%lld,\"error\":{\"message\":\"%s\"}}",
                          (long long)id, error);
    }
    if (!result_json) result_json = "null";
    return dup_printf("{\"id\":%lld,\"result\":%s}", (long long)id, result_json);
}

char* nz_ui_ipc_make_event(const char* event, const char* data_json) {
    if (!event) event = "";
    if (!data_json) data_json = "null";
    return dup_printf("{\"event\":\"%s\",\"data\":%s}", event, data_json);
}

/* ---------- Fallback stubs when no WebView is linked ---------- */
#if !defined(NZ_UI_HAS_WEBVIEW)

static bool g_available = false;

bool nz_ui_webview_available(void) { return g_available; }
const char* nz_ui_platform_name(void) {
#if defined(_WIN32)
    return "windows";
#elif defined(__APPLE__)
    return "macos";
#elif defined(__linux__)
    return "linux";
#else
    return "unknown";
#endif
}

NzUiApp* nz_ui_app_create(void) {
    log_msg("warn", "WebView not available — UI disabled (fallback stub)");
    return (NzUiApp*)1; /* non-null dummy */
}
void nz_ui_app_destroy(NzUiApp* app) { (void)app; }
int  nz_ui_app_run(NzUiApp* app) {
    (void)app;
    log_msg("error", "nz_ui_app_run: no WebView backend compiled in");
    return 1;
}
void nz_ui_app_quit(NzUiApp* app, int code) { (void)app; (void)code; }

NzUiWindow* nz_ui_window_create(NzUiApp* app, const NzUiWindowOptions* opts) {
    (void)app; (void)opts;
    log_msg("error", "nz_ui_window_create: no WebView backend");
    return NULL;
}
void nz_ui_window_destroy(NzUiWindow* win) { (void)win; }
void nz_ui_window_show(NzUiWindow* win) { (void)win; }
void nz_ui_window_hide(NzUiWindow* win) { (void)win; }
void nz_ui_window_set_title(NzUiWindow* win, const char* title) { (void)win; (void)title; }
void nz_ui_window_set_size(NzUiWindow* win, int w, int h) { (void)win; (void)w; (void)h; }
void nz_ui_window_eval(NzUiWindow* win, const char* js) { (void)win; (void)js; }
void nz_ui_window_eval_async(NzUiWindow* win, const char* js,
                             void (*cb)(const char*, void*), void* user) {
    (void)win; (void)js;
    if (cb) cb("null", user);
}
void nz_ui_window_on(NzUiWindow* win, const char* event, NzUiEventCallback cb, void* user) {
    (void)win; (void)event; (void)cb; (void)user;
}
void nz_ui_window_set_ipc_handler(NzUiWindow* win, NzUiIpcCallback cb, void* user) {
    (void)win; (void)cb; (void)user;
}

#endif /* !NZ_UI_HAS_WEBVIEW */
