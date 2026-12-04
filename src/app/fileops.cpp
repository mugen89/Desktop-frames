#include "fileops.h"
#include "config.h"
#include "shell.h"
#include <sherrors.h>

namespace fileops {

namespace {

constexpr wchar_t kLinkMarker[] = L"DeskFrames link";   // the start of a DeskFrames link's description
constexpr wchar_t kHideKeyNew[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\HideDesktopIcons\\NewStartPanel";
constexpr wchar_t kHideKeyClassic[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\HideDesktopIcons\\ClassicStartMenu";

std::wstring TrimEnd(std::wstring s, const wchar_t* chars) {
    while (!s.empty() && wcschr(chars, s.back())) s.pop_back();
    return s;
}

bool IsReservedName(const std::wstring& name) {
    const size_t dot = name.find(L'.');
    std::wstring base = TrimEnd(dot == std::wstring::npos ? name : name.substr(0, dot), L" ");
    if (base.size() < 3 || base.size() > 4) return false;
    for (auto& c : base) c = (wchar_t)towupper(c);
    static const wchar_t* const fixed[] = {L"CON", L"PRN", L"AUX", L"NUL"};
    for (const wchar_t* r : fixed)
        if (base == r) return true;
    if (base.size() == 4 && (base.compare(0, 3, L"COM") == 0 || base.compare(0, 3, L"LPT") == 0) && base[3] >= L'1' && base[3] <= L'9')
        return true;
    return false;
}

std::wstring ItemParsingName(IShellItem* item) {
    std::wstring s;
    PWSTR p = nullptr;
    if (item && SUCCEEDED(item->GetDisplayName(SIGDN_DESKTOPABSOLUTEPARSING, &p)) && p) s = p;
    CoTaskMemFree(p);
    return s;
}

// Collects what the copy engine reports for every item it moved (or did not).
class MoveSink final : public IFileOperationProgressSink {
public:
    struct Rec {
        std::wstring source, dest;
        HRESULT hr = E_FAIL;
    };
    std::vector<Rec> recs;

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == __uuidof(IFileOperationProgressSink)) {
            *ppv = static_cast<IFileOperationProgressSink*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return (ULONG)InterlockedIncrement(&m_ref); }
    IFACEMETHODIMP_(ULONG) Release() override {
        const LONG r = InterlockedDecrement(&m_ref);
        if (r == 0) delete this;
        return (ULONG)r;
    }
    IFACEMETHODIMP StartOperations() override { return S_OK; }
    IFACEMETHODIMP FinishOperations(HRESULT) override { return S_OK; }
    IFACEMETHODIMP PreRenameItem(DWORD, IShellItem*, LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP PostRenameItem(DWORD, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
    IFACEMETHODIMP PreMoveItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP PostMoveItem(DWORD, IShellItem* item, IShellItem*, LPCWSTR, HRESULT hr, IShellItem* created) override {
        Rec r;
        r.source = ItemParsingName(item);
        r.dest = created ? ItemParsingName(created) : std::wstring();
        r.hr = hr;
        recs.push_back(std::move(r));
        return S_OK;
    }
    IFACEMETHODIMP PreCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP PostCopyItem(DWORD, IShellItem*, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
    IFACEMETHODIMP PreDeleteItem(DWORD, IShellItem*) override { return S_OK; }
    IFACEMETHODIMP PostDeleteItem(DWORD, IShellItem*, HRESULT, IShellItem*) override { return S_OK; }
    IFACEMETHODIMP PreNewItem(DWORD, IShellItem*, LPCWSTR) override { return S_OK; }
    IFACEMETHODIMP PostNewItem(DWORD, IShellItem*, LPCWSTR, LPCWSTR, DWORD, HRESULT, IShellItem*) override { return S_OK; }
    IFACEMETHODIMP UpdateProgress(UINT, UINT) override { return S_OK; }
    IFACEMETHODIMP ResetTimer() override { return S_OK; }
    IFACEMETHODIMP PauseTimer() override { return S_OK; }
    IFACEMETHODIMP ResumeTimer() override { return S_OK; }

private:
    LONG m_ref = 1;
};

std::wstring HiddenListFile() { return Config::Directory() + L"\\hidden-system-icons.txt"; }

std::vector<std::wstring> ReadLines(const std::wstring& file) {
    std::vector<std::wstring> out;
    HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return out;
    std::string bytes;
    LARGE_INTEGER size{};
    if (GetFileSizeEx(h, &size) && size.QuadPart > 0 && size.QuadPart < (1 << 20)) {
        bytes.resize((size_t)size.QuadPart);
        DWORD read = 0;
        if (!ReadFile(h, bytes.data(), (DWORD)bytes.size(), &read, nullptr)) read = 0;
        bytes.resize(read);
    }
    CloseHandle(h);
    const int n = MultiByteToWideChar(CP_UTF8, 0, bytes.data(), (int)bytes.size(), nullptr, 0);
    std::wstring text((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, bytes.data(), (int)bytes.size(), text.data(), n);
    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find(L'\n', pos);
        if (eol == std::wstring::npos) eol = text.size();
        std::wstring line = TrimEnd(text.substr(pos, eol - pos), L"\r \t");
        pos = eol + 1;
        if (!line.empty() && line[0] != L';') out.push_back(std::move(line));
    }
    return out;
}

bool WriteLines(const std::wstring& file, const std::vector<std::wstring>& lines) {
    std::wstring text = L"; System icons that DeskFrames hid on the desktop (Windows' Desktop icon settings) - shown again when "
                        L"their DeskFrames links are gone\r\n";
    for (const auto& l : lines) text += l + L"\r\n";
    const int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0, nullptr, nullptr);
    std::string utf8((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), utf8.data(), n, nullptr, nullptr);
    SHCreateDirectoryExW(nullptr, ParentOf(file).c_str(), nullptr);
    const std::wstring tmp = file + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok = WriteFile(h, utf8.data(), (DWORD)utf8.size(), &written, nullptr) && written == utf8.size();
    FlushFileBuffers(h);
    CloseHandle(h);
    if (!ok) { DeleteFileW(tmp.c_str()); return false; }
    return MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

bool ReadHideValue(const wchar_t* key, const std::wstring& clsid, DWORD& value) {
    DWORD v = 0, cb = sizeof(v), type = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, key, clsid.c_str(), RRF_RT_REG_DWORD, &type, &v, &cb) != ERROR_SUCCESS) return false;
    value = v;
    return true;
}

bool WriteHideValue(const wchar_t* key, const std::wstring& clsid, DWORD value) {
    HKEY k = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, key, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k, nullptr) != ERROR_SUCCESS) return false;
    const LONG r = RegSetValueExW(k, clsid.c_str(), 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
    RegCloseKey(k);
    return r == ERROR_SUCCESS;
}

// The value as text for the list file: the number, or "-" when there was none.
std::wstring HideValueText(const wchar_t* key, const std::wstring& clsid) {
    DWORD v = 0;
    return ReadHideValue(key, clsid, v) ? std::to_wstring(v) : std::wstring(L"-");
}

bool RestoreHideValue(const wchar_t* key, const std::wstring& clsid, const std::wstring& text) {
    if (text.empty() || text == L"-") {   // there was none: back to Windows' default
        const LONG r = RegDeleteKeyValueW(HKEY_CURRENT_USER, key, clsid.c_str());
        return r == ERROR_SUCCESS || r == ERROR_FILE_NOT_FOUND;
    }
    return WriteHideValue(key, clsid, (DWORD)wcstoul(text.c_str(), nullptr, 10));
}

// A line of the list file: "{CLSID}<TAB>previous NewStartPanel value<TAB>previous ClassicStartMenu value".
struct HiddenEntry {
    std::wstring clsid, prevNew, prevClassic;
};

std::vector<HiddenEntry> ReadHidden() {
    std::vector<HiddenEntry> out;
    for (const auto& line : ReadLines(HiddenListFile())) {
        HiddenEntry e;
        const size_t t1 = line.find(L'\t');
        e.clsid = line.substr(0, t1);
        if (t1 != std::wstring::npos) {
            const size_t t2 = line.find(L'\t', t1 + 1);
            e.prevNew = line.substr(t1 + 1, t2 == std::wstring::npos ? std::wstring::npos : t2 - t1 - 1);
            if (t2 != std::wstring::npos) e.prevClassic = line.substr(t2 + 1);
        }
        if (!e.clsid.empty()) out.push_back(std::move(e));
    }
    return out;
}

bool WriteHidden(const std::vector<HiddenEntry>& entries) {
    std::vector<std::wstring> lines;
    for (const auto& e : entries) lines.push_back(e.clsid + L"\t" + (e.prevNew.empty() ? L"-" : e.prevNew) + L"\t" + (e.prevClassic.empty() ? L"-" : e.prevClassic));
    return WriteLines(HiddenListFile(), lines);
}

} // namespace

// ---- frame folders ---------------------------------------------------------------------------------------
std::wstring FileNameOf(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

std::wstring ParentOf(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring() : path.substr(0, slash);
}

bool SamePath(const std::wstring& a, const std::wstring& b) {
    return a.size() == b.size() && CompareStringOrdinal(a.c_str(), (int)a.size(), b.c_str(), (int)b.size(), TRUE) == CSTR_EQUAL;
}

bool FolderExists(const std::wstring& path) {
    const DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring DefaultRoot() {
    std::wstring desk = TrimEnd(KnownFolderPath(FOLDERID_Desktop), L"\\/");
    const size_t slash = desk.find_last_of(L"\\/");
    // (A Desktop at the root of a drive - "D:" - has nothing to put DeskFrames next to.)
    if (desk.size() > 3 && slash != std::wstring::npos && slash >= 2) return desk.substr(0, slash) + L"\\DeskFrames";
    const std::wstring profile = TrimEnd(KnownFolderPath(FOLDERID_Profile), L"\\/");
    return profile.empty() ? std::wstring() : profile + L"\\DeskFrames";
}

std::wstring RootPath() { return Config::HasFilePathOverride() ? Config::Directory() + L"\\DeskFrames" : DefaultRoot(); }

std::wstring Root() {
    std::wstring root = RootPath();
    if (root.empty()) return root;
    if (FolderExists(root)) return root;
    const int r = SHCreateDirectoryExW(nullptr, root.c_str(), nullptr);
    if (r == ERROR_SUCCESS || r == ERROR_ALREADY_EXISTS || r == ERROR_FILE_EXISTS) return root;
    Log(L"files: cannot create %s (%d)", root.c_str(), r);
    if (Config::HasFilePathOverride()) return std::wstring();
    const std::wstring profile = TrimEnd(KnownFolderPath(FOLDERID_Profile), L"\\/");
    if (profile.empty()) return std::wstring();
    const std::wstring fallback = profile + L"\\DeskFrames";
    const int r2 = SHCreateDirectoryExW(nullptr, fallback.c_str(), nullptr);
    return (r2 == ERROR_SUCCESS || r2 == ERROR_ALREADY_EXISTS || r2 == ERROR_FILE_EXISTS) ? fallback : std::wstring();
}

std::wstring SafeFolderName(const std::wstring& title) {
    size_t b = 0, e = title.size();
    while (b < e && iswspace(title[b])) ++b;
    while (e > b && iswspace(title[e - 1])) --e;
    std::wstring s;
    for (size_t i = b; i < e; ++i) s += (title[i] < 32 || wcschr(L"<>:\"/\\|?*", title[i])) ? L'_' : title[i];
    s = TrimEnd(s, L". \t");
    if (s.size() > 80) s = TrimEnd(s.substr(0, 80), L". \t");
    if (s.empty()) s = L"Desktop items";
    if (IsReservedName(s)) {
        const size_t dot = s.find(L'.');
        s.insert(dot == std::wstring::npos ? s.size() : dot, L"_");
    }
    return s;
}

std::wstring UniqueChildName(const std::wstring& parent, const std::wstring& name, bool isFile, const std::wstring& keep) {
    auto taken = [&](const std::wstring& n) {
        const std::wstring p = parent + L"\\" + n;
        if (!keep.empty() && SamePath(p, keep)) return false;
        return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES;
    };
    if (!taken(name)) return name;
    std::wstring stem = name, ext;
    if (isFile) {
        const size_t dot = name.find_last_of(L'.');
        if (dot != std::wstring::npos && dot > 0) {
            stem = name.substr(0, dot);
            ext = name.substr(dot);
        }
    }
    for (int i = 2; i < 10000; ++i) {
        const std::wstring n = isFile ? stem + L" (" + std::to_wstring(i) + L")" + ext : stem + L" " + std::to_wstring(i);
        if (!taken(n)) return n;
    }
    return name;
}

std::wstring CreateFrameFolder(const std::wstring& title) {
    const std::wstring root = Root();
    if (root.empty()) return std::wstring();
    const std::wstring path = root + L"\\" + UniqueChildName(root, SafeFolderName(title));
    if (!CreateDirectoryW(path.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
        Log(L"files: cannot create %s (%lu)", path.c_str(), GetLastError());
        return std::wstring();
    }
    Log(L"files: frame folder %s", path.c_str());
    return path;
}

std::wstring RenameFrameFolder(const std::wstring& folder, const std::wstring& title) {
    const std::wstring parent = ParentOf(folder);
    if (parent.empty() || !FolderExists(folder)) return folder;
    const std::wstring name = UniqueChildName(parent, SafeFolderName(title), false, folder);
    if (name == FileNameOf(folder)) return folder;
    const std::wstring to = parent + L"\\" + name;
    if (MoveFileExW(folder.c_str(), to.c_str(), 0)) {
        Log(L"files: frame folder %s -> %s", folder.c_str(), to.c_str());
        return to;
    }
    Log(L"files: frame folder %s keeps its name (%lu)", folder.c_str(), GetLastError());
    return folder;
}

std::vector<std::wstring> FolderContents(const std::wstring& folder) {
    std::vector<std::wstring> out;
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileExW((folder + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        const std::wstring n = fd.cFileName;
        if (n != L"." && n != L"..") out.push_back(n);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return out;
}

// Explorer's own bookkeeping files do not count (a folder whose view was customized has a desktop.ini).
static bool IsShellLeftover(const std::wstring& name) {
    return _wcsicmp(name.c_str(), L"desktop.ini") == 0 || _wcsicmp(name.c_str(), L"Thumbs.db") == 0;
}

bool IsEmptyFolder(const std::wstring& folder) {
    if (!FolderExists(folder)) return false;
    for (const auto& n : FolderContents(folder))
        if (!IsShellLeftover(n)) return false;
    return true;
}

bool RemoveEmptyFrameFolder(const std::wstring& folder) {
    if (!IsEmptyFolder(folder)) return false;
    for (const auto& n : FolderContents(folder)) {
        const std::wstring p = folder + L"\\" + n;
        SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(p.c_str());
    }
    if (!RemoveDirectoryW(folder.c_str())) return false;
    Log(L"files: removed the empty frame folder %s", folder.c_str());
    const std::wstring parent = ParentOf(folder);
    if (SamePath(parent, Root()) && IsEmptyFolder(parent) && FolderContents(parent).empty()) RemoveDirectoryW(parent.c_str());
    return true;
}

// ---- moving ----------------------------------------------------------------------------------------------
static std::function<void(const std::wstring&, const std::wstring&)> g_movedHook;

void SetMovedHook(std::function<void(const std::wstring& from, const std::wstring& to)> hook) { g_movedHook = std::move(hook); }

HRESULT Move(const std::vector<std::wstring>& sources, const std::wstring& destFolder, HWND owner, DWORD flags,
             std::vector<MoveResult>& results) {
    results.clear();
    for (const auto& s : sources) results.push_back(MoveResult{s, std::wstring(), E_FAIL});
    if (sources.empty()) return S_OK;
    ComPtr<IFileOperation> op;
    HRESULT hr = CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&op));
    if (FAILED(hr)) return hr;
    const DWORD opFlags = (flags & MoveSilent) ? (FOF_NO_UI | FOF_RENAMEONCOLLISION) : (FOF_NOCONFIRMMKDIR | FOFX_ADDUNDORECORD);
    if (FAILED(hr = op->SetOperationFlags(opFlags))) return hr;
    if (owner) op->SetOwnerWindow(owner);
    ComPtr<IShellItem> dest;
    if (FAILED(hr = SHCreateItemFromParsingName(destFolder.c_str(), nullptr, IID_PPV_ARGS(&dest)))) return hr;
    size_t queued = 0;
    for (auto& r : results) {
        ComPtr<IShellItem> item;
        r.hr = SHCreateItemFromParsingName(r.source.c_str(), nullptr, IID_PPV_ARGS(&item));
        if (FAILED(r.hr)) continue;
        r.hr = op->MoveItem(item.Get(), dest.Get(), nullptr, nullptr);
        if (SUCCEEDED(r.hr)) {
            r.hr = E_ABORT;   // until the copy engine reports it
            ++queued;
        }
    }
    if (!queued) return E_FAIL;
    MoveSink* sink = new MoveSink();
    DWORD cookie = 0;
    const bool advised = SUCCEEDED(op->Advise(sink, &cookie));
    hr = op->PerformOperations();
    if (advised) op->Unadvise(cookie);
    BOOL aborted = FALSE;
    op->GetAnyOperationsAborted(&aborted);
    bool all = SUCCEEDED(hr) && !aborted;
    for (auto& r : results) {
        const auto it = std::find_if(sink->recs.begin(), sink->recs.end(), [&](const MoveSink::Rec& x) { return SamePath(x.source, r.source); });
        if (it != sink->recs.end()) {
            r.hr = it->hr;
            if (SUCCEEDED(it->hr) && !it->dest.empty()) r.dest = it->dest;
            else if (SUCCEEDED(r.hr)) r.hr = COPYENGINE_S_USER_IGNORED;   // skipped (a name clash answered with Skip)
        } else if (r.hr == E_ABORT && FAILED(hr)) {
            r.hr = hr;   // e.g. the user cancelled before it came to this item
        }
        if (r.dest.empty()) all = false;
        else if (g_movedHook) g_movedHook(r.source, r.dest);
        Log(L"files: move \"%s\" -> \"%s\" (0x%08lx)", r.source.c_str(), r.dest.c_str(), (unsigned long)r.hr);
    }
    sink->Release();
    return all ? S_OK : (FAILED(hr) ? hr : S_FALSE);
}

bool IsInUse(HRESULT hr) {
    return hr == HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION) || hr == HRESULT_FROM_WIN32(ERROR_LOCK_VIOLATION) ||
           hr == COPYENGINE_E_SHARING_VIOLATION_SRC || hr == COPYENGINE_E_SHARING_VIOLATION_DEST;
}

// ---- DeskFrames links --------------------------------------------------------------------------------------
std::wstring CreateLink(LPCITEMIDLIST target, const std::wstring& folder, const std::wstring& name) {
    if (!target || folder.empty()) return std::wstring();
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> file;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) || FAILED(link->SetIDList(target)) ||
        FAILED(link.As(&file)))
        return std::wstring();
    const std::wstring desc = std::wstring(kLinkMarker) + L": " + name + L" stays on the desktop, hidden, while this link is in the frame";
    link->SetDescription(desc.c_str());
    const std::wstring fileName = UniqueChildName(folder, SafeFolderName(name) + L".lnk", true);
    const std::wstring path = folder + L"\\" + fileName;
    if (FAILED(file->Save(path.c_str(), TRUE))) return std::wstring();
    SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW | SHCNF_FLUSHNOWAIT, path.c_str(), nullptr);
    Log(L"files: DeskFrames link %s", path.c_str());
    return fileName;
}

bool ReadDeskFramesLink(const std::wstring& path, std::wstring& original) {
    original.clear();
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> file;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) || FAILED(link.As(&file)) ||
        FAILED(file->Load(path.c_str(), STGM_READ)))
        return false;
    wchar_t desc[INFOTIPSIZE] = {};
    if (FAILED(link->GetDescription(desc, ARRAYSIZE(desc))) || _wcsnicmp(desc, kLinkMarker, wcslen(kLinkMarker)) != 0) return false;
    LPITEMIDLIST target = nullptr;
    if (SUCCEEDED(link->GetIDList(&target)) && target) {
        original = shell::ParsingName(target);
        CoTaskMemFree(target);
    }
    return !original.empty();
}

