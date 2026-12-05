#include "shell.h"
#include <process.h>

namespace shell {

PidlPtr ParseName(const std::wstring& name) {
    if (name.empty()) return nullptr;
    LPITEMIDLIST pidl = nullptr;
    if (FAILED(SHParseDisplayName(name.c_str(), nullptr, &pidl, 0, nullptr))) return nullptr;
    return PidlPtr(pidl);
}

bool WriteLibrary(const std::wstring& file, const std::vector<std::wstring>& folders) {
    const size_t slash = file.find_last_of(L"\\/");
    if (folders.empty() || slash == std::wstring::npos) return false;
    ComPtr<IShellLibrary> lib;
    if (FAILED(CoCreateInstance(CLSID_ShellLibrary, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&lib)))) return false;
    int added = 0;
    for (const auto& f : folders) {
        ComPtr<IShellItem> item;
        HRESULT hr = SHCreateItemFromParsingName(f.c_str(), nullptr, IID_PPV_ARGS(&item));
        if (SUCCEEDED(hr)) hr = lib->AddFolder(item.Get());
        if (FAILED(hr)) {
            Log(L"library: \"%s\" not added (0x%08lx)", f.c_str(), (unsigned long)hr);
            continue;
        }
        if (++added == 1) lib->SetDefaultSaveFolder(DSFT_DETECT, item.Get());   // (new items and drops)
    }
    if (!added) return false;
    const std::wstring dir = file.substr(0, slash);
    std::wstring name = file.substr(slash + 1);
    constexpr wchar_t ext[] = L".library-ms";
    if (name.size() > wcslen(ext) && _wcsicmp(name.c_str() + name.size() - wcslen(ext), ext) == 0) name.resize(name.size() - wcslen(ext));
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    ComPtr<IShellItem> where, saved;
    HRESULT hr = SHCreateItemFromParsingName(dir.c_str(), nullptr, IID_PPV_ARGS(&where));
    if (SUCCEEDED(hr)) hr = lib->Save(where.Get(), name.c_str(), LSF_OVERRIDEEXISTING, &saved);
    if (FAILED(hr)) Log(L"library: \"%s\" not saved (0x%08lx)", file.c_str(), (unsigned long)hr);
    return SUCCEEDED(hr);
}

std::wstring NameOf(LPCITEMIDLIST abs, SIGDN sigdn) {
    PWSTR psz = nullptr;
    std::wstring s;
    if (abs && SUCCEEDED(SHGetNameFromIDList(abs, sigdn, &psz)) && psz) s = psz;
    CoTaskMemFree(psz);
    return s;
}

std::wstring NameOf(IShellFolder* folder, LPCITEMIDLIST child, SHGDNF flags) {
    STRRET sr{};
    std::wstring s;
    if (SUCCEEDED(folder->GetDisplayNameOf(child, flags, &sr))) {
        PWSTR psz = nullptr;
        if (SUCCEEDED(StrRetToStrW(&sr, child, &psz)) && psz) s = psz;
        CoTaskMemFree(psz);
    }
    return s;
}

HRESULT BindFolder(LPCITEMIDLIST abs, ComPtr<IShellFolder>& out) {
    out.Reset();
    if (!abs) return E_INVALIDARG;
    if (ILIsEmpty(abs)) return SHGetDesktopFolder(&out);
    return SHBindToObject(nullptr, abs, nullptr, IID_PPV_ARGS(&out));
}

