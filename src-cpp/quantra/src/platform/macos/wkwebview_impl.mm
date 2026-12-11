#ifdef __APPLE__

#import <Cocoa/Cocoa.h>
#import <WebKit/WebKit.h>
#include "wkwebview_impl.h"
#include <quantra/logger.hpp>
#include <filesystem>

@interface QuantraScriptHandler : NSObject <WKScriptMessageHandler>
@property (nonatomic, assign) std::function<void(const std::string&)>* messageHandler;
@property (nonatomic, assign) const quantra::OriginPolicy* originPolicy;
@end

@implementation QuantraScriptHandler
- (void)userContentController:(WKUserContentController *)userContentController didReceiveScriptMessage:(WKScriptMessage *)message {
    // Origin allowlist — same policy as WebView2's Source check. Available on
    // macOS 14+ via message.frameInfo.securityOrigin.
    if (self.originPolicy && [message.frameInfo respondsToSelector:@selector(securityOrigin)]) {
        WKSecurityOrigin* origin = message.frameInfo.securityOrigin;
        if (origin) {
            std::string src = std::string(origin.protocol.UTF8String) + "://" + origin.host.UTF8String;
            if (origin.port != 0 &&
                !([origin.protocol isEqualToString:@"http"] && origin.port == 80) &&
                !([origin.protocol isEqualToString:@"https"] && origin.port == 443)) {
                src += ":" + std::to_string(origin.port);
            }
            if (!self.originPolicy->is_allowed(src)) {
                quantra::log().warn("Blocked IPC message from disallowed origin: " + src);
                return;
            }
        }
    }
    if (self.messageHandler && [message.body isKindOfClass:[NSString class]]) {
        NSString* body = (NSString*)message.body;
        (*self.messageHandler)([body UTF8String]);
    }
}
@end

// Serves dist/ over the custom "app" scheme — the macOS equivalent of
// WebView2's SetVirtualHostNameToFolderMapping.
@interface QuantraSchemeHandler : NSObject <WKURLSchemeHandler>
@property (nonatomic, assign) std::string distFolder;
@end

@implementation QuantraSchemeHandler

- (NSString*)mimeForPath:(NSString*)path {
    NSString* ext = [[path pathExtension] lowercaseString];
    static NSDictionary* mimes = nil;
    if (!mimes) {
        mimes = @{
            @"html": @"text/html", @"htm": @"text/html", @"js": @"text/javascript",
            @"mjs": @"text/javascript", @"css": @"text/css", @"json": @"application/json",
            @"png": @"image/png", @"jpg": @"image/jpeg", @"jpeg": @"image/jpeg",
            @"svg": @"image/svg+xml", @"ico": @"image/x-icon", @"woff": @"font/woff",
            @"woff2": @"font/woff2", @"ttf": @"font/ttf", @"wasm": @"application/wasm",
            @"map": @"application/json", @"txt": @"text/plain", @"webp": @"image/webp"
        };
    }
    return mimes[ext] ?: @"application/octet-stream";
}

- (void)webView:(WKWebView *)webView startURLSchemeTask:(id<WKURLSchemeTask>)urlSchemeTask {
    NSURL* url = urlSchemeTask.request.URL;
    NSString* rel = url.path.length > 1 ? [url.path substringFromIndex:1] : @"index.html";
    std::filesystem::path file = std::filesystem::path(self.distFolder) / rel.UTF8String;
    if (!std::filesystem::exists(file) || std::filesystem::is_directory(file)) {
        // SPA fallback ONLY for extensionless routes — assets must 404.
        if (file.extension().empty()) {
            file = std::filesystem::path(self.distFolder) / "index.html";
        }
    }

    NSData* data = [NSData dataWithContentsOfFile:[NSString stringWithUTF8String:file.c_str()]];
    if (!data) {
        NSError* err = [NSError errorWithDomain:NSCocoaErrorDomain code:NSFileNoSuchFileError userInfo:nil];
        [urlSchemeTask didFailWithError:err];
        return;
    }
    NSURLResponse* response = [[NSURLResponse alloc] initWithURL:url
                                                      MIMEType:[self mimeForPath:url.path]
                                         expectedContentLength:data.length
                                              textEncodingName:@"utf-8"];
    [urlSchemeTask didReceiveResponse:response];
    [urlSchemeTask didReceiveData:data];
    [urlSchemeTask didFinish];
}

- (void)webView:(WKWebView *)webView stopURLSchemeTask:(id<WKURLSchemeTask>)urlSchemeTask {}

@end

