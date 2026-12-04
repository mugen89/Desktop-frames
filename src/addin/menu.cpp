// "Move to frame" in the desktop's right-click menu (see movemenu.h). Explorer creates this handler through COM for
// a menu of files or folders: Initialize gets the selection, QueryContextMenu adds "Move to frame ▸ <frames>" when
// every selected item is on the desktop and DeskFrames runs, InvokeCommand hands the pick to DeskFrames.
//
// The frames come from DeskFrames' settings file (its [FrameN] sections: Kind, Title, Folder). Nothing here waits for
// DeskFrames for long: the pick is sent with a timeout and DeskFrames does the moving later, on its own thread.
#ifndef UNICODE
#define UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <new>
#include <string>
#include <vector>
#include "movemenu.h"
#include "product.h"

#pragma comment(linker, "/EXPORT:DllGetClassObject,PRIVATE")
#pragma comment(linker, "/EXPORT:DllCanUnloadNow,PRIVATE")

namespace {

volatile LONG g_objects = 0;   // live handlers and factories
volatile LONG g_locks = 0;     // IClassFactory::LockServer

std::wstring Env(const wchar_t* name) {
    wchar_t buf[MAX_PATH * 2] = L"";
    const DWORD n = GetEnvironmentVariableW(name, buf, ARRAYSIZE(buf));
    return n > 0 && n < ARRAYSIZE(buf) ? std::wstring(buf, n) : std::wstring();
}

std::wstring KnownFolder(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    std::wstring s;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &p)) && p) s = p;
    CoTaskMemFree(p);
    return s;
}

bool SameFolder(const std::wstring& a, const std::wstring& b) {
    if (a.empty() || b.empty()) return false;
    std::wstring x = a, y = b;
    while (x.size() > 3 && (x.back() == L'\\' || x.back() == L'/')) x.pop_back();
    while (y.size() > 3 && (y.back() == L'\\' || y.back() == L'/')) y.pop_back();
    return CompareStringOrdinal(x.c_str(), (int)x.size(), y.c_str(), (int)y.size(), TRUE) == CSTR_EQUAL;
}

bool OnDesktop(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return false;
    const std::wstring parent = path.substr(0, slash);
    const std::wstring test = Env(movemenu::kEnvDesktop);
    if (!test.empty()) return SameFolder(parent, test);
    return SameFolder(parent, KnownFolder(FOLDERID_Desktop)) || SameFolder(parent, KnownFolder(FOLDERID_PublicDesktop));
}

HWND FindController() {
    const std::wstring cls = Env(movemenu::kEnvControllerClass);
    return FindWindowW(cls.empty() ? DF_CONTROLLER_CLASS : cls.c_str(), nullptr);
}

std::wstring ConfigFile() {
    const std::wstring test = Env(movemenu::kEnvConfig);
    if (!test.empty()) return test;
    const std::wstring local = KnownFolder(FOLDERID_LocalAppData);
    return local.empty() ? std::wstring() : local + L"\\" DF_APPDATA_DIR L"\\config.ini";
}

struct FrameEntry {
    int id = 0;
    bool desktop = false;
    std::wstring title, folder;
    int more = 0;   // more folders
};

std::wstring LastPart(const std::wstring& path) {
    std::wstring p = path;
    while (p.size() > 3 && (p.back() == L'\\' || p.back() == L'/')) p.pop_back();
    const size_t slash = p.find_last_of(L"\\/");
    return slash == std::wstring::npos ? p : p.substr(slash + 1);
}

