#ifdef _WIN32

#include <quantra/platform_services.hpp>
#include <quantra/logger.hpp>
#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl.h>
#include <winhttp.h>
#include <dbghelp.h>
#include <filesystem>
#include <vector>
#include <array>
#include <sstream>

namespace quantra::platform {

namespace {

std::wstring to_wide(const std::string& str) {
    if (str.empty()) return L"";
    int size = MultiByteToWideChar(CP_UTF8, 0, str.c_str(), -1, nullptr, 0);
    std::wstring result(size, 0);
    MultiByteToWideChar(CP_UTF8, 0, str.c_str(), -1, &result[0], size);
    if (!result.empty() && result.back() == L'\0') result.pop_back();
    return result;
}

std::string to_utf8(const std::wstring& wstr) {
    if (wstr.empty()) return "";
    int size = WideCharToMultiByte(CP_UTF8, 0, wstr.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string result(size, 0);
    WideCharToMultiByte(CP_UTF8, 0, wstr.c_str(), -1, &result[0], size, nullptr, nullptr);
    if (!result.empty() && result.back() == L'\0') result.pop_back();
    return result;
}

std::string env_path(const wchar_t* name) {
    wchar_t buf[MAX_PATH * 4];
    DWORD n = GetEnvironmentVariableW(name, buf, static_cast<DWORD>(std::size(buf)));
    return n ? to_utf8(std::wstring(buf, n)) : "";
}

std::string known_folder(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    std::string out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p)) && p) {
        out = to_utf8(p);
        CoTaskMemFree(p);
    }
    return out;
}

std::string exe_dir() {
    wchar_t buf[MAX_PATH];
    if (GetModuleFileNameW(nullptr, buf, MAX_PATH)) {
        return std::filesystem::path(buf).parent_path().string();
    }
    return "";
}

// Build COMDLG_FILTERSPEC vector from json filters: [{name, extensions:[..]}]
struct FilterStorage {
    std::vector<std::wstring> names;
    std::vector<std::wstring> specs;
    std::vector<COMDLG_FILTERSPEC> out;
};

FilterStorage build_filters(const json& opts) {
    FilterStorage fs;
    for (const auto& f : opts.value("filters", json::array())) {
        std::string name = f.value("name", "Files");
        std::wstring spec;
        for (const auto& ext : f.value("extensions", json::array())) {
            std::string e = ext.get<std::string>();
            if (!e.empty() && e[0] == '.') e = e.substr(1);
            if (!spec.empty()) spec += L';';
            spec += L"*." + to_wide(e);
        }
        if (spec.empty()) spec = L"*.*";
        fs.names.push_back(to_wide(name));
        fs.specs.push_back(spec);
        fs.out.push_back({fs.names.back().c_str(), fs.specs.back().c_str()});
    }
    return fs;
}

std::string item_path(IShellItem* item) {
    PWSTR p = nullptr;
    std::string out;
    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)) && p) {
        out = to_utf8(p);
        CoTaskMemFree(p);
    }
    return out;
}

struct ComInit {
    ComInit() { CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); }
    ~ComInit() { CoUninitialize(); }
};

} // namespace

std::string os_name() { return "windows"; }

