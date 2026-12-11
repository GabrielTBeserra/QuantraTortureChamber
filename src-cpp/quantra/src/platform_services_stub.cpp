// Platform services for Linux and macOS.
// Implemented with native toolkits where the port supports it; anything left
// logs an honest "not implemented" warning instead of failing silently.
//
// NOTE: Linux uses GTK (already linked for the webview); macOS shell-outs to
// pbpaste/pbcopy/osascript for clipboard/dialogs — real native behavior
// without pulling ObjC into this translation unit.
#if !defined(_WIN32)

#include <quantra/platform_services.hpp>
#include <quantra/logger.hpp>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <array>
#include <fcntl.h>
#include <unistd.h>
#include <limits.h>
#include <sys/utsname.h>
#include <sys/file.h>

#ifdef __linux__
#include <gtk/gtk.h>
#endif

namespace quantra::platform {

namespace {

std::string err_not_impl(const char* what) {
    std::string msg = std::string(what) + " is not implemented on this platform";
    log().warn(msg);
    return msg;
}

std::string env_or(const char* name, const char* fallback = "") {
    const char* v = std::getenv(name);
    return v ? v : fallback;
}

std::string exe_dir_impl() {
#if defined(__linux__)
    char buf[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n > 0) {
        buf[n] = 0;
        return std::filesystem::path(buf).parent_path().string();
    }
#endif
    return "";
}

// Run a shell command, capture stdout. Returns "" on failure.
std::string shell_capture(const std::string& cmd) {
    std::string full = cmd + " 2>/dev/null";
    std::array<char, 4096> buf;
    std::string out;
    FILE* p = popen(full.c_str(), "r");
    if (!p) return "";
    while (fgets(buf.data(), static_cast<int>(buf.size()), p)) {
        out += buf.data();
    }
    int status = pclose(p);
    if (status != 0) return "";
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    return out;
}

std::string shell_escape(const std::string& s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') out += "'\\''";
        else out += c;
    }
    return out + "'";
}

std::string home_dir() { return env_or("HOME"); }

} // namespace

std::string os_name() {
#if defined(__linux__)
    return "linux";
#elif defined(__APPLE__)
    return "macos";
#else
    return "unknown";
#endif
}

json os_info() {
    struct utsname uts;
    uname(&uts);
    return {
        {"platform", os_name()},
        {"arch", std::string(uts.machine)},
        {"hostname", std::string(uts.nodename)},
        {"cpuCount", static_cast<int>(sysconf(_SC_NPROCESSORS_ONLN))},
        {"totalMemoryMB", static_cast<int64_t>(sysconf(_SC_PHYS_PAGES) * sysconf(_SC_PAGESIZE) / (1024 * 1024))}
    };
}

json system_paths() {
    std::string home = home_dir();
#if defined(__APPLE__)
    std::string appdata = home + "/Library/Application Support";
#else
    std::string appdata = home + "/.local/share";
#endif
    return {
        {"appData", appdata},
        {"localAppData", appdata},
        {"home", home},
        {"temp", env_or("TMPDIR", "/tmp")},
        {"desktop", home + "/Desktop"},
        {"documents", home + "/Documents"},
        {"downloads", home + "/Downloads"},
        {"exeDir", exe_dir_impl()},
        {"cwd", std::filesystem::current_path().string()}
    };
}

std::string expand_path(const std::string& spec) {
    if (spec.empty()) return spec;
    std::string home = home_dir();
    std::string base;
    static const char* aliases[] = {"$APPDATA", "$LOCALAPPDATA", "$HOME", "$TEMP", "$CWD", "$EXE_DIR",
                                    "$DESKTOP", "$DOCUMENTS", "$DOWNLOADS"};
    for (const char* alias : aliases) {
        std::string a = alias;
        if (spec.rfind(a, 0) == 0) {
#if defined(__APPLE__)
            std::string appdata = home + "/Library/Application Support";
#else
            std::string appdata = home + "/.local/share";
#endif
            if (a == "$HOME") base = home;
            else if (a == "$APPDATA" || a == "$LOCALAPPDATA") base = appdata;
            else if (a == "$TEMP") base = env_or("TMPDIR", "/tmp");
            else if (a == "$CWD") base = std::filesystem::current_path().string();
            else if (a == "$EXE_DIR") base = exe_dir_impl();
            else if (a == "$DESKTOP") base = home + "/Desktop";
            else if (a == "$DOCUMENTS") base = home + "/Documents";
            else if (a == "$DOWNLOADS") base = home + "/Downloads";
            if (base.empty()) return "";
            std::string rest = spec.substr(a.size());
            if (!rest.empty() && rest[0] != '/') rest = "/" + rest;
            return base + rest;
        }
    }
    return spec;
}