namespace quantra {

WKWebViewImpl::WKWebViewImpl(void* ns_window) : ns_window_(ns_window) {}

WKWebViewImpl::~WKWebViewImpl() = default;

bool WKWebViewImpl::initialize(const WindowOptions& options, const std::string& preload_script) {
    origin_policy_.add("app://" + options.custom_scheme_host);
    origin_policy_.add("https://" + options.custom_scheme_host);
    if (!options.dev_url.empty()) origin_policy_.add(OriginPolicy::origin_of(options.dev_url));
    if (!options.url.empty()) origin_policy_.add(OriginPolicy::origin_of(options.url));
    for (const auto& o : options.allowed_origins) origin_policy_.add(o);

    NSWindow* win = (__bridge NSWindow*)ns_window_;
    WKWebViewConfiguration* config = [[WKWebViewConfiguration alloc] init];
    WKUserContentController* ucc = [[WKUserContentController alloc] init];

    if (!preload_script.empty()) {
        NSString* src = [NSString stringWithUTF8String:preload_script.c_str()];
        WKUserScript* script = [[WKUserScript alloc] initWithSource:src
                                                      injectionTime:WKUserScriptInjectionTimeAtDocumentStart
                                                   forMainFrameOnly:YES];
        [ucc addUserScript:script];
    }

    QuantraScriptHandler* handler = [[QuantraScriptHandler alloc] init];
    handler.messageHandler = &message_handler_;
    handler.originPolicy = &origin_policy_;
    [ucc addScriptMessageHandler:handler name:@"quantra"];
    config.userContentController = ucc;

    // Register custom scheme for dist serving when configured
    if (!options.dist_path.empty()) {
        dist_folder_ = std::filesystem::absolute(options.dist_path).string();
        QuantraSchemeHandler* scheme = [[QuantraSchemeHandler alloc] init];
        scheme.distFolder = dist_folder_;
        [config setURLSchemeHandler:scheme forURLScheme:@"app"];
    }

    WKWebView* webview = [[WKWebView alloc] initWithFrame:[win.contentView bounds] configuration:config];
    webview.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    [win.contentView addSubview:webview];

    wk_webview_ = (__bridge_retained void*)webview;
    return true;
}

void WKWebViewImpl::navigate(const std::string& url) {
    WKWebView* webview = (__bridge WKWebView*)wk_webview_;
    if (!webview) return;
    NSString* ns_url = [NSString stringWithUTF8String:url.c_str()];
    NSURL* nsurl = [NSURL URLWithString:ns_url];
    [webview loadRequest:[NSURLRequest requestWithURL:nsurl]];
}

void WKWebViewImpl::eval_js(const std::string& script,
                             std::function<void(const std::string&)> on_result) {
    WKWebView* webview = (__bridge WKWebView*)wk_webview_;
    if (!webview) {
        if (on_result) on_result("null");
        return;
    }
    NSString* ns_script = [NSString stringWithUTF8String:script.c_str()];
    if (!on_result) {
        [webview evaluateJavaScript:ns_script completionHandler:nil];
        return;
    }
    auto* cb = new std::function<void(const std::string&)>(std::move(on_result));
    [webview evaluateJavaScript:ns_script completionHandler:^(id result, NSError* error) {
        if (error) {
            quantra::log().warn(std::string("eval_js error: ") + error.localizedDescription.UTF8String);
        } else if (result != nil) {
            NSData* json = [NSJSONSerialization dataWithJSONObject:result options:0 error:nil];
            if (json) {
                NSString* s = [[NSString alloc] initWithData:json encoding:NSUTF8StringEncoding];
                (*cb)(s.UTF8String);
            } else {
                NSString* s = [NSString stringWithFormat:@"%@", result];
                (*cb)(s.UTF8String);
            }
        } else {
            (*cb)("null");
        }
        delete cb;
    }];
}

void WKWebViewImpl::post_message(const std::string& json_str) {
    std::string js = "window.__quantra__ && window.__quantra__._onNativeMessage(" + json_str + ");";
    eval_js(js);
}

void WKWebViewImpl::set_virtual_host_folder(const std::string& host_name, const std::string& folder_path) {
    dist_folder_ = folder_path;
}

void WKWebViewImpl::set_message_handler(std::function<void(const std::string&)> handler) {
    message_handler_ = std::move(handler);
}

void* WKWebViewImpl::get_native_view() {
    return wk_webview_;
}

void WKWebViewImpl::set_zoom_factor(double factor) {
    WKWebView* webview = (__bridge WKWebView*)wk_webview_;
    if (webview) webview.magnification = factor;
}

double WKWebViewImpl::get_zoom_factor() {
    WKWebView* webview = (__bridge WKWebView*)wk_webview_;
    return webview ? webview.magnification : 1.0;
}

} // namespace quantra

#endif // __APPLE__
