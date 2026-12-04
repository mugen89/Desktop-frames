// =============================================================================
//  DeskFrames Setup - installer wizard and uninstaller in a single executable.
//
//  Install   : DeskFramesSetup.exe [/S] [/dir="C:\path"] [/nodesktop] [/nostartmenu]
//                                  [/noautostart] [/launch]
//  Update    : DeskFramesSetup.exe /update [/launch] [/S]
//              (started by DeskFrames itself: Settings -> About -> Update now)
//  Uninstall : Uninstall.exe [/S] [/purge]
//              DeskFramesSetup.exe /uninstall [/S] [/purge]
//
//  The installer writes <dir>\DeskFrames.exe (embedded RCDATA payload) and copies
//  itself to <dir>\Uninstall.exe, which runs in uninstall mode because of its name.
//  Everything is registered per user (HKCU). Administrator rights are requested
//  only when the chosen folder is not writable (setup relaunches itself "runas").
//  /update installs over the registered installation with the user's current choices
//  and shows only the progress; without an installation it runs the normal wizard.
// =============================================================================
#include <windows.h>
#include <commctrl.h>
#include <prsht.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <exdisp.h>
#include <shldisp.h>
#include <shlguid.h>
#include <knownfolders.h>
#include <wrl/client.h>

#include <cstdarg>
#include <cwchar>
#include <memory>
#include <string>
#include <vector>

#include "product.h"
#include "movemenu.h"
#include "resource.h"

using Microsoft::WRL::ComPtr;

namespace {

// -----------------------------------------------------------------------------
// Constants
// -----------------------------------------------------------------------------
constexpr wchar_t kSetupMutex[]   = L"Local\\DeskFrames.Setup";
constexpr wchar_t kShortcutName[] = DF_PRODUCT_NAME L".lnk";
constexpr wchar_t kShortcutDesc[] = L"Folder frames on your desktop";

constexpr UINT WM_APP_PROGRESS = WM_APP + 1;   // wParam = percent, lParam = std::wstring* status
constexpr UINT WM_APP_DONE     = WM_APP + 2;   // wParam = success, lParam = std::wstring* error

enum ExitCode : int { kExitOk = 0, kExitFailed = 1, kExitCancelled = 2, kExitAlreadyRunning = 3 };

// -----------------------------------------------------------------------------
// Global state
// -----------------------------------------------------------------------------
HINSTANCE g_inst  = nullptr;
HANDLE    g_mutex = nullptr;

struct CmdLine {
    bool uninstall = false;   // /uninstall (or the exe is named Uninstall.exe)
    bool update    = false;   // /update    (DeskFrames' updater: progress only, current choices kept)
    bool silent    = false;   // /S
    bool elevated  = false;   // /elevated  (we relaunched ourselves with "runas")
    bool confirmed = false;   // /confirmed (uninstall already confirmed by the user)
    bool help      = false;   // /?
    bool launch    = false;   // /launch    (silent install: start the app afterwards)
    bool purge     = false;   // /purge     (uninstall: also delete settings)
    bool keepFiles = false;   // /keepfiles (uninstall: the files of desktop item frames stay in their folders)
    int  desktop   = -1;      // /desktop | /nodesktop       (-1 = not specified)
    int  startMenu = -1;      // /startmenu | /nostartmenu
    int  autostart = -1;      // /autostart | /noautostart
    std::wstring dir;         // /dir="..."  (or NSIS style /D=...)
} g_cmd;

struct State {
    std::wstring dir;                      // install directory
    bool desktop   = true;
    bool startMenu = true;
    bool autostart = true;
    bool purge     = false;
    std::wstring existingDir;              // install mode: previous installation (registry)
    std::wstring existingVersion;
    bool runningFromInstallDir = false;    // uninstall mode: we are <dir>\Uninstall.exe
    bool ownsRegistration      = true;     // uninstall mode: registry points at our dir
    bool putBack               = true;     // uninstall mode: files of desktop item frames back on the desktop
    bool hasFrameFolders       = false;    // uninstall mode: desktop item frames keep files in folders of their own
    std::wstring leftovers;                // uninstall mode: where files of such frames still are (finish page)
} g;

bool         g_busy                = false;   // worker thread running
bool         g_finished            = false;   // worker finished (finish or failed page)
bool         g_succeeded           = false;
bool         g_closingForElevation = false;   // wizard closes because an elevated copy took over
std::wstring g_error;

const wchar_t* Caption() {
    if (g_cmd.uninstall) return DF_PRODUCT_NAME L" Uninstall";
    return g_cmd.update ? DF_PRODUCT_NAME L" Update" : DF_PRODUCT_NAME L" Setup";
}

// -----------------------------------------------------------------------------
// String / path helpers
// -----------------------------------------------------------------------------
std::wstring Format(const wchar_t* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    const int n = _vscwprintf(fmt, ap);
    va_end(ap);
    if (n <= 0) return std::wstring();
    std::wstring s(static_cast<size_t>(n), L'\0');
    va_start(ap, fmt);
    vswprintf_s(s.data(), static_cast<size_t>(n) + 1, fmt, ap);
    va_end(ap);
    return s;
}

std::wstring SysErr(DWORD code) {
    wchar_t* buf = nullptr;
    const DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                       FORMAT_MESSAGE_IGNORE_INSERTS,
                                   nullptr, code, 0, reinterpret_cast<LPWSTR>(&buf), 0, nullptr);
    std::wstring s = (n && buf) ? std::wstring(buf, n) : Format(L"Error %lu.", code);
    if (buf) LocalFree(buf);
    while (!s.empty() && (s.back() == L'\n' || s.back() == L'\r' || s.back() == L' ')) s.pop_back();
    return s;
}

std::wstring Trim(const std::wstring& s) {
    const size_t b = s.find_first_not_of(L" \t\r\n");
    if (b == std::wstring::npos) return std::wstring();
    const size_t e = s.find_last_not_of(L" \t\r\n");
    return s.substr(b, e - b + 1);
}

bool EqualsI(const std::wstring& a, const std::wstring& b) {
    return CompareStringOrdinal(a.c_str(), static_cast<int>(a.size()), b.c_str(),
                                static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}

std::wstring ModulePath() {
    std::wstring p(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, p.data(), static_cast<DWORD>(p.size()));
        if (n == 0) return std::wstring();
        if (n < p.size()) { p.resize(n); return p; }
        p.resize(p.size() * 2);
    }
}

std::wstring DirOf(const std::wstring& p) {
    const size_t i = p.find_last_of(L"\\/");
    return i == std::wstring::npos ? std::wstring() : p.substr(0, i);
}

std::wstring FileNameOf(const std::wstring& p) {
    const size_t i = p.find_last_of(L"\\/");
    return i == std::wstring::npos ? p : p.substr(i + 1);
}

std::wstring Join(const std::wstring& a, const std::wstring& b) {
    if (a.empty()) return b;
    return (a.back() == L'\\') ? a + b : a + L"\\" + b;
}

std::wstring StripTrailingSlashes(std::wstring s) {
    while (s.size() > 3 && (s.back() == L'\\' || s.back() == L'/')) s.pop_back();
    return s;
}

bool FileExists(const std::wstring& p) {
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

bool DirExists(const std::wstring& p) {
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring FullPath(const std::wstring& p) {
    std::wstring out(1024, L'\0');
    DWORD n = GetFullPathNameW(p.c_str(), static_cast<DWORD>(out.size()), out.data(), nullptr);
    if (n >= out.size()) {
        out.resize(static_cast<size_t>(n) + 1);
        n = GetFullPathNameW(p.c_str(), static_cast<DWORD>(out.size()), out.data(), nullptr);
    }
    if (n == 0 || n >= out.size()) return p;
    out.resize(n);
    return out;
}

bool PathsEqual(const std::wstring& a, const std::wstring& b) {
    if (a.empty() || b.empty()) return false;
    return EqualsI(StripTrailingSlashes(FullPath(a)), StripTrailingSlashes(FullPath(b)));
}

// Parent directory; empty when p is a root ("C:\" or "\\server\share").
std::wstring ParentDir(const std::wstring& p) {
    const std::wstring s = StripTrailingSlashes(p);
    if (s.size() >= 2 && s.size() <= 3 && s[1] == L':') return std::wstring();
    if (s.rfind(L"\\\\", 0) == 0) {
        const size_t a = s.find(L'\\', 2);
        if (a == std::wstring::npos) return std::wstring();
        const size_t b = s.find(L'\\', a + 1);
        if (b == std::wstring::npos) return std::wstring();   // s is \\server\share
    }
    const size_t i = s.find_last_of(L'\\');
    if (i == std::wstring::npos) return std::wstring();
    std::wstring parent = s.substr(0, i);
    if (parent.size() == 2 && parent[1] == L':') parent += L'\\';
    return parent;
}

std::wstring NearestExistingDir(const std::wstring& p) {
    std::wstring cur = p;
    for (int guard = 0; guard < 128 && !cur.empty(); ++guard) {
        if (DirExists(cur)) return cur;
        cur = ParentDir(cur);
    }
    return std::wstring();
}

std::wstring KnownFolder(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    std::wstring s;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &p)) && p) s = p;
    CoTaskMemFree(p);
    return s;
}

std::wstring DesktopShortcutPath() {
    const std::wstring d = KnownFolder(FOLDERID_Desktop);
    return d.empty() ? std::wstring() : Join(d, kShortcutName);
}

std::wstring StartMenuShortcutPath() {
    const std::wstring d = KnownFolder(FOLDERID_Programs);
    return d.empty() ? std::wstring() : Join(d, kShortcutName);
}

std::wstring SettingsDir() {
    const std::wstring d = KnownFolder(FOLDERID_LocalAppData);
    return d.empty() ? std::wstring() : Join(d, DF_APPDATA_DIR);
}

std::wstring TempDir() {
    wchar_t buf[MAX_PATH + 1] = {};
    const DWORD n = GetTempPathW(ARRAYSIZE(buf), buf);
    return (n && n < ARRAYSIZE(buf)) ? StripTrailingSlashes(std::wstring(buf, n)) : std::wstring();
}

// Setups downloaded by DeskFrames' updater (%TEMP%\DeskFrames-update).
std::wstring UpdateCacheDir() {
    const std::wstring t = TempDir();
    return t.empty() ? std::wstring() : Join(t, DF_UPDATE_CACHE_DIR);
}

// Shortens a long path for display ("C:\Users\...\Programs\DeskFrames"); static controls
// cannot wrap a path that has no spaces.
std::wstring CompactPath(const std::wstring& p, UINT maxChars = 60) {
    if (p.size() <= maxChars) return p;
    std::wstring out(static_cast<size_t>(maxChars) + 1, L'\0');
    if (!PathCompactPathExW(out.data(), p.c_str(), maxChars + 1, 0)) return p;
    out.resize(wcslen(out.c_str()));
    return out;
}

std::wstring FormatBytes(ULONGLONG bytes) {
    wchar_t buf[64] = {};
    StrFormatByteSizeW(static_cast<LONGLONG>(bytes), buf, ARRAYSIZE(buf));
    return buf;
}

std::wstring GetDlgText(HWND dlg, int id) {
    HWND ctl = GetDlgItem(dlg, id);
    const int n = GetWindowTextLengthW(ctl);
    std::wstring s(static_cast<size_t>(n) + 1, L'\0');
    const int got = GetWindowTextW(ctl, s.data(), n + 1);
    s.resize(got > 0 ? static_cast<size_t>(got) : 0);
    return s;
}