bool shell_open(const std::string& target, std::string& err) {
#if defined(__linux__)
    std::string cmd = "xdg-open " + shell_escape(target) + " >/dev/null 2>&1 &";
#elif defined(__APPLE__)
    std::string cmd = "open " + shell_escape(target) + " >/dev/null 2>&1 &";
#else
    err = err_not_impl("shell_open");
    return false;
#endif
    return std::system(cmd.c_str()) == 0;
}

// ---------- clipboard ----------

std::string clipboard_read_text(void*) {
#if defined(__linux__)
    GtkClipboard* cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    gchar* text = gtk_clipboard_wait_for_text(cb);
    std::string out = text ? text : "";
    g_free(text);
    return out;
#elif defined(__APPLE__)
    return shell_capture("pbpaste");
#else
    err_not_impl("clipboard_read_text");
    return "";
#endif
}

bool clipboard_write_text(const std::string& text, std::string& err, void*) {
#if defined(__linux__)
    GtkClipboard* cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    gtk_clipboard_set_text(cb, text.c_str(), -1);
    gtk_clipboard_store(cb);
    return true;
#elif defined(__APPLE__)
    std::string cmd = "printf %s " + shell_escape(text) + " | pbcopy";
    bool ok = std::system(cmd.c_str()) == 0;
    if (!ok) err = "pbcopy failed";
    return ok;
#else
    err = err_not_impl("clipboard_write_text");
    return false;
#endif
}

// ---------- dialogs ----------

#if defined(__linux__)

static json gtk_run_chooser(GtkFileChooserAction action, void* parent, const json& opts) {
    GtkWindow* win = parent ? GTK_WINDOW(parent) : nullptr;
    const char* button = (action == GTK_FILE_CHOOSER_ACTION_SAVE) ? "_Save" : "_Open";
    GtkFileChooserNative* native = gtk_file_chooser_native_new(
        opts.value("title", "Select").c_str(), win, action, button, "_Cancel");
    if (action == GTK_FILE_CHOOSER_ACTION_OPEN && opts.value("multiple", false)) {
        gtk_file_chooser_set_select_multiple(GTK_FILE_CHOOSER(native), TRUE);
    }
    std::string def = opts.value("defaultPath", "");
    if (!def.empty() && action == GTK_FILE_CHOOSER_ACTION_SAVE) {
        gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(native), def.c_str());
    }
    for (const auto& f : opts.value("filters", json::array())) {
        GtkFileFilter* filter = gtk_file_filter_new();
        gtk_file_filter_set_name(filter, f.value("name", "Files").c_str());
        for (const auto& ext : f.value("extensions", json::array())) {
            std::string e = ext.get<std::string>();
            if (!e.empty() && e[0] == '.') e = e.substr(1);
            gtk_file_filter_add_pattern(filter, e == "*" ? "*" : ("*." + e).c_str());
        }
        gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(native), filter);
    }
    gint res = gtk_native_dialog_run(GTK_NATIVE_DIALOG(native));
    json result = {{"cancelled", true}};
    if (res == GTK_RESPONSE_ACCEPT) {
        if (action == GTK_FILE_CHOOSER_ACTION_OPEN && opts.value("multiple", false)) {
            json paths = json::array();
            GSList* files = gtk_file_chooser_get_filenames(GTK_FILE_CHOOSER(native));
            for (GSList* l = files; l; l = l->next) {
                paths.push_back(static_cast<char*>(l->data));
                g_free(l->data);
            }
            g_slist_free(files);
            result = {{"cancelled", false}, {"paths", paths}};
        } else {
            char* p = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(native));
            result = {{"cancelled", false}, {"path", std::string(p ? p : "")}};
            g_free(p);
        }
    }
    g_object_unref(native);
    return result;
}

json dialog_open_file(void* parent, const json& opts) {
    return gtk_run_chooser(GTK_FILE_CHOOSER_ACTION_OPEN, parent, opts);
}
json dialog_save_file(void* parent, const json& opts) {
    return gtk_run_chooser(GTK_FILE_CHOOSER_ACTION_SAVE, parent, opts);
}
json dialog_pick_folder(void* parent, const json& opts) {
    return gtk_run_chooser(GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER, parent, opts);
}