std::wstring Trim(const std::wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && iswspace(s[a])) ++a;
    while (b > a && iswspace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

// The frames in DeskFrames' settings, with the names they show.
std::vector<FrameEntry> ReadFrames() {
    std::vector<FrameEntry> out;
    const std::wstring file = ConfigFile();
    if (file.empty()) return out;
    HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return out;
    LARGE_INTEGER size{};
    std::string bytes;
    if (GetFileSizeEx(h, &size) && size.QuadPart > 0 && size.QuadPart < (16 << 20)) {
        bytes.resize((size_t)size.QuadPart);
        DWORD read = 0;
        if (!ReadFile(h, bytes.data(), (DWORD)bytes.size(), &read, nullptr)) read = 0;
        bytes.resize(read);
    }
    CloseHandle(h);
    if (bytes.size() >= 3 && (unsigned char)bytes[0] == 0xEF && (unsigned char)bytes[1] == 0xBB && (unsigned char)bytes[2] == 0xBF) bytes.erase(0, 3);
    const int n = MultiByteToWideChar(CP_UTF8, 0, bytes.data(), (int)bytes.size(), nullptr, 0);
    if (n <= 0) return out;
    std::wstring text((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, bytes.data(), (int)bytes.size(), text.data(), n);
    FrameEntry* cur = nullptr;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t eol = text.find(L'\n', pos);
        if (eol == std::wstring::npos) eol = text.size();
        const std::wstring line = Trim(text.substr(pos, eol - pos));
        pos = eol + 1;
        if (line.empty() || line[0] == L';') continue;
        if (line.front() == L'[' && line.back() == L']') {
            cur = nullptr;
            if (_wcsnicmp(line.c_str(), L"[Frame", 6) == 0) {
                out.emplace_back();
                cur = &out.back();
                cur->id = _wtoi(line.c_str() + 6);
            }
            continue;
        }
        const size_t eq = line.find(L'=');
        if (!cur || eq == std::wstring::npos) continue;
        const std::wstring key = Trim(line.substr(0, eq)), val = Trim(line.substr(eq + 1));
        if (key == L"Kind") cur->desktop = _wcsicmp(val.c_str(), L"desktop") == 0;
        else if (key == L"Title") cur->title = val;
        else if (key == L"Folder") cur->folder = val;
        else if (key == L"AlsoFolder") ++cur->more;
    }
    std::vector<FrameEntry> shown;
    for (auto& f : out) {
        if (f.id <= 0 || (!f.desktop && f.folder.empty())) continue;   // (a frame whose folder is not chosen yet)
        if (f.title.empty()) {
            f.title = f.desktop ? L"Desktop items" : LastPart(f.folder);
            if (!f.desktop && f.more > 0) f.title += L" + " + std::to_wstring(f.more) + L" more";
        }
        shown.push_back(std::move(f));
        if ((int)shown.size() >= movemenu::kMaxFrames) break;
    }
    return shown;
}

class MoveMenu final : public IShellExtInit, public IContextMenu {
public:
    MoveMenu() { InterlockedIncrement(&g_objects); }
    ~MoveMenu() { InterlockedDecrement(&g_objects); }

    // IUnknown
    IFACEMETHODIMP QueryInterface(REFIID riid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (riid == IID_IUnknown || riid == IID_IShellExtInit) *out = static_cast<IShellExtInit*>(this);
        else if (riid == IID_IContextMenu) *out = static_cast<IContextMenu*>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return (ULONG)InterlockedIncrement(&m_ref); }
    IFACEMETHODIMP_(ULONG) Release() override {
        const LONG r = InterlockedDecrement(&m_ref);
        if (r == 0) delete this;
        return (ULONG)r;
    }

    // IShellExtInit: the selected items (only when every one of them is on the desktop).
    IFACEMETHODIMP Initialize(PCIDLIST_ABSOLUTE, IDataObject* data, HKEY) override {
        m_paths.clear();
        if (!data) return E_INVALIDARG;
        FORMATETC fe{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        STGMEDIUM sm{};
        if (FAILED(data->GetData(&fe, &sm))) return S_OK;   // (not files: no menu)
        if (HDROP drop = static_cast<HDROP>(GlobalLock(sm.hGlobal))) {
            const UINT n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
            for (UINT i = 0; i < n && i < 10000; ++i) {
                const UINT len = DragQueryFileW(drop, i, nullptr, 0);
                std::wstring p(len + 1, L'\0');
                DragQueryFileW(drop, i, p.data(), len + 1);
                p.resize(len);
                if (!OnDesktop(p)) {
                    m_paths.clear();
                    break;
                }
                m_paths.push_back(std::move(p));
            }
            GlobalUnlock(sm.hGlobal);
        }
        ReleaseStgMedium(&sm);
        return S_OK;
    }

    // IContextMenu
    IFACEMETHODIMP QueryContextMenu(HMENU menu, UINT index, UINT first, UINT last, UINT flags) override {
        if ((flags & CMF_DEFAULTONLY) || m_paths.empty() || !menu || !FindController()) return MAKE_HRESULT(SEVERITY_SUCCESS, 0, 0);
        m_frames = ReadFrames();
        if (m_frames.empty()) return MAKE_HRESULT(SEVERITY_SUCCESS, 0, 0);
        HMENU sub = CreatePopupMenu();
        if (!sub) return MAKE_HRESULT(SEVERITY_SUCCESS, 0, 0);
        UINT n = 0;
        for (const auto& f : m_frames) {
            if (first + n >= last) break;
            std::wstring text;   // (an "&" in a name is shown as it is)
            for (wchar_t ch : f.title) {
                if (ch == L'&') text += L'&';
                text += ch;
            }
            InsertMenuW(sub, n, MF_BYPOSITION | MF_STRING, first + n, text.c_str());
            ++n;
        }
        m_frames.resize(n);
        MENUITEMINFOW mii{};
        mii.cbSize = sizeof(mii);
        mii.fMask = MIIM_SUBMENU | MIIM_STRING | MIIM_ID;
        mii.wID = first + n;
        mii.hSubMenu = sub;
        wchar_t label[] = L"Move to fra&me";
        mii.dwTypeData = label;
        if (!n || !InsertMenuItemW(menu, index, TRUE, &mii)) {
            DestroyMenu(sub);
            return MAKE_HRESULT(SEVERITY_SUCCESS, 0, 0);
        }
        return MAKE_HRESULT(SEVERITY_SUCCESS, 0, n + 1);
    }

    IFACEMETHODIMP InvokeCommand(CMINVOKECOMMANDINFO* ici) override {
        if (!ici || !IS_INTRESOURCE(ici->lpVerb)) return E_FAIL;   // (no verbs by name)
        const UINT cmd = LOWORD(reinterpret_cast<UINT_PTR>(ici->lpVerb));
        if (cmd >= m_frames.size() || m_paths.empty()) return E_INVALIDARG;
        HWND ctrl = FindController();
        if (!ctrl) return E_FAIL;
        std::wstring msg = std::to_wstring(m_frames[cmd].id);
        for (const auto& p : m_paths) msg += L"\n" + p;
        COPYDATASTRUCT cds{movemenu::kCopyDataMove, (DWORD)((msg.size() + 1) * sizeof(wchar_t)), const_cast<wchar_t*>(msg.c_str())};
        DWORD pid = 0;
        GetWindowThreadProcessId(ctrl, &pid);
        AllowSetForegroundWindow(pid);   // (DeskFrames may show the copy engine's questions)
        DWORD_PTR result = 0;
        if (!SendMessageTimeoutW(ctrl, WM_COPYDATA, reinterpret_cast<WPARAM>(ici->hwnd), reinterpret_cast<LPARAM>(&cds), SMTO_ABORTIFHUNG,
                                 5000, &result))
            return E_FAIL;
        return result ? S_OK : E_FAIL;
    }

    IFACEMETHODIMP GetCommandString(UINT_PTR cmd, UINT type, UINT*, CHAR* name, UINT cch) override {
        if (cmd >= m_frames.size()) return E_INVALIDARG;
        if (type == GCS_VALIDATEW || type == GCS_VALIDATEA) return S_OK;
        if (type == GCS_HELPTEXTW && name && cch) {
            const std::wstring help = L"Moves the selected items into the frame “" + m_frames[cmd].title + L"”";
            lstrcpynW(reinterpret_cast<LPWSTR>(name), help.c_str(), (int)cch);
            return S_OK;
        }
        return E_NOTIMPL;
    }

private:
    volatile LONG m_ref = 1;
    std::vector<std::wstring> m_paths;
    std::vector<FrameEntry> m_frames;
};

class Factory final : public IClassFactory {
public:
    Factory() { InterlockedIncrement(&g_objects); }
    ~Factory() { InterlockedDecrement(&g_objects); }
    IFACEMETHODIMP QueryInterface(REFIID riid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (riid != IID_IUnknown && riid != IID_IClassFactory) return E_NOINTERFACE;
        *out = static_cast<IClassFactory*>(this);
        AddRef();
        return S_OK;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return (ULONG)InterlockedIncrement(&m_ref); }
    IFACEMETHODIMP_(ULONG) Release() override {
        const LONG r = InterlockedDecrement(&m_ref);
        if (r == 0) delete this;
        return (ULONG)r;
    }
    IFACEMETHODIMP CreateInstance(IUnknown* outer, REFIID riid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        MoveMenu* m = new (std::nothrow) MoveMenu();
        if (!m) return E_OUTOFMEMORY;
        const HRESULT hr = m->QueryInterface(riid, out);
        m->Release();
        return hr;
    }
    IFACEMETHODIMP LockServer(BOOL lock) override {
        if (lock) InterlockedIncrement(&g_locks);
        else InterlockedDecrement(&g_locks);
        return S_OK;
    }

private:
    volatile LONG m_ref = 1;
};

}   // namespace

STDAPI DllGetClassObject(REFCLSID clsid, REFIID riid, LPVOID* out) {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (clsid != movemenu::kClsid) return CLASS_E_CLASSNOTAVAILABLE;
    Factory* f = new (std::nothrow) Factory();
    if (!f) return E_OUTOFMEMORY;
    const HRESULT hr = f->QueryInterface(riid, out);
    f->Release();
    return hr;
}

STDAPI DllCanUnloadNow() { return g_objects == 0 && g_locks == 0 ? S_OK : S_FALSE; }
