#include "desktopicons.h"
#include "desktop.h"
#include "shell.h"

namespace deskicons {
namespace {

// The desktop's own IFolderView (Raymond Chen, "Manipulating the positions of desktop icons").
HRESULT GetDesktopView(ComPtr<IFolderView>& view) {
    ComPtr<IShellWindows> windows;
    HRESULT hr = CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&windows));
    if (FAILED(hr)) return hr;
    VARIANT loc;
    VariantInit(&loc);
    loc.vt = VT_I4;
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
    ComPtr<IShellView> sv;
    if (FAILED(hr = browser->QueryActiveShellView(&sv))) return hr;
    return sv.As(&view);
}

struct Icon {
    PidlPtr pidl;
    POINT pos{};
    std::wstring name;   // in-folder parsing name (layout files)
    std::wstring full;   // full parsing name
    std::wstring key;    // folded full parsing name (desktop item frames)
};

struct MonInfo {
    RECT work;
    bool primary;
};

BOOL CALLBACK MonitorProc(HMONITOR mon, HDC, LPRECT, LPARAM lp) {
    MONITORINFO mi{sizeof(mi)};
    if (GetMonitorInfoW(mon, &mi))
        reinterpret_cast<std::vector<MonInfo>*>(lp)->push_back(MonInfo{mi.rcWork, (mi.dwFlags & MONITORINFOF_PRIMARY) != 0});
    return TRUE;
}

int ModeOf(const std::vector<int>& v, int def) {
    std::unordered_map<int, int> counts;
    int best = def, bestN = 0;
    for (int x : v) {
        const int n = ++counts[x];
        if (n > bestN) { bestN = n; best = x; }
    }
    return best;
}

// Everything one operation needs, read once (under the icon lock).
struct Desk {
    ComPtr<IFolderView> view;
    std::vector<Icon> icons;
    HWND listView = nullptr;
    POINT origin{};          // screen position of the list view's client origin (icons use client coordinates)
    SIZE client{};           // list view client size (the whole virtual screen)
    int sx = 0, sy = 0;      // grid pitch
    int ox = 0, oy = 0;      // grid offset
    int primary = 0;         // index of the primary monitor in `work`
    std::vector<RECT> work;  // monitor work areas, client coordinates

    RECT ToClient(RECT r) const { OffsetRect(&r, -origin.x, -origin.y); return r; }
    // Parked = right of the visible desktop. Explorer itself never puts an icon there.
    bool Parked(POINT p) const { return client.cx > 0 && p.x >= client.cx; }
    POINT CellOf(POINT p) const {
        return POINT{(int)std::floor((double)(p.x - ox) / sx + 0.5), (int)std::floor((double)(p.y - oy) / sy + 0.5)};
    }
};

bool LoadDesk(Desk& d, bool needGrid) {
    if (FAILED(GetDesktopView(d.view))) return false;
    // Names are read with our own desktop folder: same namespace and item ids, no cross-process calls.
    ComPtr<IShellFolder> desktop;
    if (FAILED(SHGetDesktopFolder(&desktop))) return false;
    ComPtr<IEnumIDList> en;
    if (FAILED(d.view->Items(SVGIO_ALLVIEW, IID_PPV_ARGS(&en))) || !en) {
        // An empty desktop (everything is in frames) has no list of items: that is no error.
        int count = -1;
        if (FAILED(d.view->ItemCount(SVGIO_ALLVIEW, &count)) || count != 0) return false;
        en.Reset();
    }
    LPITEMIDLIST pidl = nullptr;
    while (en && en->Next(1, &pidl, nullptr) == S_OK && pidl) {
        Icon ic;
        ic.pidl.reset(pidl);
        pidl = nullptr;
        if (FAILED(d.view->GetItemPosition(ic.pidl.get(), &ic.pos))) continue;
        ic.name = shell::NameOf(desktop.Get(), ic.pidl.get(), SHGDN_INFOLDER | SHGDN_FORPARSING);
        ic.full = shell::NameOf(desktop.Get(), ic.pidl.get(), SHGDN_FORPARSING);
        ic.key = shell::FoldKey(ic.full);
        d.icons.push_back(std::move(ic));
    }
    const DesktopWindows dw = FindDesktopWindows();
    d.listView = dw.listView;
    if (HWND ref = dw.listView ? dw.listView : dw.defView) {
        ClientToScreen(ref, &d.origin);
        RECT rc{};
        GetClientRect(ref, &rc);
        d.client = SIZE{rc.right, rc.bottom};
    }
    POINT spacing{};
    if (FAILED(d.view->GetSpacing(&spacing)) || spacing.x < 16 || spacing.y < 16) {
        if (needGrid && !d.icons.empty()) return false;
        spacing = POINT{76, 100};
    }
    d.sx = spacing.x;
    d.sy = spacing.y;
    // Grid pitch from the view, grid offset from where the visible icons actually are.
    std::vector<int> xs, ys;
    for (const auto& ic : d.icons) {
        if (d.Parked(ic.pos)) continue;
        xs.push_back(((ic.pos.x % d.sx) + d.sx) % d.sx);
        ys.push_back(((ic.pos.y % d.sy) + d.sy) % d.sy);
    }
    d.ox = ModeOf(xs, 0);
    d.oy = ModeOf(ys, 0);
    std::vector<MonInfo> mons;
    EnumDisplayMonitors(nullptr, nullptr, &MonitorProc, reinterpret_cast<LPARAM>(&mons));
    for (const MonInfo& m : mons) {
        if (m.primary) d.primary = (int)d.work.size();
        d.work.push_back(d.ToClient(m.work));
    }
    return true;
}

