#pragma once

#ifdef __APPLE__

#include <quantra/window.hpp>
#include "wkwebview_impl.h"

namespace quantra {

class CocoaWindowImpl : public IWindow {
public:
    explicit CocoaWindowImpl(const WindowOptions& options, const std::string& preload_script);
    ~CocoaWindowImpl() override;

    void show() override;
    void hide() override;
    void close() override;
    void set_title(const std::string& title) override;
    void set_size(int width, int height) override;
    void set_fullscreen(bool fullscreen) override;
    bool is_closed() const override;
    void* get_native_handle() override;
    std::shared_ptr<IWebView> get_webview() override;

    void minimize() override;
    void maximize() override;
    void focus() override;
    void center() override;
    bool is_maximized() override;
    bool is_minimized() override;
    json get_position() override;
    json get_size() override;
    void start_drag() override;
    void set_position(int x, int y) override;
    void set_always_on_top(bool flag) override;
    void set_resizable(bool flag) override;
    void set_tray(const std::string& icon_path, const std::string& tooltip) override;
    void remove_tray() override;
    void notify(const std::string& title, const std::string& body) override;
    void set_tray_menu(const json& items) override;
    void set_menu(const json& menu) override;
    void set_menu_event_callback(std::function<void(const std::string&)> cb) override;
    void set_on_closed(std::function<void()> callback) override { on_closed_ = std::move(callback); }
    void set_window_event_callback(std::function<void(const std::string&, const json&)> cb) override {
        window_event_cb_ = std::move(cb);
    }
    void emit_window_event(const std::string& name, const json& payload = json::object()) {
        if (window_event_cb_) window_event_cb_(name, payload);
    }
    void invoke_on_closed() { if (on_closed_) on_closed_(); }

private:
    void* ns_window_ = nullptr;
    void* status_item_ = nullptr;   // NSStatusItem (tray)
    json tray_menu_items_;
    std::shared_ptr<WKWebViewImpl> webview_;
    bool is_closed_ = false;
    std::function<void()> on_closed_;
    std::function<void(const std::string&, const json&)> window_event_cb_;
    std::function<void(const std::string&)> menu_event_cb_;
};

} // namespace quantra

#endif // __APPLE__
