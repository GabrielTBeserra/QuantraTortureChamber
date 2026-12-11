#pragma once

#include <memory>
#include <vector>
#include <string>
#include <mutex>
#include <unordered_map>
#include <functional>
#include <quantra/types.hpp>
#include <quantra/window.hpp>
#include <quantra/ipc.hpp>
#include <quantra/event.hpp>
#include <quantra/thread_pool.hpp>

namespace quantra {

class App {
public:
    App();
    ~App();

    // out_id (optional) receives the created window's id — needed for
    // emit_to_window / window_create responses.
    std::shared_ptr<IWindow> create_window(const WindowOptions& options = {}, uint64_t* out_id = nullptr);

    // dev_url overrides dist/url when non-empty (used by `quantra dev`).
    std::shared_ptr<IWindow> create_window_from_config(const std::string& config_file = "quantra.config.json",
                                                       const std::string& dev_url = "");

    void handle(const std::string& cmd, CommandHandler handler);
    void handle_async(const std::string& cmd, AsyncCommandHandler handler);
    // Handler receives a std::stop_token — signalled when JS aborts the call.
    void handle_async_cancellable(const std::string& cmd, CancellableAsyncCommandHandler handler);

    void emit(const std::string& event, const json& payload);
    // Emit to one window only (also notifies native event listeners).
    void emit_to_window(uint64_t window_id, const std::string& event, const json& payload);

    // Marshal work onto the UI/main thread (needed for window creation and
    // other OS calls that must not run inside an IPC callback).
    void run_on_ui_thread(std::function<void()> task);

    int run();
    void quit(int exit_code = 0);

    IPCDispatcher& ipc() { return ipc_; }
    EventBus& events() { return event_bus_; }
    ThreadPool& pool() { return thread_pool_; }

    std::shared_ptr<IWindow> find_window(IWebView* webview);
    std::shared_ptr<IWindow> find_window_by_id(uint64_t id);
    WindowOptions options_for(IWebView* webview);
    const WindowOptions& last_window_options() const { return last_options_; }

    // Pending deep-link URL from process launch args ("myapp://..." when the
    // OS invoked the app via a registered protocol).
    const std::string& launch_url() const { return launch_url_; }

private:
    void on_window_closed(std::shared_ptr<IWindow> window);
    void wire_window(std::shared_ptr<IWindow> window, uint64_t id);
    WindowOptions parse_config_file(const std::string& config_file);
    void validate_options(WindowOptions& options);
    void detect_launch_url();

    ThreadPool thread_pool_;
    EventBus event_bus_;
    IPCDispatcher ipc_;
    std::mutex windows_mutex_;
    std::vector<std::pair<uint64_t, std::shared_ptr<IWindow>>> windows_;
    std::unordered_map<uint64_t, WindowOptions> window_options_;
    // Closed windows are kept here briefly — destroying a window inside its
    // own WndProc is unsafe. Drained at the start of create_window().
    std::vector<std::shared_ptr<IWindow>> retired_windows_;
    WindowOptions last_options_;
    std::string launch_url_;
    uint64_t next_window_id_ = 0;
    bool running_ = false;
    int exit_code_ = 0;
};

} // namespace quantra
