#ifdef _WIN32

#include "win32_window.hpp"
#include <quantra/logger.hpp>
#include <iostream>
#include <algorithm>
#include <cctype>

namespace quantra {

static const wchar_t* WINDOW_CLASS_NAME = L"QuantraWindowClass";
static bool g_class_registered = false;

// Shared task queue drained on the UI thread via WM_QUANTRA_RUN_TASK.
static std::mutex g_task_mutex;
static std::deque<std::function<void()>> g_ui_tasks;

void win32_post_ui_task(HWND target, std::function<void()> task) {
    {
        std::lock_guard<std::mutex> lock(g_task_mutex);
        g_ui_tasks.push_back(std::move(task));
    }
    PostMessageW(target, WM_QUANTRA_RUN_TASK, 0, 0);
}

static std::wstring to_wide_str(const std::string& str) {
    if (str.empty()) return L"";
    int size = MultiByteToWideChar(CP_UTF8, 0, str.c_str(), -1, nullptr, 0);
    std::wstring result(size, 0);
    MultiByteToWideChar(CP_UTF8, 0, str.c_str(), -1, &result[0], size);
    if (!result.empty() && result.back() == L'\0') {
        result.pop_back();
    }
    return result;
}

static std::string to_utf8_str(const std::wstring& wstr) {
    if (wstr.empty()) return "";
    int size = WideCharToMultiByte(CP_UTF8, 0, wstr.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string result(size, 0);
    WideCharToMultiByte(CP_UTF8, 0, wstr.c_str(), -1, &result[0], size, nullptr, nullptr);
    if (!result.empty() && result.back() == L'\0') result.pop_back();
    return result;
}

// "Ctrl+Shift+O", "F5", "Alt+F4" -> {fVirt, key}; returns false if unparseable.
static bool parse_accelerator(const std::string& spec, ACCEL& out) {
    static const std::pair<const char*, WORD> named_keys[] = {
        {"ENTER", VK_RETURN}, {"RETURN", VK_RETURN}, {"ESC", VK_ESCAPE}, {"ESCAPE", VK_ESCAPE},
        {"SPACE", VK_SPACE}, {"TAB", VK_TAB}, {"BACKSPACE", VK_BACK}, {"DELETE", VK_DELETE},
        {"DEL", VK_DELETE}, {"INSERT", VK_INSERT}, {"INS", VK_INSERT}, {"HOME", VK_HOME},
        {"END", VK_END}, {"PAGEUP", VK_PRIOR}, {"PGUP", VK_PRIOR}, {"PAGEDOWN", VK_NEXT},
        {"PGDN", VK_NEXT}, {"UP", VK_UP}, {"DOWN", VK_DOWN}, {"LEFT", VK_LEFT}, {"RIGHT", VK_RIGHT},
        {"PLUS", VK_OEM_PLUS}, {"MINUS", VK_OEM_MINUS}, {"COMMA", VK_OEM_COMMA},
        {"PERIOD", VK_OEM_PERIOD},
    };
    std::string s = spec;
    std::replace(s.begin(), s.end(), '-', '+');
    BYTE fVirt = FVIRTKEY;
    WORD key = 0;
    size_t start = 0;
    while (start <= s.size()) {
        auto plus = s.find('+', start);
        std::string part = s.substr(start, plus == std::string::npos ? std::string::npos : plus - start);
        for (auto& c : part) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        if (part.empty()) { /* skip */ }
        else if (part == "CTRL" || part == "CONTROL") fVirt |= FCONTROL;
        else if (part == "SHIFT") fVirt |= FSHIFT;
        else if (part == "ALT") fVirt |= FALT;
        else {
            if (part.size() == 1 && std::isalnum(static_cast<unsigned char>(part[0]))) {
                key = static_cast<WORD>(part[0]);
            } else if (part.size() >= 2 && part[0] == 'F') {
                int fn = std::atoi(part.c_str() + 1);
                if (fn >= 1 && fn <= 24) key = static_cast<WORD>(VK_F1 + fn - 1);
            }
            if (!key) {
                for (auto& [name, vk] : named_keys) {
                    if (part == name) { key = vk; break; }
                }
            }
            if (!key) return false;
        }
        if (plus == std::string::npos) break;
        start = plus + 1;
    }
    if (!key) return false;
    out.fVirt = fVirt;
    out.key = key;
    return true;
}

LRESULT CALLBACK Win32Window::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    // WM_NCCREATE delivers the lpParam — store `this` before any other message
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtr(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
    }

    Win32Window* self = reinterpret_cast<Win32Window*>(GetWindowLongPtr(hwnd, GWLP_USERDATA));

    switch (msg) {
    case WM_QUANTRA_POST_WEBVIEW:
        if (self && self->webview_) {
            self->webview_->drain_post_queue();
        }
        return 0;

    case WM_QUANTRA_RUN_TASK: {
        std::deque<std::function<void()>> batch;
        {
            std::lock_guard<std::mutex> lock(g_task_mutex);
            batch.swap(g_ui_tasks);
        }
        for (auto& fn : batch) {
            try { fn(); } catch (const std::exception& e) {
                log().warn(std::string("UI task threw: ") + e.what());
            }
        }
        return 0;
    }

    case WM_COPYDATA: {
        auto* cds = reinterpret_cast<COPYDATASTRUCT*>(lParam);
        if (self && cds && cds->dwData == QUANTRA_COPYDATA_DEEP_LINK && cds->lpData) {
            std::string url(static_cast<const char*>(cds->lpData), cds->cbData);
            while (!url.empty() && url.back() == '\0') url.pop_back();
            self->emit_window_event("deep_link", {{"url", url}});
        }
        return TRUE;
    }

    case WM_SIZE:
        if (self) {
            if (self->webview_) {
                self->webview_->resize(LOWORD(lParam), HIWORD(lParam));
            }
            self->emit_window_event("resize", {
                {"width", LOWORD(lParam)},
                {"height", HIWORD(lParam)}
            });
        }
        return 0;

    case WM_MOVE:
        if (self) {
            self->emit_window_event("move", {
                {"x", static_cast<int>(static_cast<SHORT>(LOWORD(lParam)))},
                {"y", static_cast<int>(static_cast<SHORT>(HIWORD(lParam)))}
            });
        }
        break;

    case WM_SETFOCUS:
        if (self) self->emit_window_event("focus");
        break;

    case WM_KILLFOCUS:
        if (self) self->emit_window_event("blur");
        break;

    case WM_GETMINMAXINFO:
        if (self) {
            LPMINMAXINFO mmi = (LPMINMAXINFO)lParam;
            mmi->ptMinTrackSize.x = self->options_.min_width;
            mmi->ptMinTrackSize.y = self->options_.min_height;
            return 0;
        }
        break;

    case WM_HOTKEY:
        if (self) {
            auto it = self->hotkey_names_.find(static_cast<int>(wParam));
            if (it != self->hotkey_names_.end()) {
                self->emit_window_event("shortcut", {{"id", it->second}});
            }
        }
        return 0;

    case WM_COMMAND:
        if (self && LOWORD(wParam) >= 0x7000) {
            auto it = self->menu_ids_.find(LOWORD(wParam));
            if (it != self->menu_ids_.end() && self->menu_event_cb_) {
                self->menu_event_cb_(it->second);
            }
            return 0;
        }
        break;

    case WM_QUANTRA_TRAY:
        if (self) {
            UINT btn = LOWORD(lParam);
            if (btn == WM_LBUTTONUP) {
                self->emit_window_event("tray:click");
            } else if (btn == WM_LBUTTONDBLCLK) {
                self->emit_window_event("tray:doubleclick");
            } else if (btn == WM_RBUTTONUP) {
                if (!self->tray_menu_items_.empty()) {
                    self->show_tray_menu();
                } else {
                    self->emit_window_event("tray:rightclick");
                }
            }
        }
        return 0;

    case WM_CLOSE:
        if (self) {
            self->is_closed_ = true;
            self->emit_window_event("closed");
        }
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        if (self) {
            self->is_closed_ = true;
            for (auto& [sid, hid] : self->hotkeys_) UnregisterHotKey(hwnd, hid);
            self->hotkeys_.clear();
            self->hotkey_names_.clear();
            auto cb = self->on_closed_;
            if (cb) cb();
        }
        return 0;
    }

    return DefWindowProc(hwnd, msg, wParam, lParam);
}

void Win32Window::register_class() {
    if (g_class_registered) return;

    // Per-Monitor V2 DPI awareness — crisp rendering + correct WebView2 bounds.
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    WNDCLASSEXW wc = { sizeof(WNDCLASSEXW) };
    wc.lpfnWndProc = Win32Window::WndProc;
    wc.hInstance = GetModuleHandle(nullptr);
    wc.lpszClassName = WINDOW_CLASS_NAME;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);

