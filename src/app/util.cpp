#include "common.h"
#include <cstdarg>

namespace {
std::atomic<bool> g_logOn{false};
std::mutex g_logLock;
std::wstring g_instanceSuffix;
}

void SetInstanceSuffix(const std::wstring& suffix) { g_instanceSuffix = suffix; }
std::wstring ControllerClassName() { return std::wstring(DF_CONTROLLER_CLASS) + g_instanceSuffix; }
std::wstring MutexName() { return std::wstring(DF_MUTEX_NAME) + g_instanceSuffix; }

void EnableLog(bool on) { g_logOn = on; }
bool LogEnabled() { return g_logOn.load(); }

void Log(const wchar_t* fmt, ...) {
    if (!g_logOn.load()) return;
    wchar_t msg[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(msg, _TRUNCATE, fmt, ap);
    va_end(ap);
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t line[1200];
    swprintf_s(line, L"%02u:%02u:%02u.%03u [%5lu] %s\r\n", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
               GetCurrentThreadId(), msg);
    const int n = WideCharToMultiByte(CP_UTF8, 0, line, -1, nullptr, 0, nullptr, nullptr);
    std::string utf8((size_t)std::max(0, n - 1), '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, line, -1, utf8.data(), n, nullptr, nullptr);
    wchar_t path[MAX_PATH];
    const DWORD len = GetTempPathW(MAX_PATH, path);
    if (!len || len > MAX_PATH - 20) return;
    wcscat_s(path, L"DeskFrames.log");
    std::lock_guard<std::mutex> g(g_logLock);
    HANDLE h = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(h, utf8.data(), (DWORD)utf8.size(), &written, nullptr);
    CloseHandle(h);
}

std::wstring FormatKBSize(uint64_t bytes) {
    wchar_t buf[64] = {};
    if (StrFormatKBSizeW((LONGLONG)bytes, buf, ARRAYSIZE(buf))) return buf;
    return std::wstring();
}

std::wstring FormatByteSize(uint64_t bytes) {
    wchar_t buf[64] = {};
    if (SUCCEEDED(StrFormatByteSizeEx(bytes, SFBS_FLAGS_ROUND_TO_NEAREST_DISPLAYED_DIGIT, buf, ARRAYSIZE(buf))))
        return buf;
    return std::wstring();
}

std::wstring FormatDateTime(const FILETIME& utc) {
    if (!utc.dwHighDateTime && !utc.dwLowDateTime) return std::wstring();
    SYSTEMTIME st{}, lt{};
    if (!FileTimeToSystemTime(&utc, &st) || !SystemTimeToTzSpecificLocalTime(nullptr, &st, &lt)) return std::wstring();
    wchar_t d[64] = {}, t[64] = {};
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &lt, nullptr, d, 64, nullptr);
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &lt, nullptr, t, 64);
    return std::wstring(d) + L"  " + t;
}

std::wstring KnownFolderPath(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    std::wstring r;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &p)) && p) r = p;
    CoTaskMemFree(p);
    return r;
}

std::wstring ModulePath() {
    std::wstring s(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, s.data(), (DWORD)s.size());
        if (n == 0) return std::wstring();
        if (n < s.size()) { s.resize(n); return s; }
        s.resize(s.size() * 2);
    }
}

RECT WorkAreaFromRect(const RECT& rc) {
    MONITORINFO mi{sizeof(mi)};
    if (GetMonitorInfoW(MonitorFromRect(&rc, MONITOR_DEFAULTTONEAREST), &mi)) return mi.rcWork;
    RECT r{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &r, 0);
    return r;
}

RECT WorkAreaFromPoint(POINT pt) {
    MONITORINFO mi{sizeof(mi)};
    if (GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi)) return mi.rcWork;
    RECT r{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &r, 0);
    return r;
}

bool PickFolder(HWND owner, const std::wstring& initial, const wchar_t* title, std::wstring& out) {
    ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) return false;
    FILEOPENDIALOGOPTIONS opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    if (title) dlg->SetTitle(title);
    if (!initial.empty()) {
        ComPtr<IShellItem> si;
        if (SUCCEEDED(SHCreateItemFromParsingName(initial.c_str(), nullptr, IID_PPV_ARGS(&si)))) dlg->SetFolder(si.Get());
    }
    if (dlg->Show(owner) != S_OK) return false;
    ComPtr<IShellItem> res;
    if (FAILED(dlg->GetResult(&res))) return false;
    PWSTR path = nullptr;
    if (FAILED(res->GetDisplayName(SIGDN_DESKTOPABSOLUTEPARSING, &path)) || !path) return false;
    out = path;
    CoTaskMemFree(path);
    return true;
}

bool ForceForeground(HWND hwnd) {
    if (GetForegroundWindow() == hwnd) return true;
    if (SetForegroundWindow(hwnd)) return true;
    HWND fg = GetForegroundWindow();
    const DWORD me = GetCurrentThreadId();
    const DWORD other = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    if (other && other != me && AttachThreadInput(me, other, TRUE)) {
        SetForegroundWindow(hwnd);
        AttachThreadInput(me, other, FALSE);
    }
    return GetForegroundWindow() == hwnd;
}

bool IsAutostartEnabled() {
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, DF_REG_RUN_KEY, 0, KEY_QUERY_VALUE, &k) != ERROR_SUCCESS) return false;
    DWORD type = 0, cb = 0;
    const LONG r = RegQueryValueExW(k, DF_REG_RUN_VALUE, nullptr, &type, nullptr, &cb);
    RegCloseKey(k);
    return r == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ);
}

bool SetAutostart(bool enable) {
    HKEY k = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, DF_REG_RUN_KEY, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) != ERROR_SUCCESS)
        return false;
    LONG r;
    if (enable) {
        const std::wstring v = L"\"" + ModulePath() + L"\"";
        r = RegSetValueExW(k, DF_REG_RUN_VALUE, 0, REG_SZ, reinterpret_cast<const BYTE*>(v.c_str()),
                           (DWORD)((v.size() + 1) * sizeof(wchar_t)));
    } else {
        r = RegDeleteValueW(k, DF_REG_RUN_VALUE);
        if (r == ERROR_FILE_NOT_FOUND) r = ERROR_SUCCESS;
    }
    RegCloseKey(k);
    return r == ERROR_SUCCESS;
}