HRESULT Enumerate(LPCITEMIDLIST folder, bool showHidden, bool fullNames, std::vector<ItemInfo>& out) {
    out.clear();
    ComPtr<IShellFolder> sf;
    HRESULT hr = BindFolder(folder, sf);
    if (FAILED(hr)) return hr;
    ComPtr<IShellFolder2> sf2;
    sf.As(&sf2);

    SHCONTF flags = SHCONTF_FOLDERS | SHCONTF_NONFOLDERS;
    if (showHidden) flags |= SHCONTF_INCLUDEHIDDEN;
    ComPtr<IEnumIDList> en;
    hr = sf->EnumObjects(nullptr, flags, &en);
    if (FAILED(hr)) return hr;
    if (hr != S_OK || !en) return S_OK;   // S_FALSE: nothing to enumerate

    LPITEMIDLIST pidl = nullptr;
    ULONG fetched = 0;
    while (en->Next(1, &pidl, &fetched) == S_OK && pidl) {
        ItemInfo it;
        it.child.reset(pidl);
        LPCITEMIDLIST c = pidl;
        SFGAOF a = SFGAO_FOLDER | SFGAO_STREAM | SFGAO_LINK | SFGAO_HIDDEN | SFGAO_GHOSTED | SFGAO_FILESYSTEM |
                   SFGAO_DROPTARGET | SFGAO_CANRENAME | SFGAO_CANCOPY | SFGAO_CANMOVE | SFGAO_CANLINK | SFGAO_CANDELETE;
        if (SUCCEEDED(sf->GetAttributesOf(1, &c, &a))) it.attrs = a;
        it.name = NameOf(sf.Get(), c, SHGDN_INFOLDER | SHGDN_NORMAL);
        it.key = NameOf(sf.Get(), c, SHGDN_INFOLDER | SHGDN_FORPARSING);
        if (it.key.empty()) it.key = it.name;
        if (fullNames) it.full = NameOf(sf.Get(), c, SHGDN_FORPARSING);

        WIN32_FIND_DATAW fd{};
        if (SUCCEEDED(SHGetDataFromIDListW(sf.Get(), c, SHGDFIL_FINDDATA, &fd, sizeof(fd)))) {
            it.mtime = fd.ftLastWriteTime;
            it.ctime = fd.ftCreationTime;
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                it.size = ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
                it.hasSize = true;
            }
        }
        if (sf2) {
            VARIANT v;
            VariantInit(&v);
            if (SUCCEEDED(sf2->GetDetailsEx(c, &PKEY_ItemTypeText, &v))) {
                if (v.vt == VT_BSTR && v.bstrVal) it.type = v.bstrVal;
                VariantClear(&v);
            }
        }
        out.push_back(std::move(it));
        pidl = nullptr;
    }
    return S_OK;
}

// Shortcut-arrow overlay from the system image list, cached per pixel size.
static const Image* LinkOverlay(int size) {
    static std::mutex lock;
    static std::unordered_map<int, std::unique_ptr<Image>> cache;
    std::lock_guard<std::mutex> g(lock);
    auto it = cache.find(size);
    if (it != cache.end()) return it->second.get();

    std::unique_ptr<Image> img;
    // SHGetIconOverlayIndex returns an *overlay* index (1..15); map it to an image index first.
    const int overlay = SHGetIconOverlayIndexW(nullptr, IDO_SHGIOI_LINK);
    if (overlay > 0) {
        const int shil = size <= 16 ? SHIL_SMALL : size <= 32 ? SHIL_LARGE : size <= 48 ? SHIL_EXTRALARGE : SHIL_JUMBO;
        ComPtr<IImageList> il;
        int idx = -1;
        if (SUCCEEDED(SHGetImageList(shil, IID_PPV_ARGS(&il))) && SUCCEEDED(il->GetOverlayImage(overlay, &idx)) && idx >= 0) {
            HICON hi = nullptr;
            if (SUCCEEDED(il->GetIcon(idx, ILD_TRANSPARENT, &hi)) && hi) {
                Image raw;
                if (ImageFromHICON(hi, raw))
                    img = std::make_unique<Image>((raw.w == size && raw.h == size) ? raw : ResizeImage(raw, size, size));
                DestroyIcon(hi);
            }
        }
    }
    const Image* p = img.get();
    cache[size] = std::move(img);
    return p;
}

