#pragma once
#include "nexus/nexusnative.hpp"
namespace nexus::platform {
void* app_create();
int app_run(void* app);
void app_quit(void* app, int code);
void app_destroy(void* app);
bool available() noexcept;
void* window_create(void* app, const WindowOptions& options, const char* html, const char* url);
void window_destroy(void* window);
void window_show(void* window);
void window_hide(void* window);
void window_set_title(void* window, const char* title);
void window_set_size(void* window, int width, int height);
void window_eval(void* window, const char* javascript);
}