json os_info() {
    SYSTEM_INFO si;
    GetNativeSystemInfo(&si);
    std::string arch = "unknown";
    switch (si.wProcessorArchitecture) {
        case PROCESSOR_ARCHITECTURE_AMD64: arch = "x64"; break;
        case PROCESSOR_ARCHITECTURE_ARM64: arch = "arm64"; break;
        case PROCESSOR_ARCHITECTURE_INTEL: arch = "x86"; break;
        case PROCESSOR_ARCHITECTURE_ARM: arch = "arm"; break;
    }
    wchar_t host[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD host_size = std::size(host);
    GetComputerNameW(host, &host_size);
    MEMORYSTATUSEX mem{sizeof(mem)};
    GlobalMemoryStatusEx(&mem);
    return {
        {"platform", "windows"},
        {"arch", arch},
        {"hostname", to_utf8(host)},
        {"cpuCount", static_cast<int>(si.dwNumberOfProcessors)},
        {"totalMemoryMB", static_cast<int64_t>(mem.ullTotalPhys / (1024 * 1024))}
    };
}

json system_paths() {
    return {
        {"appData", known_folder(FOLDERID_RoamingAppData)},
        {"localAppData", known_folder(FOLDERID_LocalAppData)},
        {"home", known_folder(FOLDERID_Profile)},
        {"temp", env_path(L"TEMP")},
        {"desktop", known_folder(FOLDERID_Desktop)},
        {"documents", known_folder(FOLDERID_Documents)},
        {"downloads", known_folder(FOLDERID_Downloads)},
        {"exeDir", exe_dir()},
        {"cwd", std::filesystem::current_path().string()}
    };
}

std::string expand_path(const std::string& spec) {
    if (spec.empty()) return spec;
    static const std::pair<std::string, std::string> aliases[] = {
        {"$APPDATA", ""}, {"$LOCALAPPDATA", ""}, {"$HOME", ""}, {"$TEMP", ""},
        {"$CWD", ""}, {"$EXE_DIR", ""}, {"$DESKTOP", ""}, {"$DOCUMENTS", ""}, {"$DOWNLOADS", ""}
    };
    for (auto& [alias, _] : aliases) {
        if (spec.rfind(alias, 0) == 0) {
            std::string base;
            if (alias == "$APPDATA") base = known_folder(FOLDERID_RoamingAppData);
            else if (alias == "$LOCALAPPDATA") base = known_folder(FOLDERID_LocalAppData);
            else if (alias == "$HOME") base = known_folder(FOLDERID_Profile);
            else if (alias == "$TEMP") base = env_path(L"TEMP");
            else if (alias == "$CWD") base = std::filesystem::current_path().string();
            else if (alias == "$EXE_DIR") base = exe_dir();
            else if (alias == "$DESKTOP") base = known_folder(FOLDERID_Desktop);
            else if (alias == "$DOCUMENTS") base = known_folder(FOLDERID_Documents);
            else if (alias == "$DOWNLOADS") base = known_folder(FOLDERID_Downloads);
            if (base.empty()) return "";
            std::string rest = spec.substr(alias.size());
            if (!rest.empty() && rest[0] != '/' && rest[0] != '\\') rest = "/" + rest;
            return base + rest;
        }
    }
    return spec;
}

bool shell_open(const std::string& target, std::string& err) {
    std::wstring w = to_wide(target);
    HINSTANCE r = ShellExecuteW(nullptr, L"open", w.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(r) <= 32) {
        err = "ShellExecute failed (code " + std::to_string(reinterpret_cast<INT_PTR>(r)) + ")";
        return false;
    }
    return true;
}

std::string clipboard_read_text(void* owner) {
    if (!OpenClipboard(static_cast<HWND>(owner))) return "";
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    std::string out;
    if (h) {
        wchar_t* data = static_cast<wchar_t*>(GlobalLock(h));
        if (data) {
            out = to_utf8(data);
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    return out;
}

bool clipboard_write_text(const std::string& text, std::string& err, void* owner) {
    std::wstring w = to_wide(text);
    if (!OpenClipboard(static_cast<HWND>(owner))) {
        err = "OpenClipboard failed";
        return false;
    }
    EmptyClipboard();
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, (w.size() + 1) * sizeof(wchar_t));
    if (!h) {
        CloseClipboard();
        err = "GlobalAlloc failed";
        return false;
    }
    wchar_t* buf = static_cast<wchar_t*>(GlobalLock(h));
    memcpy(buf, w.c_str(), (w.size() + 1) * sizeof(wchar_t));
    GlobalUnlock(h);
    if (!SetClipboardData(CF_UNICODETEXT, h)) {
        GlobalFree(h);
        CloseClipboard();
        err = "SetClipboardData failed";
        return false;
    }
    CloseClipboard();
    return true;
}

json dialog_open_file(void* parent, const json& opts) {
    ComInit com;
    Microsoft::WRL::ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL,
                              IID_PPV_ARGS(&dlg)))) {
        return {{"cancelled", true}};
    }
    dlg->SetTitle(to_wide(opts.value("title", "Open")).c_str());
    DWORD flags = 0;
    dlg->GetOptions(&flags);
    if (opts.value("multiple", false)) flags |= FOS_ALLOWMULTISELECT;
    dlg->SetOptions(flags | FOS_FORCEFILESYSTEM);

    FilterStorage fs = build_filters(opts);
    if (!fs.out.empty()) dlg->SetFileTypes(static_cast<UINT>(fs.out.size()), fs.out.data());

    if (FAILED(dlg->Show(static_cast<HWND>(parent)))) {
        return {{"cancelled", true}};
    }
    json paths = json::array();
    Microsoft::WRL::ComPtr<IShellItemArray> items;
    if (SUCCEEDED(dlg->GetResults(&items)) && items) {
        DWORD count = 0;
        items->GetCount(&count);
        for (DWORD i = 0; i < count; i++) {
            Microsoft::WRL::ComPtr<IShellItem> item;
            if (SUCCEEDED(items->GetItemAt(i, &item)) && item) {
                paths.push_back(item_path(item.Get()));
            }
        }
    }
    return {{"cancelled", false}, {"paths", paths}};
}