bool LoadItemImage(LPCITEMIDLIST abs, int size, bool thumbnails, bool linkOverlay, Image& out) {
    ComPtr<IShellItemImageFactory> factory;
    if (FAILED(SHCreateItemFromIDList(abs, IID_PPV_ARGS(&factory)))) return false;
    HBITMAP hbm = nullptr;
    const SIZE sz{size, size};
    HRESULT hr = factory->GetImage(sz, (SIIGBF)(SIIGBF_RESIZETOFIT | (thumbnails ? 0 : SIIGBF_ICONONLY)), &hbm);
    if ((FAILED(hr) || !hbm) && thumbnails)
        hr = factory->GetImage(sz, (SIIGBF)(SIIGBF_RESIZETOFIT | SIIGBF_ICONONLY), &hbm);
    if (FAILED(hr) || !hbm) return false;
    Image raw;
    const bool ok = ImageFromHBITMAP(hbm, raw);
    DeleteObject(hbm);
    if (!ok) return false;
    out = FitImageSquare(raw, size);
    if (linkOverlay) {
        if (const Image* ov = LinkOverlay(size)) CompositeOver(out, *ov, 0, 0);
    }
    return true;
}

const wchar_t kRecycleBinIconKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\CLSID\\{645FF040-5081-101B-9F08-00AA002F954E}\\DefaultIcon";

bool IsRecycleBin(LPCITEMIDLIST abs) {
    return abs && _wcsicmp(ParsingName(abs).c_str(), L"::{645FF040-5081-101B-9F08-00AA002F954E}") == 0;
}

bool ShowsRecycleBin(LPCITEMIDLIST abs) {
    if (!abs) return false;
    if (IsRecycleBin(abs)) return true;
    ComPtr<IShellFolder> parent;
    LPCITEMIDLIST last = nullptr;
    if (FAILED(SHBindToParent(abs, IID_PPV_ARGS(&parent), &last))) return false;
    SFGAOF a = SFGAO_LINK;
    if (FAILED(parent->GetAttributesOf(1, &last, &a)) || !(a & SFGAO_LINK)) return false;
    ComPtr<IShellLinkW> link;   // (a shortcut: where it points - .url and other links have no IShellLink)
    if (FAILED(parent->GetUIObjectOf(nullptr, 1, &last, IID_IShellLinkW, nullptr, reinterpret_cast<void**>(link.GetAddressOf()))))
        return false;
    LPITEMIDLIST target = nullptr;
    if (FAILED(link->GetIDList(&target)) || !target) return false;
    PidlPtr t(target);
    return IsRecycleBin(t.get());
}

std::wstring RecycleBinIconValue() {
    wchar_t buf[MAX_PATH * 2] = {};
    DWORD cb = sizeof(buf) - sizeof(wchar_t);
    if (RegGetValueW(HKEY_CURRENT_USER, kRecycleBinIconKey, nullptr, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, nullptr, buf, &cb) !=
        ERROR_SUCCESS)
        return std::wstring();
    return buf;
}

PidlPtr LinkTarget(IShellFolder* parent, LPCITEMIDLIST child, HWND hwnd, SFGAOF& attrs) {
    attrs = 0;
    if (!parent || !child) return nullptr;
    ComPtr<IShellLinkW> link;
    LPCITEMIDLIST c = child;
    if (FAILED(parent->GetUIObjectOf(hwnd, 1, &c, IID_IShellLinkW, nullptr, reinterpret_cast<void**>(link.GetAddressOf()))))
        return nullptr;
    LPITEMIDLIST target = nullptr;
    if (FAILED(link->GetIDList(&target)) || !target) return nullptr;
    PidlPtr t(target);
    ComPtr<IShellFolder> tp;
    LPCITEMIDLIST last = nullptr;
    if (FAILED(SHBindToParent(target, IID_PPV_ARGS(&tp), &last))) return nullptr;
    SFGAOF a = SFGAO_FOLDER | SFGAO_STREAM | SFGAO_FILESYSTEM;
    if (FAILED(tp->GetAttributesOf(1, &last, &a))) return nullptr;
    attrs = a;
    return t;
}

