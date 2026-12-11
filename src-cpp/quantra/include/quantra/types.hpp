#pragma once

#include <string>
#include <vector>
#include <functional>
#include <memory>
#include <nlohmann/json.hpp>

namespace quantra {

using json = nlohmann::json;

// Structured IPC error — handlers throw this to control the error "code"
// field sent back to JS (default is HANDLER_ERROR).
struct IpcError : std::exception {
    std::string code;
    std::string message;
    IpcError(std::string c, std::string m) : code(std::move(c)), message(std::move(m)) {}
    const char* what() const noexcept override { return message.c_str(); }
};

struct WindowOptions {
    std::string app_name = "QuantraApp";    // used for user-data folder, single-instance key
    std::string title = "Quantra Application";
    int width = 1024;
    int height = 768;
    int min_width = 300;
    int min_height = 200;
    bool resizable = true;
    bool frameless = false;
    bool fullscreen = false;
    bool dev_tools = true;
    bool single_instance = false;
    bool always_on_top = false;
    bool skip_taskbar = false;
    bool crash_reports = true;              // install a minidump handler (Windows)
    double zoom_factor = 1.0;

    std::string icon_path = "";             // path to .ico (Windows)

    // URL or local asset path
    std::string url = "";
    std::string dev_url = "";      // e.g. "http://localhost:5173" for Vite dev
    std::string dist_path = "";    // e.g. "dist" or relative path to web build
    std::string custom_scheme_host = "app.localhost"; // e.g. https://app.localhost/

    // Deep-link URI schemes this app owns (e.g. "myapp" -> myapp:// URLs are
    // delivered to the app via the quantra:deep_link event). Windows only.
    std::vector<std::string> protocols;

    // Origins allowed to use IPC (in addition to dev_url / scheme host / url)
    std::vector<std::string> allowed_origins;

    // Allowed filesystem roots for the fs_* IPC commands (empty = fs disabled)
    // Supports $APPDATA, $HOME, $TEMP, $CWD, $EXE_DIR aliases
    std::vector<std::string> fs_allowlist;

    // Native menu bar spec: [{label, submenu:[{id,label,accelerator,enabled}]}]
    // "accelerator" registers a real keyboard shortcut (e.g. "Ctrl+O", "F5",
    // "Ctrl+Shift+S") that fires the item's menu event on Windows.
    json menu = json();

    // Tray icon context menu spec: [{id,label,enabled}] — shown on right-click.
    json tray_menu = json();
};

using InvokeResolveCallback = std::function<void(const json& response)>;
using InvokeRejectCallback = std::function<void(const std::string& error_message)>;

using CommandHandler = std::function<json(const json& args)>;
using AsyncCommandHandler = std::function<void(const json& args, InvokeResolveCallback resolve, InvokeRejectCallback reject)>;

using EventListener = std::function<void(const json& payload)>;

} // namespace quantra