std::mutex g_iconLock;   // serializes icon operations across worker threads
std::vector<PidlPtr> g_held;   // item ids of the held icons found by the last Sync (under g_iconLock)

// The icons DeskFrames itself parked (folded keys, under g_iconLock). Only these ever come back by
// themselves: other programs park icons the same way (Stardock Fences hides the icons of its fences
// off-screen too) and must be left alone. Kept in a file, so icons parked by a run that crashed are
// brought back by the next one.
std::wstring g_oursFile;
KeySet g_ours;
bool g_oursLoaded = false;

void LoadOurs() {
    if (g_oursLoaded) return;
    g_oursLoaded = true;
    g_ours.clear();
    if (g_oursFile.empty()) return;
    HANDLE h = CreateFileW(g_oursFile.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    std::string bytes;
    LARGE_INTEGER size{};
    if (GetFileSizeEx(h, &size) && size.QuadPart > 0 && size.QuadPart < (8 << 20)) {
        bytes.resize((size_t)size.QuadPart);
        DWORD read = 0;
        if (!ReadFile(h, bytes.data(), (DWORD)bytes.size(), &read, nullptr)) read = 0;
        bytes.resize(read);
    }
    CloseHandle(h);
    size_t pos = 0;
    while (pos < bytes.size()) {
        size_t eol = bytes.find('\n', pos);
        if (eol == std::string::npos) eol = bytes.size();
        std::string line = bytes.substr(pos, eol - pos);
        pos = eol + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.empty() || line[0] == ';') continue;
        const int n = MultiByteToWideChar(CP_UTF8, 0, line.data(), (int)line.size(), nullptr, 0);
        std::wstring key((size_t)std::max(0, n), L'\0');
        if (n > 0) MultiByteToWideChar(CP_UTF8, 0, line.data(), (int)line.size(), key.data(), n);
        if (!key.empty()) g_ours.insert(key);
    }
}