namespace {

struct OpenRequest {
    PidlPtr folder;
    std::vector<PidlPtr> select;
};

unsigned __stdcall OpenFolderThread(void* param) {
    std::unique_ptr<OpenRequest> req(static_cast<OpenRequest*>(param));
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (!req->select.empty()) {
        std::vector<LPCITEMIDLIST> children;
        for (const auto& p : req->select) children.push_back(p.get());
        SHOpenFolderAndSelectItems(req->folder.get(), (UINT)children.size(), children.data(), 0);
    } else {
        SHELLEXECUTEINFOW sei{};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_IDLIST | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;   // (the thread ends right after)
        sei.lpIDList = req->folder.get();
        sei.nShow = SW_SHOWNORMAL;
        ShellExecuteExW(&sei);   // the default verb: what a double-click on the desktop does
    }
    req.reset();
    if (SUCCEEDED(init)) CoUninitialize();
    return 0;
}

std::function<void(const std::wstring&, size_t)> g_openHook;

} // namespace

void SetOpenFolderHookForTests(std::function<void(const std::wstring& folder, size_t selected)> hook) { g_openHook = std::move(hook); }

bool OpenFolderWindow(LPCITEMIDLIST folder, const std::vector<LPCITEMIDLIST>& select) {
    if (g_openHook) {
        if (!folder) return false;
        g_openHook(ParsingName(folder), select.size());
        return true;
    }
    auto req = std::make_unique<OpenRequest>();
    req->folder = ClonePidl(folder);
    if (!req->folder) return false;
    for (LPCITEMIDLIST c : select) {
        if (PidlPtr p = ClonePidl(c)) req->select.push_back(std::move(p));
        else return false;
    }
    const uintptr_t h = _beginthreadex(nullptr, 0, &OpenFolderThread, req.get(), 0, nullptr);
    if (!h) return false;
    req.release();   // the thread owns it now
    CloseHandle(reinterpret_cast<HANDLE>(h));
    return true;
}

PidlPtr DesktopRoot() {
    // The empty item id list (a lone 16-bit terminator) is the namespace root.
    PidlPtr p(static_cast<LPITEMIDLIST>(CoTaskMemAlloc(sizeof(USHORT))));
    if (p) p->mkid.cb = 0;
    return p;
}

std::wstring FoldKey(const std::wstring& s) {
    if (s.empty()) return s;
    std::wstring out(s.size(), L'\0');
    const int n = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, s.c_str(), (int)s.size(), out.data(),
                                (int)out.size(), nullptr, nullptr, 0);
    if (n <= 0) return s;
    out.resize((size_t)n);
    return out;
}

static bool SameDir(const std::wstring& path, size_t dirLen, const std::wstring& dir) {
    return !dir.empty() && dirLen == dir.size() &&
           CompareStringOrdinal(path.c_str(), (int)dirLen, dir.c_str(), (int)dir.size(), TRUE) == CSTR_EQUAL;
}

bool IsDesktopItem(const std::wstring& name) {
    if (name.size() > 3 && name[0] == L':' && name[1] == L':')
        return name.find(L'\\') == std::wstring::npos;   // "::{CLSID}" directly on the desktop
    const size_t slash = name.find_last_of(L'\\');
    if (slash == std::wstring::npos || slash == 0 || slash + 1 >= name.size()) return false;
    std::wstring user = KnownFolderPath(FOLDERID_Desktop), pub = KnownFolderPath(FOLDERID_PublicDesktop);
    while (!user.empty() && user.back() == L'\\') user.pop_back();
    while (!pub.empty() && pub.back() == L'\\') pub.pop_back();
    return SameDir(name, slash, user) || SameDir(name, slash, pub);
}