json dialog_save_file(void* parent, const json& opts) {
    ComInit com;
    Microsoft::WRL::ComPtr<IFileSaveDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_ALL,
                              IID_PPV_ARGS(&dlg)))) {
        return {{"cancelled", true}};
    }
    dlg->SetTitle(to_wide(opts.value("title", "Save")).c_str());
    std::string def = opts.value("defaultPath", "");
    if (!def.empty()) dlg->SetFileName(to_wide(def).c_str());

    FilterStorage fs = build_filters(opts);
    if (!fs.out.empty()) dlg->SetFileTypes(static_cast<UINT>(fs.out.size()), fs.out.data());

    if (FAILED(dlg->Show(static_cast<HWND>(parent)))) {
        return {{"cancelled", true}};
    }
    Microsoft::WRL::ComPtr<IShellItem> item;
    if (FAILED(dlg->GetResult(&item)) || !item) {
        return {{"cancelled", true}};
    }
    return {{"cancelled", false}, {"path", item_path(item.Get())}};
}

json dialog_pick_folder(void* parent, const json& opts) {
    ComInit com;
    Microsoft::WRL::ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL,
                              IID_PPV_ARGS(&dlg)))) {
        return {{"cancelled", true}};
    }
    dlg->SetTitle(to_wide(opts.value("title", "Select Folder")).c_str());
    DWORD flags = 0;
    dlg->GetOptions(&flags);
    dlg->SetOptions(flags | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);

    if (FAILED(dlg->Show(static_cast<HWND>(parent)))) {
        return {{"cancelled", true}};
    }
    Microsoft::WRL::ComPtr<IShellItem> item;
    if (FAILED(dlg->GetResult(&item)) || !item) {
        return {{"cancelled", true}};
    }
    return {{"cancelled", false}, {"path", item_path(item.Get())}};
}

std::string context_menu(void* parent, const json& items, int x, int y) {
    if (!items.is_array() || items.empty()) return "";
    HMENU menu = CreatePopupMenu();
    if (!menu) return "";

    std::vector<std::string> ids;
    UINT cmd_base = 1;
    for (const auto& item : items) {
        std::string label = item.value("label", item.value("id", ""));
        std::string id = item.value("id", label);
        UINT flags = MF_STRING;
        if (item.value("enabled", true) == false) flags |= MF_GRAYED;
        if (item.value("type", "") == "separator") {
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            continue;
        }
        UINT cmd = cmd_base + static_cast<UINT>(ids.size());
        AppendMenuW(menu, flags, cmd, to_wide(label).c_str());
        ids.push_back(id);
    }
    if (ids.empty()) {
        DestroyMenu(menu);
        return "";
    }

    HWND hwnd = static_cast<HWND>(parent);
    if (x < 0 || y < 0) {
        POINT pt;
        GetCursorPos(&pt);
        x = pt.x;
        y = pt.y;
    }
    SetForegroundWindow(hwnd);
    UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, x, y, 0, hwnd, nullptr);
    DestroyMenu(menu);
    if (cmd >= cmd_base && cmd - cmd_base < ids.size()) {
        return ids[cmd - cmd_base];
    }
    return "";
}

// ---------- single instance ----------

