#pragma once

#include <string>
#include <functional>
#include <memory>
#include <quantra/types.hpp>

namespace quantra {

class IWebView {
public:
    virtual ~IWebView() = default;

    virtual void navigate(const std::string& url) = 0;

    // Execute JavaScript. If on_result is provided it is called with the
    // JSON-encoded result (platform permitting).
    virtual void eval_js(const std::string& script,
                         std::function<void(const std::string& result_json)> on_result = nullptr) = 0;

    virtual void post_message(const std::string& json_str) = 0;
    virtual void set_virtual_host_folder(const std::string& host_name, const std::string& folder_path) = 0;
    virtual void set_message_handler(std::function<void(const std::string&)> handler) = 0;
    virtual void* get_native_view() = 0;

    // Optional capabilities (default no-op on platforms that don't support them)
    virtual void set_zoom_factor(double /*factor*/) {}
    virtual double get_zoom_factor() { return 1.0; }
};

} // namespace quantra