// Validates and normalizes an install folder typed by the user.
// Returns an empty string (and an explanation in *err) when the path is unusable.
std::wstring NormalizeInstallPath(const std::wstring& input, std::wstring* err) {
    std::wstring s = Trim(input);
    if (s.size() >= 2 && s.front() == L'"' && s.back() == L'"') s = Trim(s.substr(1, s.size() - 2));
    if (s.empty()) { *err = L"Please enter the folder to install DeskFrames into."; return {}; }

    wchar_t expanded[2048] = {};
    const DWORD n = ExpandEnvironmentStringsW(s.c_str(), expanded, ARRAYSIZE(expanded));
    if (n > 0 && n <= ARRAYSIZE(expanded)) s = expanded;
    for (auto& c : s) if (c == L'/') c = L'\\';

    const bool drive = s.size() >= 3 && ((s[0] >= L'A' && s[0] <= L'Z') || (s[0] >= L'a' && s[0] <= L'z')) &&
                       s[1] == L':' && s[2] == L'\\';
    const bool unc = s.size() > 2 && s[0] == L'\\' && s[1] == L'\\' && s[2] != L'?' && s[2] != L'.';
    if (!drive && !unc) {
        *err = L"Please enter a complete path, for example:\nC:\\Users\\Name\\AppData\\Local\\Programs\\DeskFrames";
        return {};
    }
    for (size_t i = 0; i < s.size(); ++i) {
        const wchar_t c = s[i];
        if (c < 32 || wcschr(L"<>\"|?*", c) || (c == L':' && !(drive && i == 1))) {
            *err = L"The folder name contains characters that are not allowed:\n< > : \" | ? *";
            return {};
        }
    }
    s = StripTrailingSlashes(FullPath(s));
    if (ParentDir(s).empty()) { *err = L"Please choose a folder, not the root of a drive."; return {}; }
    if (s.size() > 200) { *err = L"The folder path is too long. Please choose a shorter path."; return {}; }
    return s;
}

// Checks that we can create files in dir (or create dir) without leaving anything behind.
DWORD CheckWriteAccess(const std::wstring& dir) {
    std::wstring cur = dir;
    bool exists = false;
    for (int guard = 0; guard < 128; ++guard) {
        if (cur.empty()) return ERROR_PATH_NOT_FOUND;
        const DWORD a = GetFileAttributesW(cur.c_str());
        if (a != INVALID_FILE_ATTRIBUTES) {
            if (!(a & FILE_ATTRIBUTE_DIRECTORY)) return ERROR_DIRECTORY;   // a file is in the way
            exists = (guard == 0);
            break;
        }
        if (GetLastError() == ERROR_ACCESS_DENIED) return ERROR_ACCESS_DENIED;
        cur = ParentDir(cur);
    }
    const unsigned long pid = GetCurrentProcessId();
    if (exists) {
        const std::wstring probe = Join(dir, Format(L"~dfsetup_%lu.tmp", pid));
        HANDLE h = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (h == INVALID_HANDLE_VALUE) return GetLastError();
        CloseHandle(h);
        return ERROR_SUCCESS;
    }
    const std::wstring probe = Join(cur, Format(L"~dfsetup_%lu", pid));
    if (!CreateDirectoryW(probe.c_str(), nullptr)) {
        const DWORD e = GetLastError();
        if (e != ERROR_ALREADY_EXISTS) return e;
    }
    RemoveDirectoryW(probe.c_str());
    return ERROR_SUCCESS;
}

bool IsElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION te = {};
    DWORD cb = 0;
    const BOOL ok = GetTokenInformation(token, TokenElevation, &te, sizeof(te), &cb);
    CloseHandle(token);
    return ok && te.TokenIsElevated;
}

// -----------------------------------------------------------------------------
// Registry helpers (HKCU)
// -----------------------------------------------------------------------------
std::wstring RegGetString(HKEY root, const wchar_t* key, const wchar_t* value) {
    DWORD cb = 0;
    if (RegGetValueW(root, key, value, RRF_RT_REG_SZ, nullptr, nullptr, &cb) != ERROR_SUCCESS ||
        cb < sizeof(wchar_t))
        return std::wstring();
    std::wstring s(cb / sizeof(wchar_t), L'\0');
    if (RegGetValueW(root, key, value, RRF_RT_REG_SZ, nullptr, s.data(), &cb) != ERROR_SUCCESS)
        return std::wstring();
    s.resize(wcsnlen(s.c_str(), s.size()));
    return s;
}

bool RegSetString(HKEY key, const wchar_t* name, const std::wstring& v) {
    return RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(v.c_str()),
                          static_cast<DWORD>((v.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

bool RegSetDword(HKEY key, const wchar_t* name, DWORD v) {
    return RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&v), sizeof(v)) ==
           ERROR_SUCCESS;
}

void RegDeleteKeyFully(const wchar_t* key) {
    RegDeleteTreeW(HKEY_CURRENT_USER, key);
    RegDeleteKeyW(HKEY_CURRENT_USER, key);
}

// -----------------------------------------------------------------------------
// Payload
// -----------------------------------------------------------------------------
bool GetPayload(const void** data, DWORD* size) {
    HRSRC res = FindResourceW(g_inst, MAKEINTRESOURCEW(IDR_PAYLOAD_APP), RT_RCDATA);
    if (!res) return false;
    HGLOBAL h = LoadResource(g_inst, res);
    const DWORD sz = SizeofResource(g_inst, res);
    const void* p = h ? LockResource(h) : nullptr;
    if (!p || sz == 0) return false;
    if (data) *data = p;
    if (size) *size = sz;
    return true;
}

ULONGLONG RequiredBytes() {
    DWORD payload = 0;
    GetPayload(nullptr, &payload);
    ULONGLONG self = 0;
    WIN32_FILE_ATTRIBUTE_DATA fa = {};
    if (GetFileAttributesExW(ModulePath().c_str(), GetFileExInfoStandard, &fa))
        self = (static_cast<ULONGLONG>(fa.nFileSizeHigh) << 32) | fa.nFileSizeLow;
    return payload + self;
}

// -----------------------------------------------------------------------------
// User prompts (no-ops in silent mode)
// -----------------------------------------------------------------------------
HWND g_sheet = nullptr;

bool AskRetry(const std::wstring& msg) {
    if (g_cmd.silent) return false;
    return MessageBoxW(g_sheet, msg.c_str(), Caption(), MB_RETRYCANCEL | MB_ICONWARNING | MB_SETFOREGROUND) ==
           IDRETRY;
}

bool IsRetryableFileError(DWORD e) {
    return e == ERROR_ACCESS_DENIED || e == ERROR_SHARING_VIOLATION || e == ERROR_LOCK_VIOLATION ||
           e == ERROR_USER_MAPPED_FILE;
}

// -----------------------------------------------------------------------------
// File operations
// -----------------------------------------------------------------------------
bool MoveIntoPlace(const std::wstring& tmp, const std::wstring& target, std::wstring& err) {
    for (;;) {
        DWORD e = ERROR_SUCCESS;
        for (int i = 0; i < 25; ++i) {   // ~5 seconds
            if (MoveFileExW(tmp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                return true;
            e = GetLastError();
            if (!IsRetryableFileError(e)) break;
            Sleep(200);
        }
        if (!AskRetry(Format(L"Setup cannot replace this file:\n%ls\n\n%ls\n\nClose DeskFrames and any program "
                             L"that may be using the file, then click Retry.",
                             target.c_str(), SysErr(e).c_str()))) {
            DeleteFileW(tmp.c_str());
            err = Format(L"Could not write\n%ls\n\n%ls", target.c_str(), SysErr(e).c_str());
            return false;
        }
    }
}

bool WriteFileReplacing(const std::wstring& target, const void* data, DWORD size, std::wstring& err) {
    const std::wstring tmp = target + L".new";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD e = GetLastError();
        err = Format(L"Could not create\n%ls\n\n%ls", tmp.c_str(), SysErr(e).c_str());
        return false;
    }
    DWORD written = 0;
    const BOOL ok = WriteFile(h, data, size, &written, nullptr) && written == size && FlushFileBuffers(h);
    const DWORD e = GetLastError();
    CloseHandle(h);
    if (!ok) {
        DeleteFileW(tmp.c_str());
        err = Format(L"Could not write\n%ls\n\n%ls", tmp.c_str(), SysErr(e).c_str());
        return false;
    }
    return MoveIntoPlace(tmp, target, err);
}

bool CopyFileReplacing(const std::wstring& source, const std::wstring& target, std::wstring& err) {
    const std::wstring tmp = target + L".new";
    if (!CopyFileW(source.c_str(), tmp.c_str(), FALSE)) {
        const DWORD e = GetLastError();
        err = Format(L"Could not copy\n%ls\nto\n%ls\n\n%ls", source.c_str(), tmp.c_str(), SysErr(e).c_str());
        return false;
    }
    SetFileAttributesW(tmp.c_str(), FILE_ATTRIBUTE_NORMAL);
    return MoveIntoPlace(tmp, target, err);
}

bool DeleteFileRetry(const std::wstring& path, std::wstring& err) {
    for (;;) {
        DWORD e = ERROR_SUCCESS;
        for (int i = 0; i < 25; ++i) {
            if (DeleteFileW(path.c_str())) return true;
            e = GetLastError();
            if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) return true;
            if (e == ERROR_ACCESS_DENIED) {
                const DWORD a = GetFileAttributesW(path.c_str());
                if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_READONLY))
                    SetFileAttributesW(path.c_str(), a & ~FILE_ATTRIBUTE_READONLY);
            }
            if (!IsRetryableFileError(e)) break;
            Sleep(200);
        }
        if (!AskRetry(Format(L"Cannot remove this file:\n%ls\n\n%ls\n\nClose DeskFrames, then click Retry.",
                             path.c_str(), SysErr(e).c_str()))) {
            err = Format(L"Could not remove\n%ls\n\n%ls", path.c_str(), SysErr(e).c_str());
            return false;
        }
    }
}

// Recursive delete that never follows junctions / symbolic links.
void DeleteTree(const std::wstring& dir) {
    WIN32_FIND_DATAW fd = {};
    HANDLE h = FindFirstFileExW(Join(dir, L"*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            const std::wstring name = fd.cFileName;
            if (name == L"." || name == L"..") continue;
            const std::wstring p = Join(dir, name);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) RemoveDirectoryW(p.c_str());
                else DeleteTree(p);
            } else {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(p.c_str());
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir.c_str());
}

// -----------------------------------------------------------------------------
// Running application
// -----------------------------------------------------------------------------
// Asks a running DeskFrames to save and exit (WM_CLOSE to its controller window);
// terminates it if it does not exit within timeoutMs.
bool CloseRunningApp(DWORD timeoutMs) {
    for (int round = 0; round < 4; ++round) {
        HWND w = FindWindowW(DF_CONTROLLER_CLASS, nullptr);
        if (!w) return true;
        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        HANDLE proc = pid ? OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, pid) : nullptr;
        PostMessageW(w, WM_CLOSE, 0, 0);
        if (proc) {
            if (WaitForSingleObject(proc, timeoutMs) == WAIT_TIMEOUT) {
                TerminateProcess(proc, 1);
                WaitForSingleObject(proc, 3000);
            }
            CloseHandle(proc);
        } else {
            const ULONGLONG start = GetTickCount64();
            while (IsWindow(w) && GetTickCount64() - start < timeoutMs) Sleep(100);
            if (IsWindow(w)) return false;
        }
    }
    return FindWindowW(DF_CONTROLLER_CLASS, nullptr) == nullptr;
}