#elif defined(__APPLE__)

// macOS native dialogs via osascript (real Cocoa panels, no ObjC needed here).
json dialog_open_file(void*, const json& opts) {
    std::string prompt = opts.value("title", "Open");
    std::string script = "osascript -e 'POSIX path of (choose file with prompt " +
                         shell_escape(prompt) + ")'";
    std::string path = shell_capture(script);
    if (path.empty()) return {{"cancelled", true}};
    return {{"cancelled", false}, {"paths", json::array({path})}};
}
json dialog_save_file(void*, const json& opts) {
    std::string prompt = opts.value("title", "Save");
    std::string def = opts.value("defaultPath", "untitled");
    std::string script = "osascript -e 'POSIX path of (choose file name with prompt " +
                         shell_escape(prompt) + " default name " + shell_escape(def) + ")'";
    std::string path = shell_capture(script);
    if (path.empty()) return {{"cancelled", true}};
    return {{"cancelled", false}, {"path", path}};
}
json dialog_pick_folder(void*, const json& opts) {
    std::string prompt = opts.value("title", "Select Folder");
    std::string script = "osascript -e 'POSIX path of (choose folder with prompt " +
                         shell_escape(prompt) + ")'";
    std::string path = shell_capture(script);
    if (path.empty()) return {{"cancelled", true}};
    return {{"cancelled", false}, {"path", path}};
}

#else

json dialog_open_file(void*, const json&) {
    err_not_impl("dialog_open_file");
    return {{"cancelled", true}};
}
json dialog_save_file(void*, const json&) {
    err_not_impl("dialog_save_file");
    return {{"cancelled", true}};
}
json dialog_pick_folder(void*, const json&) {
    err_not_impl("dialog_pick_folder");
    return {{"cancelled", true}};
}

#endif

std::string context_menu(void*, const json&, int, int) {
    err_not_impl("context_menu");
    return "";
}

// ---------- single instance (flock on a per-app lock file) ----------

static int g_lock_fd = -1;

static std::string lock_path_for(const std::string& app_name) {
    std::string dir = env_or("XDG_RUNTIME_DIR");
    if (dir.empty()) dir = env_or("TMPDIR", "/tmp");
    return dir + "/quantra-" + app_name + ".lock";
}

bool acquire_single_instance(const std::string& app_name) {
    std::string path = lock_path_for(app_name);
    int fd = open(path.c_str(), O_CREAT | O_RDWR, 0600);
    if (fd < 0) return true; // fail-open: never block the user's app
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        close(fd);
        log().info("Another instance holds the lock: " + path);
        return false;
    }
    g_lock_fd = fd;
    return true;
}

void release_single_instance() {
    if (g_lock_fd >= 0) {
        flock(g_lock_fd, LOCK_UN);
        close(g_lock_fd);
        g_lock_fd = -1;
    }
}

// ---------- deep links / crash handler (stubs — see notes) ----------

void register_protocols(const std::string& app_name, const std::vector<std::string>& schemes) {
#if defined(__linux__)
    // Real registration needs a .desktop file + xdg-mime — log a clear hint.
    for (const auto& s : schemes) {
        log().warn("protocol '" + s + "': register via a .desktop file + "
                   "'xdg-mime default " + app_name + ".desktop x-scheme-handler/" + s + "'");
    }
#else
    for (const auto& s : schemes) {
        log().warn("protocol '" + s + "': declare CFBundleURLTypes in Info.plist");
    }
#endif
}

void forward_deep_link(const std::string&, const std::string&) {
    err_not_impl("forward_deep_link");
}

void install_crash_handler(const std::string& app_name) {
    // Unix writes cores via the OS; document where to look.
    log().info("Crash dumps: use system core dump tooling (ulimit -c / coredumpctl) for " + app_name);
}

// ---------- http client ----------

void http_request(const json&,
                  std::function<void(const json&)>,
                  std::function<void(const std::string&)> reject) {
    reject(err_not_impl("http_request").c_str());
}

// ---------- fs_watch ----------

json fs_watch(const std::string& path,
              std::function<void(const json&)>,
              std::shared_ptr<std::atomic<bool>>) {
    return {{"error", err_not_impl("fs_watch")}, {"path", path}};
}

} // namespace quantra::platform

#endif // !_WIN32