void SaveOurs() {
    if (g_oursFile.empty()) return;
    if (g_ours.empty()) {
        DeleteFileW(g_oursFile.c_str());
        return;
    }
    std::string out = "; Desktop icons that DeskFrames has hidden (moved off-screen) - written automatically\r\n";
    for (const auto& k : g_ours) {
        const int n = WideCharToMultiByte(CP_UTF8, 0, k.data(), (int)k.size(), nullptr, 0, nullptr, nullptr);
        std::string s((size_t)std::max(0, n), '\0');
        if (n > 0) WideCharToMultiByte(CP_UTF8, 0, k.data(), (int)k.size(), s.data(), n, nullptr, nullptr);
        out += s + "\r\n";
    }
    const std::wstring tmp = g_oursFile + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    const BOOL ok = WriteFile(h, out.data(), (DWORD)out.size(), &written, nullptr) && written == out.size();
    FlushFileBuffers(h);
    CloseHandle(h);
    if (!ok || !MoveFileExW(tmp.c_str(), g_oursFile.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) DeleteFileW(tmp.c_str());
}

// Icons that were just put back on the desktop. Explorer may re-apply its own (older) positions once
// more right after a desktop change; for a few seconds Sync puts these icons back where they were placed.
struct Placed {
    PidlPtr pidl;
    std::wstring key;
    POINT pt;
    ULONGLONG until;
};
std::vector<Placed> g_placed;   // under g_iconLock
constexpr ULONGLONG kPlacedGuardMs = 3000;

void PurgePlaced() {
    const ULONGLONG now = GetTickCount64();
    g_placed.erase(std::remove_if(g_placed.begin(), g_placed.end(), [now](const Placed& p) { return now >= p.until; }),
                   g_placed.end());
}

inline int64_t CellKey(int c, int r) { return ((int64_t)c << 32) ^ (uint32_t)r; }

std::string PidlBytes(LPCITEMIDLIST p) {
    return p ? std::string(reinterpret_cast<const char*>(p), ILGetSize(p)) : std::string();
}

// A free spot on the desktop: a grid cell that fits a work area and is not under an obstacle.
struct Cand {
    int c, r, mon;
    POINT pt;
};

struct Grid {
    const Desk& d;
    std::vector<RECT> obstacles, avoid;   // client coordinates
    int inset;
    Grid(const Desk& desk, const std::vector<RECT>& framesScreen, const std::vector<RECT>& avoidScreen)
        : d(desk), inset(std::min(desk.sx, desk.sy) / 6) {   // ignore rects that only graze a cell's margin
        for (const RECT& r : framesScreen) obstacles.push_back(d.ToClient(r));
        for (const RECT& r : avoidScreen) avoid.push_back(d.ToClient(r));
    }
    bool Hits(const RECT& cell, const std::vector<RECT>& rects) const {
        RECT core = cell;
        InflateRect(&core, -inset, -inset);
        for (const RECT& o : rects) {
            RECT t;
            if (IntersectRect(&t, &core, &o)) return true;
        }
        return false;
    }
    bool Blocked(POINT pos) const { return Hits(RECT{pos.x, pos.y, pos.x + d.sx, pos.y + d.sy}, obstacles); }
    std::vector<Cand> FreeCells() const {
        std::vector<Cand> cands;
        for (size_t m = 0; m < d.work.size(); ++m) {
            const RECT& w = d.work[m];
            const int c0 = (int)std::ceil((double)(w.left - d.ox) / d.sx), c1 = (int)std::floor((double)(w.right - d.ox - d.sx) / d.sx);
            const int r0 = (int)std::ceil((double)(w.top - d.oy) / d.sy), r1 = (int)std::floor((double)(w.bottom - d.oy - d.sy) / d.sy);
            for (int c = c0; c <= c1; ++c)
                for (int r = r0; r <= r1; ++r) {
                    const POINT pt{d.ox + c * d.sx, d.oy + r * d.sy};
                    const RECT cell{pt.x, pt.y, pt.x + d.sx, pt.y + d.sy};
                    if (!Hits(cell, obstacles) && !Hits(cell, avoid)) cands.push_back(Cand{c, r, (int)m, pt});
                }
        }
        return cands;
    }
    int MonitorOf(POINT p) const {
        for (size_t i = 0; i < d.work.size(); ++i)
            if (PtInRect(&d.work[i], p)) return (int)i;
        return -1;
    }
};

// Where parked icons go: grid slots right of the visible desktop. LVM_SETITEMPOSITION packs the
// coordinates into 16 bits, so every slot stays below 32767.
struct Parking {
    int x0 = 0, cols = 0, rows = 1;
    explicit Parking(const Desk& d) {
        const int start = (int)d.client.cx + 2 * d.sx;
        x0 = d.ox + (int)std::ceil((double)(start - d.ox) / d.sx) * d.sx;
        cols = std::max(0, (32000 - d.sx - x0) / d.sx + 1);
        rows = std::max(1, (int)(d.client.cy - d.sy) / d.sy + 1);
    }
    int64_t SlotOf(const Desk& d, POINT p) const {
        return CellKey((int)std::lround((double)(p.x - x0) / d.sx), (int)std::lround((double)(p.y - d.oy) / d.sy));
    }
    POINT Pos(const Desk& d, int c, int r) const { return POINT{x0 + c * d.sx, d.oy + r * d.sy}; }
};

// Icons can only be placed freely while "Auto arrange icons" is off.
bool AllowFreePlacement(const Desk& d) {
    ComPtr<IFolderView2> view2;
    if (SUCCEEDED(d.view.As(&view2))) {
        DWORD flags = 0;
        if (SUCCEEDED(view2->GetCurrentFolderFlags(&flags)) && (flags & FWF_AUTOARRANGE))
            view2->SetCurrentFolderFlags(FWF_AUTOARRANGE, 0);
    }
    if (d.listView && (GetWindowLongPtrW(d.listView, GWL_STYLE) & LVS_AUTOARRANGE)) {
        Log(L"icons: the desktop is still auto-arranged - not moving icons this time");
        return false;
    }
    return true;
}

// Moves icons (positions in list view coordinates) with LVM_SETITEMPOSITION on the desktop list
// view; the view's item indexes are the list view's indexes. The documented
// IFolderView::SelectAndPositionItems is NOT used while the list view exists: on Windows 10 it
// answers S_OK and does nothing (verified again in round 3). It is only a fallback when there is no
// list view. Returns the number of icons that ended up at their target, or -1 on error.
int Move(const Desk& d, const std::vector<LPCITEMIDLIST>& pidls, const std::vector<POINT>& pts) {
    if (pidls.empty()) return 0;
    IFolderView* view = d.view.Get();
    auto landed = [&](size_t i) {
        POINT now{};
        return SUCCEEDED(view->GetItemPosition(pidls[i], &now)) && now.x == pts[i].x && now.y == pts[i].y;
    };
    const HWND lv = d.listView;
    int count = 0;
    if (!lv || FAILED(view->ItemCount(SVGIO_ALLVIEW, &count))) {
        view->SelectAndPositionItems((UINT)pidls.size(), const_cast<LPCITEMIDLIST*>(pidls.data()),
                                     const_cast<POINT*>(pts.data()), SVSI_POSITIONITEM);
        Log(L"icons: no desktop list view - asked the shell to move %zu icon(s)", pidls.size());
        return (int)pidls.size();
    }
    std::unordered_map<std::string, size_t> wanted;   // pidl bytes -> index into pidls/pts
    for (size_t i = 0; i < pidls.size(); ++i) wanted.emplace(PidlBytes(pidls[i]), i);
    size_t sent = 0;
    for (int k = 0; k < count && sent < wanted.size(); ++k) {
        LPITEMIDLIST p = nullptr;
        if (FAILED(view->Item(k, &p)) || !p) continue;
        auto it = wanted.find(PidlBytes(p));
        CoTaskMemFree(p);
        if (it == wanted.end()) continue;
        const POINT& pt = pts[it->second];
        DWORD_PTR result = 0;
        SendMessageTimeoutW(lv, LVM_SETITEMPOSITION, (WPARAM)k, MAKELPARAM(pt.x, pt.y), SMTO_ABORTIFHUNG, 2000, &result);
        ++sent;
    }
    int ok = 0;
    for (size_t i = 0; i < pidls.size(); ++i)
        if (landed(i)) ++ok;
    Log(L"icons: moved %d of %zu", ok, pidls.size());
    return ok;
}

int WriteLayout(const Desk& d, const std::wstring& file) {
    std::wstring text = L"; DeskFrames desktop icon layout: x<TAB>y<TAB>name (list view coordinates)\r\n";
    for (const auto& ic : d.icons) {
        if (ic.name.empty()) continue;
        text += std::to_wstring(ic.pos.x) + L"\t" + std::to_wstring(ic.pos.y) + L"\t" + ic.name + L"\r\n";
    }
    const int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0, nullptr, nullptr);
    std::string utf8((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), utf8.data(), n, nullptr, nullptr);
    const size_t slash = file.find_last_of(L"\\/");
    if (slash != std::wstring::npos) SHCreateDirectoryExW(nullptr, file.substr(0, slash).c_str(), nullptr);
    HANDLE h = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return -1;
    DWORD written = 0;
    const bool ok = WriteFile(h, utf8.data(), (DWORD)utf8.size(), &written, nullptr) && written == utf8.size();
    CloseHandle(h);
    return ok ? (int)d.icons.size() : -1;
}