bool IsDeskFramesLink(const std::wstring& path) {
    std::wstring original;
    return ReadDeskFramesLink(path, original);
}

bool DeleteFileNow(const std::wstring& path) {
    if (!DeleteFileW(path.c_str())) return GetLastError() == ERROR_FILE_NOT_FOUND;
    SHChangeNotify(SHCNE_DELETE, SHCNF_PATHW | SHCNF_FLUSHNOWAIT, path.c_str(), nullptr);
    return true;
}

// ---- system icons ----------------------------------------------------------------------------------------
std::wstring ClsidOf(const std::wstring& name) {
    // "::{20D04FE0-3AEA-1069-A2D8-08002B30309D}" - directly on the desktop (no "\")
    if (name.size() == 40 && name[0] == L':' && name[1] == L':' && name[2] == L'{' && name.back() == L'}') {
        CLSID id{};
        if (SUCCEEDED(CLSIDFromString(name.c_str() + 2, &id))) return name.substr(2);
    }
    return std::wstring();
}

std::vector<std::wstring> HiddenSystemIcons() {
    std::vector<std::wstring> out;
    for (auto& e : ReadHidden()) out.push_back(std::move(e.clsid));
    return out;
}

bool SystemIconHiddenByWindows(const std::wstring& clsid) {
    DWORD v = 0;
    return ReadHideValue(kHideKeyNew, clsid, v) && v != 0;
}

