#pragma once

#ifdef __APPLE__

#include <quantra/webview.hpp>
#include <quantra/security.hpp>
#include <string>
#include <functional>

namespace quantra {

class WKWebViewImpl : public IWebView {
public:
    explicit WKWebViewImpl(void* ns_window);
    ~WKWebViewImpl() override;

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

    // called by the ObjC scheme handler
    const std::string& dist_folder() const { return dist_folder_; }
    const OriginPolicy& origin_policy() const { return origin_policy_; }

private:
    void* ns_window_ = nullptr;
    void* wk_webview_ = nullptr;
    std::string dist_folder_;
    OriginPolicy origin_policy_;
    std::function<void(const std::string&)> message_handler_;
};

} // namespace quantra

#endif // __APPLE__
