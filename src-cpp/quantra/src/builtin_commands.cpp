#include <quantra/builtin_commands.hpp>
#include <quantra/app.hpp>
#include <quantra/platform_services.hpp>
#include <quantra/version.hpp>
#include <quantra/logger.hpp>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <optional>
#include <algorithm>
#include <atomic>
#include <mutex>
#include <unordered_map>

namespace quantra {

namespace {

std::shared_ptr<IWindow> require_window(App& app, std::shared_ptr<IWebView> webview) {
    auto w = app.find_window(webview.get());
    if (!w) throw IpcError("NO_WINDOW", "No window associated with this webview");
    return w;
}

json err(const std::string& msg) {
    throw std::runtime_error(msg);
}

// ---------- fs allowlist ----------

std::filesystem::path canonical_or(const std::string& p) {
    std::error_code ec;
    auto c = std::filesystem::weakly_canonical(std::filesystem::path(p), ec);
    if (ec) return std::filesystem::path(p).lexically_normal();
    return c;
}

std::optional<std::filesystem::path> resolve_fs_path(const std::string& spec, const WindowOptions& opts) {
    std::string expanded = platform::expand_path(spec);
    if (expanded.empty()) return std::nullopt;
    auto target = canonical_or(expanded);
    for (const auto& root_spec : opts.fs_allowlist) {
        std::string root_exp = platform::expand_path(root_spec);
        if (root_exp.empty()) continue;
        auto root = canonical_or(root_exp);
        auto [r_end, t_end] = std::mismatch(root.begin(), root.end(), target.begin(), target.end());
        if (r_end == root.end()) {
            return target; // target is root itself or under it
        }
    }
    return std::nullopt;
}

bool is_valid_utf8(const std::string& s) {
    const unsigned char* p = reinterpret_cast<const unsigned char*>(s.data());
    size_t n = s.size(), i = 0;
    while (i < n) {
        unsigned char c = p[i];
        if (c < 0x80) { i++; continue; }
        int len = (c >= 0xF0) ? 4 : (c >= 0xE0) ? 3 : (c >= 0xC0) ? 2 : 0;
        if (len == 0 || i + len > n) return false;
        for (int j = 1; j < len; j++) {
            if ((p[i + j] & 0xC0) != 0x80) return false;
        }
        i += len;
    }
    return true;
}

std::string b64_encode(const std::string& in) {
    static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    int val = 0, valb = -6;
    for (unsigned char c : in) {
        val = (val << 8) + c;
        valb += 8;
        while (valb >= 0) {
            out.push_back(tbl[(val >> valb) & 0x3F]);
            valb -= 6;
        }
    }
    if (valb > -6) out.push_back(tbl[((val << 8) >> (valb + 8)) & 0x3F]);
    while (out.size() % 4) out.push_back('=');
    return out;
}

std::string b64_decode(const std::string& in) {
    static int T[256] = {0};
    static bool init = [] {
        std::fill(std::begin(T), std::end(T), -1);
        const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        for (int i = 0; i < 64; i++) T[static_cast<unsigned char>(tbl[i])] = i;
        return true;
    }();
    std::string out;
    int val = 0, valb = -8;
    for (unsigned char c : in) {
        if (T[c] == -1) break;
        val = (val << 6) + T[c];
        valb += 6;
        if (valb >= 0) {
            out.push_back(static_cast<char>((val >> valb) & 0xFF));
            valb -= 8;
        }
    }
    return out;
}

void* window_handle(App& app, std::shared_ptr<IWebView> webview) {
    auto w = app.find_window(webview.get());
    return w ? w->get_native_handle() : nullptr;
}

void deny() { throw IpcError("PERMISSION_DENIED", "fs access denied — path not in fsAllowlist"); }

} // namespace

void register_builtin_commands(App& app) {

    // ---------- window controls ----------

    auto window_cmd = [&app](const char* name, std::function<json(std::shared_ptr<IWindow>, const json&)> fn) {
        app.ipc().register_internal_handler(name, [&app, fn](const json& args, std::shared_ptr<IWebView> wv) -> json {
            auto w = require_window(app, wv);
            return fn(w, args);
        });
    };

    window_cmd("quantra:window_minimize", [](auto w, const json&) -> json { w->minimize(); return true; });
    window_cmd("quantra:window_maximize", [](auto w, const json&) -> json { w->maximize(); return true; });
    window_cmd("quantra:window_close", [](auto w, const json&) -> json { w->close(); return true; });
    window_cmd("quantra:window_focus", [](auto w, const json&) -> json { w->focus(); return true; });
    window_cmd("quantra:window_center", [](auto w, const json&) -> json { w->center(); return true; });
    window_cmd("quantra:window_start_drag", [](auto w, const json&) -> json { w->start_drag(); return true; });
    window_cmd("quantra:window_show", [](auto w, const json&) -> json { w->show(); return true; });
    window_cmd("quantra:window_hide", [](auto w, const json&) -> json { w->hide(); return true; });
    window_cmd("quantra:window_get_position", [](auto w, const json&) -> json { return w->get_position(); });
    window_cmd("quantra:window_get_size", [](auto w, const json&) -> json { return w->get_size(); });

    window_cmd("quantra:window_set_title", [](auto w, const json& a) -> json {
        w->set_title(a.value("title", ""));
        return true;
    });
    window_cmd("quantra:window_set_size", [](auto w, const json& a) -> json {
        w->set_size(a.value("width", 800), a.value("height", 600));
        return true;
    });
    window_cmd("quantra:window_set_position", [](auto w, const json& a) -> json {
        w->set_position(a.value("x", 0), a.value("y", 0));
        return true;
    });
    window_cmd("quantra:window_set_fullscreen", [](auto w, const json& a) -> json {
        w->set_fullscreen(a.value("fullscreen", true));
        return true;
    });
    window_cmd("quantra:window_set_zoom", [](auto w, const json& a) -> json {
        w->set_zoom(a.value("factor", 1.0));
        return true;
    });
    window_cmd("quantra:window_set_always_on_top", [](auto w, const json& a) -> json {
        w->set_always_on_top(a.value("flag", true));
        return true;
    });
    window_cmd("quantra:window_set_skip_taskbar", [](auto w, const json& a) -> json {
        w->set_skip_taskbar(a.value("flag", true));
        return true;
    });
    window_cmd("quantra:window_set_resizable", [](auto w, const json& a) -> json {
        w->set_resizable(a.value("flag", true));
        return true;
    });
    window_cmd("quantra:window_set_ignore_cursor", [](auto w, const json& a) -> json {
        w->set_ignore_cursor_events(a.value("flag", true));
        return true;
    });
    window_cmd("quantra:window_get_state", [](auto w, const json&) -> json {
        return {
            {"maximized", w->is_maximized()},
            {"minimized", w->is_minimized()},
            {"closed", w->is_closed()}
        };
    });
    window_cmd("quantra:tray_set", [](auto w, const json& a) -> json {
        w->set_tray(a.value("icon", ""), a.value("tooltip", ""));
        if (a.contains("menu")) w->set_tray_menu(a["menu"]);
        return true;
    });
    window_cmd("quantra:tray_remove", [](auto w, const json&) -> json { w->remove_tray(); return true; });
    window_cmd("quantra:notify", [](auto w, const json& a) -> json {
        w->notify(a.value("title", ""), a.value("body", ""));
        return true;
    });
    window_cmd("quantra:menu_set", [](auto w, const json& a) -> json {
        if (a.contains("menu")) w->set_menu(a["menu"]);
        return true;
    });

    app.ipc().register_internal_handler("quantra:context_menu", [&app](const json& args, std::shared_ptr<IWebView> wv) -> json {
        void* hwnd = window_handle(app, wv);
        auto items = args.value("items", json::array());
        int x = args.value("x", -1), y = args.value("y", -1);
        std::string id = platform::context_menu(hwnd, items, x, y);
        return {{"id", id}, {"cancelled", id.empty()}};
    });

    // ---------- multi-window ----------

    // Window creation is marshalled to the UI thread — WebView2 init runs a
    // nested modal loop, and running it inside WebMessageReceived would
    // re-enter every queued IPC message.
    app.ipc().register_internal_async_handler("quantra:window_create",
        [&app](const json& args, std::shared_ptr<IWebView>,
               InvokeResolveCallback resolve, InternalRejectCallback reject) {
            app.run_on_ui_thread([&app, args, resolve, reject]() {
                try {
                    WindowOptions opts = app.last_window_options();
                    if (args.contains("title")) opts.title = args["title"].get<std::string>();
                    if (args.contains("width")) opts.width = args["width"].get<int>();
                    if (args.contains("height")) opts.height = args["height"].get<int>();
                    if (args.contains("url")) { opts.url = args["url"].get<std::string>(); opts.dist_path.clear(); opts.dev_url.clear(); }
                    if (args.contains("frameless")) opts.frameless = args["frameless"].get<bool>();
                    opts.fullscreen = false;
                    opts.single_instance = false;
                    uint64_t id = 0;
                    auto w = app.create_window(opts, &id);
                    if (!w) {
                        reject("CREATE_FAILED", "Window creation failed");
                        return;
                    }
                    resolve({{"ok", true}, {"id", id}});
                } catch (const std::exception& e) {
                    reject("HANDLER_ERROR", e.what());
                }
            });
        });

    // ---------- app ----------

    app.ipc().register_internal_handler("quantra:app_quit", [&app](const json& args, std::shared_ptr<IWebView>) -> json {
        app.quit(args.value("code", 0));
        return true;
    });

    app.ipc().register_internal_handler("quantra:app_version", [](const json&, std::shared_ptr<IWebView>) -> json {
        return {
            {"version", QUANTRA_VERSION},
            {"protocolVersion", QUANTRA_IPC_PROTOCOL_VERSION}
        };
    });

    app.ipc().register_internal_handler("quantra:app_launch_url", [&app](const json&, std::shared_ptr<IWebView>) -> json {
        return {{"url", app.launch_url()}};
    });

    // ---------- system ----------

    app.ipc().register_internal_handler("quantra:os_info", [](const json&, std::shared_ptr<IWebView>) -> json {
        return platform::os_info();
    });

    app.ipc().register_internal_handler("quantra:paths", [](const json&, std::shared_ptr<IWebView>) -> json {
        return platform::system_paths();
    });

    app.ipc().register_internal_handler("quantra:shell_open", [](const json& args, std::shared_ptr<IWebView>) -> json {
        std::string target = args.value("target", "");
        if (target.empty()) err("shell_open requires 'target'");
        std::string e;
        if (!platform::shell_open(target, e)) err(e);
        return true;
    });

    app.ipc().register_internal_handler("quantra:clipboard_read", [&app](const json&, std::shared_ptr<IWebView> wv) -> json {
        return {{"text", platform::clipboard_read_text(window_handle(app, wv))}};
    });

    app.ipc().register_internal_handler("quantra:clipboard_write", [&app](const json& args, std::shared_ptr<IWebView> wv) -> json {
        std::string e;
        if (!platform::clipboard_write_text(args.value("text", ""), e, window_handle(app, wv))) err(e);
        return true;
    });

    // ---------- http (native client — no web CORS) ----------

    app.ipc().register_internal_async_handler("quantra:http_request",
        [&app](const json& args, std::shared_ptr<IWebView>,
               InvokeResolveCallback resolve, InternalRejectCallback reject) {
            app.pool().enqueue([args, resolve, reject]() {
                platform::http_request(args, resolve,
                    [reject](const std::string& e) { reject("HTTP_ERROR", e); });
            });
        });

    // ---------- dialogs ----------

    app.ipc().register_internal_handler("quantra:dialog_open", [&app](const json& args, std::shared_ptr<IWebView> wv) -> json {
        return platform::dialog_open_file(window_handle(app, wv), args);
    });
    app.ipc().register_internal_handler("quantra:dialog_save", [&app](const json& args, std::shared_ptr<IWebView> wv) -> json {
        return platform::dialog_save_file(window_handle(app, wv), args);
    });
    app.ipc().register_internal_handler("quantra:dialog_pick_folder", [&app](const json& args, std::shared_ptr<IWebView> wv) -> json {
        return platform::dialog_pick_folder(window_handle(app, wv), args);
    });

    // ---------- fs (allowlist-gated, offloaded to the thread pool) ----------

    auto fs_opts = [&app](std::shared_ptr<IWebView> wv) { return app.options_for(wv.get()); };

    // fs commands do real I/O — run them on the pool so a big file or huge
    // directory never stalls the UI thread.
    auto fs_cmd = [&app, fs_opts](const char* name, std::function<json(const json&, const WindowOptions&)> fn) {
        app.ipc().register_internal_async_handler(name,
            [&app, fs_opts, fn](const json& args, std::shared_ptr<IWebView> wv,
                                InvokeResolveCallback resolve, InternalRejectCallback reject) {
                WindowOptions opts = fs_opts(wv);
                app.pool().enqueue([args, opts, fn, resolve, reject]() {
                    try {
                        resolve(fn(args, opts));
                    } catch (const IpcError& e) {
                        reject(e.code, e.message);
                    } catch (const std::exception& e) {
                        reject("HANDLER_ERROR", e.what());
                    }
                });
            });
    };

    fs_cmd("quantra:fs_read", [](const json& args, const WindowOptions& opts) -> json {
        auto p = resolve_fs_path(args.value("path", ""), opts);
        if (!p) deny();
        std::ifstream f(*p, std::ios::binary);
        if (!f) err("Cannot open file: " + p->string());
        std::ostringstream ss; ss << f.rdbuf();
        std::string content = ss.str();
        if (!is_valid_utf8(content)) {
            throw IpcError("INVALID_UTF8",
                "File is not valid UTF-8 — use fs.readBinaryFile() instead: " + p->string());
        }
        return {{"content", content}};
    });

    fs_cmd("quantra:fs_read_binary", [](const json& args, const WindowOptions& opts) -> json {
        auto p = resolve_fs_path(args.value("path", ""), opts);
        if (!p) deny();
        std::ifstream f(*p, std::ios::binary);
        if (!f) err("Cannot open file: " + p->string());
        std::ostringstream ss; ss << f.rdbuf();
        return {{"base64", b64_encode(ss.str())}};
    });

    fs_cmd("quantra:fs_write", [](const json& args, const WindowOptions& opts) -> json {
        auto p = resolve_fs_path(args.value("path", ""), opts);
        if (!p) deny();
        auto mode = std::ios::binary | (args.value("append", false) ? std::ios::app : std::ios::trunc);
        std::ofstream f(*p, mode);
        if (!f) err("Cannot write file: " + p->string());
        f << args.value("content", "");
        return true;
    });

    fs_cmd("quantra:fs_write_binary", [](const json& args, const WindowOptions& opts) -> json {
        auto p = resolve_fs_path(args.value("path", ""), opts);
        if (!p) deny();
        std::ofstream f(*p, std::ios::binary | std::ios::trunc);
        if (!f) err("Cannot write file: " + p->string());
        f << b64_decode(args.value("base64", ""));
        return true;
    });

    fs_cmd("quantra:fs_readdir", [](const json& args, const WindowOptions& opts) -> json {
        auto p = resolve_fs_path(args.value("path", ""), opts);
        if (!p) deny();
        json entries = json::array();
        for (const auto& e : std::filesystem::directory_iterator(*p)) {
            entries.push_back({
                {"name", e.path().filename().string()},
                {"path", e.path().string()},
                {"isDir", e.is_directory()},
                {"size", e.is_regular_file() ? static_cast<int64_t>(e.file_size()) : 0}
            });
        }
        return {{"entries", entries}};
    });

    fs_cmd("quantra:fs_mkdir", [](const json& args, const WindowOptions& opts) -> json {
        auto p = resolve_fs_path(args.value("path", ""), opts);
        if (!p) deny();
        std::filesystem::create_directories(*p);
        return true;
    });

    fs_cmd("quantra:fs_remove", [](const json& args, const WindowOptions& opts) -> json {
        auto p = resolve_fs_path(args.value("path", ""), opts);
        if (!p) deny();
        std::error_code ec;
        std::filesystem::remove_all(*p, ec);
        if (ec) err(ec.message());
        return true;
    });

    fs_cmd("quantra:fs_exists", [](const json& args, const WindowOptions& opts) -> json {
        auto p = resolve_fs_path(args.value("path", ""), opts);
        if (!p) return {{"exists", false}};
        return {{"exists", std::filesystem::exists(*p)}};
    });

    fs_cmd("quantra:fs_stat", [](const json& args, const WindowOptions& opts) -> json {
        auto p = resolve_fs_path(args.value("path", ""), opts);
        if (!p) deny();
        if (!std::filesystem::exists(*p)) err("Path does not exist: " + p->string());
        return {
            {"isDir", std::filesystem::is_directory(*p)},
            {"size", std::filesystem::is_regular_file(*p) ? static_cast<int64_t>(std::filesystem::file_size(*p)) : 0}
        };
    });

    fs_cmd("quantra:fs_rename", [](const json& args, const WindowOptions& opts) -> json {
        auto from = resolve_fs_path(args.value("from", ""), opts);
        auto to = resolve_fs_path(args.value("to", ""), opts);
        if (!from || !to) deny();
        std::error_code ec;
        std::filesystem::rename(*from, *to, ec);
        if (ec) err("rename failed: " + ec.message());
        return true;
    });

    fs_cmd("quantra:fs_copy", [](const json& args, const WindowOptions& opts) -> json {
        auto from = resolve_fs_path(args.value("from", ""), opts);
        auto to = resolve_fs_path(args.value("to", ""), opts);
        if (!from || !to) deny();
        std::error_code ec;
        if (std::filesystem::is_directory(*from)) {
            std::filesystem::copy(*from, *to,
                std::filesystem::copy_options::recursive |
                (args.value("overwrite", false) ? std::filesystem::copy_options::overwrite_existing
                                               : std::filesystem::copy_options::none), ec);
        } else {
            std::filesystem::copy_file(*from, *to,
                args.value("overwrite", false) ? std::filesystem::copy_options::overwrite_existing
                                               : std::filesystem::copy_options::none, ec);
        }
        if (ec) err("copy failed: " + ec.message());
        return true;
    });

    fs_cmd("quantra:fs_tempdir", [](const json& args, const WindowOptions& opts) -> json {
        auto root = resolve_fs_path(args.value("path", "$TEMP"), opts);
        if (!root) deny();
        std::filesystem::path dir = *root / std::filesystem::path("quantra-" + std::to_string(
            std::hash<std::string>{}(args.value("prefix", "tmp"))));
        std::filesystem::create_directories(dir);
        return {{"path", dir.string()}};
    });

    // ---------- eval (async) ----------

    // SECURITY NOTE: eval executes arbitrary JS in the page — equivalent to
    // DevTools console access. Only callable from an allowlisted origin.
    app.ipc().register_internal_async_handler("quantra:eval", [](const json& args, std::shared_ptr<IWebView> wv,
                                                          InvokeResolveCallback resolve, InternalRejectCallback /*reject*/) {
        wv->eval_js(args.value("script", ""), [resolve](const std::string& result) {
            json parsed = nullptr;
            try { parsed = json::parse(result); } catch (...) { parsed = result; }
            resolve(parsed);
        });
    });

    // ---------- fs_watch (ReadDirectoryChangesW — events broadcast as "fs:watch") ----------

    static std::mutex g_watches_mu;
    static std::unordered_map<int, std::shared_ptr<std::atomic<bool>>> g_watches;
    static int g_next_watch_id = 1;

    app.ipc().register_internal_handler("quantra:fs_watch", [&app, fs_opts](const json& args, std::shared_ptr<IWebView> wv) -> json {
        auto root = resolve_fs_path(args.value("path", ""), fs_opts(wv));
        if (!root) deny();
        if (!std::filesystem::is_directory(*root)) err("fs_watch: not a directory");
        int id;
        {
            std::lock_guard<std::mutex> lock(g_watches_mu);
            if (g_watches.size() >= 64) err("fs_watch: too many active watches (64 max)");
            id = g_next_watch_id++;
        }
        auto stop = std::make_shared<std::atomic<bool>>(false);
        {
            std::lock_guard<std::mutex> lock(g_watches_mu);
            g_watches[id] = stop;
        }
        std::string path = root->string();
        app.pool().enqueue([&app, id, path, stop]() {
            platform::fs_watch(path, [&app](const json& batch) {
                app.emit("fs:watch", batch);
            }, stop);
            std::lock_guard<std::mutex> lock(g_watches_mu);
            g_watches.erase(id);
        });
        return {{"watchId", id}, {"path", path}};
    });

    app.ipc().register_internal_handler("quantra:fs_unwatch", [](const json& args, std::shared_ptr<IWebView>) -> json {
        int id = args.value("watchId", 0);
        std::lock_guard<std::mutex> lock(g_watches_mu);
        auto it = g_watches.find(id);
        if (it == g_watches.end()) throw IpcError("NOT_FOUND", "no such watchId");
        it->second->store(true);
        g_watches.erase(it);
        return true;
    });

    // ---------- global shortcuts (RegisterHotKey → "window:shortcut" event) ----------

    app.ipc().register_internal_handler("quantra:shortcut_register", [&app](const json& args, std::shared_ptr<IWebView> wv) -> json {
        auto w = app.find_window(wv.get());
        std::string accel = args.value("accelerator", "");
        std::string id = args.value("id", accel);
        if (!w || accel.empty()) throw IpcError("BAD_REQUEST", "shortcut_register needs {accelerator}");
        if (!w->register_shortcut(id, accel)) {
            throw IpcError("UNAVAILABLE", "hotkey registration failed — already claimed by another app?");
        }
        return {{"id", id}};
    });

    app.ipc().register_internal_handler("quantra:shortcut_unregister", [&app](const json& args, std::shared_ptr<IWebView> wv) -> json {
        auto w = app.find_window(wv.get());
        std::string id = args.value("id", "");
        if (!w || id.empty()) throw IpcError("BAD_REQUEST", "shortcut_unregister needs {id}");
        w->unregister_shortcut(id);
        return true;
    });
}

} // namespace quantra
