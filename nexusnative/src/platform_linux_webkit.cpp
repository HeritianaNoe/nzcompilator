#include "platform_backend.hpp"
#include <gtk/gtk.h>
#include <webkit2/webkit2.h>
#include <memory>
namespace nexus::platform {
struct App { int exit_code{0}; };
struct Window { GtkWidget* top{}; WebKitWebView* view{}; };
void* app_create(){ if(!gtk_init_check(nullptr,nullptr)) return nullptr; return new App; }
int app_run(void* p){ if(!p) return 1; gtk_main(); return static_cast<App*>(p)->exit_code; }
void app_quit(void* p,int code){ if(p) static_cast<App*>(p)->exit_code=code; if(gtk_main_level()) gtk_main_quit(); }
void app_destroy(void* p){ delete static_cast<App*>(p); }
bool available() noexcept{return gtk_init_check(nullptr,nullptr)!=FALSE;} // false without a display
void* window_create(void* app,const WindowOptions& o,const char* html,const char* url){
 if(!app) return nullptr;
 auto* w=new Window; w->top=gtk_window_new(GTK_WINDOW_TOPLEVEL);
 gtk_window_set_title(GTK_WINDOW(w->top),o.title.c_str()); gtk_window_set_default_size(GTK_WINDOW(w->top),o.width,o.height);
 gtk_window_set_resizable(GTK_WINDOW(w->top),o.resizable);
 gtk_window_set_decorated(GTK_WINDOW(w->top),o.decorated);
 if(o.fullscreen) gtk_window_fullscreen(GTK_WINDOW(w->top));
 w->view=WEBKIT_WEB_VIEW(webkit_web_view_new()); gtk_container_add(GTK_CONTAINER(w->top),GTK_WIDGET(w->view));
 if(url&&*url) webkit_web_view_load_uri(w->view,url);
 else if(html&&*html) webkit_web_view_load_html(w->view,html,nullptr);
 else webkit_web_view_load_html(w->view,"<!doctype html><html><body></body></html>",nullptr);
 g_signal_connect(w->top,"destroy",G_CALLBACK(+[](GtkWidget*,gpointer data){ auto* closed=static_cast<Window*>(data); closed->top=nullptr; closed->view=nullptr; if(gtk_main_level()) gtk_main_quit(); }),w);
 return w;
}
void window_destroy(void* p){auto*w=static_cast<Window*>(p); if(!w)return; if(w->top)gtk_widget_destroy(w->top); delete w;}
void window_show(void*p){auto*w=static_cast<Window*>(p);if(w&&w->top)gtk_widget_show_all(w->top);}
void window_hide(void*p){auto*w=static_cast<Window*>(p);if(w&&w->top)gtk_widget_hide(w->top);}
void window_set_title(void*p,const char*t){auto*w=static_cast<Window*>(p);if(w&&w->top&&t)gtk_window_set_title(GTK_WINDOW(w->top),t);}
void window_set_size(void*p,int x,int y){auto*w=static_cast<Window*>(p);if(w&&w->top)gtk_window_resize(GTK_WINDOW(w->top),x,y);}
void window_eval(void*p,const char*js){auto*w=static_cast<Window*>(p);if(w&&w->view&&js)webkit_web_view_evaluate_javascript(w->view,js,-1,nullptr,nullptr,nullptr,nullptr,nullptr);}
}
