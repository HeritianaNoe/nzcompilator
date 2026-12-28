#include "nexus/nexusnative.hpp"
#include "platform_backend.hpp"
#include "page.hpp"
#include <cstdlib>
#include <cstring>
#include <string>
#include <cstdio>
#include <list>
#include <new>

// NEXUS_HEADLESS=1 (CI, servers): report no WebView, so programs never open a window and block.
static bool headless() { const char* v = std::getenv("NEXUS_HEADLESS"); return v && *v && std::strcmp(v, "0") != 0; }

struct NexusApp { nexus::Application app; };
struct NexusWindow { NexusApp* app{}; std::string title, html, url; int width{800},height{600}; void* native{}; };
extern "C" {
NexusApp* nexus_app_create(void){try{return new NexusApp;}catch(...){return nullptr;}}
void nexus_app_destroy(NexusApp* a){delete a;}
int nexus_app_run(NexusApp* a){return a?a->app.run():1;}
void nexus_app_quit(NexusApp* a,int c){if(a)a->app.quit(c);}
NexusWindow* nexus_window_create(NexusApp* a,const NexusWindowOptions* o){
 if (!a || !o || headless()) return nullptr;
 auto* w = new(std::nothrow) NexusWindow;
 if (!w) return nullptr;
 w->app = a;
 w->title = o->title ? o->title : "NZ";
 w->width = o->width > 0 ? o->width : 800;
 w->height = o->height > 0 ? o->height : 600;
 if (o->html) w->html = nexus::page::expand(o->html);
 if (o->url) w->url = o->url;
 nexus::WindowOptions opts; opts.title=w->title; opts.width=w->width; opts.height=w->height;
 opts.resizable=o->resizable!=0; opts.decorated=o->decorated!=0; opts.fullscreen=o->fullscreen!=0;
 w->native=nexus::platform::window_create(a->app.native_handle(),opts,w->html.c_str(),o->url);
 if (!w->native) { delete w; return nullptr; }
 return w;
}
void nexus_window_destroy(NexusWindow*w){if(w){nexus::platform::window_destroy(w->native);delete w;}}
void nexus_window_show(NexusWindow*w){if(w)nexus::platform::window_show(w->native);}
void nexus_window_hide(NexusWindow*w){if(w)nexus::platform::window_hide(w->native);}
void nexus_window_set_title(NexusWindow*w,const char*t){if(w&&t){w->title=t;nexus::platform::window_set_title(w->native,t);}}
void nexus_window_set_size(NexusWindow*w,int x,int y){if(w){w->width=x;w->height=y;nexus::platform::window_set_size(w->native,x,y);}}
void nexus_window_eval(NexusWindow*w,const char*js){if(w)nexus::platform::window_eval(w->native,js);}
int nexus_webview_available(void){return !headless() && nexus::platform::available()?1:0;}
const char* nexus_platform_name(void){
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
}

// Stable integer-handle entry points: safe to declare directly from NZ as `int`.
#include <cstdint>
#include <limits>
static int64_t to_handle(void* p) { return static_cast<int64_t>(reinterpret_cast<intptr_t>(p)); }
static void* from_handle(int64_t h) { return reinterpret_cast<void*>(static_cast<intptr_t>(h)); }
extern "C" {
int64_t nexus_app_create_handle(void) {
    NexusApp* app = nexus_app_create();
    if (!app) return 0;
    if (headless() || !app->app.available()) { nexus_app_destroy(app); return 0; }
    return to_handle(app);
}
void nexus_app_destroy_handle(int64_t h) { nexus_app_destroy(static_cast<NexusApp*>(from_handle(h))); }
int64_t nexus_app_run_handle(int64_t h) { return nexus_app_run(static_cast<NexusApp*>(from_handle(h))); }
void nexus_app_quit_handle(int64_t h, int64_t c) { nexus_app_quit(static_cast<NexusApp*>(from_handle(h)), static_cast<int>(c)); }
int64_t nexus_window_create_handle(int64_t a, const char* title, int64_t width, int64_t height,
                                   const char* html, const char* url) {
    NexusWindowOptions o{}; o.title=title; o.width=static_cast<int>(width); o.height=static_cast<int>(height);
    o.resizable=1; o.decorated=1; o.html=html; o.url=url;
    return to_handle(nexus_window_create(static_cast<NexusApp*>(from_handle(a)), &o));
}
int64_t nexus_window_create_data_handle(int64_t a, const char* title, int64_t width, int64_t height,
                                        const char* html, const char* json) {
    const std::string page = nexus::page::with_data(html, json);
    return nexus_window_create_handle(a, title, width, height, page.c_str(), "");
}
static std::list<std::string> kept;   // NZ keeps the pointer, so the text must stay alive
static const char* keep(std::string message) { kept.push_back(std::move(message)); return kept.back().c_str(); }
// Non-blocking pair, for programs that run work in another thread.
int64_t nexus_window_is_open_handle(int64_t h) {
    auto* w = static_cast<NexusWindow*>(from_handle(h));
    return w && nexus::platform::window_poll(w->native) ? 1 : 0;
}
const char* nexus_window_poll_message_handle(int64_t h) {
    auto* w = static_cast<NexusWindow*>(from_handle(h));
    std::string message;
    return w && nexus::platform::window_take(w->native, message) ? keep(std::move(message)) : "";
}
// JS -> NZ. Returns "" once the window is closed.
const char* nexus_window_wait_message_handle(int64_t h) {
    auto* w = static_cast<NexusWindow*>(from_handle(h));
    std::string message;
    if (!w || !nexus::platform::window_wait(w->native, message)) return "";
    return keep(std::move(message));
}
// NZ -> JS. The text travels as an escaped string literal: it is never run as code.
void nexus_window_post_handle(int64_t h, const char* json) {
    std::string js = "window.nz && window.nz.receive(\"";
    for (const char* p = json ? json : ""; *p; ++p) {
        const unsigned char c = static_cast<unsigned char>(*p);
        if (c == '"' || c == '\\') { js += '\\'; js += *p; }
        else if (c < 32) { char u[8]; std::snprintf(u, sizeof u, "\\u%04x", c); js += u; }
        else js += *p;
    }
    js += "\")";
    nexus_window_eval_handle(h, js.c_str());
}
void nexus_window_destroy_handle(int64_t h) { nexus_window_destroy(static_cast<NexusWindow*>(from_handle(h))); }
void nexus_window_show_handle(int64_t h) { nexus_window_show(static_cast<NexusWindow*>(from_handle(h))); }
void nexus_window_hide_handle(int64_t h) { nexus_window_hide(static_cast<NexusWindow*>(from_handle(h))); }
void nexus_window_eval_handle(int64_t h, const char* js) { nexus_window_eval(static_cast<NexusWindow*>(from_handle(h)), js); }
}