// Size of an item id list that must lie completely inside [base, base + total); 0 if it does not.
static size_t PidlSizeWithin(const BYTE* base, size_t total, size_t offset) {
    size_t pos = offset;
    for (int guard = 0; guard < 512; ++guard) {
        if (pos + sizeof(USHORT) > total) return 0;
        USHORT cb = 0;
        memcpy(&cb, base + pos, sizeof(cb));
        if (cb == 0) return pos + sizeof(USHORT) - offset;
        if (cb < sizeof(USHORT)) return 0;
        pos += cb;
    }
    return 0;
}

std::vector<std::wstring> ItemNamesFromData(IDataObject* data) {
    std::vector<std::wstring> names;
    if (!data) return names;
    FORMATETC fe{(CLIPFORMAT)RegisterClipboardFormatW(CFSTR_SHELLIDLIST), nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM sm{};
    if (FAILED(data->GetData(&fe, &sm))) return names;
    if (sm.tymed == TYMED_HGLOBAL && sm.hGlobal) {
        const size_t total = GlobalSize(sm.hGlobal);
        if (const BYTE* base = static_cast<const BYTE*>(GlobalLock(sm.hGlobal))) {
            const CIDA* cida = reinterpret_cast<const CIDA*>(base);
            if (total >= sizeof(UINT) * 2 && cida->cidl > 0 && cida->cidl < 100000 &&
                total >= sizeof(UINT) * (2 + (size_t)cida->cidl)) {
                const size_t parentSize = PidlSizeWithin(base, total, cida->aoffset[0]);
                LPCITEMIDLIST parent = reinterpret_cast<LPCITEMIDLIST>(base + cida->aoffset[0]);
                for (UINT i = 1; parentSize && i <= cida->cidl; ++i) {
                    if (!PidlSizeWithin(base, total, cida->aoffset[i])) { names.clear(); break; }
                    PidlPtr abs(ILCombine(parent, reinterpret_cast<LPCITEMIDLIST>(base + cida->aoffset[i])));
                    std::wstring n = abs ? ParsingName(abs.get()) : std::wstring();
                    if (n.empty()) { names.clear(); break; }
                    names.push_back(std::move(n));
                }
            }
            GlobalUnlock(sm.hGlobal);
        }
    }
    ReleaseStgMedium(&sm);
    return names;
}

std::vector<std::wstring> FilePathsFromData(IDataObject* data) {
    std::vector<std::wstring> paths;
    if (!data) return paths;
    FORMATETC fe{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    STGMEDIUM sm{};
    if (FAILED(data->GetData(&fe, &sm))) return paths;
    if (sm.tymed == TYMED_HGLOBAL && sm.hGlobal) {
        HDROP drop = static_cast<HDROP>(sm.hGlobal);   // the HGLOBAL itself is the HDROP
        const UINT n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < n && i < 100000; ++i) {
            const UINT len = DragQueryFileW(drop, i, nullptr, 0);
            std::wstring p((size_t)len + 1, L'\0');
            DragQueryFileW(drop, i, p.data(), len + 1);
            p.resize(len);
            if (!p.empty()) paths.push_back(std::move(p));
        }
    }
    ReleaseStgMedium(&sm);
    return paths;
}

std::wstring InfoTip(LPCITEMIDLIST abs) {
    ComPtr<IShellFolder> parent;
    LPCITEMIDLIST last = nullptr;
    if (FAILED(SHBindToParent(abs, IID_PPV_ARGS(&parent), &last))) return std::wstring();
    ComPtr<IQueryInfo> qi;
    if (FAILED(parent->GetUIObjectOf(nullptr, 1, &last, IID_IQueryInfo, nullptr, reinterpret_cast<void**>(qi.GetAddressOf()))))
        return std::wstring();
    PWSTR tip = nullptr;
    std::wstring s;
    if (SUCCEEDED(qi->GetInfoTip(QITIPF_DEFAULT, &tip)) && tip) s = tip;
    CoTaskMemFree(tip);
    return s;
}

} // namespace shell