// Raymond Chen's technique: ask the (unelevated) desktop shell to launch the program, so an
// elevated setup does not start DeskFrames elevated.
HRESULT ShellExecuteViaDesktop(const std::wstring& file, const std::wstring& dir) {
    ComPtr<IShellWindows> windows;
    HRESULT hr = CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&windows));
    if (FAILED(hr)) return hr;

    VARIANT loc;
    VariantInit(&loc);
    loc.vt   = VT_I4;
    loc.lVal = CSIDL_DESKTOP;
    VARIANT empty;
    VariantInit(&empty);
    long hwnd = 0;
    ComPtr<IDispatch> disp;
    hr = windows->FindWindowSW(&loc, &empty, SWC_DESKTOP, &hwnd, SWFO_NEEDDISPATCH, &disp);
    if (hr != S_OK || !disp) return FAILED(hr) ? hr : E_FAIL;

    ComPtr<IServiceProvider> sp;
    if (FAILED(hr = disp.As(&sp))) return hr;
    ComPtr<IShellBrowser> browser;
    if (FAILED(hr = sp->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser)))) return hr;
    ComPtr<IShellView> view;
    if (FAILED(hr = browser->QueryActiveShellView(&view))) return hr;
    ComPtr<IDispatch> viewDisp;
    if (FAILED(hr = view->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(&viewDisp)))) return hr;
    ComPtr<IShellFolderViewDual> folderView;
    if (FAILED(hr = viewDisp.As(&folderView))) return hr;
    ComPtr<IDispatch> appDisp;
    if (FAILED(hr = folderView->get_Application(&appDisp))) return hr;
    ComPtr<IShellDispatch2> shell;
    if (FAILED(hr = appDisp.As(&shell))) return hr;

    BSTR bFile = SysAllocString(file.c_str());
    VARIANT args, wd, op, show;
    VariantInit(&args);
    VariantInit(&wd);
    VariantInit(&op);
    VariantInit(&show);
    args.vt      = VT_BSTR;
    args.bstrVal = SysAllocString(L"");
    wd.vt        = VT_BSTR;
    wd.bstrVal   = SysAllocString(dir.c_str());
    op.vt        = VT_BSTR;
    op.bstrVal   = SysAllocString(L"");
    show.vt      = VT_I4;
    show.lVal    = SW_SHOWNORMAL;
    hr = (bFile && args.bstrVal && wd.bstrVal && op.bstrVal) ? shell->ShellExecute(bFile, args, wd, op, show)
                                                             : E_OUTOFMEMORY;
    SysFreeString(bFile);
    VariantClear(&args);
    VariantClear(&wd);
    VariantClear(&op);
    return hr;
}

bool LaunchApp(const std::wstring& exe, const std::wstring& dir) {
    if (!FileExists(exe)) return false;
    if (IsElevated() && SUCCEEDED(ShellExecuteViaDesktop(exe, dir))) return true;
    SHELLEXECUTEINFOW sei = {sizeof(sei)};
    sei.fMask       = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    sei.lpFile      = exe.c_str();
    sei.lpDirectory = dir.c_str();
    sei.nShow       = SW_SHOWNORMAL;
    return ShellExecuteExW(&sei) != FALSE;
}

// Relaunches this executable elevated. The single-instance mutex is released first so the
// elevated copy can take it; it is re-acquired if the user declines the UAC prompt.
bool RestartElevated(HWND owner, const std::wstring& args, bool wait, DWORD* exitCode) {
    const std::wstring self = ModulePath();
    if (g_mutex) {
        CloseHandle(g_mutex);
        g_mutex = nullptr;
    }
    SHELLEXECUTEINFOW sei = {sizeof(sei)};
    sei.fMask        = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    sei.hwnd         = owner;
    sei.lpVerb       = L"runas";
    sei.lpFile       = self.c_str();
    sei.lpParameters = args.c_str();
    sei.nShow        = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&sei)) {
        const DWORD e = GetLastError();
        g_mutex = CreateMutexW(nullptr, FALSE, kSetupMutex);
        if (owner && e != ERROR_CANCELLED)
            MessageBoxW(owner, Format(L"Setup could not be restarted with administrator rights.\n\n%ls",
                                      SysErr(e).c_str()).c_str(),
                        Caption(), MB_OK | MB_ICONERROR);
        return false;
    }
    if (sei.hProcess) {
        if (wait) {
            WaitForSingleObject(sei.hProcess, INFINITE);
            DWORD code = kExitFailed;
            GetExitCodeProcess(sei.hProcess, &code);
            if (exitCode) *exitCode = code;
        }
        CloseHandle(sei.hProcess);
    }
    return true;
}

std::wstring InstallArgs(bool silent) {
    std::wstring a = L"/elevated /dir=\"" + g.dir + L"\"";
    a += g.desktop ? L" /desktop" : L" /nodesktop";
    a += g.startMenu ? L" /startmenu" : L" /nostartmenu";
    a += g.autostart ? L" /autostart" : L" /noautostart";
    if (g_cmd.launch) a += L" /launch";
    if (silent) a += L" /S";
    return a;
}

std::wstring UninstallArgs(bool silent) {
    std::wstring a = L"/uninstall /elevated /confirmed";
    if (g.purge) a += L" /purge";
    if (!g.putBack) a += L" /keepfiles";
    if (silent) a += L" /S";
    return a;
}

std::wstring UpdateArgs(bool launch) {
    std::wstring a = L"/update /elevated";
    if (launch) a += L" /launch";
    if (g_cmd.silent) a += L" /S";
    return a;
}

// -----------------------------------------------------------------------------
// Shortcuts
// -----------------------------------------------------------------------------
HRESULT CreateShortcut(const std::wstring& lnk, const std::wstring& target, const std::wstring& workDir) {
    ComPtr<IShellLinkW> link;
    HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link));
    if (FAILED(hr)) return hr;
    link->SetPath(target.c_str());
    link->SetWorkingDirectory(workDir.c_str());
    link->SetDescription(kShortcutDesc);
    link->SetIconLocation(target.c_str(), 0);
    ComPtr<IPersistFile> file;
    if (FAILED(hr = link.As(&file))) return hr;
    hr = file->Save(lnk.c_str(), TRUE);
    if (SUCCEEDED(hr)) SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW | SHCNF_FLUSHNOWAIT, lnk.c_str(), nullptr);
    return hr;
}

std::wstring ShortcutTarget(const std::wstring& lnk) {
    ComPtr<IShellLinkW> link;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))))
        return std::wstring();
    ComPtr<IPersistFile> file;
    if (FAILED(link.As(&file)) || FAILED(file->Load(lnk.c_str(), STGM_READ))) return std::wstring();
    wchar_t path[MAX_PATH] = {};
    if (FAILED(link->GetPath(path, ARRAYSIZE(path), nullptr, SLGP_RAWPATH))) return std::wstring();
    return path;
}

// Deletes lnk if it is a DeskFrames shortcut. With a non-empty dir, the shortcut must point
// into that folder, unless we own the registration (then any DeskFrames.exe target counts).
void RemoveShortcutIfOurs(const std::wstring& lnk, const std::wstring& dir) {
    if (lnk.empty() || !FileExists(lnk)) return;
    const std::wstring target = ShortcutTarget(lnk);
    if (target.empty() || !EqualsI(FileNameOf(target), DF_APP_EXE)) return;
    if (!dir.empty() && !PathsEqual(DirOf(target), dir) && !g.ownsRegistration) return;
    if (DeleteFileW(lnk.c_str()))
        SHChangeNotify(SHCNE_DELETE, SHCNF_PATHW | SHCNF_FLUSHNOWAIT, lnk.c_str(), nullptr);
}

// -----------------------------------------------------------------------------
// Install / uninstall steps (run on a worker thread in UI mode)
// -----------------------------------------------------------------------------
struct Progress {
    HWND page = nullptr;   // null in silent mode
    void Step(int percent, const wchar_t* text) const {
        if (!page) return;
        PostMessageW(page, WM_APP_PROGRESS, static_cast<WPARAM>(percent),
                     reinterpret_cast<LPARAM>(new std::wstring(text)));
        Sleep(140);   // keep each step readable; the whole install takes well under a second
    }
};

bool WriteRegistration(const std::wstring& dir, std::wstring& err) {
    const std::wstring exe = Join(dir, DF_APP_EXE);
    const std::wstring uninstaller = Join(dir, DF_UNINSTALL_EXE);

    HKEY key = nullptr;
    LSTATUS st = RegCreateKeyExW(HKEY_CURRENT_USER, DF_REG_APP_KEY, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key,
                                 nullptr);
    if (st != ERROR_SUCCESS) {
        err = Format(L"Could not write to the registry:\n%ls", SysErr(static_cast<DWORD>(st)).c_str());
        return false;
    }
    bool ok = RegSetString(key, L"InstallDir", dir) && RegSetString(key, L"Version", DF_VERSION_STR);
    RegCloseKey(key);

    st = RegCreateKeyExW(HKEY_CURRENT_USER, DF_REG_UNINSTALL_KEY, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key,
                         nullptr);
    if (st != ERROR_SUCCESS) {
        err = Format(L"Could not register DeskFrames in Apps & features:\n%ls", SysErr(static_cast<DWORD>(st)).c_str());
        return false;
    }
    SYSTEMTIME t = {};
    GetLocalTime(&t);
    const DWORD sizeKb = static_cast<DWORD>((RequiredBytes() + 1023) / 1024);
    ok = ok && RegSetString(key, L"DisplayName", DF_PRODUCT_NAME) &&
         RegSetString(key, L"DisplayVersion", DF_VERSION_STR) && RegSetString(key, L"Publisher", DF_PUBLISHER) &&
         RegSetString(key, L"DisplayIcon", exe + L",0") && RegSetString(key, L"InstallLocation", dir) &&
         RegSetString(key, L"UninstallString", L"\"" + uninstaller + L"\" /uninstall") &&
         RegSetString(key, L"QuietUninstallString", L"\"" + uninstaller + L"\" /uninstall /S") &&
         RegSetString(key, L"InstallDate", Format(L"%04u%02u%02u", t.wYear, t.wMonth, t.wDay)) &&
         RegSetString(key, L"URLInfoAbout", DF_HOMEPAGE_URL) && RegSetString(key, L"HelpLink", DF_HOMEPAGE_URL) &&
         RegSetString(key, L"URLUpdateInfo", DF_RELEASES_URL) &&
         RegSetDword(key, L"NoModify", 1) && RegSetDword(key, L"NoRepair", 1) &&
         RegSetDword(key, L"EstimatedSize", sizeKb);
    RegCloseKey(key);
    if (!ok) {
        err = L"Could not write the uninstall information to the registry.";
        return false;
    }
    return true;
}

void SetAutostart(bool enable, const std::wstring& exe) {
    if (enable) {
        HKEY key = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, DF_REG_RUN_KEY, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key,
                            nullptr) == ERROR_SUCCESS) {
            RegSetString(key, DF_REG_RUN_VALUE, L"\"" + exe + L"\"");
            RegCloseKey(key);
        }
    } else {
        RegDeleteKeyValueW(HKEY_CURRENT_USER, DF_REG_RUN_KEY, DF_REG_RUN_VALUE);
    }
}

// Removes only the files we put into a previous install folder, then the folder if empty.
void RemoveOldInstallFiles(const std::wstring& oldDir) {
    const wchar_t* names[] = {DF_APP_EXE, DF_UNINSTALL_EXE, DF_APP_EXE L".new", DF_UNINSTALL_EXE L".new"};
    for (const wchar_t* name : names) {
        const std::wstring p = Join(oldDir, name);
        SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(p.c_str());
    }
    RemoveDirectoryW(oldDir.c_str());
}

