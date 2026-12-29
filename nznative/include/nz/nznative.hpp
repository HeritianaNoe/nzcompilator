#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <mutex>

#if defined(_WIN32)
#  if defined(NZ_NATIVE_BUILD)
#    define NZ_API __declspec(dllexport)
#  else
#    define NZ_API __declspec(dllimport)
#  endif
#elif defined(__GNUC__) || defined(__clang__)
#  define NZ_API __attribute__((visibility("default")))
#else
#  define NZ_API
#endif

namespace nz {
struct WindowOptions {
    std::string title{"NZ Application"};
    int width{900}, height{650};
    bool resizable{true}, decorated{true}, fullscreen{false};
};
class NZ_API CommandRouter {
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
class NZ_API Application {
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
typedef struct NZApp NZApp;
typedef struct NZWindow NZWindow;
typedef struct NZWindowOptions {
    const char* title;
    int width, height;
    int resizable, decorated, fullscreen;
    const char* html;
    const char* url;
} NZWindowOptions;
NZ_API NZApp* nz_app_create(void);
NZ_API void nz_app_destroy(NZApp*);
NZ_API int nz_app_run(NZApp*);
NZ_API void nz_app_quit(NZApp*, int code);
NZ_API NZWindow* nz_window_create(NZApp*, const NZWindowOptions*);
NZ_API void nz_window_destroy(NZWindow*);
NZ_API void nz_window_show(NZWindow*);
NZ_API void nz_window_hide(NZWindow*);
NZ_API void nz_window_set_title(NZWindow*, const char*);
NZ_API void nz_window_set_size(NZWindow*, int, int);
NZ_API void nz_window_eval(NZWindow*, const char*);
NZ_API int nz_webview_available(void);
NZ_API const char* nz_platform_name(void);
// Integer-handle ABI for NZ FFI (NZ `int` is signed 64-bit).
NZ_API int64_t nz_app_create_handle(void);
NZ_API void nz_app_destroy_handle(int64_t app);
NZ_API int64_t nz_app_run_handle(int64_t app);
NZ_API void nz_app_quit_handle(int64_t app, int64_t code);
NZ_API int64_t nz_window_create_handle(int64_t app, const char* title,
                                              int64_t width, int64_t height,
                                              const char* html, const char* url);
NZ_API int64_t nz_window_create_data_handle(int64_t app, const char* title,
                                                   int64_t width, int64_t height,
                                                   const char* html, const char* json);
NZ_API const char* nz_window_wait_message_handle(int64_t window);
NZ_API int64_t nz_window_is_open_handle(int64_t window);
NZ_API const char* nz_window_poll_message_handle(int64_t window);
NZ_API void nz_window_post_handle(int64_t window, const char* json);
NZ_API void nz_window_destroy_handle(int64_t window);
NZ_API void nz_window_show_handle(int64_t window);
NZ_API void nz_window_hide_handle(int64_t window);
NZ_API void nz_window_eval_handle(int64_t window, const char* javascript);
}
