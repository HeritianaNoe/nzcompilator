#include "nz/nznative.hpp"
#include <cassert>
#include <stdexcept>
#include <string>

int main() {
    nz::CommandRouter router;
    router.register_command("echo", [](std::string_view payload) {
        return std::string(payload);
    });
    bool denied = false;
    try { (void)router.invoke("echo", "{} "); }
    catch (const std::runtime_error&) { denied = true; }
    assert(denied);
    router.allow("echo");
    assert(router.invoke("echo", "{\"ok\":true}") == "{\"ok\":true}");

    NZApp* app = nz_app_create();
    assert(app != nullptr);
    NZWindowOptions opts{};
    opts.title = "NZ test"; opts.width = 640; opts.height = 480;
    NZWindow* win = nz_window_create(app, &opts);
    if (nz_webview_available()) {
        assert(win != nullptr);
        nz_window_set_title(win, "NZ updated");
        nz_window_set_size(win, 800, 600);
        nz_window_destroy(win);
    } else {
        assert(win == nullptr);
    }
    nz_app_destroy(app);
    assert(nz_platform_name() != nullptr);
    const int64_t appHandle = nz_app_create_handle();
    if (nz_webview_available()) {
        assert(appHandle != 0);
        nz_app_destroy_handle(appHandle);
    } else {
        assert(appHandle == 0);
    }
    return 0;
}
