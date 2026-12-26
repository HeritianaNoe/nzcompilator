/**
 * NZ UI Bridge — native <-> WebView IPC
 *
 * JSON message protocol:
 *   { "id": number|string, "method": string, "params": any }
 *   response / event: { "id": ..., "result": ..., "error": ... } or { "event": string, "data": any }
 *
 * Platform WebView hosts implement the functions marked PLATFORM.
 * Common layer (bridge/src) provides JSON helpers, asset registry and event loop glue.
 */
#ifndef NZ_UI_BRIDGE_H
#define NZ_UI_BRIDGE_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---------- Opaque handles ---------- */
typedef struct NzUiWindow NzUiWindow;
typedef struct NzUiApp    NzUiApp;

/* ---------- Callbacks ---------- */
typedef void (*NzUiEventCallback)(const char* event, const char* json_data, void* user);
typedef void (*NzUiIpcCallback)(const char* request_json, void* user);

/* ---------- Application ---------- */
NzUiApp*   nz_ui_app_create(void);
void       nz_ui_app_destroy(NzUiApp* app);
int        nz_ui_app_run(NzUiApp* app);          /* blocking event loop, returns exit code */
void       nz_ui_app_quit(NzUiApp* app, int code);

/* ---------- Window ---------- */
typedef struct {
    const char* title;
    int         width;
    int         height;
    int         min_width;
    int         min_height;
    bool        resizable;
    bool        fullscreen;
    bool        decorated;       /* title bar */
    const char* html;            /* initial HTML (or NULL) */
    const char* url;             /* or load from URL / assets:// */
} NzUiWindowOptions;

NzUiWindow* nz_ui_window_create(NzUiApp* app, const NzUiWindowOptions* opts);
void        nz_ui_window_destroy(NzUiWindow* win);
void        nz_ui_window_show(NzUiWindow* win);
void        nz_ui_window_hide(NzUiWindow* win);
void        nz_ui_window_set_title(NzUiWindow* win, const char* title);
void        nz_ui_window_set_size(NzUiWindow* win, int w, int h);
void        nz_ui_window_eval(NzUiWindow* win, const char* js);          /* fire-and-forget */
void        nz_ui_window_eval_async(NzUiWindow* win, const char* js,
                                    void (*cb)(const char* result_json, void*), void* user);
void        nz_ui_window_on(NzUiWindow* win, const char* event, NzUiEventCallback cb, void* user);
void        nz_ui_window_set_ipc_handler(NzUiWindow* win, NzUiIpcCallback cb, void* user);

/* ---------- Assets (embedded or assets://) ---------- */
void        nz_ui_asset_register(const char* name, const uint8_t* data, size_t len, const char* mime);
const char* nz_ui_asset_get(const char* name, size_t* out_len);          /* returns NULL if missing */
void        nz_ui_asset_clear(void);

/* Convenience: register a null-terminated string as UTF-8 text asset */
void        nz_ui_asset_register_str(const char* name, const char* content, const char* mime);

/* ---------- IPC helpers (JSON) ---------- */
/* Build a request string (caller frees). Simple helper; full JSON via nz.json on NZ side. */
char*       nz_ui_ipc_make_request(int64_t id, const char* method, const char* params_json);
char*       nz_ui_ipc_make_response(int64_t id, const char* result_json, const char* error);
char*       nz_ui_ipc_make_event(const char* event, const char* data_json);

/* ---------- Platform status ---------- */
bool        nz_ui_webview_available(void);   /* false → use fallback / print error */
const char* nz_ui_platform_name(void);       /* "windows" | "linux" | "macos" | "unknown" */

/* ---------- Error / logging ---------- */
typedef void (*NzUiLogFn)(const char* level, const char* msg);
void        nz_ui_set_logger(NzUiLogFn fn);

#ifdef __cplusplus
}
#endif

#endif /* NZ_UI_BRIDGE_H */