bool HideSystemIcon(const std::wstring& clsid) {
    if (clsid.empty()) return false;
    std::vector<HiddenEntry> ours = ReadHidden();
    const bool listed = std::any_of(ours.begin(), ours.end(), [&](const HiddenEntry& e) { return _wcsicmp(e.clsid.c_str(), clsid.c_str()) == 0; });
    if (!listed && SystemIconHiddenByWindows(clsid)) return true;   // hidden by the user: not ours to show again later
    if (!listed) {
        // Noted first - with the values it had, so it can be put back exactly as it was.
        ours.push_back(HiddenEntry{clsid, HideValueText(kHideKeyNew, clsid), HideValueText(kHideKeyClassic, clsid)});
        if (!WriteHidden(ours)) return false;
    }
    const bool ok = WriteHideValue(kHideKeyNew, clsid, 1) && WriteHideValue(kHideKeyClassic, clsid, 1);
    Log(L"files: system icon %s hidden (%d)", clsid.c_str(), ok ? 1 : 0);
    return ok;
}

bool ShowSystemIcon(const std::wstring& clsid) {
    std::vector<HiddenEntry> ours = ReadHidden();
    const auto it = std::find_if(ours.begin(), ours.end(), [&](const HiddenEntry& e) { return _wcsicmp(e.clsid.c_str(), clsid.c_str()) == 0; });
    if (it == ours.end()) return false;   // not hidden by DeskFrames
    // Back to what it was before (This PC shown on purpose: 0; the Recycle Bin: usually no value at all).
    const bool ok = RestoreHideValue(kHideKeyNew, clsid, it->prevNew) && RestoreHideValue(kHideKeyClassic, clsid, it->prevClassic);
    if (ok) {
        ours.erase(it);
        WriteHidden(ours);
    }
    Log(L"files: system icon %s shown again (%d)", clsid.c_str(), ok ? 1 : 0);
    return ok;
}

void NotifyDesktopIconsChanged() {
    // What the desktop needs to read the setting again (measured: the icon goes or comes back within ~250 ms,
    // without a refresh of the desktop).
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST | SHCNF_FLUSHNOWAIT, nullptr, nullptr);
}

} // namespace fileops
