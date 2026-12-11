#include <quantra/app.hpp>
#include <quantra/logger.hpp>
#include <quantra/version.hpp>
#include <quantra/platform_services.hpp>
#include <quantra/builtin_commands.hpp>
#include <cstdlib>
#include <cctype>
#include <fstream>
#include <iostream>
#include <filesystem>

#if defined(_WIN32)
#include "platform/windows/win32_window.hpp"
#elif defined(__linux__)
#include "platform/linux/gtk_window.hpp"
#include <glib.h>
#elif defined(__APPLE__)
#include "platform/macos/cocoa_window.h"
#include "platform/macos/app_loop.h"
#include <crt_externs.h>
#endif

namespace quantra {

App::App() : ipc_(thread_pool_, event_bus_) {
    ipc_.set_event_relay([this](const std::string& event, const json& payload, uint64_t target) {
        if (target == 0) {
            emit(event, payload);
        } else {
            emit_to_window(target, event, payload);
        }
    });
    detect_launch_url();
    register_builtin_commands(*this);
}

App::~App() {
    quit(0);
}

void App::wire_window(std::shared_ptr<IWindow> window, uint64_t id) {
    window->set_on_closed([this, window]() {
        on_window_closed(window);
    });
    window->set_window_event_callback([this, id](const std::string& name, const json& payload) {
        std::shared_ptr<IWindow> w = find_window_by_id(id);
        if (w && w->get_webview()) {
            ipc_.emit_to_webview("window:" + name, payload, w->get_webview());
        }
        event_bus_.emit("window:" + name, payload);
    });
    window->set_menu_event_callback([this, id](const std::string& menu_id) {
        std::shared_ptr<IWindow> w = find_window_by_id(id);
        json payload = {{"id", menu_id}, {"windowId", id}};
        if (w && w->get_webview()) {
            ipc_.emit_to_webview("menu:selected", payload, w->get_webview());
        }
        event_bus_.emit("menu:selected", payload);
    });
    if (!window->get_webview()) return;
    auto webview = window->get_webview();
    webview->set_message_handler([this, webview](const std::string& raw) {
        this->ipc_.handle_message(raw, webview);
    });
}

std::shared_ptr<IWindow> App::create_window(const WindowOptions& options, uint64_t* out_id) {
    // Drain destroyed windows while it's safe (we're not inside a WndProc).
    retired_windows_.clear();

    WindowOptions opts = options;
    validate_options(opts);
    std::string preload_script = IPCDispatcher::get_client_script();
    std::shared_ptr<IWindow> window;

#if defined(_WIN32)
    window = std::make_shared<Win32Window>(opts, preload_script);
#elif defined(__linux__)
    window = std::make_shared<GtkWindowImpl>(opts, preload_script);
#elif defined(__APPLE__)
    window = std::make_shared<CocoaWindowImpl>(opts, preload_script);
#else
    #error "Platform not supported yet by Quantra"
#endif

    uint64_t id = ++next_window_id_;
    wire_window(window, id);
    {
        std::lock_guard<std::mutex> lock(windows_mutex_);
        windows_.emplace_back(id, window);
        window_options_[id] = opts;
    }
    last_options_ = opts;
    if (out_id) *out_id = id;

    if (!opts.menu.is_null() && opts.menu.is_array()) {
        window->set_menu(opts.menu);
    }
    if (!opts.tray_menu.is_null() && opts.tray_menu.is_array()) {
        window->set_tray_menu(opts.tray_menu);
    }
    return window;
}

void App::on_window_closed(std::shared_ptr<IWindow> window) {
    {
        std::lock_guard<std::mutex> lock(windows_mutex_);
        for (auto it = windows_.begin(); it != windows_.end(); ++it) {
            if (it->second == window) {
                retired_windows_.push_back(it->second); // keep alive; we're inside its WndProc
                window_options_.erase(it->first);
                windows_.erase(it);
                break;
            }
        }
    }
    if (windows_.empty()) {
        quit(exit_code_);
    }
}

std::shared_ptr<IWindow> App::find_window(IWebView* webview) {
    std::lock_guard<std::mutex> lock(windows_mutex_);
    for (auto& [id, w] : windows_) {
        if (w && w->get_webview().get() == webview) return w;
    }
    return nullptr;
}

std::shared_ptr<IWindow> App::find_window_by_id(uint64_t id) {
    std::lock_guard<std::mutex> lock(windows_mutex_);
    for (auto& [wid, w] : windows_) {
        if (wid == id) return w;
    }
    return nullptr;
}

WindowOptions App::options_for(IWebView* webview) {
    std::lock_guard<std::mutex> lock(windows_mutex_);
    for (auto& [id, w] : windows_) {
        if (w && w->get_webview().get() == webview) {
            auto it = window_options_.find(id);
            if (it != window_options_.end()) return it->second;
            break; // known window, missing options — do NOT fall back blindly
        }
    }
    // Fallback only when a single window exists — a retired window's webview
    // must never inherit another window's allowlist.
    return windows_.size() <= 1 ? last_options_ : WindowOptions{};
}

void App::validate_options(WindowOptions& options) {
    if (options.width <= 0) {
        log().warn("config width <= 0, clamped to 1024");
        options.width = 1024;
    }
    if (options.height <= 0) {
        log().warn("config height <= 0, clamped to 768");
        options.height = 768;
    }
    if (options.min_width <= 0) options.min_width = 1;
    if (options.min_height <= 0) options.min_height = 1;
    if (options.min_width > options.width) {
        log().warn("config minWidth > width, clamped");
        options.min_width = options.width;
    }
    if (options.min_height > options.height) {
        log().warn("config minHeight > height, clamped");
        options.min_height = options.height;
    }
    if (options.app_name.empty()) {
        options.app_name = options.title.empty() ? "QuantraApp" : options.title;
    }
    // Sanitize app_name for use in paths/mutex names
    for (auto& c : options.app_name) {
        if (!(isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '_' || c == '-')) {
            c = '_';
        }
    }
}

WindowOptions App::parse_config_file(const std::string& config_file) {
    WindowOptions options;

    std::vector<std::string> candidates;
    if (const char* env_config = std::getenv("QUANTRA_CONFIG")) {
        candidates.push_back(env_config);
    }
    candidates.insert(candidates.end(), {
        config_file,
        "../" + config_file,
        "../../" + config_file,
        "quantra.config.json",
        "../quantra.config.json"
    });

#if defined(_WIN32)
    wchar_t exe_path[MAX_PATH];
    if (GetModuleFileNameW(nullptr, exe_path, MAX_PATH)) {
        std::filesystem::path dir = std::filesystem::path(exe_path).parent_path();
        candidates.push_back((dir / config_file).string());
        candidates.push_back((dir / ".." / config_file).string());
        candidates.push_back((dir / "quantra.config.json").string());
    }
#endif

    std::ifstream f;
    for (const auto& path : candidates) {
        if (std::filesystem::exists(path)) {
            f.open(path);
            if (f.is_open()) {
                std::cout << "[Quantra] Loaded configuration from: " << path << "\n";
                break;
            }
        }
    }

    if (f.is_open()) {
        try {
            json data = json::parse(f);
            if (data.contains("name")) options.app_name = data["name"].get<std::string>();
            if (data.contains("title")) options.title = data["title"].get<std::string>();
            if (data.contains("width")) options.width = data["width"].get<int>();
            if (data.contains("height")) options.height = data["height"].get<int>();
            if (data.contains("minWidth")) options.min_width = data["minWidth"].get<int>();
            if (data.contains("minHeight")) options.min_height = data["minHeight"].get<int>();
            if (data.contains("resizable")) options.resizable = data["resizable"].get<bool>();
            if (data.contains("frameless")) options.frameless = data["frameless"].get<bool>();
            if (data.contains("devTools")) options.dev_tools = data["devTools"].get<bool>();
            if (data.contains("fullscreen")) options.fullscreen = data["fullscreen"].get<bool>();
            if (data.contains("singleInstance")) options.single_instance = data["singleInstance"].get<bool>();
            if (data.contains("alwaysOnTop")) options.always_on_top = data["alwaysOnTop"].get<bool>();
            if (data.contains("skipTaskbar")) options.skip_taskbar = data["skipTaskbar"].get<bool>();
            if (data.contains("crashReports")) options.crash_reports = data["crashReports"].get<bool>();
            if (data.contains("zoom")) options.zoom_factor = data["zoom"].get<double>();
            if (data.contains("icon")) options.icon_path = data["icon"].get<std::string>();
            if (data.contains("url")) options.url = data["url"].get<std::string>();
            if (data.contains("distPath")) options.dist_path = data["distPath"].get<std::string>();
            if (data.contains("customSchemeHost")) options.custom_scheme_host = data["customSchemeHost"].get<std::string>();
            if (data.contains("allowedOrigins")) options.allowed_origins = data["allowedOrigins"].get<std::vector<std::string>>();
            if (data.contains("fsAllowlist")) options.fs_allowlist = data["fsAllowlist"].get<std::vector<std::string>>();
            if (data.contains("protocols")) options.protocols = data["protocols"].get<std::vector<std::string>>();
            if (data.contains("menu")) options.menu = data["menu"];
            if (data.contains("trayMenu")) options.tray_menu = data["trayMenu"];
        } catch (const std::exception& e) {
            std::cerr << "[Quantra] Warning parsing " << config_file << ": " << e.what() << "\n";
        }
    } else {
        log().warn("Config file '" + config_file + "' not found — using defaults");
    }

    return options;
}

std::shared_ptr<IWindow> App::create_window_from_config(const std::string& config_file,
                                                       const std::string& dev_url) {
    WindowOptions options = parse_config_file(config_file);

    if (options.crash_reports) {
        platform::install_crash_handler(options.app_name);
    }
    if (!options.protocols.empty()) {
        platform::register_protocols(options.app_name, options.protocols);
    }

    if (options.single_instance && !platform::acquire_single_instance(options.app_name)) {
        // Forward our launch URL (deep link) to the running instance, then exit.
        if (!launch_url_.empty()) {
            platform::forward_deep_link(options.app_name, launch_url_);
        }
        std::cerr << "[Quantra] Another instance of " << options.app_name << " is already running.\n";
        return nullptr;
    }

    // Dev URL wins — the CLI passes it so the first navigation is already correct.
    if (!dev_url.empty()) {
        options.dev_url = dev_url;
    }

    return create_window(options);
}

void App::detect_launch_url() {
#if defined(_WIN32)
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return;
    for (int i = 1; i < argc; i++) {
        std::wstring arg = argv[i];
        if (arg.find(L"://") != std::wstring::npos && arg.find(L"http") != 0) {
            int size = WideCharToMultiByte(CP_UTF8, 0, arg.c_str(), -1, nullptr, 0, nullptr, nullptr);
            std::string utf8(size, 0);
            WideCharToMultiByte(CP_UTF8, 0, arg.c_str(), -1, utf8.data(), size, nullptr, nullptr);
            if (!utf8.empty() && utf8.back() == '\0') utf8.pop_back();
            launch_url_ = utf8;
            break;
        }
    }
    LocalFree(argv);
#elif defined(__linux__)
    std::ifstream cmdline("/proc/self/cmdline", std::ios::binary);
    std::string raw((std::istreambuf_iterator<char>(cmdline)), std::istreambuf_iterator<char>());
    size_t pos = 0;
    bool first = true;
    while (pos < raw.size()) {
        std::string arg = raw.substr(pos, raw.find('\0', pos) - pos);
        pos += arg.size() + 1;
        if (first) { first = false; continue; }
        if (arg.find("://") != std::string::npos && arg.rfind("http", 0) != 0) {
            launch_url_ = arg;
            break;
        }
    }
#elif defined(__APPLE__)
    char** argv = *_NSGetArgv();
    int argc = *_NSGetArgc();
    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        if (arg.find("://") != std::string::npos && arg.rfind("http", 0) != 0) {
            launch_url_ = arg;
            break;
        }
    }
#endif
}

