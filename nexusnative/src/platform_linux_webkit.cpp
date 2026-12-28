#include "platform_backend.hpp"
#include <gtk/gtk.h>
#include <webkit2/webkit2.h>
#include <memory>
#include <queue>
namespace nexus::platform {
struct App { int exit_code{0}; };
struct Window { GtkWidget* top{}; WebKitWebView* view{}; std::queue<std::string> inbox; };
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
 auto* manager=webkit_user_content_manager_new();
 g_signal_connect(manager,"script-message-received::nz",G_CALLBACK(+[](WebKitUserContentManager*,WebKitJavascriptResult* result,gpointer data){
   char* text=jsc_value_to_string(webkit_javascript_result_get_js_value(result));
   if(text){ static_cast<Window*>(data)->inbox.emplace(text); g_free(text); } }),w);
 webkit_user_content_manager_register_script_message_handler(manager,"nz");
 w->view=WEBKIT_WEB_VIEW(webkit_web_view_new_with_user_content_manager(manager)); g_object_unref(manager); gtk_container_add(GTK_CONTAINER(w->top),GTK_WIDGET(w->view));
 if(url&&*url) webkit_web_view_load_uri(w->view,url);
 else if(html&&*html) {
  // Relative URLs (../images, ../audio) resolve against the assets/html folder.
  gchar* base=nullptr;
  if(const char* dir=g_getenv("NEXUS_ASSETS_DIR")){ gchar* full=g_canonicalize_filename(dir,nullptr); gchar* htmlDir=g_build_filename(full,"html","",nullptr); gchar* uri=g_filename_to_uri(htmlDir,nullptr,nullptr); base=g_strconcat(uri,"/",nullptr); g_free(uri); g_free(htmlDir); g_free(full); }
  webkit_web_view_load_html(w->view,html,base); g_free(base);
 }
 else webkit_web_view_load_html(w->view,"<!doctype html><html><body></body></html>",nullptr);
 g_signal_connect(w->top,"destroy",G_CALLBACK(+[](GtkWidget*,gpointer data){ auto* closed=static_cast<Window*>(data); closed->top=nullptr; closed->view=nullptr; if(gtk_main_level()) gtk_main_quit(); }),w);
 return w;
}
bool window_wait(void* p,std::string& out){auto*w=static_cast<Window*>(p); if(!w)return false;
 while(w->inbox.empty()&&w->top) gtk_main_iteration();
 if(!w->top) return false;
 out=w->inbox.front(); w->inbox.pop(); return true;}
bool window_poll(void*p){auto*w=static_cast<Window*>(p);if(!w)return false;
 while(gtk_events_pending()) gtk_main_iteration(); return w->top!=nullptr;}
bool window_take(void*p,std::string&out){auto*w=static_cast<Window*>(p);if(!w||w->inbox.empty())return false;out=w->inbox.front();w->inbox.pop();return true;}
void window_destroy(void* p){auto*w=static_cast<Window*>(p); if(!w)return; if(w->top)gtk_widget_destroy(w->top); delete w;}
void window_show(void*p){auto*w=static_cast<Window*>(p);if(w&&w->top)gtk_widget_show_all(w->top);}
void window_hide(void*p){auto*w=static_cast<Window*>(p);if(w&&w->top)gtk_widget_hide(w->top);}
void window_set_title(void*p,const char*t){auto*w=static_cast<Window*>(p);if(w&&w->top&&t)gtk_window_set_title(GTK_WINDOW(w->top),t);}
void window_set_size(void*p,int x,int y){auto*w=static_cast<Window*>(p);if(w&&w->top)gtk_window_resize(GTK_WINDOW(w->top),x,y);}
void window_eval(void*p,const char*js){auto*w=static_cast<Window*>(p);if(w&&w->view&&js)webkit_web_view_evaluate_javascript(w->view,js,-1,nullptr,nullptr,nullptr,nullptr,nullptr);}
}