bool DoInstall(const Progress& progress, std::wstring& err) {
    const std::wstring dir         = g.dir;
    const std::wstring exe         = Join(dir, DF_APP_EXE);
    const std::wstring uninstaller = Join(dir, DF_UNINSTALL_EXE);
    const bool freshFolder  = !DirExists(dir);
    const bool freshInstall = g.existingDir.empty();
    std::vector<std::wstring> written;
    auto rollback = [&]() {
        if (!freshInstall) return;   // never undo parts of an upgrade
        for (const auto& f : written) DeleteFileW(f.c_str());
        RegDeleteKeyFully(DF_REG_UNINSTALL_KEY);
        RegDeleteKeyFully(DF_REG_APP_KEY);
        if (freshFolder) RemoveDirectoryW(dir.c_str());
    };

    progress.Step(5, L"Closing DeskFrames if it is running...");
    CloseRunningApp(5000);

    progress.Step(15, L"Creating the installation folder...");
    const int mk = SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    if ((mk != ERROR_SUCCESS && mk != ERROR_ALREADY_EXISTS && mk != ERROR_FILE_EXISTS) || !DirExists(dir)) {
        err = Format(L"Could not create the folder\n%ls\n\n%ls", dir.c_str(),
                     SysErr(mk != ERROR_SUCCESS ? static_cast<DWORD>(mk) : ERROR_DIRECTORY).c_str());
        return false;
    }

    progress.Step(30, L"Installing " DF_APP_EXE L"...");
    const void* data = nullptr;
    DWORD size = 0;
    if (!GetPayload(&data, &size)) {
        err = L"This setup program is damaged (the application is missing from it). Please rebuild or download "
              L"it again.";
        rollback();
        return false;
    }
    if (!WriteFileReplacing(exe, data, size, err)) { rollback(); return false; }
    written.push_back(exe);

    progress.Step(50, L"Installing the uninstaller...");
    if (!CopyFileReplacing(ModulePath(), uninstaller, err)) { rollback(); return false; }
    written.push_back(uninstaller);

    progress.Step(65, L"Registering DeskFrames in Apps & features...");
    if (!WriteRegistration(dir, err)) { rollback(); return false; }

    progress.Step(75, L"Configuring automatic start...");
    SetAutostart(g.autostart, exe);

    progress.Step(85, L"Creating shortcuts...");
    if (g.startMenu) CreateShortcut(StartMenuShortcutPath(), exe, dir);
    else RemoveShortcutIfOurs(StartMenuShortcutPath(), std::wstring());
    if (g.desktop) CreateShortcut(DesktopShortcutPath(), exe, dir);
    else RemoveShortcutIfOurs(DesktopShortcutPath(), std::wstring());

    if (!g.existingDir.empty() && !PathsEqual(g.existingDir, dir)) {
        progress.Step(95, L"Removing the previous installation...");
        RemoveOldInstallFiles(g.existingDir);
    }
    progress.Step(100, L"Installation complete.");
    return true;
}

// -----------------------------------------------------------------------------
// Desktop item frames that keep their files in folders of their own (DeskFrames 1.5): on uninstall their files go
// back onto the desktop. The setup does not run DeskFrames' code: it works from config.ini and the folders, and it
// only empties folders that are directly in a DeskFrames folder (<parent of Desktop>\DeskFrames or
// %USERPROFILE%\DeskFrames) - nothing else the user keeps there is touched.
// -----------------------------------------------------------------------------
struct FrameFolder {
    std::wstring folder;
    std::vector<std::wstring> links;   // DeskFrames links in it (file names)
};

std::wstring ReadUtf8File(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return std::wstring();
    std::string bytes;
    LARGE_INTEGER size = {};
    if (GetFileSizeEx(h, &size) && size.QuadPart > 0 && size.QuadPart < (16 << 20)) {
        bytes.resize(static_cast<size_t>(size.QuadPart));
        DWORD read = 0;
        if (!ReadFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr)) read = 0;
        bytes.resize(read);
    }
    CloseHandle(h);
    if (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xEF) bytes.erase(0, 3);
    const int n = MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
    std::wstring text(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(bytes.size()), text.data(), n);
    return text;
}

std::vector<std::wstring> Lines(const std::wstring& text) {
    std::vector<std::wstring> out;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find(L'\n', pos);
        if (eol == std::wstring::npos) eol = text.size();
        out.push_back(Trim(text.substr(pos, eol - pos)));
        pos = eol + 1;
    }
    return out;
}

std::vector<std::wstring> FrameRoots() {
    std::vector<std::wstring> roots;
    const std::wstring desk = StripTrailingSlashes(KnownFolder(FOLDERID_Desktop));
    if (desk.size() > 3 && !DirOf(desk).empty()) roots.push_back(Join(DirOf(desk), L"DeskFrames"));
    const std::wstring profile = KnownFolder(FOLDERID_Profile);
    if (!profile.empty()) roots.push_back(Join(profile, L"DeskFrames"));
    return roots;
}

// The frames in config.ini that keep their files in a folder of their own (in a DeskFrames folder).
std::vector<FrameFolder> ReadFrameFolders() {
    std::vector<FrameFolder> out;
    const std::wstring text = ReadUtf8File(Join(SettingsDir(), DF_CONFIG_FILE));
    const std::vector<std::wstring> roots = FrameRoots();
    bool inFrame = false, desktop = false, own = false;
    FrameFolder cur;
    auto flush = [&]() {
        if (inFrame && desktop && own && !cur.folder.empty())
            for (const auto& r : roots)
                if (PathsEqual(DirOf(StripTrailingSlashes(cur.folder)), r)) { out.push_back(cur); break; }
        cur = FrameFolder();
        desktop = own = false;
    };
    for (const auto& line : Lines(text)) {
        if (line.empty() || line[0] == L';') continue;
        if (line.front() == L'[' && line.back() == L']') {
            flush();
            inFrame = _wcsnicmp(line.c_str() + 1, L"Frame", 5) == 0;
            continue;
        }
        const size_t eq = line.find(L'=');
        if (!inFrame || eq == std::wstring::npos) continue;
        const std::wstring key = Trim(line.substr(0, eq)), value = Trim(line.substr(eq + 1));
        if (EqualsI(key, L"Kind")) desktop = EqualsI(value, L"desktop");
        else if (EqualsI(key, L"Store")) own = EqualsI(value, L"folder");
        else if (EqualsI(key, L"Folder")) cur.folder = StripTrailingSlashes(value);
        else if (EqualsI(key, L"Link")) {
            const size_t bar = value.find(L'|');
            if (bar != std::wstring::npos && bar > 0) cur.links.push_back(Trim(value.substr(0, bar)));
        }
    }
    flush();
    return out;
}

bool IsDeskFramesLinkFile(const std::wstring& path) {
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> file;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) || FAILED(link.As(&file)) ||
        FAILED(file->Load(path.c_str(), STGM_READ)))
        return false;
    wchar_t desc[INFOTIPSIZE] = {};
    return SUCCEEDED(link->GetDescription(desc, ARRAYSIZE(desc))) && _wcsnicmp(desc, L"DeskFrames link", 15) == 0;
}

// "Move to frame" in Explorer's menu (movemenu.h): DeskFrames registered its menu handler for this user. Removed -
// unless another copy of DeskFrames (a portable one, with its own settings folder) registered its own.
void RemoveMoveToMenu() {
    const std::wstring handler = std::wstring(L"Software\\Classes\\AllFilesystemObjects\\shellex\\ContextMenuHandlers\\") + movemenu::kHandlerName;
    const std::wstring clsid = std::wstring(L"Software\\Classes\\CLSID\\") + movemenu::kClsidText;
    if (RegGetString(HKEY_CURRENT_USER, handler.c_str(), nullptr) != movemenu::kClsidText) return;
    const std::wstring dll = RegGetString(HKEY_CURRENT_USER, (clsid + L"\\InprocServer32").c_str(), nullptr);
    if (!dll.empty() && !EqualsI(StripTrailingSlashes(DirOf(dll)), Join(SettingsDir(), L"addin"))) return;
    RegDeleteKeyFully(handler.c_str());
    RegDeleteKeyFully(clsid.c_str());
    RegDeleteKeyValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Shell Extensions\\Approved", movemenu::kClsidText);
}

// System icons (This PC, the Recycle Bin ...) that DeskFrames hid with Windows' own setting while a DeskFrames link
// stood for them: shown again, exactly as they were before (hidden-system-icons.txt has the old values).
void RestoreHiddenSystemIcons() {
    const std::wstring list = Join(SettingsDir(), L"hidden-system-icons.txt");
    const std::wstring text = ReadUtf8File(list);
    bool changed = false;
    for (const auto& line : Lines(text)) {
        if (line.empty() || line[0] == L';') continue;
        std::vector<std::wstring> f;
        size_t pos = 0;
        while (pos <= line.size()) {
            size_t tab = line.find(L'\t', pos);
            if (tab == std::wstring::npos) tab = line.size();
            f.push_back(line.substr(pos, tab - pos));
            pos = tab + 1;
        }
        if (f.empty() || f[0].size() != 38 || f[0][0] != L'{') continue;
        const wchar_t* keys[] = {L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\HideDesktopIcons\\NewStartPanel",
                                 L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\HideDesktopIcons\\ClassicStartMenu"};
        for (int k = 0; k < 2; ++k) {
            const std::wstring prev = f.size() > (size_t)k + 1 ? f[(size_t)k + 1] : std::wstring(L"0");
            if (prev.empty() || prev == L"-") {
                RegDeleteKeyValueW(HKEY_CURRENT_USER, keys[k], f[0].c_str());
            } else {
                HKEY key = nullptr;
                if (RegCreateKeyExW(HKEY_CURRENT_USER, keys[k], 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) == ERROR_SUCCESS) {
                    const DWORD v = wcstoul(prev.c_str(), nullptr, 10);
                    RegSetValueExW(key, f[0].c_str(), 0, REG_DWORD, reinterpret_cast<const BYTE*>(&v), sizeof(v));
                    RegCloseKey(key);
                }
            }
        }
        changed = true;
    }
    if (changed) {
        DeleteFileW(list.c_str());
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST | SHCNF_FLUSHNOWAIT, nullptr, nullptr);
    }
}

std::vector<std::wstring> FolderEntries(const std::wstring& dir) {
    std::vector<std::wstring> out;
    WIN32_FIND_DATAW fd = {};
    HANDLE h = FindFirstFileExW(Join(dir, L"*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        const std::wstring n = fd.cFileName;
        if (n != L"." && n != L".." && !EqualsI(n, L"desktop.ini") && !EqualsI(n, L"Thumbs.db")) out.push_back(n);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return out;
}

void RemoveIfEmpty(const std::wstring& dir) {
    if (!DirExists(dir) || !FolderEntries(dir).empty()) return;
    for (const wchar_t* n : {L"desktop.ini", L"Thumbs.db"}) {
        const std::wstring p = Join(dir, n);
        SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(p.c_str());
    }
    RemoveDirectoryW(dir.c_str());
}

// Moves the files of every such frame onto the desktop (a name clash: "name - Copy"), deletes its DeskFrames links
// and removes the emptied folders (and the DeskFrames folder, when empty). Returns what stayed, for the finish page.
std::wstring PutBackFrameFiles() {
    const std::wstring desk = KnownFolder(FOLDERID_Desktop);
    std::wstring left;
    if (desk.empty()) return left;
    for (const auto& ff : ReadFrameFolders()) {
        if (!DirExists(ff.folder)) continue;
        std::vector<std::wstring> names = FolderEntries(ff.folder);
        ComPtr<IFileOperation> op;
        ComPtr<IShellItem> dest;
        size_t queued = 0;
        if (SUCCEEDED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&op))) &&
            SUCCEEDED(op->SetOperationFlags(FOF_NO_UI | FOF_RENAMEONCOLLISION)) &&
            SUCCEEDED(SHCreateItemFromParsingName(desk.c_str(), nullptr, IID_PPV_ARGS(&dest)))) {
            for (const auto& n : names) {
                const std::wstring p = Join(ff.folder, n);
                if (EqualsI(PathFindExtensionW(n.c_str()), L".lnk") && IsDeskFramesLinkFile(p)) {   // a link: its original is back
                    SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL);
                    DeleteFileW(p.c_str());
                    continue;
                }
                ComPtr<IShellItem> item;
                if (SUCCEEDED(SHCreateItemFromParsingName(p.c_str(), nullptr, IID_PPV_ARGS(&item))) &&
                    SUCCEEDED(op->MoveItem(item.Get(), dest.Get(), nullptr, nullptr)))
                    ++queued;
            }
            if (queued) op->PerformOperations();
        }
        RemoveIfEmpty(ff.folder);
        const size_t stayed = DirExists(ff.folder) ? FolderEntries(ff.folder).size() : 0;
        if (stayed)
            left += Format(L"\n%zu item%ls still in %ls", stayed, stayed == 1 ? L" is" : L"s are", ff.folder.c_str());
    }
    for (const auto& r : FrameRoots()) RemoveIfEmpty(r);
    return left;
}

