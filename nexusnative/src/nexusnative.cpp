#include "nexus/nexusnative.hpp"
#include "platform_backend.hpp"
#include <stdexcept>
#if defined(_WIN32)
#include <windows.h>
#endif

namespace nexus {
void CommandRouter::allow(std::string command) {
    std::scoped_lock lock(mutex_); allowed_[std::move(command)] = true;
}
void CommandRouter::register_command(std::string command, Handler handler) {
    if (command.empty() || !handler) throw std::invalid_argument("Invalid native command");
    std::scoped_lock lock(mutex_); handlers_.insert_or_assign(std::move(command), std::move(handler));
}
std::string CommandRouter::invoke(std::string_view command, std::string_view payload) {
    Handler handler;
    {
        std::scoped_lock lock(mutex_);
        auto key = std::string(command);
        if (!allowed_.contains(key)) throw std::runtime_error("NexusNative: command denied");
        auto it = handlers_.find(key);
        if (it == handlers_.end()) throw std::runtime_error("NexusNative: unknown command");
        handler = it->second;
    }
    // Never execute user handlers while holding the registry lock.
    return handler(payload);
}
struct Application::Impl { WindowOptions options; void* native{}; int exit_code{0}; };
Application::Application(WindowOptions o):impl_(std::make_unique<Impl>()){
 impl_->options=std::move(o); impl_->native=platform::app_create();
}
Application::~Application(){platform::app_destroy(impl_->native);}
bool Application::available() const noexcept{return platform::available() && impl_->native;}
int Application::run(){return available()?platform::app_run(impl_->native):1;}
void Application::quit(int code){impl_->exit_code=code;platform::app_quit(impl_->native,code);}
CommandRouter& Application::commands() noexcept{return commands_;}
void* Application::native_handle() const noexcept{return impl_->native;}
}