double Dist2(POINT a, POINT b) {
    const double dx = a.x - b.x, dy = a.y - b.y;
    return dx * dx + dy * dy;
}

// Squared distance from a point to a rectangle (0 inside).
double Dist2(POINT p, const RECT& r) {
    const double dx = p.x < r.left ? r.left - p.x : (p.x > r.right ? p.x - r.right : 0);
    const double dy = p.y < r.top ? r.top - p.y : (p.y > r.bottom ? p.y - r.bottom : 0);
    return dx * dx + dy * dy;
}

} // namespace

int SaveLayout(const std::wstring& file) {
    std::lock_guard<std::mutex> guard(g_iconLock);
    Desk d;
    if (!LoadDesk(d, false)) return -1;
    return WriteLayout(d, file);
}

int CountPresent(const std::vector<std::wstring>& keys) {
    if (keys.empty()) return 0;
    std::lock_guard<std::mutex> guard(g_iconLock);
    ComPtr<IFolderView> view;
    ComPtr<IShellFolder> desktop;
    ComPtr<IEnumIDList> en;
    if (FAILED(GetDesktopView(view)) || FAILED(SHGetDesktopFolder(&desktop))) return -1;
    if (FAILED(view->Items(SVGIO_ALLVIEW, IID_PPV_ARGS(&en))) || !en) {
        int count = -1;   // (an empty desktop has no list of items)
        return SUCCEEDED(view->ItemCount(SVGIO_ALLVIEW, &count)) && count == 0 ? 0 : -1;
    }
    KeySet want(keys.begin(), keys.end());
    int n = 0;
    LPITEMIDLIST pidl = nullptr;
    while (!want.empty() && en->Next(1, &pidl, nullptr) == S_OK && pidl) {
        if (want.erase(shell::FoldKey(shell::NameOf(desktop.Get(), pidl, SHGDN_FORPARSING)))) ++n;
        CoTaskMemFree(pidl);
        pidl = nullptr;
    }
    return n;
}