bool DoUninstall(const Progress& progress, std::wstring& err) {
    const std::wstring dir = g.dir;
    const std::wstring exe = Join(dir, DF_APP_EXE);

    progress.Step(10, L"Closing DeskFrames...");
    CloseRunningApp(5000);

    // Nothing keeps system icons hidden for DeskFrames any more: always shown again.
    RestoreHiddenSystemIcons();
    if (g.hasFrameFolders && g.putBack) {
        progress.Step(20, L"Putting the files of desktop item frames back on the desktop...");
        g.leftovers = PutBackFrameFiles();
    }

    progress.Step(30, L"Removing program files...");
    if (!DeleteFileRetry(exe, err)) return false;
    DeleteFileW(Join(dir, DF_APP_EXE L".new").c_str());
    DeleteFileW(Join(dir, DF_UNINSTALL_EXE L".new").c_str());

    progress.Step(50, L"Removing shortcuts...");
    RemoveShortcutIfOurs(StartMenuShortcutPath(), dir);
    RemoveShortcutIfOurs(DesktopShortcutPath(), dir);

    progress.Step(70, L"Removing registry entries...");
    RemoveMoveToMenu();
    if (g.ownsRegistration) {
        RegDeleteKeyFully(DF_REG_UNINSTALL_KEY);
        RegDeleteKeyFully(DF_REG_APP_KEY);
    }
    const std::wstring run = RegGetString(HKEY_CURRENT_USER, DF_REG_RUN_KEY, DF_REG_RUN_VALUE);
    if (!run.empty() && (g.ownsRegistration || StrStrIW(run.c_str(), dir.c_str()) != nullptr))
        RegDeleteKeyValueW(HKEY_CURRENT_USER, DF_REG_RUN_KEY, DF_REG_RUN_VALUE);

    // Downloaded updates are not settings: they always go.
    const std::wstring cache = UpdateCacheDir();
    if (!cache.empty() && EqualsI(FileNameOf(cache), DF_UPDATE_CACHE_DIR) && DirExists(cache)) DeleteTree(cache);

    if (g.purge) {
        progress.Step(85, L"Deleting your frames layout and settings...");
        const std::wstring settings = SettingsDir();
        if (!settings.empty() && EqualsI(FileNameOf(settings), DF_APPDATA_DIR)) DeleteTree(settings);
        const std::wstring temp = TempDir();
        if (!temp.empty()) DeleteFileW(Join(temp, L"DeskFrames.log").c_str());   // diagnostics ("/log")
    }

    // When run as "DeskFramesSetup.exe /uninstall" the uninstaller in the folder is not in use.
    if (!g.runningFromInstallDir) {
        DeleteFileW(Join(dir, DF_UNINSTALL_EXE).c_str());
        RemoveDirectoryW(dir.c_str());
    }
    progress.Step(100, L"DeskFrames has been removed.");
    return true;
}

// The running Uninstall.exe cannot delete itself: a hidden cmd.exe removes it (and the then
// empty folder - never recursively) a moment after this process has exited.
void ScheduleSelfDelete(const std::wstring& exePath, const std::wstring& dir) {
    wchar_t sys[MAX_PATH] = {};
    if (!GetSystemDirectoryW(sys, ARRAYSIZE(sys))) return;
    std::wstring cmd = Format(L"\"%ls\\cmd.exe\" /d /c ping 127.0.0.1 -n 3 >nul & del /f /q \"%ls\" & rmdir \"%ls\"",
                              sys, exePath.c_str(), dir.c_str());
    STARTUPINFOW si = {sizeof(si)};
    si.dwFlags     = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi = {};
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, sys, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

DWORD WINAPI WorkerThread(LPVOID param) {
    HWND page = static_cast<HWND>(param);
    const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const Progress progress{page};
    std::wstring err;
    const bool ok = g_cmd.uninstall ? DoUninstall(progress, err) : DoInstall(progress, err);
    if (SUCCEEDED(hr)) CoUninitialize();
    PostMessageW(page, WM_APP_DONE, ok ? 1 : 0, reinterpret_cast<LPARAM>(new std::wstring(err)));
    return 0;
}

// -----------------------------------------------------------------------------
// State initialisation
// -----------------------------------------------------------------------------
void InitInstallState() {
    g.existingDir     = RegGetString(HKEY_CURRENT_USER, DF_REG_APP_KEY, L"InstallDir");
    g.existingVersion = RegGetString(HKEY_CURRENT_USER, DF_REG_APP_KEY, L"Version");

    if (!g_cmd.dir.empty()) {
        std::wstring err;
        const std::wstring n = NormalizeInstallPath(g_cmd.dir, &err);
        g.dir = n.empty() ? g_cmd.dir : n;
    } else if (!g.existingDir.empty()) {
        g.dir = g.existingDir;
    } else {
        std::wstring base = KnownFolder(FOLDERID_UserProgramFiles);   // %LOCALAPPDATA%\Programs
        if (base.empty()) base = Join(KnownFolder(FOLDERID_LocalAppData), L"Programs");
        g.dir = Join(base, DF_PRODUCT_NAME);
    }

    if (!g.existingDir.empty()) {   // upgrade: keep what the user has now
        g.desktop   = FileExists(DesktopShortcutPath());
        g.startMenu = FileExists(StartMenuShortcutPath());
        g.autostart = !RegGetString(HKEY_CURRENT_USER, DF_REG_RUN_KEY, DF_REG_RUN_VALUE).empty();
    }
    if (g_cmd.desktop >= 0) g.desktop = g_cmd.desktop != 0;
    if (g_cmd.startMenu >= 0) g.startMenu = g_cmd.startMenu != 0;
    if (g_cmd.autostart >= 0) g.autostart = g_cmd.autostart != 0;
}

bool InitUninstallState(std::wstring& err) {
    const std::wstring self   = ModulePath();
    const std::wstring regDir = RegGetString(HKEY_CURRENT_USER, DF_REG_APP_KEY, L"InstallDir");
    g.runningFromInstallDir   = EqualsI(FileNameOf(self), DF_UNINSTALL_EXE);
    g.dir                     = g.runningFromInstallDir ? DirOf(self) : regDir;
    if (g.dir.empty()) {
        err = L"DeskFrames does not appear to be installed for this user.";
        return false;
    }
    g.ownsRegistration = regDir.empty() || PathsEqual(regDir, g.dir);
    g.purge            = g_cmd.purge;
    g.putBack          = !g_cmd.keepFiles;
    g.hasFrameFolders  = !ReadFrameFolders().empty();
    return true;
}

// -----------------------------------------------------------------------------
// Wizard UI
// -----------------------------------------------------------------------------
INT_PTR SetResult(HWND dlg, LONG_PTR value) {
    SetWindowLongPtrW(dlg, DWLP_MSGRESULT, value);
    return TRUE;
}

// The property sheet window for a page. In Aero wizards a page's parent is an internal
// "CtrlNotifySink" host, not the sheet, so GetParent() must not be used for PSM_* messages.
HWND SheetOf(HWND page) {
    if (g_sheet) return g_sheet;
    HWND root = GetAncestor(page, GA_ROOT);
    return root ? root : GetParent(page);
}

LONG_PTR OnQueryCancel(HWND page) {   // TRUE = prevent cancel
    if (g_busy) {
        MessageBeep(MB_ICONWARNING);
        return TRUE;
    }
    if (g_finished || g_closingForElevation) return FALSE;
    const wchar_t* msg = g_cmd.uninstall ? L"Are you sure you want to cancel?\n\nDeskFrames will not be removed."
                                         : L"Are you sure you want to cancel Setup?\n\nDeskFrames has not been "
                                           L"installed yet.";
    return MessageBoxW(SheetOf(page), msg, Caption(), MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES ? FALSE
                                                                                                            : TRUE;
}

void SetBigIcon(HWND dlg) {
    HWND ctl = GetDlgItem(dlg, IDC_BIGICON);
    if (!ctl) return;
    const int size = MulDiv(48, static_cast<int>(GetDpiForWindow(dlg)), 96);
    HICON icon = nullptr;
    if (SUCCEEDED(LoadIconWithScaleDown(g_inst, MAKEINTRESOURCEW(IDI_APP), size, size, &icon))) {
        HICON old = reinterpret_cast<HICON>(SendMessageW(ctl, STM_SETICON, reinterpret_cast<WPARAM>(icon), 0));
        if (old) DestroyIcon(old);
    }
}

void DestroyBigIcon(HWND dlg) {
    HICON icon = reinterpret_cast<HICON>(SendDlgItemMessageW(dlg, IDC_BIGICON, STM_GETICON, 0, 0));
    if (icon) DestroyIcon(icon);
}

void SetNavButtons(HWND page, DWORD buttons, const wchar_t* nextText) {
    HWND sheet = SheetOf(page);
    PropSheet_SetWizButtons(sheet, buttons);
    if (nextText) PropSheet_SetNextText(sheet, nextText);
}

// Hides Cancel and shows Finish (used on the last pages).
void ShowFinishOnly(HWND page, const wchar_t* finishText) {
    HWND sheet = SheetOf(page);
    PropSheet_SetWizButtons(sheet, PSWIZB_FINISH);
    PropSheet_SetFinishText(sheet, finishText);
    PropSheet_ShowWizButtons(sheet, PSWIZB_FINISH, PSWIZB_FINISH | PSWIZB_CANCEL | PSWIZB_BACK | PSWIZB_NEXT);
}

// ---- Welcome -----------------------------------------------------------------
INT_PTR CALLBACK WelcomeProc(HWND dlg, UINT msg, WPARAM, LPARAM lParam) {
    switch (msg) {
    case WM_INITDIALOG: {
        SetBigIcon(dlg);
        SetDlgItemTextW(dlg, IDC_MAINTEXT,
                        Format(L"DeskFrames places translucent frames on your desktop that show the contents of "
                               L"your folders. Open subfolders right inside a frame, give every frame its own color "
                               L"and opacity, and collapse frames down to their title bar.\n\nThis wizard will "
                               L"install DeskFrames %ls on your computer.",
                               DF_VERSION_STR)
                            .c_str());
        std::wstring sub;
        if (!g.existingDir.empty()) {
            const std::wstring ver = g.existingVersion.empty() ? std::wstring(L"(unknown version)") : g.existingVersion;
            const std::wstring action = EqualsI(ver, DF_VERSION_STR)
                                            ? std::wstring(L"reinstall (repair) it")
                                            : Format(L"replace it with version %ls", DF_VERSION_STR);
            sub = Format(L"DeskFrames %ls is already installed in:\n%ls\n\nSetup will %ls. Your frames and settings "
                         L"will be kept.",
                         ver.c_str(), CompactPath(g.existingDir).c_str(), action.c_str());
        } else {
            sub = L"Click Next to continue, or Cancel to exit Setup.";
        }
        SetDlgItemTextW(dlg, IDC_SUBTEXT, sub.c_str());
        return TRUE;
    }
    case WM_DESTROY:
        DestroyBigIcon(dlg);
        break;
    case WM_NOTIFY:
        switch (reinterpret_cast<const NMHDR*>(lParam)->code) {
        case PSN_SETACTIVE:
            SetNavButtons(dlg, PSWIZB_NEXT, L"&Next");
            return SetResult(dlg, 0);
        case PSN_QUERYCANCEL:
            return SetResult(dlg, OnQueryCancel(dlg));
        }
        break;
    }
    return FALSE;
}

// ---- Install location ----------------------------------------------------------
void UpdateSpaceInfo(HWND dlg) {
    SetDlgItemTextW(dlg, IDC_SPACE_REQ, (L"Space required: " + FormatBytes(RequiredBytes())).c_str());
    std::wstring err;
    const std::wstring dir = NormalizeInstallPath(GetDlgText(dlg, IDC_DIR), &err);
    const std::wstring anc = dir.empty() ? std::wstring() : NearestExistingDir(dir);
    ULARGE_INTEGER avail = {};
    if (!anc.empty() && GetDiskFreeSpaceExW(anc.c_str(), &avail, nullptr, nullptr))
        SetDlgItemTextW(dlg, IDC_SPACE_AVAIL, (L"Space available: " + FormatBytes(avail.QuadPart)).c_str());
    else
        SetDlgItemTextW(dlg, IDC_SPACE_AVAIL, L"Space available: -");
}

void BrowseForFolder(HWND dlg) {
    ComPtr<IFileOpenDialog> fd;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&fd)))) return;
    DWORD opts = 0;
    fd->GetOptions(&opts);
    fd->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR);
    fd->SetTitle(L"Choose the folder to install DeskFrames into");
    std::wstring err;
    const std::wstring cur = NormalizeInstallPath(GetDlgText(dlg, IDC_DIR), &err);
    const std::wstring start = cur.empty() ? std::wstring() : NearestExistingDir(cur);
    if (!start.empty()) {
        ComPtr<IShellItem> item;
        if (SUCCEEDED(SHCreateItemFromParsingName(start.c_str(), nullptr, IID_PPV_ARGS(&item))))
            fd->SetFolder(item.Get());
    }
    if (FAILED(fd->Show(SheetOf(dlg)))) return;
    ComPtr<IShellItem> result;
    PWSTR path = nullptr;
    if (FAILED(fd->GetResult(&result)) || FAILED(result->GetDisplayName(SIGDN_FILESYSPATH, &path)) || !path) return;
    std::wstring chosen = StripTrailingSlashes(path);
    CoTaskMemFree(path);
    if (!EqualsI(FileNameOf(chosen), DF_PRODUCT_NAME)) chosen = Join(chosen, DF_PRODUCT_NAME);
    SetDlgItemTextW(dlg, IDC_DIR, chosen.c_str());
}

