#ifdef __linux__

#include "webkit_impl.hpp"
#include <quantra/logger.hpp>
#include <iostream>
#include <filesystem>
#include <unordered_map>

namespace quantra {

WebKitImpl::WebKitImpl(GtkWidget* window) : parent_window_(window) {}

WebKitImpl::~WebKitImpl() = default;

static void on_script_message(WebKitUserContentManager*, WebKitJavascriptResult* js_result, gpointer user_data) {
    auto* self = static_cast<WebKitImpl*>(user_data);
    if (!self || !self->message_handler()) return;

    // Origin allowlist — same policy as WebView2's Source check. A cross-origin
    // iframe must not reach native code.
    const gchar* uri = self->raw_view() ? webkit_web_view_get_uri(self->raw_view()) : nullptr;
    if (uri && !self->origin_policy().is_allowed(uri)) {
        log().warn(std::string("Blocked IPC message from disallowed origin: ") + uri);
        return;
    }

#if WEBKIT_CHECK_VERSION(2, 22, 0)
    JSCValue* value = webkit_javascript_result_get_js_value(js_result);
    char* str_value = jsc_value_to_string(value);
    if (str_value) {
        self->message_handler()(str_value);
        g_free(str_value);
    }
#endif
}

static const char* mime_for_path(const std::string& path) {
    static const std::unordered_map<std::string, const char*> mimes = {
        {".html", "text/html"}, {".htm", "text/html"}, {".js", "text/javascript"},
        {".mjs", "text/javascript"}, {".css", "text/css"}, {".json", "application/json"},
        {".png", "image/png"}, {".jpg", "image/jpeg"}, {".jpeg", "image/jpeg"},
        {".svg", "image/svg+xml"}, {".ico", "image/x-icon"}, {".woff", "font/woff"},
        {".woff2", "font/woff2"}, {".ttf", "font/ttf"}, {".wasm", "application/wasm"},
        {".map", "application/json"}, {".txt", "text/plain"}, {".webp", "image/webp"}
    };
    auto dot = path.rfind('.');
    if (dot == std::string::npos) return "application/octet-stream";
    auto it = mimes.find(path.substr(dot));
    return it != mimes.end() ? it->second : "application/octet-stream";
}

// Serves dist files over the custom "app" scheme — the Linux equivalent of
// WebView2's SetVirtualHostNameToFolderMapping.
static void on_uri_scheme_request(WebKitURISchemeRequest* request, gpointer user_data) {
    auto* self = static_cast<WebKitImpl*>(user_data);
    const char* uri = webkit_uri_scheme_request_get_uri(request);
    std::string uri_str = uri ? uri : "";

    // uri looks like: app://app.localhost/<path>
    std::string rel = "/index.html";
    auto scheme_end = uri_str.find("://");
    if (scheme_end != std::string::npos) {
        auto path_start = uri_str.find('/', scheme_end + 3);
        if (path_start != std::string::npos) {
            rel = uri_str.substr(path_start);
        }
    }
    if (rel == "/" || rel.empty()) rel = "/index.html";

    std::filesystem::path file = std::filesystem::path(self->dist_folder()) / rel.substr(1);
    std::error_code ec;
    if (!std::filesystem::exists(file, ec) || std::filesystem::is_directory(file, ec)) {
        // SPA fallback ONLY for extensionless routes — a missing asset with an
        // extension (.js/.png/...) must 404, not return HTML.
        if (file.extension().empty()) {
            file = std::filesystem::path(self->dist_folder()) / "index.html";
        }
    }

    std::string body;
    if (std::filesystem::exists(file, ec)) {
        GInputStream* stream = G_INPUT_STREAM(g_file_read(g_file_new_for_path(file.c_str().c_str()), nullptr, nullptr));
        if (stream) {
            auto size = static_cast<gint64>(std::filesystem::file_size(file, ec));
            webkit_uri_scheme_request_finish(request, stream, size, mime_for_path(file.string()));
            g_object_unref(stream);
            return;
        }
    }
    webkit_uri_scheme_request_finish_error(request, g_error_new_literal(
        G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "file not found"));
}

bool WebKitImpl::initialize(const WindowOptions& options, const std::string& preload_script) {
    origin_policy_.add("app://" + options.custom_scheme_host);
    origin_policy_.add("https://" + options.custom_scheme_host);
    if (!options.dev_url.empty()) origin_policy_.add(OriginPolicy::origin_of(options.dev_url));
    if (!options.url.empty()) origin_policy_.add(OriginPolicy::origin_of(options.url));
    for (const auto& o : options.allowed_origins) origin_policy_.add(o);

    web_context_ = webkit_web_context_get_default();
    WebKitUserContentManager* ucm = webkit_user_content_manager_new();

    if (!preload_script.empty()) {
        WebKitUserScript* script = webkit_user_script_new(
            preload_script.c_str(),
            WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
            WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START,
            nullptr, nullptr
        );
        webkit_user_content_manager_add_script(ucm, script);
        webkit_user_script_unref(script);
    }

    g_signal_connect(ucm, "script-message-received::quantra", G_CALLBACK(on_script_message), this);
    webkit_user_content_manager_register_script_message_handler(ucm, "quantra");

    // Custom scheme for production dist folder
    if (!options.dist_path.empty()) {
        set_virtual_host_folder(options.custom_scheme_host, options.dist_path);
    }

    webview_widget_ = webkit_web_view_new_with_user_content_manager(ucm);
    webview_ = WEBKIT_WEB_VIEW(webview_widget_);

    gtk_container_add(GTK_CONTAINER(parent_window_), webview_widget_);
    gtk_widget_show_all(parent_window_);

    return true;
}

void WebKitImpl::navigate(const std::string& url) {
    if (webview_) webkit_web_view_load_uri(webview_, url.c_str());
}

void WebKitImpl::eval_js(const std::string& script,
                          std::function<void(const std::string&)> on_result) {
    if (!webview_) {
        if (on_result) on_result("null");
        return;
    }
    if (!on_result) {
        webkit_web_view_run_javascript(webview_, script.c_str(), nullptr, nullptr, nullptr);
        return;
    }
    auto* cb = new std::function<void(const std::string&)>(std::move(on_result));
    webkit_web_view_run_javascript(
        webview_, script.c_str(), nullptr,
        [](GObject* obj, GAsyncResult* res, gpointer data) {
            auto* cb = static_cast<std::function<void(const std::string&)>*>(data);
            GError* error = nullptr;
            WebKitJavascriptResult* result = webkit_web_view_run_javascript_finish(
                WEBKIT_WEB_VIEW(obj), res, &error);
            if (result) {
#if WEBKIT_CHECK_VERSION(2, 22, 0)
                JSCValue* v = webkit_javascript_result_get_js_value(result);
                char* s = jsc_value_to_json(v, 0);
                if (s) {
                    (*cb)(s);
                    g_free(s);
                }
#endif
                webkit_javascript_result_unref(result);
            } else if (error) {
                log().warn(std::string("eval_js error: ") + error->message);
                g_error_free(error);
            }
            delete cb;
        },
        cb);
}

void WebKitImpl::post_message(const std::string& json_str) {
    std::string js = "window.__quantra__ && window.__quantra__._onNativeMessage(" + json_str + ");";
    eval_js(js);
}

void WebKitImpl::set_virtual_host_folder(const std::string& host_name, const std::string& folder_path) {
    scheme_host_ = host_name;
    std::error_code ec;
    dist_folder_ = std::filesystem::absolute(folder_path, ec).string();
    if (ec || dist_folder_.empty()) dist_folder_ = folder_path;
    webkit_web_context_register_uri_scheme(web_context_, "app", on_uri_scheme_request, this, nullptr);
}

void WebKitImpl::set_message_handler(std::function<void(const std::string&)> handler) {
    message_handler_ = std::move(handler);
}

void* WebKitImpl::get_native_view() {
    return webview_;
}

void WebKitImpl::set_zoom_factor(double factor) {
    if (webview_) webkit_web_view_set_zoom_level(webview_, factor);
}

double WebKitImpl::get_zoom_factor() {
    return webview_ ? webkit_web_view_get_zoom_level(webview_) : 1.0;
}

} // namespace quantra

#endif // __linux__