std::vector<std::wstring> ItemsInRect(const RECT& screenRect) {
    std::lock_guard<std::mutex> guard(g_iconLock);
    std::vector<std::wstring> names;
    Desk d;
    if (!LoadDesk(d, false)) return names;
    const RECT r = d.ToClient(screenRect);
    struct Hit { POINT cell; const Icon* ic; };
    std::vector<Hit> hits;
    for (const auto& ic : d.icons) {
        if (ic.full.empty() || d.Parked(ic.pos)) continue;   // parked icons belong to frames already
        const POINT center{ic.pos.x + d.sx / 2, ic.pos.y + d.sy / 2};
        if (PtInRect(&r, center)) hits.push_back(Hit{d.CellOf(ic.pos), &ic});
    }
    // Reading order, the way they appear on the desktop: row by row, left to right.
    std::sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) {
        return a.cell.y != b.cell.y ? a.cell.y < b.cell.y : a.cell.x < b.cell.x;
    });
    for (const Hit& h : hits) names.push_back(h.ic->full);
    return names;
}

int RestoreLayout(const std::wstring& file, const ManagedFn& managed) {
    std::lock_guard<std::mutex> guard(g_iconLock);
    HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return -1;
    LARGE_INTEGER size{};
    GetFileSizeEx(h, &size);
    std::string bytes((size_t)std::min<LONGLONG>(size.QuadPart, 8 << 20), '\0');
    DWORD read = 0;
    if (!bytes.empty() && !ReadFile(h, bytes.data(), (DWORD)bytes.size(), &read, nullptr)) read = 0;
    CloseHandle(h);
    bytes.resize(read);
    const int n = MultiByteToWideChar(CP_UTF8, 0, bytes.data(), (int)bytes.size(), nullptr, 0);
    std::wstring text((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, bytes.data(), (int)bytes.size(), text.data(), n);

    std::unordered_map<std::wstring, POINT> saved;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find(L'\n', pos);
        if (eol == std::wstring::npos) eol = text.size();
        std::wstring line = text.substr(pos, eol - pos);
        pos = eol + 1;
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        if (line.empty() || line[0] == L';') continue;
        const size_t t1 = line.find(L'\t'), t2 = t1 == std::wstring::npos ? t1 : line.find(L'\t', t1 + 1);
        if (t2 == std::wstring::npos) continue;
        POINT p{_wtoi(line.substr(0, t1).c_str()), _wtoi(line.substr(t1 + 1, t2 - t1 - 1).c_str())};
        saved[line.substr(t2 + 1)] = p;
    }
    if (saved.empty()) return 0;

    Desk d;
    if (!LoadDesk(d, false)) return -1;
    const auto held = managed ? managed() : nullptr;
    std::vector<LPCITEMIDLIST> pidls;
    std::vector<POINT> pts;
    for (const auto& ic : d.icons) {
        auto it = saved.find(ic.name);
        if (it == saved.end() || (it->second.x == ic.pos.x && it->second.y == ic.pos.y)) continue;
        if (d.Parked(it->second)) continue;                       // a layout saved while icons were in frames
        if (held && !ic.key.empty() && held->count(ic.key)) continue;   // frames keep their icons
        pidls.push_back(ic.pidl.get());
        pts.push_back(it->second);
    }
    return Move(d, pidls, pts);
}

