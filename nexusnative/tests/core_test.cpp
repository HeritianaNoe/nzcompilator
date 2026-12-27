#include "nexus/nexusnative.hpp"
#include <cassert>
#include <stdexcept>
#include <string>

int main() {
    nexus::CommandRouter router;
    router.register_command("echo", [](std::string_view payload) {
        return std::string(payload);
    });
    bool denied = false;
    try { (void)router.invoke("echo", "{} "); }
    catch (const std::runtime_error&) { denied = true; }
    assert(denied);
    router.allow("echo");
    assert(router.invoke("echo", "{\"ok\":true}") == "{\"ok\":true}");

    NexusApp* app = nexus_app_create();
    assert(app != nullptr);
    NexusWindowOptions opts{};
    opts.title = "NZ test"; opts.width = 640; opts.height = 480;
    NexusWindow* win = nexus_window_create(app, &opts);
    if (nexus_webview_available()) {
        assert(win != nullptr);
        nexus_window_set_title(win, "NZ updated");
        nexus_window_set_size(win, 800, 600);
        nexus_window_destroy(win);
    } else {
        assert(win == nullptr);
    }
    nexus_app_destroy(app);
    assert(nexus_platform_name() != nullptr);
    const int64_t appHandle = nexus_app_create_handle();
    if (nexus_webview_available()) {
        assert(appHandle != 0);
        nexus_app_destroy_handle(appHandle);
    } else {
        assert(appHandle == 0);
    }
    return 0;
}