    RegisterClassExW(&wc);
    g_class_registered = true;
}

Win32Window::Win32Window(const WindowOptions& options, const std::string& preload_script)
    : options_(options) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    register_class();

    DWORD style = WS_OVERLAPPEDWINDOW;
    if (options.frameless) {
        // WS_THICKFRAME keeps invisible resize borders on borderless windows
        style = WS_POPUP | (options.resizable ? WS_THICKFRAME : 0);
    } else if (!options.resizable) {
        style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    }
    DWORD ex_style = options.skip_taskbar ? WS_EX_TOOLWINDOW : 0;

    // Center on screen
    int screen_w = GetSystemMetrics(SM_CXSCREEN);
    int screen_h = GetSystemMetrics(SM_CYSCREEN);
    int x = (screen_w - options.width) / 2;
    int y = (screen_h - options.height) / 2;

    std::wstring w_title = to_wide_str(options.title);

    hwnd_ = CreateWindowExW(
        ex_style,
        WINDOW_CLASS_NAME,
        w_title.c_str(),
        style,
        x, y,
        options.width, options.height,
        nullptr,
        nullptr,
        GetModuleHandle(nullptr),
        this  // delivered via WM_NCCREATE -> GWLP_USERDATA
    );

    if (!hwnd_) {
        std::cerr << "[Quantra] Failed to create Win32 window!\n";
        return;
    }

    if (options.always_on_top) {
        SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    }

    apply_icon();

    // Create and initialize WebView2
    webview_ = std::make_shared<WebView2Impl>(hwnd_);
    bool ok = webview_->initialize(options, preload_script);
    if (!ok) {
        std::cerr << "[Quantra] WebView2 initialization failed!\n";
        return;
    }

    webview_->set_navigation_event_callback([this](const std::string& phase, const std::string& url) {
        emit_window_event("navigation", {{"phase", phase}, {"url", url}});
    });

    // Determine initial navigation target — dev_url always wins so the first
    // load goes straight to the dev server (no wasted dist navigation).
    if (!options.dev_url.empty()) {
        webview_->navigate(options.dev_url);
    } else if (!options.url.empty()) {
        webview_->navigate(options.url);
    } else if (!options.dist_path.empty()) {
        std::string target = "https://" + options.custom_scheme_host + "/index.html";
        webview_->navigate(target);
    }

    if (options.fullscreen) {
        set_fullscreen(true);
    }

    ShowWindow(hwnd_, SW_SHOW);
    UpdateWindow(hwnd_);
}

