#include <quantra/ipc.hpp>
#include <quantra/webview.hpp>
#include <quantra/logger.hpp>
#include <quantra/version.hpp>
#include <atomic>

namespace quantra {

static const std::string RESERVED_PREFIX = "quantra:";

IPCDispatcher::IPCDispatcher(ThreadPool& thread_pool, EventBus& event_bus)
    : thread_pool_(thread_pool), event_bus_(event_bus) {}

void IPCDispatcher::register_handler(const std::string& cmd, CommandHandler handler) {
    if (cmd.rfind(RESERVED_PREFIX, 0) == 0) {
        log().warn("Cannot register handler '" + cmd + "' — the 'quantra:' prefix is reserved for built-in commands");
        return;
    }
    std::lock_guard<std::mutex> lock(handlers_mutex_);
    sync_handlers_[cmd] = std::move(handler);
}

void IPCDispatcher::register_async_handler(const std::string& cmd, AsyncCommandHandler handler) {
    if (cmd.rfind(RESERVED_PREFIX, 0) == 0) {
        log().warn("Cannot register handler '" + cmd + "' — the 'quantra:' prefix is reserved for built-in commands");
        return;
    }
    std::lock_guard<std::mutex> lock(handlers_mutex_);
    async_handlers_[cmd] = std::move(handler);
}

void IPCDispatcher::register_cancellable_async_handler(const std::string& cmd, CancellableAsyncCommandHandler handler) {
    if (cmd.rfind(RESERVED_PREFIX, 0) == 0) {
        log().warn("Cannot register handler '" + cmd + "' — the 'quantra:' prefix is reserved for built-in commands");
        return;
    }
    std::lock_guard<std::mutex> lock(handlers_mutex_);
    cancellable_handlers_[cmd] = std::move(handler);
}

void IPCDispatcher::register_internal_handler(const std::string& cmd, InternalCommandHandler handler) {
    std::lock_guard<std::mutex> lock(handlers_mutex_);
    internal_handlers_[cmd] = std::move(handler);
}

void IPCDispatcher::register_internal_async_handler(const std::string& cmd, InternalAsyncCommandHandler handler) {
    std::lock_guard<std::mutex> lock(handlers_mutex_);
    internal_async_handlers_[cmd] = std::move(handler);
}

void IPCDispatcher::set_event_relay(std::function<void(const std::string&, const json&, uint64_t)> relay) {
    event_relay_ = std::move(relay);
}

void IPCDispatcher::track_invoke(uint64_t callback_id, PendingInvoke p) {
    std::lock_guard<std::mutex> lock(pending_mutex_);
    pending_invokes_[callback_id] = std::move(p);
}

void IPCDispatcher::untrack_invoke(uint64_t callback_id) {
    std::lock_guard<std::mutex> lock(pending_mutex_);
    pending_invokes_.erase(callback_id);
}

void IPCDispatcher::cancel_invoke(uint64_t callback_id) {
    PendingInvoke p;
    {
        std::lock_guard<std::mutex> lock(pending_mutex_);
        auto it = pending_invokes_.find(callback_id);
        if (it == pending_invokes_.end()) return;
        p = it->second;
        pending_invokes_.erase(it);
    }
    if (p.resolved) p.resolved->store(true);   // drop any late resolve/reject
    if (p.stop) p.stop->request_stop();
}

static void send_error(std::shared_ptr<IWebView> webview, uint64_t callback_id,
                       const std::string& code, const std::string& message) {
    if (!webview) return;
    json resp = {
        {"type", "response"},
        {"callbackId", callback_id},
        {"status", "error"},
        {"error", {{"code", code}, {"message", message}}}
    };
    webview->post_message(resp.dump());
}

static void send_ok(std::shared_ptr<IWebView> webview, uint64_t callback_id, const json& payload) {
    if (!webview) return;
    json resp = {
        {"type", "response"},
        {"callbackId", callback_id},
        {"status", "ok"},
        {"payload", payload}
    };
    webview->post_message(resp.dump());
}

void IPCDispatcher::handle_message(const std::string& raw_message, std::shared_ptr<IWebView> webview) {
    if (!webview) return;

    json msg;
    try {
        msg = json::parse(raw_message);
    } catch (const std::exception& e) {
        log().warn(std::string("IPC JSON parse error: ") + e.what());
        send_error(webview, 0, "PARSE_ERROR", e.what());
        return;
    }

    std::string type = msg.value("type", "");

    if (type == "event") {
        std::string event = msg.value("event", "");
        json payload = msg.value("payload", json::object());
        uint64_t target = msg.value("target", 0ULL);
        // Relay only — App::emit performs event_bus_.emit + webview posting.
        // Calling event_bus_.emit here as well would fire native listeners twice.
        if (event_relay_) {
            event_relay_(event, payload, target);
        } else {
            event_bus_.emit(event, payload);
        }
        return;
    }

    if (type == "cancel") {
        cancel_invoke(msg.value("callbackId", 0ULL));
        return;
    }

    if (type == "invoke") {
        std::string cmd = msg.value("cmd", "");
        uint64_t callback_id = msg.value("callbackId", 0ULL);
        json payload = msg.value("payload", json::object());

        CommandHandler sync_fn = nullptr;
        AsyncCommandHandler async_fn = nullptr;
        CancellableAsyncCommandHandler cancellable_fn = nullptr;
        InternalCommandHandler internal_fn = nullptr;
        InternalAsyncCommandHandler internal_async_fn = nullptr;

        {
            std::lock_guard<std::mutex> lock(handlers_mutex_);
            auto sync_it = sync_handlers_.find(cmd);
            if (sync_it != sync_handlers_.end()) sync_fn = sync_it->second;
            auto async_it = async_handlers_.find(cmd);
            if (async_it != async_handlers_.end()) async_fn = async_it->second;
            auto cancel_it = cancellable_handlers_.find(cmd);
            if (cancel_it != cancellable_handlers_.end()) cancellable_fn = cancel_it->second;
            auto int_it = internal_handlers_.find(cmd);
            if (int_it != internal_handlers_.end()) internal_fn = int_it->second;
            auto int_async_it = internal_async_handlers_.find(cmd);
            if (int_async_it != internal_async_handlers_.end()) internal_async_fn = int_async_it->second;
        }

        auto resolved = std::make_shared<std::atomic<bool>>(false);
        auto stop = std::make_shared<std::stop_source>();
        track_invoke(callback_id, {resolved, stop});
        auto untrack = [this, callback_id] { untrack_invoke(callback_id); };

        auto make_resolve = [resolved, callback_id, webview, untrack](const json& res) {
            if (resolved->exchange(true)) return;
            untrack();
            send_ok(webview, callback_id, res);
        };
        auto make_reject = [resolved, callback_id, webview, untrack](const std::string& err) {
            if (resolved->exchange(true)) return;
            untrack();
            send_error(webview, callback_id, "HANDLER_ERROR", err);
        };

        if (internal_fn) {
            // Built-ins run on the caller thread (UI thread): they perform
            // window/OS operations that require it.
            try {
                json result = internal_fn(payload, webview);
                make_resolve(result);
            } catch (const IpcError& e) {
                if (!resolved->exchange(true)) { untrack(); send_error(webview, callback_id, e.code, e.message); }
            } catch (const std::exception& e) {
                make_reject(e.what());
            }
        } else if (internal_async_fn) {
            auto internal_reject = [resolved, callback_id, webview, untrack](const std::string& code, const std::string& err) {
                if (resolved->exchange(true)) return;
                untrack();
                send_error(webview, callback_id, code, err);
            };
            try {
                internal_async_fn(payload, webview, make_resolve, internal_reject);
            } catch (const IpcError& e) {
                internal_reject(e.code, e.message);
            } catch (const std::exception& e) {
                internal_reject("HANDLER_ERROR", e.what());
            }
        } else if (sync_fn) {
            // User sync handlers are offloaded to the pool so a slow handler
            // never freezes the webview UI thread.
            thread_pool_.enqueue([this, sync_fn, payload, callback_id, webview,
                                  make_resolve, make_reject, resolved]() {
                try {
                    make_resolve(sync_fn(payload));
                } catch (const IpcError& e) {
                    if (!resolved->exchange(true)) { untrack_invoke(callback_id); send_error(webview, callback_id, e.code, e.message); }
                } catch (const std::exception& e) {
                    make_reject(e.what());
                }
            });
        } else if (async_fn || cancellable_fn) {
            thread_pool_.enqueue([this, async_fn, cancellable_fn, payload, callback_id, webview,
                                  make_resolve, make_reject, resolved, stop]() {
                try {
                    if (cancellable_fn) {
                        cancellable_fn(payload, make_resolve, make_reject, stop->get_token());
                    } else {
                        async_fn(payload, make_resolve, make_reject);
                    }
                } catch (const IpcError& e) {
                    if (!resolved->exchange(true)) { untrack_invoke(callback_id); send_error(webview, callback_id, e.code, e.message); }
                } catch (const std::exception& e) {
                    make_reject(e.what());
                }
            });
        } else {
            untrack();
            log().warn("IPC command not found: " + cmd);
            send_error(webview, callback_id, "NOT_FOUND", "Command not found: " + cmd);
        }
        return;
    }

    log().warn("IPC message with unknown type: '" + type + "'");
}

void IPCDispatcher::emit_to_webview(const std::string& event, const json& payload, std::shared_ptr<IWebView> webview) {
    if (!webview) return;
    json msg = {
        {"type", "event"},
        {"event", event},
        {"payload", payload}
    };
    webview->post_message(msg.dump());
}

std::string IPCDispatcher::get_client_script() {
    return R"JS(
(function() {
    if (window.__quantra__) return;

    var PROTOCOL_VERSION = )JS" + std::to_string(QUANTRA_IPC_PROTOCOL_VERSION) + R"JS(;
    var INVOKE_TIMEOUT_MS = 30000;

    let _nextId = 1;
    const _callbacks = new Map();
    const _listeners = new Map();

    function _postNative(data) {
        const jsonStr = JSON.stringify(data);
        if (window.chrome && window.chrome.webview && window.chrome.webview.postMessage) {
            window.chrome.webview.postMessage(jsonStr);
        } else if (window.webkit && window.webkit.messageHandlers && window.webkit.messageHandlers.quantra) {
            window.webkit.messageHandlers.quantra.postMessage(jsonStr);
        } else if (window.__quantra_nativePostMessage) {
            window.__quantra_nativePostMessage(jsonStr);
        } else {
            console.warn("[Quantra] Native bridge not found for message:", data);
        }
    }

    function _handleMessage(raw) {
        let data;
        try {
            data = typeof raw === 'string' ? JSON.parse(raw) : raw;
        } catch(e) {
            console.error("[Quantra] Failed to parse message from native:", e, raw);
            return;
        }

        if (data.type === 'response') {
            const cb = _callbacks.get(data.callbackId);
            if (cb) {
                _callbacks.delete(data.callbackId);
                clearTimeout(cb.timer);
                if (data.status === 'ok') {
                    cb.resolve(data.payload);
                } else {
                    const errData = (data.error && typeof data.error === 'object') ? data.error : { code: 'ERROR', message: String(data.error || 'Unknown native error') };
                    const err = new Error(errData.message);
                    err.code = errData.code;
                    cb.reject(err);
                }
            }
        } else if (data.type === 'event') {
            const list = _listeners.get(data.event);
            if (list) {
                list.forEach(fn => {
                    try { fn(data.payload); } catch(err) { console.error(err); }
                });
            }
        }
    }

    // Windows WebView2 listener
    if (window.chrome && window.chrome.webview) {
        window.chrome.webview.addEventListener('message', function(evt) {
            _handleMessage(evt.data);
        });
    }

    window.__quantra__ = {
        protocolVersion: PROTOCOL_VERSION,
        invoke: function(cmd, payload = {}, opts = {}) {
            return new Promise((resolve, reject) => {
                const callbackId = _nextId++;
                const timeoutMs = typeof opts.timeout === 'number' ? opts.timeout : INVOKE_TIMEOUT_MS;
                const timer = setTimeout(() => {
                    if (_callbacks.delete(callbackId)) {
                        const err = new Error('invoke "' + cmd + '" timed out after ' + timeoutMs + 'ms');
                        err.code = 'TIMEOUT';
                        reject(err);
                    }
                }, timeoutMs);

                const entry = { resolve, reject, timer };
                if (opts.signal) {
                    if (opts.signal.aborted) {
                        const err = new Error('The operation was aborted');
                        err.name = 'AbortError';
                        reject(err);
                        return;
                    }
                    entry.onAbort = () => {
                        if (_callbacks.delete(callbackId)) {
                            clearTimeout(timer);
                            _postNative({ type: 'cancel', callbackId: callbackId });
                            const err = new Error('The operation was aborted');
                            err.name = 'AbortError';
                            reject(err);
                        }
                    };
                    opts.signal.addEventListener('abort', entry.onAbort, { once: true });
                }
                _callbacks.set(callbackId, entry);
                _postNative({
                    type: 'invoke',
                    cmd: cmd,
                    callbackId: callbackId,
                    payload: payload
                });
            });
        },
        emit: function(event, payload = {}, target = 0) {
            _postNative({
                type: 'event',
                event: event,
                payload: payload,
                target: target
            });
        },
        listen: function(event, callback) {
            if (!_listeners.has(event)) {
                _listeners.set(event, new Set());
            }
            _listeners.get(event).add(callback);
            return function unlisten() {
                const set = _listeners.get(event);
                if (set) {
                    set.delete(callback);
                    if (set.size === 0) _listeners.delete(event);
                }
            };
        },
        _onNativeMessage: _handleMessage
    };

    // Global event dispatching ready signal
    window.dispatchEvent(new CustomEvent('quantra:ready', { detail: window.__quantra__ }));
})();
)JS";
}

} // namespace quantra
