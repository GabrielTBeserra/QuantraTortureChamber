#pragma once

#include <string>
#include <functional>
#include <atomic>
#include <quantra/types.hpp>

namespace quantra::platform {

// "windows" | "linux" | "macos" | "unknown"
std::string os_name();

// {platform, arch, hostname, cpuCount, totalMemoryMB}
json os_info();

// {appData, temp, home, exeDir, cwd}
json system_paths();

// Expand $APPDATA/$HOME/$TEMP/$CWD/$EXE_DIR prefixes in a path spec.
std::string expand_path(const std::string& spec);

// Open a file/URL with the OS default handler. Returns false + sets err on failure.
bool shell_open(const std::string& target, std::string& err);

// owner: native window handle to associate the clipboard with (HWND, may be nullptr).
std::string clipboard_read_text(void* owner = nullptr);
bool clipboard_write_text(const std::string& text, std::string& err, void* owner = nullptr);

// parent is a native window handle (HWND on Windows, may be nullptr).
// Return {cancelled:true} or {paths:[...]} / {path:"..."}
json dialog_open_file(void* parent, const json& opts);
json dialog_save_file(void* parent, const json& opts);
json dialog_pick_folder(void* parent, const json& opts);

// Native context menu. items: [{id, label, enabled}]. Returns clicked item id
// or "" if dismissed. Blocks while the menu is open.
std::string context_menu(void* parent, const json& items, int x, int y);

// Single-instance enforcement. Returns false if another instance is already
// running (the existing window is focused before returning).
bool acquire_single_instance(const std::string& app_name);
void release_single_instance();

// Register URI schemes (e.g. "myapp" -> myapp://) pointing at this exe (Windows).
void register_protocols(const std::string& app_name, const std::vector<std::string>& schemes);
// Forward a deep-link URL to the already-running instance (Windows).
void forward_deep_link(const std::string& app_name, const std::string& url);

// Install an unhandled-exception crash handler that writes a minidump under
// the app's crash directory (Windows: %LOCALAPPDATA%/Quantra/<app>/crashes).
void install_crash_handler(const std::string& app_name);

// HTTP(S) request via the OS stack (WinHTTP on Windows — bypasses web CORS).
// args: {method, url, headers:{}, body, timeoutMs}
// resolve receives {status, statusText, headers:{}, bodyText} or
// {status, headers:{}, bodyBase64} when the response isn't UTF-8 text.
void http_request(const json& args,
                  std::function<void(const json&)> resolve,
                  std::function<void(const std::string&)> reject);

// Watch a directory tree; cb is invoked (on the calling thread) with
// {changes:[{file, action}]} for each batch until *stop turns true or an
// error occurs. Blocking — run it on a worker thread. Returns the closing
// status json: {stopped:true} or {error:"..."}.
json fs_watch(const std::string& path,
              std::function<void(const json&)> cb,
              std::shared_ptr<std::atomic<bool>> stop);

} // namespace quantra::platform