void App::handle(const std::string& cmd, CommandHandler handler) {
    ipc_.register_handler(cmd, std::move(handler));
}

void App::handle_async(const std::string& cmd, AsyncCommandHandler handler) {
    ipc_.register_async_handler(cmd, std::move(handler));
}

void App::handle_async_cancellable(const std::string& cmd, CancellableAsyncCommandHandler handler) {
    ipc_.register_cancellable_async_handler(cmd, std::move(handler));
}

void App::emit(const std::string& event, const json& payload) {
    event_bus_.emit(event, payload);
    std::vector<std::shared_ptr<IWindow>> snapshot;
    {
        std::lock_guard<std::mutex> lock(windows_mutex_);
        for (auto& [id, w] : windows_) snapshot.push_back(w);
    }
    for (auto& w : snapshot) {
        if (w && w->get_webview()) {
            ipc_.emit_to_webview(event, payload, w->get_webview());
        }
    }
}

void App::emit_to_window(uint64_t window_id, const std::string& event, const json& payload) {
    event_bus_.emit(event, payload);
    auto w = find_window_by_id(window_id);
    if (w && w->get_webview()) {
        ipc_.emit_to_webview(event, payload, w->get_webview());
    } else {
        log().warn("emit_to_window: no window with id " + std::to_string(window_id));
    }
}

