#pragma once

#ifdef __linux__

#include <quantra/webview.hpp>
#include <quantra/security.hpp>
#include <gtk/gtk.h>
#include <webkit2/webkit2.h>
#include <string>
#include <functional>

namespace quantra {

class WebKitImpl : public IWebView {
public:
    explicit WebKitImpl(GtkWidget* window);
    ~WebKitImpl() override;

    bool initialize(const WindowOptions& options, const std::string& preload_script);

    void navigate(const std::string& url) override;
    void eval_js(const std::string& script,
                 std::function<void(const std::string& result_json)> on_result = nullptr) override;
    void post_message(const std::string& json_str) override;
    void set_virtual_host_folder(const std::string& host_name, const std::string& folder_path) override;
    void set_message_handler(std::function<void(const std::string&)> handler) override;
    void* get_native_view() override;
    void set_zoom_factor(double factor) override;
    double get_zoom_factor() override;

    GtkWidget* get_widget() const { return webview_widget_; }

    // used by the C callbacks below
    std::function<void(const std::string&)>& message_handler() { return message_handler_; }
    const std::string& dist_folder() const { return dist_folder_; }
    const OriginPolicy& origin_policy() const { return origin_policy_; }
    WebKitWebView* raw_view() const { return webview_; }

private:
    GtkWidget* parent_window_ = nullptr;
    GtkWidget* webview_widget_ = nullptr;
    WebKitWebView* webview_ = nullptr;
    WebKitWebContext* web_context_ = nullptr;
    std::string dist_folder_;
    std::string scheme_host_;
    OriginPolicy origin_policy_;
    std::function<void(const std::string&)> message_handler_;
};

} // namespace quantra

#endif // __linux__