static HANDLE g_single_instance_mutex = nullptr;
static const wchar_t* SINGLE_INSTANCE_CLASS = L"QuantraWindowClass";
// Keep in sync with win32_window.hpp
constexpr ULONG_PTR QUANTRA_COPYDATA_DEEP_LINK = 0x51544C4E; // "QTLN"

bool acquire_single_instance(const std::string& app_name) {
    std::wstring name = L"Local\\Quantra." + to_wide(app_name);
    SetLastError(0);
    HANDLE m = CreateMutexW(nullptr, TRUE, name.c_str());
    if (!m) return false;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(m);
        // Focus existing window (all Quantra windows share the class name)
        HWND existing = FindWindowW(SINGLE_INSTANCE_CLASS, nullptr);
        if (existing) {
            ShowWindow(existing, SW_RESTORE);
            SetForegroundWindow(existing);
        }
        return false;
    }
    g_single_instance_mutex = m;
    return true;
}

void release_single_instance() {
    if (g_single_instance_mutex) {
        ReleaseMutex(g_single_instance_mutex);
        CloseHandle(g_single_instance_mutex);
        g_single_instance_mutex = nullptr;
    }
}

// ---------- deep links ----------

void register_protocols(const std::string& /*app_name*/, const std::vector<std::string>& schemes) {
    wchar_t exe[MAX_PATH];
    if (!GetModuleFileNameW(nullptr, exe, MAX_PATH)) return;
    std::wstring cmd = L"\"" + std::wstring(exe) + L"\" \"%1\"";
    for (const auto& scheme : schemes) {
        std::wstring base = L"Software\\Classes\\" + to_wide(scheme);
        HKEY key = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, base.c_str(), 0, nullptr, 0,
                            KEY_WRITE, nullptr, &key, nullptr) != ERROR_SUCCESS) {
            log().warn("Failed to register protocol: " + scheme);
            continue;
        }
        std::wstring desc = L"URL:" + to_wide(scheme) + L" Protocol";
        RegSetValueExW(key, nullptr, 0, REG_SZ,
                       reinterpret_cast<const BYTE*>(desc.c_str()),
                       static_cast<DWORD>((desc.size() + 1) * sizeof(wchar_t)));
        RegSetValueExW(key, L"URL Protocol", 0, REG_SZ,
                       reinterpret_cast<const BYTE*>(L""), sizeof(wchar_t));
        RegCloseKey(key);

        HKEY cmd_key = nullptr;
        std::wstring open_cmd = base + L"\\shell\\open\\command";
        if (RegCreateKeyExW(HKEY_CURRENT_USER, open_cmd.c_str(), 0, nullptr, 0,
                            KEY_WRITE, nullptr, &cmd_key, nullptr) == ERROR_SUCCESS) {
            RegSetValueExW(cmd_key, nullptr, 0, REG_SZ,
                           reinterpret_cast<const BYTE*>(cmd.c_str()),
                           static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
            RegCloseKey(cmd_key);
            log().info("Registered protocol: " + scheme + "://");
        }
    }
}

void forward_deep_link(const std::string& /*app_name*/, const std::string& url) {
    HWND existing = FindWindowW(SINGLE_INSTANCE_CLASS, nullptr);
    if (!existing) return;
    COPYDATASTRUCT cds{};
    cds.dwData = QUANTRA_COPYDATA_DEEP_LINK;
    cds.cbData = static_cast<DWORD>(url.size() + 1);
    cds.lpData = const_cast<char*>(url.c_str());
    SendMessageW(existing, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&cds));
}

// ---------- crash reporting ----------

static std::wstring g_crash_dir;

