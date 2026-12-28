#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <mutex>

#if defined(_WIN32)
#  if defined(NEXUS_NATIVE_BUILD)
#    define NEXUS_API __declspec(dllexport)
#  else
#    define NEXUS_API __declspec(dllimport)
#  endif
#elif defined(__GNUC__) || defined(__clang__)
#  define NEXUS_API __attribute__((visibility("default")))
#else
#  define NEXUS_API
#endif

namespace nexus {
struct WindowOptions {
    std::string title{"NZ Application"};
    int width{900}, height{650};
    bool resizable{true}, decorated{true}, fullscreen{false};
};
class NEXUS_API CommandRouter {
public:
    using Handler = std::function<std::string(std::string_view)>;
    void allow(std::string command);
    void register_command(std::string command, Handler handler);
    std::string invoke(std::string_view command, std::string_view json_payload);
private:
    std::mutex mutex_;
    std::unordered_map<std::string, Handler> handlers_;
    std::unordered_map<std::string, bool> allowed_;
};
class NEXUS_API Application {
public:
    explicit Application(WindowOptions options = {});
    ~Application();
    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;
    bool available() const noexcept;
    int run();
    void quit(int code = 0);
    CommandRouter& commands() noexcept;
    void* native_handle() const noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    CommandRouter commands_;
};
}
extern "C" {
typedef struct NexusApp NexusApp;
typedef struct NexusWindow NexusWindow;
typedef struct NexusWindowOptions {
    const char* title;
    int width, height;
    int resizable, decorated, fullscreen;
    const char* html;
    const char* url;
} NexusWindowOptions;
NEXUS_API NexusApp* nexus_app_create(void);
NEXUS_API void nexus_app_destroy(NexusApp*);
NEXUS_API int nexus_app_run(NexusApp*);
NEXUS_API void nexus_app_quit(NexusApp*, int code);
NEXUS_API NexusWindow* nexus_window_create(NexusApp*, const NexusWindowOptions*);
NEXUS_API void nexus_window_destroy(NexusWindow*);
NEXUS_API void nexus_window_show(NexusWindow*);
NEXUS_API void nexus_window_hide(NexusWindow*);
NEXUS_API void nexus_window_set_title(NexusWindow*, const char*);
NEXUS_API void nexus_window_set_size(NexusWindow*, int, int);
NEXUS_API void nexus_window_eval(NexusWindow*, const char*);
NEXUS_API int nexus_webview_available(void);
NEXUS_API const char* nexus_platform_name(void);
// Integer-handle ABI for NZ FFI (NZ `int` is signed 64-bit).
NEXUS_API int64_t nexus_app_create_handle(void);
NEXUS_API void nexus_app_destroy_handle(int64_t app);
NEXUS_API int64_t nexus_app_run_handle(int64_t app);
NEXUS_API void nexus_app_quit_handle(int64_t app, int64_t code);
NEXUS_API int64_t nexus_window_create_handle(int64_t app, const char* title,
                                              int64_t width, int64_t height,
                                              const char* html, const char* url);
NEXUS_API int64_t nexus_window_create_data_handle(int64_t app, const char* title,
                                                   int64_t width, int64_t height,
                                                   const char* html, const char* json);
NEXUS_API const char* nexus_window_wait_message_handle(int64_t window);
NEXUS_API int64_t nexus_window_is_open_handle(int64_t window);
NEXUS_API const char* nexus_window_poll_message_handle(int64_t window);
NEXUS_API void nexus_window_post_handle(int64_t window, const char* json);
NEXUS_API void nexus_window_destroy_handle(int64_t window);
NEXUS_API void nexus_window_show_handle(int64_t window);
NEXUS_API void nexus_window_hide_handle(int64_t window);
NEXUS_API void nexus_window_eval_handle(int64_t window, const char* javascript);
}