Win32Window::~Win32Window() {
    remove_tray();
    if (accel_table_) {
        DestroyAcceleratorTable(accel_table_);
        accel_table_ = nullptr;
    }
    if (app_icon_) {
        DestroyIcon(app_icon_);
        app_icon_ = nullptr;
    }
    if (hwnd_ && IsWindow(hwnd_)) {
        DestroyWindow(hwnd_);
    }
    CoUninitialize();
}

void Win32Window::apply_icon() {
    if (options_.icon_path.empty() || !hwnd_) return;
    std::wstring w = to_wide_str(options_.icon_path);
    HICON ico = (HICON)LoadImageW(nullptr, w.c_str(), IMAGE_ICON, 0, 0,
                                LR_LOADFROMFILE | LR_DEFAULTSIZE);
    if (ico) {
        app_icon_ = ico;
        SendMessage(hwnd_, WM_SETICON, ICON_BIG, (LPARAM)ico);
        SendMessage(hwnd_, WM_SETICON, ICON_SMALL, (LPARAM)ico);
    } else {
        log().warn("Could not load icon: " + options_.icon_path);
    }
}

void Win32Window::emit_window_event(const std::string& name, const json& payload) {
    if (window_event_cb_) {
        window_event_cb_(name, payload);
    }
}

void Win32Window::show() {
    if (hwnd_) ShowWindow(hwnd_, SW_SHOW);
}

void Win32Window::hide() {
    if (hwnd_) ShowWindow(hwnd_, SW_HIDE);
}

void Win32Window::close() {
    if (hwnd_) PostMessage(hwnd_, WM_CLOSE, 0, 0);
}

void Win32Window::set_title(const std::string& title) {
    if (hwnd_) {
        std::wstring w = to_wide_str(title);
        SetWindowTextW(hwnd_, w.c_str());
    }
}