bool ValidateLocation(HWND dlg) {
    HWND sheet = SheetOf(dlg);
    std::wstring err;
    const std::wstring dir = NormalizeInstallPath(GetDlgText(dlg, IDC_DIR), &err);
    if (dir.empty()) {
        MessageBoxW(sheet, err.c_str(), Caption(), MB_OK | MB_ICONWARNING);
        SetFocus(GetDlgItem(dlg, IDC_DIR));
        return false;
    }
    SetDlgItemTextW(dlg, IDC_DIR, dir.c_str());

    const DWORD access = CheckWriteAccess(dir);
    if (access == ERROR_ACCESS_DENIED) {
        if (IsElevated()) {
            MessageBoxW(sheet, Format(L"Access to this folder is denied:\n%ls\n\nPlease choose a different folder.",
                                      dir.c_str()).c_str(),
                        Caption(), MB_OK | MB_ICONWARNING);
            return false;
        }
        const int answer = MessageBoxW(
            sheet,
            Format(L"You do not have permission to install into:\n%ls\n\nClick Yes to restart Setup with "
                   L"administrator rights, or No to choose a different folder.",
                   dir.c_str()).c_str(),
            Caption(), MB_YESNO | MB_ICONQUESTION);
        if (answer != IDYES) return false;
        g.dir = dir;
        if (RestartElevated(sheet, InstallArgs(false), false, nullptr)) {
            g_closingForElevation = true;
            PostMessageW(sheet, PSM_PRESSBUTTON, PSBTN_CANCEL, 0);
        }
        return false;
    }
    if (access != ERROR_SUCCESS) {
        MessageBoxW(sheet, Format(L"Setup cannot use this folder:\n%ls\n\n%ls", dir.c_str(), SysErr(access).c_str()).c_str(),
                    Caption(), MB_OK | MB_ICONWARNING);
        return false;
    }

    ULARGE_INTEGER avail = {};
    const std::wstring anc = NearestExistingDir(dir);
    if (!anc.empty() && GetDiskFreeSpaceExW(anc.c_str(), &avail, nullptr, nullptr) &&
        avail.QuadPart < RequiredBytes() + (1ull << 20)) {
        MessageBoxW(sheet, L"There is not enough free disk space in this location.\n\nPlease choose a different "
                           L"folder or free up some space.",
                    Caption(), MB_OK | MB_ICONWARNING);
        return false;
    }
    g.dir = dir;
    return true;
}

INT_PTR CALLBACK LocationProc(HWND dlg, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_INITDIALOG:
        SendDlgItemMessageW(dlg, IDC_DIR, EM_LIMITTEXT, 240, 0);
        SetDlgItemTextW(dlg, IDC_DIR, g.dir.c_str());
        SHAutoComplete(GetDlgItem(dlg, IDC_DIR), SHACF_FILESYS_DIRS);
        UpdateSpaceInfo(dlg);
        return TRUE;
    case WM_COMMAND:
        if (LOWORD(wParam) == IDC_BROWSE && HIWORD(wParam) == BN_CLICKED) {
            BrowseForFolder(dlg);
            return TRUE;
        }
        if (LOWORD(wParam) == IDC_DIR && HIWORD(wParam) == EN_CHANGE) {
            UpdateSpaceInfo(dlg);
            return TRUE;
        }
        break;
    case WM_NOTIFY:
        switch (reinterpret_cast<const NMHDR*>(lParam)->code) {
        case PSN_SETACTIVE:
            SetNavButtons(dlg, PSWIZB_BACK | PSWIZB_NEXT, L"&Next");
            return SetResult(dlg, 0);
        case PSN_WIZNEXT:
            return SetResult(dlg, ValidateLocation(dlg) ? 0 : -1);
        case PSN_QUERYCANCEL:
            return SetResult(dlg, OnQueryCancel(dlg));
        }
        break;
    }
    return FALSE;
}