static LONG WINAPI quantra_unhandled_filter(EXCEPTION_POINTERS* ep) {
    if (!g_crash_dir.empty()) {
        std::filesystem::create_directories(g_crash_dir);
        wchar_t path[MAX_PATH];
        SYSTEMTIME st;
        GetLocalTime(&st);
        swprintf_s(path, L"%s\\crash_%04d%02d%02d_%02d%02d%02d.dmp",
                   g_crash_dir.c_str(), st.wYear, st.wMonth, st.wDay,
                   st.wHour, st.wMinute, st.wSecond);
        HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr,
                                  CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE) {
            MINIDUMP_EXCEPTION_INFORMATION info{};
            info.ThreadId = GetCurrentThreadId();
            info.ExceptionPointers = ep;
            info.ClientPointers = FALSE;
            MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file,
                              MiniDumpWithIndirectlyReferencedMemory, &info, nullptr, nullptr);
            CloseHandle(file);
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

void install_crash_handler(const std::string& app_name) {
    static bool installed = false;
    if (installed) return;
    installed = true;
    g_crash_dir = to_wide(known_folder(FOLDERID_LocalAppData)) + L"\\Quantra\\" +
                  to_wide(app_name) + L"\\crashes";
    SetUnhandledExceptionFilter(quantra_unhandled_filter);
    log().info("Crash handler installed — dumps: " + to_utf8(g_crash_dir));
}

// ---------- http client (WinHTTP) ----------

void http_request(const json& args,
                  std::function<void(const json&)> resolve,
                  std::function<void(const std::string&)> reject) {
    std::string method = args.value("method", "GET");
    std::string url = args.value("url", "");
    int timeout_ms = args.value("timeoutMs", 30000);
    if (url.empty()) { reject("http_request requires 'url'"); return; }

    std::wstring wurl = to_wide(url);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256], path[2048];
    uc.lpszHostName = host; uc.dwHostNameLength = std::size(host);
    uc.lpszUrlPath = path; uc.dwUrlPathLength = std::size(path);
    if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &uc)) {
        reject("Invalid URL: " + url);
        return;
    }
    bool secure = (uc.nScheme == INTERNET_SCHEME_HTTPS);

    HINTERNET session = WinHttpOpen(L"Quantra/0.2", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) { reject("WinHttpOpen failed"); return; }
    WinHttpSetTimeouts(session, timeout_ms, timeout_ms, timeout_ms, timeout_ms);

    HINTERNET conn = WinHttpConnect(session, host, uc.nPort, 0);
    if (!conn) { WinHttpCloseHandle(session); reject("WinHttpConnect failed"); return; }

    HINTERNET req = WinHttpOpenRequest(conn, to_wide(method).c_str(), path,
                                       nullptr, WINHTTP_NO_REFERER,
                                       WINHTTP_DEFAULT_ACCEPT_TYPES,
                                       secure ? WINHTTP_FLAG_SECURE : 0);
    if (!req) {
        WinHttpCloseHandle(conn); WinHttpCloseHandle(session);
        reject("WinHttpOpenRequest failed");
        return;
    }

    std::wstring headers;
    for (auto& [k, v] : args.value("headers", json::object()).items()) {
        headers += to_wide(k) + L": " + to_wide(v.get<std::string>()) + L"\r\n";
    }
    std::string body = args.value("body", "");

    BOOL ok = WinHttpSendRequest(req,
        headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
        static_cast<DWORD>(headers.size()),
        body.empty() ? WINHTTP_NO_REQUEST_DATA : (LPVOID)body.data(),
        static_cast<DWORD>(body.size()),
        static_cast<DWORD>(body.size()), 0);
    if (!ok || !WinHttpReceiveResponse(req, nullptr)) {
        WinHttpCloseHandle(req); WinHttpCloseHandle(conn); WinHttpCloseHandle(session);
        reject("Request failed (send/receive)");
        return;
    }

    DWORD status = 0, sz = sizeof(status);
    WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);

    wchar_t status_text[128] = {};
    DWORD st_len = sizeof(status_text);
    WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_TEXT,
                        WINHTTP_HEADER_NAME_BY_INDEX, status_text, &st_len, WINHTTP_NO_HEADER_INDEX);

    // Raw header block -> {name: value}
    DWORD raw_len = 0;
    WinHttpQueryHeaders(req, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX,
                        nullptr, &raw_len, WINHTTP_NO_HEADER_INDEX);
    std::wstring raw(raw_len / sizeof(wchar_t) + 1, L'\0');
    WinHttpQueryHeaders(req, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX,
                        raw.data(), &raw_len, WINHTTP_NO_HEADER_INDEX);
    json resp_headers = json::object();
    {
        std::wstringstream ss(raw);
        std::wstring line;
        while (std::getline(ss, line)) {
            auto colon = line.find(L':');
            if (colon != std::wstring::npos) {
                std::string k = to_utf8(line.substr(0, colon));
                std::string v = to_utf8(line.substr(colon + 1));
                while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.erase(v.begin());
                if (!k.empty()) resp_headers[k] = v;
            }
        }
    }

    std::string body_bytes;
    DWORD avail = 0;
    while (WinHttpQueryDataAvailable(req, &avail) && avail > 0) {
        size_t off = body_bytes.size();
        body_bytes.resize(off + avail);
        DWORD read = 0;
        if (!WinHttpReadData(req, body_bytes.data() + off, avail, &read) || read == 0) break;
        body_bytes.resize(off + read);
    }

    WinHttpCloseHandle(req); WinHttpCloseHandle(conn); WinHttpCloseHandle(session);

    // Return text when valid UTF-8, base64 otherwise
    bool utf8 = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                    body_bytes.data(), (int)body_bytes.size(), nullptr, 0) > 0
                || body_bytes.empty();
    json result = {
        {"status", static_cast<int>(status)},
        {"statusText", to_utf8(status_text)},
        {"headers", resp_headers},
    };
    if (utf8) {
        result["bodyText"] = body_bytes;
    } else {
        static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string b64;
        int val = 0, valb = -6;
        for (unsigned char c : body_bytes) {
            val = (val << 8) + c; valb += 8;
            while (valb >= 0) { b64.push_back(tbl[(val >> valb) & 0x3F]); valb -= 6; }
        }
        if (valb > -6) b64.push_back(tbl[((val << 8) >> (valb + 8)) & 0x3F]);
        while (b64.size() % 4) b64.push_back('=');
        result["bodyBase64"] = b64;
    }
    resolve(result);
}