int Sync(const std::vector<RECT>& frames, const std::vector<RECT>& avoid, bool push, const ManagedFn& managed,
         const std::wstring& snapshotFile) {
    std::lock_guard<std::mutex> guard(g_iconLock);
    Desk d;
    if (!LoadDesk(d, true)) return -1;
    if (d.icons.empty()) return 0;
    const auto held = managed ? managed() : nullptr;   // read under the lock: see App::ManagedSnapshot
    auto isHeld = [&](const Icon& ic) { return held && !ic.key.empty() && held->count(ic.key) > 0; };

    const Grid grid(d, frames, avoid);
    const Parking parking(d);
    PurgePlaced();
    std::unordered_map<std::wstring, POINT> placedAt;
    for (const Placed& p : g_placed) placedAt[p.key] = p.pt;
    std::vector<size_t> toPark, toUnpark, toPush, toReplace;
    std::unordered_set<int64_t> usedCells, usedSlots;
    LoadOurs();
    bool oursChanged = false;
    KeySet present;
    size_t foreign = 0;
    g_held.clear();
    for (size_t i = 0; i < d.icons.size(); ++i) {
        const Icon& ic = d.icons[i];
        const bool parked = d.Parked(ic.pos);
        if (!ic.key.empty()) present.insert(ic.key);
        if (isHeld(ic)) {
            g_held.push_back(ClonePidl(ic.pidl.get()));
            if (parked) {
                usedSlots.insert(parking.SlotOf(d, ic.pos));
                if (!ic.key.empty() && g_ours.insert(ic.key).second) oursChanged = true;   // a frame has it: ours
            } else {
                toPark.push_back(i);
            }
            continue;
        }
        const bool ours = !ic.key.empty() && g_ours.count(ic.key) > 0;
        if (ours && !parked) {   // back on the desktop by itself (F5, Explorer restarted)
            g_ours.erase(ic.key);
            oursChanged = true;
        }
        auto pl = placedAt.find(ic.key);
        if (pl != placedAt.end() && (ic.pos.x != pl->second.x || ic.pos.y != pl->second.y)) {
            toReplace.push_back(i);   // just put back on the desktop, then moved away by Explorer
            const POINT c = d.CellOf(pl->second);
            usedCells.insert(CellKey(c.x, c.y));
        } else if (parked) {
            // Only icons that DeskFrames parked come back. Others belong to another program (Stardock Fences
            // keeps the icons of its fences off-screen as well): leave them, and their spots, alone.
            if (ours) toUnpark.push_back(i);
            else {
                usedSlots.insert(parking.SlotOf(d, ic.pos));
                ++foreign;
            }
        } else if (push && grid.Blocked(ic.pos)) {
            toPush.push_back(i);
        } else {
            const POINT c = d.CellOf(ic.pos);
            usedCells.insert(CellKey(c.x, c.y));
        }
    }
    for (auto it = g_ours.begin(); it != g_ours.end();) {   // icons that are gone (deleted, moved away)
        if (present.count(*it)) {
            ++it;
        } else {
            it = g_ours.erase(it);
            oursChanged = true;
        }
    }
    if (oursChanged) SaveOurs();
    if (toPark.empty() && toUnpark.empty() && toPush.empty() && toReplace.empty()) {
        Log(L"icons: sync - nothing to move (%zu icons, %zu held, %zu parked by other programs)", d.icons.size(),
            held ? held->size() : (size_t)0, foreign);
        return 0;
    }

    std::vector<LPCITEMIDLIST> pidls;
    std::vector<POINT> pts;
    for (size_t idx : toReplace) {
        pidls.push_back(d.icons[idx].pidl.get());
        pts.push_back(placedAt[d.icons[idx].key]);
    }

    // 1. Icons that frames hold leave the visible desktop.
    int col = 0, row = 0;
    for (size_t idx : toPark) {
        while (col < parking.cols && usedSlots.count(CellKey(col, row))) {
            if (++row >= parking.rows) { row = 0; ++col; }
        }
        if (col >= parking.cols) break;
        usedSlots.insert(CellKey(col, row));
        pidls.push_back(d.icons[idx].pidl.get());
        pts.push_back(parking.Pos(d, col, row));
    }

    const std::vector<Cand> cands = grid.FreeCells();
    // 2. Icons under a frame move to the nearest free cell, preferably on the same monitor.
    std::sort(toPush.begin(), toPush.end(), [&](size_t a, size_t b) {
        const POINT pa = d.icons[a].pos, pb = d.icons[b].pos;
        return pa.x != pb.x ? pa.x < pb.x : pa.y < pb.y;   // top-left first: stable and predictable
    });
    for (size_t idx : toPush) {
        const Icon& ic = d.icons[idx];
        const POINT center{ic.pos.x + d.sx / 2, ic.pos.y + d.sy / 2};
        const int mon = grid.MonitorOf(center);
        double bestD = 1e300;
        const Cand* best = nullptr;
        for (const Cand& k : cands) {
            if (usedCells.count(CellKey(k.c, k.r))) continue;
            const double dd = Dist2(POINT{k.pt.x + d.sx / 2, k.pt.y + d.sy / 2}, center) + (k.mon != mon ? 1e12 : 0.0);
            if (dd < bestD) { bestD = dd; best = &k; }
        }
        if (!best) continue;
        usedCells.insert(CellKey(best->c, best->r));
        pidls.push_back(ic.pidl.get());
        pts.push_back(best->pt);
    }

    // 3. Parked icons that no frame holds come back where Windows puts new icons: the first free cells,
    //    column by column, on the primary monitor.
    if (!toUnpark.empty()) {
        std::vector<const Cand*> order;
        for (const Cand& k : cands) order.push_back(&k);
        std::sort(order.begin(), order.end(), [&](const Cand* a, const Cand* b) {
            const bool pa = a->mon == d.primary, pb = b->mon == d.primary;
            if (pa != pb) return pa;
            if (a->mon != b->mon) return a->mon < b->mon;
            return a->c != b->c ? a->c < b->c : a->r < b->r;
        });
        size_t next = 0;
        for (size_t idx : toUnpark) {
            while (next < order.size() && usedCells.count(CellKey(order[next]->c, order[next]->r))) ++next;
            if (next >= order.size()) break;
            const Cand& k = *order[next];
            usedCells.insert(CellKey(k.c, k.r));
            pidls.push_back(d.icons[idx].pidl.get());
            pts.push_back(k.pt);
        }
    }
    if (pidls.empty()) return 0;

    if (!snapshotFile.empty() && GetFileAttributesW(snapshotFile.c_str()) == INVALID_FILE_ATTRIBUTES)
        WriteLayout(d, snapshotFile);   // safety net: the layout before DeskFrames ever moved an icon
    if (!AllowFreePlacement(d)) return 0;
    Log(L"icons: spacing=%dx%d offset=%d,%d - park %zu, unpark %zu, push %zu, keep placed %zu (of %zu icons, %zu parked by "
        L"other programs)", d.sx, d.sy, d.ox, d.oy, toPark.size(), toUnpark.size(), toPush.size(), toReplace.size(),
        d.icons.size(), foreign);
    const int moved = Move(d, pidls, pts);
    if (!toPark.empty() || !toUnpark.empty()) {
        for (size_t idx : toPark)
            if (!d.icons[idx].key.empty()) g_ours.insert(d.icons[idx].key);
        for (size_t idx : toUnpark) g_ours.erase(d.icons[idx].key);
        SaveOurs();
    }
    return moved;
}

