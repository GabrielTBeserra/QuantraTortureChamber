#pragma once

#include <string>
#include <functional>
#include <memory>
#include <quantra/types.hpp>
#include <quantra/webview.hpp>

namespace quantra {

class IWindow {
public:
    virtual ~IWindow() = default;

    virtual void show() = 0;
    virtual void hide() = 0;
    virtual void close() = 0;
    virtual void set_title(const std::string& title) = 0;
    virtual void set_size(int width, int height) = 0;
    virtual void set_fullscreen(bool fullscreen) = 0;
    virtual bool is_closed() const = 0;
    virtual void* get_native_handle() = 0;
    virtual std::shared_ptr<IWebView> get_webview() = 0;

    // Extended controls — no-op on platforms without support.
    virtual void minimize() {}
    virtual void maximize() {}           // toggles maximize/restore
    virtual void focus() {}
    virtual void center() {}
    virtual bool is_maximized() { return false; }
    virtual bool is_minimized() { return false; }
    virtual json get_position() { return {{"x", 0}, {"y", 0}}; }
    virtual json get_size() { return {{"width", 0}, {"height", 0}}; }
    virtual void start_drag() {}         // begin native drag (frameless windows)
    virtual void set_zoom(double factor) { if (get_webview()) get_webview()->set_zoom_factor(factor); }
    virtual void set_position(int /*x*/, int /*y*/) {}
    virtual void set_always_on_top(bool /*flag*/) {}
    virtual void set_skip_taskbar(bool /*flag*/) {}
    virtual void set_resizable(bool /*flag*/) {}
    // Click-through window (Windows: WS_EX_TRANSPARENT|WS_EX_LAYERED)
    virtual void set_ignore_cursor_events(bool /*flag*/) {}

    // Called from the app message pump — translate accelerator keys into
    // menu commands. msg is a platform-native message (MSG* on Windows).
    virtual bool translate_accelerator(void* /*msg*/) { return false; }

    // System-wide hotkeys (Windows: RegisterHotKey). Fires the "shortcut"
    // window event with {id} even when the app is unfocused.
    virtual bool register_shortcut(const std::string& /*id*/, const std::string& /*accelerator*/) { return false; }
    virtual void unregister_shortcut(const std::string& /*id*/) {}

    // Called once when the native window is destroyed.
    virtual void set_on_closed(std::function<void()> /*callback*/) {}

    // Window lifecycle events -> callback(name, payload):
    //   "resize" {width,height} | "move" {x,y} | "focus" | "blur" | "closed"
    virtual void set_window_event_callback(std::function<void(const std::string&, const json&)> /*cb*/) {}

    // System tray (Windows).
    virtual void set_tray(const std::string& /*icon_path*/, const std::string& /*tooltip*/) {}
    virtual void remove_tray() {}
    virtual void notify(const std::string& /*title*/, const std::string& /*body*/) {}
    // Right-click tray popup menu: [{id,label,enabled}]; clicks arrive as
    // the "tray:menu" window event with payload {id}.
    virtual void set_tray_menu(const json& /*items*/) {}

    // Native menu bar: [{label, submenu:[{id,label}]}]; selection reported
    // through set_menu_event_callback with the item id.
    virtual void set_menu(const json& /*menu*/) {}
    virtual void set_menu_event_callback(std::function<void(const std::string&)> /*cb*/) {}
};

} // namespace quantra