// ---------- fs_watch (ReadDirectoryChangesW, polling stop flag) ----------

json fs_watch(const std::string& path,
              std::function<void(const json&)> cb,
              std::shared_ptr<std::atomic<bool>> stop) {
    HANDLE dir = CreateFileW(to_wide(path).c_str(), FILE_LIST_DIRECTORY,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             nullptr, OPEN_EXISTING,
                             FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
    if (dir == INVALID_HANDLE_VALUE) {
        return {{"error", "OPEN_FAILED"}, {"path", path}};
    }
    HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ev) { CloseHandle(dir); return {{"error", "EVENT_FAILED"}}; }

    std::vector<char> buf(64 * 1024);
    OVERLAPPED ov{};
    ov.hEvent = ev;

    while (stop && !stop->load()) {
        DWORD bytes = 0;
        ResetEvent(ev);
        if (!ReadDirectoryChangesW(dir, buf.data(), static_cast<DWORD>(buf.size()), TRUE,
                                   FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                                   FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE,
                                   &bytes, &ov, nullptr)) {
            CloseHandle(ev); CloseHandle(dir);
            return {{"error", "WATCH_FAILED"}, {"path", path}};
        }
        // Poll so the stop flag is observed without extra cancellation plumbing.
        if (WaitForSingleObject(ev, 500) == WAIT_TIMEOUT) {
            CancelIoEx(dir, &ov);
            WaitForSingleObject(ev, INFINITE);
            continue;
        }
        DWORD got = 0;
        if (!GetOverlappedResult(dir, &ov, &got, FALSE)) {
            if (GetLastError() == ERROR_OPERATION_ABORTED) continue;
            break;
        }
        json changes = json::array();
        char* p = buf.data();
        for (;;) {
            auto* info = reinterpret_cast<FILE_NOTIFY_INFORMATION*>(p);
            std::wstring wname(info->FileName, info->FileNameLength / sizeof(wchar_t));
            const char* action = "modified";
            switch (info->Action) {
                case FILE_ACTION_ADDED: action = "added"; break;
                case FILE_ACTION_REMOVED: action = "removed"; break;
                case FILE_ACTION_RENAMED_OLD_NAME: action = "renamed_from"; break;
                case FILE_ACTION_RENAMED_NEW_NAME: action = "renamed_to"; break;
            }
            changes.push_back({{"file", to_utf8(wname)}, {"action", action}});
            if (!info->NextEntryOffset) break;
            p += info->NextEntryOffset;
        }
        if (cb) cb({{"path", path}, {"changes", changes}});
    }
    CloseHandle(ev);
    CloseHandle(dir);
    return {{"stopped", true}, {"path", path}};
}

} // namespace quantra::platform

#endif // _WIN32