// ---- Additional tasks ------------------------------------------------------------
INT_PTR CALLBACK TasksProc(HWND dlg, UINT msg, WPARAM, LPARAM lParam) {
    switch (msg) {
    case WM_INITDIALOG:
        CheckDlgButton(dlg, IDC_DESKTOP, g.desktop ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dlg, IDC_STARTMENU, g.startMenu ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(dlg, IDC_AUTOSTART, g.autostart ? BST_CHECKED : BST_UNCHECKED);
        return TRUE;
    case WM_NOTIFY:
        switch (reinterpret_cast<const NMHDR*>(lParam)->code) {
        case PSN_SETACTIVE:
            SetNavButtons(dlg, PSWIZB_BACK | PSWIZB_NEXT, L"&Next");
            return SetResult(dlg, 0);
        case PSN_KILLACTIVE:
            g.desktop   = IsDlgButtonChecked(dlg, IDC_DESKTOP) == BST_CHECKED;
            g.startMenu = IsDlgButtonChecked(dlg, IDC_STARTMENU) == BST_CHECKED;
            g.autostart = IsDlgButtonChecked(dlg, IDC_AUTOSTART) == BST_CHECKED;
            return SetResult(dlg, FALSE);
        case PSN_QUERYCANCEL:
            return SetResult(dlg, OnQueryCancel(dlg));
        }
        break;
    }
    return FALSE;
}

// ---- Ready -------------------------------------------------------------------------
std::wstring BuildSummary() {
    std::wstring s = L"Destination folder:\r\n      " + g.dir + L"\r\n\r\nAdditional tasks:\r\n";
    bool any = false;
    if (g.desktop) { s += L"      Create a desktop shortcut\r\n"; any = true; }
    if (g.startMenu) { s += L"      Create a Start menu shortcut\r\n"; any = true; }
    if (g.autostart) { s += L"      Start DeskFrames automatically when I sign in\r\n"; any = true; }
    if (!any) s += L"      (none)\r\n";
    if (!g.existingDir.empty()) {
        s += L"\r\nExisting installation:\r\n      ";
        if (PathsEqual(g.existingDir, g.dir)) {
            s += Format(L"DeskFrames %ls will be replaced with version %ls (frames and settings are kept)",
                        g.existingVersion.empty() ? L"(unknown version)" : g.existingVersion.c_str(), DF_VERSION_STR);
        } else {
            s += L"Will be moved here from " + g.existingDir;
        }
        s += L"\r\n";
    }
    return s;
}

INT_PTR CALLBACK ReadyProc(HWND dlg, UINT msg, WPARAM, LPARAM lParam) {
    switch (msg) {
    case WM_NOTIFY:
        switch (reinterpret_cast<const NMHDR*>(lParam)->code) {
        case PSN_SETACTIVE:
            SetDlgItemTextW(dlg, IDC_SUMMARY, BuildSummary().c_str());
            SetNavButtons(dlg, PSWIZB_BACK | PSWIZB_NEXT, L"&Install");
            return SetResult(dlg, 0);
        case PSN_QUERYCANCEL:
            return SetResult(dlg, OnQueryCancel(dlg));
        }
        break;
    }
    return FALSE;
}

// ---- Progress (install and uninstall) ------------------------------------------------
// After an update the finish page closes by itself (DeskFrames is started again after the wizard).
void CALLBACK AutoFinishTimerProc(HWND sheet, UINT, UINT_PTR id, DWORD) {
    KillTimer(sheet, id);
    PropSheet_PressButton(sheet, PSBTN_FINISH);
}

INT_PTR CALLBACK ProgressProc(HWND dlg, UINT msg, WPARAM wParam, LPARAM lParam) {
    static bool started = false;
    switch (msg) {
    case WM_INITDIALOG:
        SendDlgItemMessageW(dlg, IDC_PROGRESS, PBM_SETRANGE32, 0, 100);
        SetDlgItemTextW(dlg, IDC_STATUS, L"Preparing...");
        return TRUE;
    case WM_APP_PROGRESS: {
        std::unique_ptr<std::wstring> text(reinterpret_cast<std::wstring*>(lParam));
        SendDlgItemMessageW(dlg, IDC_PROGRESS, PBM_SETPOS, wParam, 0);
        if (text) SetDlgItemTextW(dlg, IDC_STATUS, text->c_str());
        return TRUE;
    }
    case WM_APP_DONE: {
        std::unique_ptr<std::wstring> err(reinterpret_cast<std::wstring*>(lParam));
        g_busy      = false;
        g_finished  = true;
        g_succeeded = wParam != 0;
        g_error     = err ? *err : std::wstring();
        HWND sheet  = SheetOf(dlg);
        EnableMenuItem(GetSystemMenu(sheet, FALSE), SC_CLOSE, MF_BYCOMMAND | MF_ENABLED);
        PropSheet_SetCurSelByID(sheet, g_succeeded ? IDD_FINISH : IDD_FAILED);
        if (g_cmd.update && g_cmd.launch && g_succeeded) SetTimer(sheet, 2, 1500, AutoFinishTimerProc);
        return TRUE;
    }
    case WM_NOTIFY:
        switch (reinterpret_cast<const NMHDR*>(lParam)->code) {
        case PSN_SETACTIVE:
            if (!started) {
                started = true;
                g_busy  = true;
                HWND sheet = SheetOf(dlg);
                PropSheet_SetWizButtons(sheet, 0);                       // Back/Next disabled
                PropSheet_SetNextText(sheet, L"&Next");
                PropSheet_EnableWizButtons(sheet, 0, PSWIZB_CANCEL);     // no cancelling mid-way
                EnableMenuItem(GetSystemMenu(sheet, FALSE), SC_CLOSE, MF_BYCOMMAND | MF_GRAYED);
                HANDLE thread = CreateThread(nullptr, 0, WorkerThread, dlg, 0, nullptr);
                if (thread) {
                    CloseHandle(thread);
                } else {
                    PostMessageW(dlg, WM_APP_DONE, 0,
                                 reinterpret_cast<LPARAM>(new std::wstring(L"Could not start the setup worker.")));
                }
            }
            return SetResult(dlg, 0);
        case PSN_WIZBACK:
            return SetResult(dlg, -1);
        case PSN_QUERYCANCEL:
            return SetResult(dlg, OnQueryCancel(dlg));
        }
        break;
    }
    return FALSE;
}

// ---- Finish (install and uninstall) --------------------------------------------------
INT_PTR CALLBACK FinishProc(HWND dlg, UINT msg, WPARAM, LPARAM lParam) {
    switch (msg) {
    case WM_INITDIALOG:
        SetBigIcon(dlg);
        CheckDlgButton(dlg, IDC_LAUNCH, BST_CHECKED);
        // No launch option after an uninstall, or after an update that starts DeskFrames anyway:
        // give the message the whole page.
        if (g_cmd.uninstall || (g_cmd.update && g_cmd.launch)) {
            ShowWindow(GetDlgItem(dlg, IDC_LAUNCH), SW_HIDE);
            HWND text = GetDlgItem(dlg, IDC_MAINTEXT);
            RECT page = {}, rc = {};
            GetClientRect(dlg, &page);
            GetWindowRect(text, &rc);
            MapWindowPoints(nullptr, dlg, reinterpret_cast<POINT*>(&rc), 2);
            SetWindowPos(text, nullptr, 0, 0, rc.right - rc.left, page.bottom - rc.top, SWP_NOMOVE | SWP_NOZORDER);
        }
        return TRUE;
    case WM_DESTROY:
        DestroyBigIcon(dlg);
        break;
    case WM_NOTIFY:
        switch (reinterpret_cast<const NMHDR*>(lParam)->code) {
        case PSN_SETACTIVE: {
            std::wstring text;
            if (g_cmd.uninstall) {
                text = L"DeskFrames was successfully removed from your computer.";
                if (!g.purge)
                    text += Format(L"\n\nYour frames layout and settings were kept in\n%ls\nThey will be used again "
                                   L"if you reinstall DeskFrames.",
                                   SettingsDir().c_str());
                if (g.hasFrameFolders && !g.putBack)
                    text += L"\n\nThe files of your desktop item frames are still in their folders in " +
                            (FrameRoots().empty() ? std::wstring(L"your DeskFrames folder") : FrameRoots().front()) + L".";
                else if (!g.leftovers.empty())
                    text += L"\n\nSome files of desktop item frames could not be moved:" + g.leftovers;
            } else if (g_cmd.update) {
                text = Format(L"DeskFrames has been updated to version %ls.", DF_VERSION_STR);
                if (g_cmd.launch) text += L"\n\nDeskFrames is starting again with your frames and settings.";
            } else {
                text = Format(L"DeskFrames %ls has been installed on your computer.\n\nTo create a frame, "
                              L"right-click and drag on an empty part of your desktop, or use the DeskFrames icon in "
                              L"the notification area of the taskbar.",
                              DF_VERSION_STR);
            }
            SetDlgItemTextW(dlg, IDC_MAINTEXT, text.c_str());
            ShowFinishOnly(dlg, L"&Finish");
            return SetResult(dlg, 0);
        }
        case PSN_WIZFINISH:
            // (after /update /launch, RunUpdate starts DeskFrames once the wizard has closed)
            if (!g_cmd.uninstall && !(g_cmd.update && g_cmd.launch) && g_succeeded &&
                IsDlgButtonChecked(dlg, IDC_LAUNCH) == BST_CHECKED)
                LaunchApp(Join(g.dir, DF_APP_EXE), g.dir);
            return SetResult(dlg, FALSE);
        case PSN_QUERYCANCEL:
            return SetResult(dlg, FALSE);
        }
        break;
    }
    return FALSE;
}

// ---- Failed (install and uninstall) --------------------------------------------------
INT_PTR CALLBACK FailedProc(HWND dlg, UINT msg, WPARAM, LPARAM lParam) {
    switch (msg) {
    case WM_NOTIFY:
        switch (reinterpret_cast<const NMHDR*>(lParam)->code) {
        case PSN_SETACTIVE: {
            const std::wstring head = g_cmd.uninstall ? L"DeskFrames could not be completely removed."
                                      : g_cmd.update  ? L"DeskFrames could not be updated."
                                                      : L"DeskFrames could not be installed.";
            std::wstring text = head + L"\n\n" + (g_error.empty() ? std::wstring(L"Unknown error.") : g_error);
            if (g_cmd.update && g_cmd.launch) text += L"\n\nWhen you close this window, your current version of DeskFrames starts again.";
            SetDlgItemTextW(dlg, IDC_MAINTEXT, text.c_str());
            ShowFinishOnly(dlg, L"&Close");
            return SetResult(dlg, 0);
        }
        case PSN_WIZFINISH:
        case PSN_QUERYCANCEL:
            return SetResult(dlg, FALSE);
        }
        break;
    }
    return FALSE;
}

// ---- Uninstall confirmation ------------------------------------------------------------
bool ConfirmUninstallAccess(HWND dlg) {
    if (IsElevated() || CheckWriteAccess(g.dir) != ERROR_ACCESS_DENIED) return true;
    HWND sheet = SheetOf(dlg);
    if (MessageBoxW(sheet, Format(L"Administrator rights are required to remove DeskFrames from:\n%ls\n\nContinue?",
                                  g.dir.c_str()).c_str(),
                    Caption(), MB_OKCANCEL | MB_ICONINFORMATION) != IDOK)
        return false;
    if (RestartElevated(sheet, UninstallArgs(false), false, nullptr)) {
        g_closingForElevation = true;
        PostMessageW(sheet, PSM_PRESSBUTTON, PSBTN_CANCEL, 0);
    }
    return false;
}

INT_PTR CALLBACK UConfirmProc(HWND dlg, UINT msg, WPARAM, LPARAM lParam) {
    switch (msg) {
    case WM_INITDIALOG:
        SetBigIcon(dlg);
        SetDlgItemTextW(dlg, IDC_MAINTEXT,
                        Format(L"DeskFrames will be removed from your computer.\n\nInstalled in:\n%ls\n\nClick "
                               L"Uninstall to continue.",
                               CompactPath(g.dir).c_str()).c_str());
        CheckDlgButton(dlg, IDC_PURGE, g.purge ? BST_CHECKED : BST_UNCHECKED);
        SetDlgItemTextW(dlg, IDC_PURGE_NOTE,
                        Format(L"Deletes %ls. The folders and files that your frames show are never touched.",
                               SettingsDir().c_str()).c_str());
        // Only when desktop item frames keep their files in folders of their own.
        CheckDlgButton(dlg, IDC_PUTBACK, g.putBack ? BST_CHECKED : BST_UNCHECKED);
        ShowWindow(GetDlgItem(dlg, IDC_PUTBACK), g.hasFrameFolders ? SW_SHOW : SW_HIDE);
        return TRUE;
    case WM_DESTROY:
        DestroyBigIcon(dlg);
        break;
    case WM_NOTIFY:
        switch (reinterpret_cast<const NMHDR*>(lParam)->code) {
        case PSN_SETACTIVE:
            SetNavButtons(dlg, PSWIZB_NEXT, L"&Uninstall");
            return SetResult(dlg, 0);
        case PSN_WIZNEXT:
            g.purge = IsDlgButtonChecked(dlg, IDC_PURGE) == BST_CHECKED;
            if (g.hasFrameFolders) g.putBack = IsDlgButtonChecked(dlg, IDC_PUTBACK) == BST_CHECKED;
            return SetResult(dlg, ConfirmUninstallAccess(dlg) ? 0 : -1);
        case PSN_QUERYCANCEL:
            return SetResult(dlg, OnQueryCancel(dlg));
        }
        break;
    }
    return FALSE;
}

// ---- Property sheet ----------------------------------------------------------------------
void CenterOnMonitor(HWND hwnd) {
    RECT r = {};
    GetWindowRect(hwnd, &r);
    MONITORINFO mi = {sizeof(mi)};
    if (!GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY), &mi)) return;
    const int w = r.right - r.left, h = r.bottom - r.top;
    const int x = mi.rcWork.left + ((mi.rcWork.right - mi.rcWork.left) - w) / 2;
    const int y = mi.rcWork.top + ((mi.rcWork.bottom - mi.rcWork.top) - h) / 2;
    SetWindowPos(hwnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void CALLBACK CenterTimerProc(HWND hwnd, UINT, UINT_PTR id, DWORD) {
    KillTimer(hwnd, id);
    CenterOnMonitor(hwnd);
    SetForegroundWindow(hwnd);
}

struct DlgTemplateExHead {   // leading fields of DLGTEMPLATEEX (not declared by the SDK)
    WORD  dlgVer;
    WORD  signature;
    DWORD helpID;
    DWORD exStyle;
    DWORD style;
};

int CALLBACK SheetCallback(HWND hwnd, UINT msg, LPARAM lParam) {
    if (msg == PSCB_PRECREATE && lParam) {
        auto* ex = reinterpret_cast<DlgTemplateExHead*>(lParam);
        if (ex->signature == 0xFFFF) {
            ex->style = (ex->style | DS_CENTER) & ~DS_CONTEXTHELP;
            ex->exStyle &= ~WS_EX_CONTEXTHELP;
        } else {
            auto* t = reinterpret_cast<DLGTEMPLATE*>(lParam);
            t->style = (t->style | DS_CENTER) & ~DS_CONTEXTHELP;
            t->dwExtendedStyle &= ~WS_EX_CONTEXTHELP;
        }
    } else if (msg == PSCB_INITIALIZED) {
        g_sheet = hwnd;
        const UINT dpi = GetDpiForWindow(hwnd);
        HICON iconBig = nullptr, iconSmall = nullptr;
        LoadIconWithScaleDown(g_inst, MAKEINTRESOURCEW(IDI_APP), GetSystemMetricsForDpi(SM_CXICON, dpi),
                              GetSystemMetricsForDpi(SM_CYICON, dpi), &iconBig);
        LoadIconWithScaleDown(g_inst, MAKEINTRESOURCEW(IDI_APP), GetSystemMetricsForDpi(SM_CXSMICON, dpi),
                              GetSystemMetricsForDpi(SM_CYSMICON, dpi), &iconSmall);
        if (iconBig) SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(iconBig));
        if (iconSmall) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(iconSmall));
        CenterOnMonitor(hwnd);
        SetTimer(hwnd, 1, 10, CenterTimerProc);   // re-center once the final size is known
    }
    return 0;
}

