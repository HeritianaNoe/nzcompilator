#include "platform_backend.hpp"
namespace nexus::platform {
void* app_create(){return nullptr;} int app_run(void*){return 1;} void app_quit(void*,int){}
void app_destroy(void*){} bool available() noexcept{return false;}
void* window_create(void*,const WindowOptions&,const char*,const char*){return nullptr;}
void window_destroy(void*){} void window_show(void*){} void window_hide(void*){}
void window_set_title(void*,const char*){} void window_set_size(void*,int,int){} void window_eval(void*,const char*){}
bool window_wait(void*,std::string&){return false;}
bool window_poll(void*){return false;}
bool window_take(void*,std::string&){return false;}
}