void SetParkedListFile(const std::wstring& file) {
    std::lock_guard<std::mutex> guard(g_iconLock);
    g_oursFile = file;
    g_oursLoaded = false;
}

bool HeldIconsDisturbed() {
    std::lock_guard<std::mutex> guard(g_iconLock);
    PurgePlaced();
    if (g_held.empty() && g_placed.empty()) return false;
    ComPtr<IFolderView> view;
    if (FAILED(GetDesktopView(view))) return false;
    const DesktopWindows dw = FindDesktopWindows();
    RECT rc{};
    if (!dw.listView || !GetClientRect(dw.listView, &rc) || rc.right <= 0) return false;
    for (const auto& p : g_held) {
        POINT pt{};
        if (FAILED(view->GetItemPosition(p.get(), &pt)) || pt.x < rc.right) return true;
    }
    PurgePlaced();
    for (const Placed& p : g_placed) {
        POINT pt{};
        if (SUCCEEDED(view->GetItemPosition(p.pidl.get(), &pt)) && (pt.x != p.pt.x || pt.y != p.pt.y)) return true;
    }
    return false;
}

int Release(const std::vector<Group>& groups, const std::vector<RECT>& frames, const std::vector<RECT>& avoid,
            const ManagedFn& managed) {
    std::lock_guard<std::mutex> guard(g_iconLock);
    if (groups.empty()) return 0;
    Desk d;
    if (!LoadDesk(d, true)) return -1;
    const auto held = managed ? managed() : nullptr;
    std::unordered_map<std::wstring, size_t> byKey;   // folded key -> icon
    for (size_t i = 0; i < d.icons.size(); ++i)
        if (!d.icons[i].key.empty()) byKey.emplace(d.icons[i].key, i);

    std::unordered_set<size_t> moving;
    std::vector<std::vector<size_t>> perGroup(groups.size());
    for (size_t g = 0; g < groups.size(); ++g)
        for (const auto& k : groups[g].keys) {
            auto it = byKey.find(k);
            if (it == byKey.end() || (held && held->count(k))) continue;   // gone, or held by a frame again
            if (moving.insert(it->second).second) perGroup[g].push_back(it->second);
        }
    if (moving.empty()) return 0;

    const Grid grid(d, frames, avoid);
    std::unordered_set<int64_t> usedCells;
    for (size_t i = 0; i < d.icons.size(); ++i) {
        if (moving.count(i) || d.Parked(d.icons[i].pos)) continue;
        const POINT c = d.CellOf(d.icons[i].pos);
        usedCells.insert(CellKey(c.x, c.y));
    }
    const std::vector<Cand> cands = grid.FreeCells();
    std::vector<LPCITEMIDLIST> pidls;
    std::vector<POINT> pts;
    for (size_t g = 0; g < groups.size(); ++g) {
        if (perGroup[g].empty()) continue;
        const RECT t = d.ToClient(groups[g].target);
        const POINT center{(t.left + t.right) / 2, (t.top + t.bottom) / 2};
        const int mon = grid.MonitorOf(center);
        struct Scored { double score; const Cand* k; };
        std::vector<Scored> order;
        for (const Cand& k : cands) {
            const RECT cell{k.pt.x, k.pt.y, k.pt.x + d.sx, k.pt.y + d.sy};
            const POINT cc{k.pt.x + d.sx / 2, k.pt.y + d.sy / 2};
            double s;
            if (groups[g].inside && cell.left >= t.left && cell.top >= t.top && cell.right <= t.right && cell.bottom <= t.bottom)
                s = -1e9 + k.r * 1e4 + k.c;   // inside the area: row by row, like the frame showed them
            else
                s = Dist2(cc, t) + Dist2(cc, center) / 1000.0;
            if (k.mon != mon && mon >= 0) s += 1e12;
            order.push_back(Scored{s, &k});
        }
        std::sort(order.begin(), order.end(), [](const Scored& a, const Scored& b) { return a.score < b.score; });
        size_t next = 0;
        for (size_t idx : perGroup[g]) {
            while (next < order.size() && usedCells.count(CellKey(order[next].k->c, order[next].k->r))) ++next;
            if (next >= order.size()) break;
            const Cand& k = *order[next].k;
            usedCells.insert(CellKey(k.c, k.r));
            pidls.push_back(d.icons[idx].pidl.get());
            pts.push_back(k.pt);
        }
    }
    if (pidls.empty() || !AllowFreePlacement(d)) return 0;
    Log(L"icons: releasing %zu icon(s) to the desktop", pidls.size());
    const int moved = Move(d, pidls, pts);
    LoadOurs();
    PurgePlaced();
    const ULONGLONG until = GetTickCount64() + kPlacedGuardMs;
    ComPtr<IShellFolder> desktop;
    SHGetDesktopFolder(&desktop);
    for (size_t i = 0; i < pidls.size() && desktop; ++i) {
        const std::wstring key = shell::FoldKey(shell::NameOf(desktop.Get(), pidls[i], SHGDN_FORPARSING));
        g_ours.erase(key);   // not hidden by DeskFrames any more
        g_placed.erase(std::remove_if(g_placed.begin(), g_placed.end(), [&](const Placed& p) { return p.key == key; }),
                       g_placed.end());
        g_placed.push_back(Placed{ClonePidl(pidls[i]), key, pts[i], until});
    }
    SaveOurs();
    return moved;
}

} // namespace deskicons
