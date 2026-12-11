#pragma once

#include <quantra/types.hpp>
#include <quantra/thread_pool.hpp>
#include <quantra/event.hpp>
#include <unordered_map>
#include <mutex>
#include <memory>
#include <atomic>
#include <stop_token>

namespace quantra {

class IWebView;

// Built-in "quantra:*" commands receive the originating webview so the
// dispatcher can resolve which window issued the call.
using InternalCommandHandler = std::function<json(const json& args, std::shared_ptr<IWebView> webview)>;
// Internal async reject carries an error code + message (=> JS err.code).
using InternalRejectCallback = std::function<void(const std::string& code, const std::string& message)>;
using InternalAsyncCommandHandler = std::function<void(const json& args, std::shared_ptr<IWebView> webview,
                                                     InvokeResolveCallback resolve, InternalRejectCallback reject)>;

// Async handler that receives a stop_token — signalled when JS aborts the
// invoke (AbortSignal). The handler should check token.stop_requested().
using CancellableAsyncCommandHandler = std::function<void(const json& args,
                                                          InvokeResolveCallback resolve,
                                                          InvokeRejectCallback reject,
                                                          std::stop_token token)>;

class IPCDispatcher {
public:
    explicit IPCDispatcher(ThreadPool& thread_pool, EventBus& event_bus);

    // Commands with the reserved "quantra:" prefix are rejected (logged).
    void register_handler(const std::string& cmd, CommandHandler handler);
    void register_async_handler(const std::string& cmd, AsyncCommandHandler handler);
    void register_cancellable_async_handler(const std::string& cmd, CancellableAsyncCommandHandler handler);

    // Built-in framework commands (quantra:*). Internal handlers run on the
    // thread that called handle_message (the UI thread) — user sync handlers
    // are offloaded to the thread pool instead.
    void register_internal_handler(const std::string& cmd, InternalCommandHandler handler);
    void register_internal_async_handler(const std::string& cmd, InternalAsyncCommandHandler handler);

    // Called when JS emits an event — App relays it back to webviews.
    // target_window_id == 0 means broadcast to all windows.
    void set_event_relay(std::function<void(const std::string&, const json&, uint64_t target_window_id)> relay);

    // Process incoming message string from WebView
    void handle_message(const std::string& raw_message, std::shared_ptr<IWebView> webview);

    // Emit event to a specific webview
    void emit_to_webview(const std::string& event, const json& payload, std::shared_ptr<IWebView> webview);

    // Get client runtime JavaScript that is injected into each webview
    static std::string get_client_script();

private:
    struct PendingInvoke {
        std::shared_ptr<std::atomic<bool>> resolved;
        std::shared_ptr<std::stop_source> stop;
    };
    void cancel_invoke(uint64_t callback_id);
    void track_invoke(uint64_t callback_id, PendingInvoke p);
    void untrack_invoke(uint64_t callback_id);

    ThreadPool& thread_pool_;
    EventBus& event_bus_;
    std::mutex handlers_mutex_;
    std::unordered_map<std::string, CommandHandler> sync_handlers_;
    std::unordered_map<std::string, AsyncCommandHandler> async_handlers_;
    std::unordered_map<std::string, CancellableAsyncCommandHandler> cancellable_handlers_;
    std::unordered_map<std::string, InternalCommandHandler> internal_handlers_;
    std::unordered_map<std::string, InternalAsyncCommandHandler> internal_async_handlers_;
    std::function<void(const std::string&, const json&, uint64_t)> event_relay_;

    std::mutex pending_mutex_;
    std::unordered_map<uint64_t, PendingInvoke> pending_invokes_;
};

} // namespace quantra