void Win32Window::set_size(int width, int height) {
    if (hwnd_) {
        SetWindowPos(hwnd_, nullptr, 0, 0, width, height, SWP_NOMOVE | SWP_NOZORDER);
    }
}

void Win32Window::set_position(int x, int y) {
    if (hwnd_) {
        SetWindowPos(hwnd_, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    }
}

void Win32Window::set_fullscreen(bool fullscreen) {
    if (!hwnd_ || is_fullscreen_ == fullscreen) return;

    if (fullscreen) {
        GetWindowRect(hwnd_, &saved_window_rect_);
        saved_style_ = GetWindowLong(hwnd_, GWL_STYLE);

        SetWindowLong(hwnd_, GWL_STYLE, saved_style_ & ~WS_OVERLAPPEDWINDOW);
        SetWindowPos(hwnd_, HWND_TOP, 0, 0,
            GetSystemMetrics(SM_CXSCREEN),
            GetSystemMetrics(SM_CYSCREEN),
            SWP_FRAMECHANGED);
        is_fullscreen_ = true;
    } else {
        SetWindowLong(hwnd_, GWL_STYLE, saved_style_);
        SetWindowPos(hwnd_, nullptr,
            saved_window_rect_.left,
            saved_window_rect_.top,
            saved_window_rect_.right - saved_window_rect_.left,
            saved_window_rect_.bottom - saved_window_rect_.top,
            SWP_NOZORDER | SWP_FRAMECHANGED);
        is_fullscreen_ = false;
    }
}

void Win32Window::set_always_on_top(bool flag) {
    if (hwnd_) {
        SetWindowPos(hwnd_, flag ? HWND_TOPMOST : HWND_NOTOPMOST,
                     0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    }
}

void Win32Window::set_skip_taskbar(bool flag) {
    if (!hwnd_) return;
    // Toggling WS_EX_TOOLWINDOW requires hiding first or the taskbar keeps it.
    ShowWindow(hwnd_, SW_HIDE);
    LONG_PTR ex = GetWindowLongPtr(hwnd_, GWL_EXSTYLE);
    if (flag) ex |= WS_EX_TOOLWINDOW; else ex &= ~WS_EX_TOOLWINDOW;
    SetWindowLongPtr(hwnd_, GWL_EXSTYLE, ex);
    ShowWindow(hwnd_, SW_SHOW);
}

void Win32Window::set_resizable(bool flag) {
    if (!hwnd_) return;
    LONG_PTR style = GetWindowLongPtr(hwnd_, GWL_STYLE);
    if (flag) style |= (WS_THICKFRAME | WS_MAXIMIZEBOX);
    else style &= ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
    SetWindowLongPtr(hwnd_, GWL_STYLE, style);
    SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
    options_.resizable = flag;
}

void Win32Window::set_ignore_cursor_events(bool flag) {
    if (!hwnd_) return;
    LONG_PTR ex = GetWindowLongPtr(hwnd_, GWL_EXSTYLE);
    if (flag) ex |= (WS_EX_TRANSPARENT | WS_EX_LAYERED);
    else ex &= ~(WS_EX_TRANSPARENT | WS_EX_LAYERED);
    SetWindowLongPtr(hwnd_, GWL_EXSTYLE, ex);
}

bool Win32Window::translate_accelerator(void* msg) {
    if (!accel_table_ || !hwnd_) return false;
    return TranslateAcceleratorW(hwnd_, accel_table_, static_cast<LPMSG>(msg)) != 0;
}

void Win32Window::minimize() {
    if (hwnd_) ShowWindow(hwnd_, SW_MINIMIZE);
}

void Win32Window::maximize() {
    if (!hwnd_) return;
    ShowWindow(hwnd_, IsZoomed(hwnd_) ? SW_RESTORE : SW_MAXIMIZE);
}

void Win32Window::focus() {
    if (hwnd_) {
        ShowWindow(hwnd_, SW_RESTORE);
        SetForegroundWindow(hwnd_);
    }
}

void Win32Window::center() {
    if (!hwnd_) return;
    RECT rc;
    GetWindowRect(hwnd_, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    int x = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;
    SetWindowPos(hwnd_, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
}

bool Win32Window::is_maximized() {
    return hwnd_ && IsZoomed(hwnd_);
}

bool Win32Window::is_minimized() {
    return hwnd_ && IsIconic(hwnd_);
}

// Content rect (client area), not the outer frame — consistent across platforms.
json Win32Window::get_position() {
    POINT pt{0, 0};
    if (hwnd_) ClientToScreen(hwnd_, &pt);
    return {{"x", pt.x}, {"y", pt.y}};
}

json Win32Window::get_size() {
    RECT rc{};
    if (hwnd_) GetClientRect(hwnd_, &rc);
    return {{"width", rc.right - rc.left}, {"height", rc.bottom - rc.top}};
}

void Win32Window::start_drag() {
    if (!hwnd_) return;
    POINT pt;
    GetCursorPos(&pt);
    ReleaseCapture();
    PostMessage(hwnd_, WM_NCLBUTTONDOWN, HTCAPTION, MAKELPARAM(pt.x, pt.y));
}

bool Win32Window::is_closed() const {
    return is_closed_;
}

void* Win32Window::get_native_handle() {
    return static_cast<void*>(hwnd_);
}

std::shared_ptr<IWebView> Win32Window::get_webview() {
    return webview_;
}

void Win32Window::set_on_closed(std::function<void()> callback) {
    on_closed_ = std::move(callback);
}

void Win32Window::set_window_event_callback(std::function<void(const std::string&, const json&)> cb) {
    window_event_cb_ = std::move(cb);
}

// ---------- tray ----------

void Win32Window::set_tray(const std::string& icon_path, const std::string& tooltip) {
    if (!hwnd_) return;
    remove_tray();

    memset(&tray_icon_, 0, sizeof(tray_icon_));
    tray_icon_.cbSize = sizeof(tray_icon_);
    tray_icon_.hWnd = hwnd_;
    tray_icon_.uID = 1;
    tray_icon_.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    tray_icon_.uCallbackMessage = WM_QUANTRA_TRAY;

    HICON icon = nullptr;
    if (!icon_path.empty()) {
        icon = (HICON)LoadImageW(nullptr, to_wide_str(icon_path).c_str(), IMAGE_ICON,
                                 0, 0, LR_LOADFROMFILE | LR_DEFAULTSIZE);
    }
    if (!icon) {
        icon = (HICON)SendMessage(hwnd_, WM_GETICON, ICON_SMALL, 0);
        if (!icon) icon = LoadIcon(nullptr, IDI_APPLICATION);
    }
    tray_icon_.hIcon = icon;

    std::wstring tip = to_wide_str(tooltip.empty() ? options_.title : tooltip);
    wcsncpy_s(tray_icon_.szTip, tip.c_str(), _TRUNCATE);

    if (Shell_NotifyIconW(NIM_ADD, &tray_icon_)) {
        tray_added_ = true;
    } else {
        log().warn("Shell_NotifyIcon NIM_ADD failed");
    }
}

void Win32Window::remove_tray() {
    if (tray_added_) {
        Shell_NotifyIconW(NIM_DELETE, &tray_icon_);
        tray_added_ = false;
    }
}

void Win32Window::notify(const std::string& title, const std::string& body) {
    if (!hwnd_) return;
    if (!tray_added_) {
        // Notifications ride on the tray icon — create one automatically
        set_tray("", options_.title);
        if (!tray_added_) return;
    }
    tray_icon_.uFlags = NIF_INFO;
    tray_icon_.dwInfoFlags = NIIF_INFO;
    wcsncpy_s(tray_icon_.szInfoTitle, to_wide_str(title).c_str(), _TRUNCATE);
    wcsncpy_s(tray_icon_.szInfo, to_wide_str(body).c_str(), _TRUNCATE);
    if (!Shell_NotifyIconW(NIM_MODIFY, &tray_icon_)) {
        log().warn("Shell_NotifyIcon NIM_MODIFY (notification) failed");
    }
    tray_icon_.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
}

void Win32Window::set_tray_menu(const json& items) {
    if (items.is_array()) tray_menu_items_ = items;
}

void Win32Window::show_tray_menu() {
    if (!hwnd_ || !tray_menu_items_.is_array()) return;
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    tray_menu_ids_.clear();
    UINT cmd_id = next_tray_menu_id_;
    for (const auto& item : tray_menu_items_) {
        if (item.value("type", "") == "separator") {
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            continue;
        }
        std::string label = item.value("label", item.value("id", ""));
        UINT flags = MF_STRING | (item.value("enabled", true) ? 0 : MF_GRAYED);
        tray_menu_ids_[cmd_id] = item.value("id", label);
        AppendMenuW(menu, flags, cmd_id, to_wide_str(label).c_str());
        cmd_id++;
    }
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd_); // required for the popup to dismiss correctly
    UINT picked = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
                                 pt.x, pt.y, 0, hwnd_, nullptr);
    DestroyMenu(menu);
    auto it = tray_menu_ids_.find(picked);
    if (it != tray_menu_ids_.end()) {
        emit_window_event("tray:menu", {{"id", it->second}});
    }
}

// ---------- menu ----------

HMENU Win32Window::build_menu(const json& items) {
    HMENU menu = CreateMenu();
    if (!items.is_array()) return menu;
    for (const auto& item : items) {
        std::string type = item.value("type", "item");
        if (type == "separator") {
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            continue;
        }
        std::string label = item.value("label", item.value("id", "Item"));
        bool enabled = item.value("enabled", true);
        UINT flags = MF_STRING | (enabled ? 0 : MF_GRAYED);

        if (item.contains("submenu")) {
            HMENU sub = build_menu(item["submenu"]);
            AppendMenuW(menu, MF_POPUP | (enabled ? 0 : MF_GRAYED),
                        reinterpret_cast<UINT_PTR>(sub), to_wide_str(label).c_str());
        } else {
            UINT id = next_menu_id_++;
            menu_ids_[id] = item.value("id", label);
            std::wstring wlabel = to_wide_str(label);
            std::string accel = item.value("accelerator", "");
            if (!accel.empty()) {
                wlabel += L"\t" + to_wide_str(accel);
                ACCEL a{};
                if (parse_accelerator(accel, a)) {
                    a.cmd = static_cast<WORD>(id);
                    accels_.push_back(a);
                } else {
                    log().warn("Unparseable menu accelerator: " + accel);
                }
            }
            AppendMenuW(menu, flags, id, wlabel.c_str());
        }
    }
    return menu;
}

void Win32Window::rebuild_accelerators(const json&) {
    if (accel_table_) {
        DestroyAcceleratorTable(accel_table_);
        accel_table_ = nullptr;
    }
    if (!accels_.empty()) {
        accel_table_ = CreateAcceleratorTableW(accels_.data(), static_cast<int>(accels_.size()));
    }
}

void Win32Window::set_menu(const json& menu) {
    if (!hwnd_ || !menu.is_array()) return;
    menu_ids_.clear();
    accels_.clear();
    next_menu_id_ = 0x7000;
    HMENU bar = CreateMenu();
    for (const auto& top : menu) {
        if (top.contains("submenu")) {
            HMENU sub = build_menu(top["submenu"]);
            AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(sub),
                        to_wide_str(top.value("label", "Menu")).c_str());
        }
    }
    rebuild_accelerators(menu);
    HMENU old = GetMenu(hwnd_);
    SetMenu(hwnd_, bar);
    if (old) DestroyMenu(old);
}

void Win32Window::set_menu_event_callback(std::function<void(const std::string&)> cb) {
    menu_event_cb_ = std::move(cb);
}

// ---------- global hotkeys (RegisterHotKey → WM_HOTKEY → "shortcut" event) ----------

bool Win32Window::register_shortcut(const std::string& id, const std::string& accelerator) {
    if (!hwnd_ || id.empty()) return false;
    ACCEL a{};
    if (!parse_accelerator(accelerator, a)) {
        log().warn("Unparseable shortcut accelerator: " + accelerator);
        return false;
    }
    UINT mods = MOD_NOREPEAT;
    if (a.fVirt & FALT) mods |= MOD_ALT;
    if (a.fVirt & FCONTROL) mods |= MOD_CONTROL;
    if (a.fVirt & FSHIFT) mods |= MOD_SHIFT;
    int hid = next_hotkey_id_++;
    if (!RegisterHotKey(hwnd_, hid, mods, a.key)) {
        log().warn("RegisterHotKey failed for '" + accelerator + "' — likely claimed by another app");
        return false;
    }
    unregister_shortcut(id); // replace any previous binding for this id
    hotkeys_[id] = hid;
    hotkey_names_[hid] = id;
    return true;
}

void Win32Window::unregister_shortcut(const std::string& id) {
    auto it = hotkeys_.find(id);
    if (it == hotkeys_.end()) return;
    if (hwnd_) UnregisterHotKey(hwnd_, it->second);
    hotkey_names_.erase(it->second);
    hotkeys_.erase(it);
}

} // namespace quantra

#endif // _WIN32