int RunWizard() {
    struct PageDef {
        int id;
        DLGPROC proc;
        const wchar_t* title;
    };
    std::vector<PageDef> defs;
    int start = 0;
    if (g_cmd.update) {   // started by DeskFrames' updater: the user already chose "Update now"
        defs = {{IDD_PROGRESS, ProgressProc, L"Updating DeskFrames"},
                {IDD_FINISH, FinishProc, L"DeskFrames is up to date"},
                {IDD_FAILED, FailedProc, L"The update was not completed"}};
    } else if (!g_cmd.uninstall) {
        defs = {{IDD_WELCOME, WelcomeProc, L"Welcome to DeskFrames Setup"},
                {IDD_LOCATION, LocationProc, L"Choose the install location"},
                {IDD_TASKS, TasksProc, L"Select additional tasks"},
                {IDD_READY, ReadyProc, L"Ready to install"},
                {IDD_PROGRESS, ProgressProc, L"Installing DeskFrames"},
                {IDD_FINISH, FinishProc, L"DeskFrames is installed"},
                {IDD_FAILED, FailedProc, L"Setup was not completed"}};
        if (g_cmd.elevated && !g_cmd.dir.empty()) start = 2;   // relaunched from the location page
    } else {
        defs = {{IDD_UCONFIRM, UConfirmProc, L"Uninstall DeskFrames"},
                {IDD_PROGRESS, ProgressProc, L"Removing DeskFrames"},
                {IDD_FINISH, FinishProc, L"DeskFrames has been removed"},
                {IDD_FAILED, FailedProc, L"Uninstall was not completed"}};
        if (g_cmd.confirmed) start = 1;   // elevated relaunch: the user already confirmed
    }

    std::vector<HPROPSHEETPAGE> pages;
    for (const auto& d : defs) {
        PROPSHEETPAGEW p   = {sizeof(p)};
        p.dwFlags          = PSP_USEHEADERTITLE;
        p.hInstance        = g_inst;
        p.pszTemplate      = MAKEINTRESOURCEW(d.id);
        p.pfnDlgProc       = d.proc;
        p.pszHeaderTitle   = d.title;
        HPROPSHEETPAGE h   = CreatePropertySheetPageW(&p);
        if (!h) {
            for (HPROPSHEETPAGE created : pages) DestroyPropertySheetPage(created);
            MessageBoxW(nullptr, L"Setup could not create its window.", Caption(), MB_OK | MB_ICONERROR);
            return kExitFailed;
        }
        pages.push_back(h);
    }

    PROPSHEETHEADERW psh = {sizeof(psh)};
    psh.dwFlags          = PSH_WIZARD | PSH_AEROWIZARD | PSH_USECALLBACK;
    psh.hInstance        = g_inst;
    psh.hwndParent       = nullptr;
    psh.pszCaption       = Caption();
    psh.nPages           = static_cast<UINT>(pages.size());
    psh.nStartPage       = static_cast<UINT>(start);
    psh.phpage           = pages.data();
    psh.pfnCallback      = SheetCallback;
    if (PropertySheetW(&psh) == -1) {
        MessageBoxW(nullptr, Format(L"Setup could not show its window.\n\n%ls", SysErr(GetLastError()).c_str()).c_str(),
                    Caption(), MB_OK | MB_ICONERROR);
        return kExitFailed;
    }
    g_sheet = nullptr;
    if (g_closingForElevation) return kExitOk;   // the elevated copy carries on
    if (!g_finished) return kExitCancelled;
    return g_succeeded ? kExitOk : kExitFailed;
}

// -----------------------------------------------------------------------------
// Entry points per mode
// -----------------------------------------------------------------------------
int RunSilentInstall(bool launch) {
    std::wstring err;
    const std::wstring dir = NormalizeInstallPath(g.dir, &err);
    if (dir.empty()) return kExitFailed;
    g.dir = dir;
    const DWORD access = CheckWriteAccess(dir);
    if (access == ERROR_ACCESS_DENIED && !IsElevated()) {
        DWORD code = kExitFailed;
        if (!RestartElevated(nullptr, InstallArgs(true), true, &code)) return kExitFailed;
        return static_cast<int>(code);
    }
    if (access != ERROR_SUCCESS) return kExitFailed;
    const Progress progress{};
    if (!DoInstall(progress, err)) return kExitFailed;
    if (launch) LaunchApp(Join(g.dir, DF_APP_EXE), g.dir);
    return kExitOk;
}

// "/update": started by DeskFrames (Settings -> About -> Update now) from the setup it downloaded, while
// DeskFrames closes itself. Installs over the registered installation with the user's current choices and
// shows only the progress. With /launch, DeskFrames is started again afterwards - also when the update
// failed or administrator rights were refused - so the user is never left without it.
int RunUpdate() {
    int rc = kExitFailed;
    if (CheckWriteAccess(g.dir) == ERROR_ACCESS_DENIED && !IsElevated()) {
        if (RestartElevated(nullptr, UpdateArgs(g_cmd.launch), false, nullptr)) return kExitOk;   // the elevated copy carries on
        rc = kExitCancelled;
    } else {
        rc = g_cmd.silent ? RunSilentInstall(false) : RunWizard();
    }
    if (g_cmd.launch && !FindWindowW(DF_CONTROLLER_CLASS, nullptr)) LaunchApp(Join(g.dir, DF_APP_EXE), g.dir);
    return rc;
}

int RunUninstall() {
    std::wstring err;
    if (!InitUninstallState(err)) {
        if (!g_cmd.silent) MessageBoxW(nullptr, err.c_str(), Caption(), MB_OK | MB_ICONINFORMATION);
        return kExitFailed;
    }
    int rc = kExitFailed;
    if (g_cmd.silent) {
        if (!IsElevated() && CheckWriteAccess(g.dir) == ERROR_ACCESS_DENIED) {
            DWORD code = kExitFailed;
            if (!RestartElevated(nullptr, UninstallArgs(true), true, &code)) return kExitFailed;
            return static_cast<int>(code);
        }
        const Progress progress{};
        g_succeeded = DoUninstall(progress, err);
        rc          = g_succeeded ? kExitOk : kExitFailed;
    } else {
        rc = RunWizard();
        g_succeeded = g_finished && g_succeeded;
    }
    if (g_succeeded && g.runningFromInstallDir) ScheduleSelfDelete(ModulePath(), g.dir);
    return rc;
}

void ParseCommandLine() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return;
    for (int i = 1; i < argc; ++i) {
        const std::wstring arg = argv[i];
        if (arg.size() < 2 || (arg[0] != L'/' && arg[0] != L'-')) continue;
        std::wstring key = arg.substr(1), value;
        const size_t eq = key.find(L'=');
        if (eq != std::wstring::npos) {
            value = key.substr(eq + 1);
            key   = key.substr(0, eq);
        }
        if (value.size() >= 2 && value.front() == L'"' && value.back() == L'"') value = value.substr(1, value.size() - 2);

        if (EqualsI(key, L"S") || EqualsI(key, L"silent") || EqualsI(key, L"quiet")) g_cmd.silent = true;
        else if (EqualsI(key, L"dir") || EqualsI(key, L"D")) g_cmd.dir = value;
        else if (EqualsI(key, L"desktop")) g_cmd.desktop = 1;
        else if (EqualsI(key, L"nodesktop")) g_cmd.desktop = 0;
        else if (EqualsI(key, L"startmenu")) g_cmd.startMenu = 1;
        else if (EqualsI(key, L"nostartmenu")) g_cmd.startMenu = 0;
        else if (EqualsI(key, L"autostart")) g_cmd.autostart = 1;
        else if (EqualsI(key, L"noautostart")) g_cmd.autostart = 0;
        else if (EqualsI(key, L"launch")) g_cmd.launch = true;
        else if (EqualsI(key, L"uninstall")) g_cmd.uninstall = true;
        else if (EqualsI(key, L"update")) g_cmd.update = true;
        else if (EqualsI(key, L"purge")) g_cmd.purge = true;
        else if (EqualsI(key, L"keepfiles")) g_cmd.keepFiles = true;
        else if (EqualsI(key, L"elevated")) g_cmd.elevated = true;
        else if (EqualsI(key, L"confirmed")) g_cmd.confirmed = true;
        else if (key == L"?" || EqualsI(key, L"h") || EqualsI(key, L"help")) g_cmd.help = true;
    }
    LocalFree(argv);
}

void ShowUsage() {
    MessageBoxW(nullptr,
                L"Install:\n"
                L"  DeskFramesSetup.exe [/S] [/dir=\"C:\\path\"] [/nodesktop] [/nostartmenu] [/noautostart] [/launch]\n\n"
                L"Update the installed copy (keeps its folder and options; used by DeskFrames itself):\n"
                L"  DeskFramesSetup.exe /update [/launch] [/S]\n\n"
                L"Uninstall:\n"
                L"  Uninstall.exe [/S] [/purge] [/keepfiles]\n"
                L"  DeskFramesSetup.exe /uninstall [/S] [/purge] [/keepfiles]\n\n"
                L"/S\t\tSilent - no user interface (exit code 0 = success)\n"
                L"/dir=\t\tInstallation folder\n"
                L"/nodesktop\tDo not create a desktop shortcut\n"
                L"/nostartmenu\tDo not create a Start menu shortcut\n"
                L"/noautostart\tDo not start DeskFrames when you sign in\n"
                L"/launch\t\tStart DeskFrames after a silent install or an update\n"
                L"/purge\t\tUninstall: also delete the frames layout and settings\n"
                L"/keepfiles\tUninstall: leave the files of desktop item frames in their folders\n"
                L"\t\t(by default they go back onto the desktop)",
                DF_PRODUCT_NAME L" Setup", MB_OK | MB_ICONINFORMATION);
}

bool AcquireSingleInstance() {
    // An elevated relaunch may briefly overlap with the instance that started it.
    const ULONGLONG deadline = GetTickCount64() + (g_cmd.elevated ? 10000 : 0);
    for (;;) {
        HANDLE m = CreateMutexW(nullptr, FALSE, kSetupMutex);
        const DWORD e = GetLastError();
        if (m && e != ERROR_ALREADY_EXISTS) {
            g_mutex = m;
            return true;
        }
        if (m) CloseHandle(m);
        if (GetTickCount64() >= deadline) return false;
        Sleep(200);
    }
}

}  // namespace

int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int) {
    g_inst = instance;
    ParseCommandLine();
    if (!g_cmd.uninstall && EqualsI(FileNameOf(ModulePath()), DF_UNINSTALL_EXE)) g_cmd.uninstall = true;
    if (g_cmd.help) {
        ShowUsage();
        return kExitOk;
    }

    // Never keep the install folder busy as our current directory.
    wchar_t sys[MAX_PATH] = {};
    if (GetSystemDirectoryW(sys, ARRAYSIZE(sys))) SetCurrentDirectoryW(sys);

    const HRESULT hrCom = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    INITCOMMONCONTROLSEX icc = {sizeof(icc), ICC_STANDARD_CLASSES | ICC_PROGRESS_CLASS};
    InitCommonControlsEx(&icc);

    int rc = kExitFailed;
    if (!AcquireSingleInstance()) {
        if (!g_cmd.silent)
            MessageBoxW(nullptr, L"DeskFrames Setup is already running.", Caption(), MB_OK | MB_ICONINFORMATION);
        rc = kExitAlreadyRunning;
    } else if (g_cmd.uninstall) {
        rc = RunUninstall();
    } else if (!GetPayload(nullptr, nullptr)) {
        if (!g_cmd.silent)
            MessageBoxW(nullptr, L"This setup program is damaged (the application is missing from it).", Caption(),
                        MB_OK | MB_ICONERROR);
        rc = kExitFailed;
    } else {
        InitInstallState();
        // Nothing installed to update (or it was deleted): the normal wizard.
        if (g_cmd.update && (g.existingDir.empty() || !FileExists(Join(g.existingDir, DF_APP_EXE)))) g_cmd.update = false;
        if (g_cmd.update) rc = RunUpdate();
        else rc = g_cmd.silent ? RunSilentInstall(g_cmd.launch) : RunWizard();
    }

    if (g_mutex) CloseHandle(g_mutex);
    if (SUCCEEDED(hrCom)) CoUninitialize();
    return rc;
}