void App::run_on_ui_thread(std::function<void()> task) {
#if defined(_WIN32)
    // Any live Quantra HWND works — all windows live on the main thread.
    HWND target = nullptr;
    {
        std::lock_guard<std::mutex> lock(windows_mutex_);
        for (auto& [id, w] : windows_) {
            if (w) {
                target = static_cast<HWND>(w->get_native_handle());
                if (target) break;
            }
        }
    }
    if (target) {
        win32_post_ui_task(target, std::move(task));
    } else {
        log().warn("run_on_ui_thread: no live window to marshal to");
    }
#elif defined(__linux__)
    auto* heap_fn = new std::function<void()>(std::move(task));
    g_idle_add([](gpointer data) -> gboolean {
        auto* fn = static_cast<std::function<void()>*>(data);
        (*fn)();
        delete fn;
        return G_SOURCE_REMOVE;
    }, heap_fn);
#elif defined(__APPLE__)
    auto* heap_fn = new std::function<void()>(std::move(task));
    dispatch_async_f(dispatch_get_main_queue(), heap_fn, [](void* data) {
        auto* fn = static_cast<std::function<void()>*>(data);
        (*fn)();
        delete fn;
    });
#endif
}

int App::run() {
    running_ = true;

#if defined(_WIN32)
    MSG msg{};
    while (running_ && GetMessage(&msg, nullptr, 0, 0)) {
        // Menu accelerators (Ctrl+O etc.) translate to WM_COMMAND per window.
        bool consumed = false;
        {
            std::lock_guard<std::mutex> lock(windows_mutex_);
            for (auto& [id, w] : windows_) {
                if (w && w->translate_accelerator(&msg)) {
                    consumed = true;
                    break;
                }
            }
        }
        if (!consumed) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
    }
    return static_cast<int>(msg.wParam);
#elif defined(__linux__)
    gtk_main();
    return exit_code_;
#elif defined(__APPLE__)
    macos_run_loop();
    return exit_code_;
#else
    return 0;
#endif
}

void App::quit(int exit_code) {
    exit_code_ = exit_code;
    running_ = false;
    platform::release_single_instance();

#if defined(_WIN32)
    PostQuitMessage(exit_code);
#elif defined(__linux__)
    gtk_main_quit();
#elif defined(__APPLE__)
    macos_terminate();
#endif
}

} // namespace quantra
