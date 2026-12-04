// DeskFrames Explorer add-in (DeskFramesExplorer.dll): runs inside explorer.exe, on the thread of the desktop's icon
// view, while DeskFrames runs. It hides the desktop icons that DeskFrames' frames hold *before Explorer draws them*.
// Out of Explorer, DeskFrames can only "park" such icons after Explorer has shown them, so every rebuild of the
// desktop (F5, a new file, Explorer restoring its positions) showed them for a moment (plan-round8.md, section 6).
//
// How it gets in: DeskFrames loads this DLL itself and sets a WH_GETMESSAGE hook on the desktop's thread; Windows
// loads the DLL into Explorer for that hook. DeskFrames then posts DeskFrames.Addin.Attach to the desktop list view:
// the hook sees it on the desktop thread and the add-in attaches - it subclasses the list view and its parent
// (SHELLDLL_DefView). After that DeskFrames sends it messages (Update, Detach) and gives it the held icons' names in
// a shared memory block (addin_protocol.h).
//
// The desktop list view is a virtual (owner-data) list view: Explorer's DefView keeps the items, and the list view
// knows them only by index. So the add-in asks DefView which item an index is (IFolderView::Item), and for the held
// ones it
//  - skips drawing them (custom draw: CDRF_SKIPDEFAULT) - nothing is drawn, nothing flashes;
//  - keeps them parked right of the visible desktop (any position DefView gives them is replaced), so they cannot be
//    clicked or caught by the rubber band;
//  - keeps them from being selected or focused (Ctrl+A, arrow keys, typing a name): Delete never sees them.
// Explorer's own remembered positions are never changed: if DeskFrames or the add-in goes away, F5 - or the watchdog
// below - brings every icon back.
//
// Safety: the module pins itself (subclass procedures point into it, so it is never unloaded); anything unexpected
// -> status "failed", it lets go, and DeskFrames falls back to parking. A watchdog notices when DeskFrames is gone
// (crashed, ended by force), lets go and refreshes the desktop, so every icon comes back. The code paths that run
// inside Explorer's painting avoid C++ exceptions and allocations.
#ifndef UNICODE
#define UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <shlguid.h>
#include <exdisp.h>
#include <algorithm>
#include <cstdio>
#include <cstdarg>
#include <cwchar>
#include "addin_protocol.h"

#ifndef WM_GETISHELLBROWSER
#define WM_GETISHELLBROWSER (WM_USER + 7)   // the desktop window answers with its IShellBrowser (not AddRef'ed)
#endif

namespace {

using SetSubclassFn = BOOL(WINAPI*)(HWND, SUBCLASSPROC, UINT_PTR, DWORD_PTR);
using RemoveSubclassFn = BOOL(WINAPI*)(HWND, SUBCLASSPROC, UINT_PTR);
using DefSubclassFn = LRESULT(WINAPI*)(HWND, UINT, WPARAM, LPARAM);

constexpr UINT_PTR kSubclassId = 0x44464131;   // "DFA1"
constexpr UINT_PTR kWatchTimer = 1;
constexpr UINT kWatchMs = 2000;

HMODULE g_self = nullptr;
bool g_msgsReady = false;
UINT g_msgAttach = 0, g_msgUpdate = 0, g_msgDetach = 0, g_msgProbe = 0, g_msgPark = 0;

// ---- attached state (desktop thread only) ------------------------------------------------------------------
bool g_attached = false;
HWND g_list = nullptr, g_defView = nullptr, g_host = nullptr, g_watch = nullptr;
SetSubclassFn pSetSubclass = nullptr;
RemoveSubclassFn pRemoveSubclass = nullptr;
DefSubclassFn pDefSubclass = nullptr;
HANDLE g_map = nullptr;
addin::Header* g_hdr = nullptr;
HANDLE g_controller = nullptr;   // DeskFrames' process (SYNCHRONIZE)
IFolderView* g_view = nullptr;
IShellFolder* g_desk = nullptr;
bool g_log = false;
bool g_inPark = false;           // our own position changes pass straight through
bool g_defViewItemDraw = false;  // DefView asked for item custom draw itself
bool g_parkPosted = false;
LONG g_itemPaints = 0, g_heldSkipped = 0, g_reparked = 0;   // since the last update (diagnostics)

// Held names: a copy of the shared block's names and an open-addressing table of their hashes.
wchar_t* g_names = nullptr;
DWORD g_nameCount = 0;
struct NameSlot { unsigned long long hash; const wchar_t* name; DWORD index; };
NameSlot* g_table = nullptr;
DWORD g_tableSize = 0;   // power of two

// Item ids already classified: hash of the id's bytes -> held (2) / not held (1). Cleared with every update.
struct CacheSlot { unsigned long long hash; unsigned char state; DWORD slot; };
constexpr DWORD kCacheSize = 2048;
CacheSlot g_cache[kCacheSize];

// ---- diagnostics -----------------------------------------------------------------------------------------
void LogLine(const wchar_t* fmt, ...) {
    if (!g_log) return;
    wchar_t msg[600];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(msg, _TRUNCATE, fmt, ap);
    va_end(ap);
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t line[700];
    const int n = swprintf_s(line, L"%02u:%02u:%02u.%03u %s\r\n", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, msg);
    if (n <= 0) return;
    char utf8[1400];
    const int b = WideCharToMultiByte(CP_UTF8, 0, line, n, utf8, (int)sizeof(utf8), nullptr, nullptr);
    wchar_t path[MAX_PATH];
    const DWORD len = GetTempPathW(MAX_PATH, path);
    if (!len || len > MAX_PATH - 30 || b <= 0) return;
    wcscat_s(path, L"DeskFramesExplorer.log");
    HANDLE h = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(h, utf8, (DWORD)b, &written, nullptr);
    CloseHandle(h);
}

void SetNote(const wchar_t* text) {
    if (g_hdr) wcsncpy_s(g_hdr->note, text, _TRUNCATE);
    LogLine(L"note: %s", text);
}

void Fail(LONG step, const wchar_t* why) {
    if (g_hdr) {
        g_hdr->error = step;
        InterlockedExchange(&g_hdr->status, addin::StatusFailed);
    }
    SetNote(why);
}

// ---- names ------------------------------------------------------------------------------------------------
unsigned long long HashBytes(const void* p, size_t n) {
    unsigned long long h = 1469598103934665603ull;
    const unsigned char* b = static_cast<const unsigned char*>(p);
    for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ull; }
    return h ? h : 1;
}

void Fold(wchar_t* s) {
    const int n = (int)wcslen(s);
    if (n > 0) LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, s, n, s, n, nullptr, nullptr, 0);
}

// The held name for a folded parsing name; its position in the list (its parking slot), or -1.
int FindHeld(const wchar_t* folded) {
    if (!g_tableSize) return -1;
    const unsigned long long h = HashBytes(folded, wcslen(folded) * sizeof(wchar_t));
    for (DWORD i = (DWORD)h & (g_tableSize - 1), probes = 0; probes < g_tableSize; i = (i + 1) & (g_tableSize - 1), ++probes) {
        const NameSlot& s = g_table[i];
        if (!s.name) return -1;
        if (s.hash == h && wcscmp(s.name, folded) == 0) return (int)s.index;
    }
    return -1;
}

void FreeHeld() {
    HeapFree(GetProcessHeap(), 0, g_names);
    HeapFree(GetProcessHeap(), 0, g_table);
    g_names = nullptr;
    g_table = nullptr;
    g_nameCount = 0;
    g_tableSize = 0;
    memset(g_cache, 0, sizeof(g_cache));
}

// Copies the held set out of the shared block. False if the block looks wrong.
bool LoadHeld() {
    FreeHeld();
    if (!g_hdr || g_hdr->magic != addin::kMagic || g_hdr->abi != addin::kAbi) return false;
    const DWORD count = g_hdr->count, bytes = g_hdr->bytes;
    if (!count) return true;
    if (bytes > addin::MaxNameBytes() || bytes < count * sizeof(wchar_t) || count > 100000) return false;
    g_names = static_cast<wchar_t*>(HeapAlloc(GetProcessHeap(), 0, bytes + sizeof(wchar_t)));
    if (!g_names) return false;
    memcpy(g_names, addin::Names(g_hdr), bytes);
    g_names[bytes / sizeof(wchar_t)] = 0;
    DWORD size = 16;
    while (size < count * 2 + 16) size <<= 1;
    g_table = static_cast<NameSlot*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size * sizeof(NameSlot)));
    if (!g_table) { FreeHeld(); return false; }
    g_tableSize = size;
    const wchar_t* p = g_names;
    const wchar_t* end = g_names + bytes / sizeof(wchar_t);
    for (DWORD k = 0; k < count && p < end; ++k) {
        const size_t len = wcsnlen(p, (size_t)(end - p));
        if (p + len >= end && len) break;
        const unsigned long long h = HashBytes(p, len * sizeof(wchar_t));
        for (DWORD i = (DWORD)h & (size - 1);; i = (i + 1) & (size - 1))
            if (!g_table[i].name) { g_table[i] = NameSlot{h, p, k}; break; }
        g_nameCount = k + 1;
        p += len + 1;
    }
    return true;
}

bool Hiding() { return g_attached && g_nameCount > 0; }

// Which item an index is: 2 = held (slot in *slot), 1 = not held, 0 = unknown.
int Classify(int index, DWORD* slot = nullptr) {
    if (!g_view || !g_desk || index < 0) return 0;
    PITEMID_CHILD child = nullptr;
    if (FAILED(g_view->Item(index, &child)) || !child) return 0;
    const unsigned long long h = HashBytes(child, ILGetSize(child));
    DWORD free = kCacheSize;
    for (DWORD i = (DWORD)h & (kCacheSize - 1), probes = 0; probes < 8; i = (i + 1) & (kCacheSize - 1), ++probes) {
        if (g_cache[i].hash == h) {
            CoTaskMemFree(child);
            if (slot) *slot = g_cache[i].slot;
            return g_cache[i].state;
        }
        if (!g_cache[i].hash && free == kCacheSize) free = i;
    }
    int state = 1;
    DWORD heldSlot = 0;
    STRRET sr{};
    wchar_t name[1024];
    if (SUCCEEDED(g_desk->GetDisplayNameOf(child, SHGDN_FORPARSING, &sr)) && SUCCEEDED(StrRetToBufW(&sr, child, name, ARRAYSIZE(name)))) {
        Fold(name);
        const int k = FindHeld(name);
        if (k >= 0) { state = 2; heldSlot = (DWORD)k; }
    } else {
        state = 0;
    }
    CoTaskMemFree(child);
    if (state && free < kCacheSize) g_cache[free] = CacheSlot{h, (unsigned char)state, heldSlot};
    if (slot) *slot = heldSlot;
    return state;
}

bool IsHeld(int index, DWORD* slot = nullptr) { return Hiding() && Classify(index, slot) == 2; }

int ItemCount() { return (int)SendMessageW(g_list, LVM_GETITEMCOUNT, 0, 0); }

void ItemName(int index, wchar_t* out, size_t cch) {
    out[0] = 0;
    PITEMID_CHILD child = nullptr;
    if (!g_view || !g_desk || FAILED(g_view->Item(index, &child)) || !child) return;
    STRRET sr{};
    if (SUCCEEDED(g_desk->GetDisplayNameOf(child, SHGDN_INFOLDER | SHGDN_FORPARSING, &sr))) StrRetToBufW(&sr, child, out, (UINT)cch);
    CoTaskMemFree(child);
}

// ---- parking ----------------------------------------------------------------------------------------------
// Grid slots right of the visible desktop (list view client coordinates); Explorer itself never puts an icon there.
POINT SlotPos(DWORD slot) {
    RECT rc{};
    GetClientRect(g_list, &rc);
    const DWORD spacing = (DWORD)SendMessageW(g_list, LVM_GETITEMSPACING, FALSE, 0);
    const int sx = std::max(16, (int)LOWORD(spacing)), sy = std::max(16, (int)HIWORD(spacing));
    const int rows = std::max(1, (int)(rc.bottom - sy) / sy + 1);
    const int x0 = rc.right + 2 * sx;
    return POINT{x0 + (int)(slot / (DWORD)rows) * sx, (int)(slot % (DWORD)rows) * sy};
}

bool IsParked(int index) {
    POINT pt{};
    RECT rc{};
    if (!SendMessageW(g_list, LVM_GETITEMPOSITION, (WPARAM)index, (LPARAM)&pt) || !GetClientRect(g_list, &rc)) return false;
    return pt.x >= rc.right;
}

void Park(int index, DWORD slot) {
    POINT pt = SlotPos(slot);
    g_inPark = true;
    SendMessageW(g_list, LVM_SETITEMPOSITION32, (WPARAM)index, (LPARAM)&pt);
    g_inPark = false;
}

// Parks every held icon that is not parked; returns how many it moved.
int ParkAll() {
    if (!Hiding()) return 0;
    const int n = ItemCount();
    int moved = 0;
    for (int i = 0; i < n; ++i) {
        DWORD slot = 0;
        if (Classify(i, &slot) == 2 && !IsParked(i)) {
            Park(i, slot);
            ++moved;
        }
    }
    return moved;
}

// Takes selection and focus away from held icons.
int Unselect(int from, int to) {
    if (!Hiding()) return 0;
    const int n = ItemCount();
    if (from < 0) from = 0;
    if (to < 0 || to >= n) to = n - 1;
    int cleared = 0;
    for (int i = from; i <= to; ++i) {
        const UINT st = (UINT)SendMessageW(g_list, LVM_GETITEMSTATE, (WPARAM)i, LVIS_SELECTED | LVIS_FOCUSED);
        if (!st || Classify(i) != 2) continue;
        LVITEMW lvi{};
        lvi.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
        lvi.state = 0;
        SendMessageW(g_list, LVM_SETITEMSTATE, (WPARAM)i, (LPARAM)&lvi);
        ++cleared;
    }
    return cleared;
}

void Detach(bool refresh);

// ---- the list view (messages DefView sends it) --------------------------------------------------------------
LRESULT ListUpdate(LONG seq) {
    if (!g_hdr) return 0;
    if (!LoadHeld()) {
        Fail(20, L"the held set in the shared block is not valid");
        Detach(false);
        return 0;
    }
    InterlockedExchange(&g_hdr->appliedSeq, seq);
    g_itemPaints = g_heldSkipped = g_reparked = 0;
    const int parked = ParkAll();
    const int unselected = Unselect(-1, -1);
    InvalidateRect(g_list, nullptr, TRUE);
    LogLine(L"update %ld: %lu held, parked %d, unselected %d", seq, g_nameCount, parked, unselected);
    return seq;
}

LRESULT Probe(WPARAM cmd) {
    const int n = ItemCount();
    if (cmd == addin::ProbeListItems) {
        RECT rc{};
        GetClientRect(g_list, &rc);
        LogLine(L"probe: %d items, client %ldx%ld, style 0x%08lx", n, rc.right, rc.bottom, (unsigned long)GetWindowLongPtrW(g_list, GWL_STYLE));
        for (int i = 0; i < n; ++i) {
            wchar_t name[300];
            ItemName(i, name, ARRAYSIZE(name));
            POINT pt{};
            SendMessageW(g_list, LVM_GETITEMPOSITION, (WPARAM)i, (LPARAM)&pt);
            const UINT st = (UINT)SendMessageW(g_list, LVM_GETITEMSTATE, (WPARAM)i, LVIS_SELECTED | LVIS_FOCUSED);
            LogLine(L"  [%d] %ld,%ld state 0x%x held %d  %s", i, pt.x, pt.y, st, Classify(i) == 2 ? 1 : 0, name);
        }
        return n;
    }
    if (cmd == addin::ProbeHeldVisible || cmd == addin::ProbeHeldSelected) {
        int count = 0;
        for (int i = 0; i < n; ++i) {
            if (Classify(i) != 2) continue;
            if (cmd == addin::ProbeHeldVisible ? !IsParked(i)
                                               : SendMessageW(g_list, LVM_GETITEMSTATE, (WPARAM)i, LVIS_SELECTED | LVIS_FOCUSED) != 0)
                ++count;
        }
        return count;
    }
    if (cmd == addin::ProbeSelectAll || cmd == addin::ProbeSelectNone) {   // Ctrl+A (DefView sends this) / nothing selected
        LVITEMW lvi{};
        lvi.stateMask = LVIS_SELECTED;
        lvi.state = cmd == addin::ProbeSelectAll ? LVIS_SELECTED : 0;
        SendMessageW(g_list, LVM_SETITEMSTATE, (WPARAM)-1, (LPARAM)&lvi);
        return (LRESULT)SendMessageW(g_list, LVM_GETSELECTEDCOUNT, 0, 0);
    }
    if (cmd == addin::ProbeItemPaints) return g_itemPaints;
    if (cmd == addin::ProbeHeldSkipped) return g_heldSkipped;
    if (cmd == addin::ProbeReparked) return g_reparked;
    if (cmd == addin::ProbeFocusIsHeld) {   // after keys: 1 = the focused item is a held one
        const int f = (int)SendMessageW(g_list, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_FOCUSED);
        return f >= 0 && Classify(f) == 2 ? 1 : 0;
    }
    if (cmd == addin::ProbePositionTest) {   // does SelectAndPositionItems work from inside Explorer?
        for (int i = 0; i < n; ++i) {
            wchar_t name[300];
            ItemName(i, name, ARRAYSIZE(name));
            if (_wcsnicmp(name, L"DFTEST-probe", 12) != 0) continue;
            PITEMID_CHILD child = nullptr;
            if (FAILED(g_view->Item(i, &child)) || !child) return -1;
            POINT before{}, want{}, after{};
            g_view->GetItemPosition(child, &before);
            POINT spacing{};
            g_view->GetSpacing(&spacing);
            want = POINT{before.x + spacing.x, before.y};
            PCUITEMID_CHILD items[1] = {child};
            const HRESULT hr = g_view->SelectAndPositionItems(1, items, &want, SVSI_POSITIONITEM);
            g_view->GetItemPosition(child, &after);
            CoTaskMemFree(child);
            LogLine(L"probe: SelectAndPositionItems(%s) hr=0x%08lx: %ld,%ld -> wanted %ld,%ld, now %ld,%ld", name, (unsigned long)hr, before.x,
                    before.y, want.x, want.y, after.x, after.y);
            return (after.x == want.x && after.y == want.y) ? 1 : 0;
        }
        return -1;
    }
    return 0;
}

LRESULT CALLBACK ListProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == g_msgUpdate) return ListUpdate((LONG)wp);
    if (msg == g_msgDetach) {
        LogLine(L"detach (asked)");
        Detach(false);
        return 1;
    }
    if (msg == g_msgProbe) return Probe(wp);
    if (msg == g_msgPark) {
        g_parkPosted = false;
        const int moved = ParkAll();
        g_reparked += moved;
        if (moved) LogLine(L"parked %d held icon(s) that Explorer had put on the desktop (not painted)", moved);
        return 0;
    }
    switch (msg) {
    case LVM_SETITEMCOUNT: {
        const int before = ItemCount();
        const LRESULT r = pDefSubclass(h, msg, wp, lp);
        const int after = ItemCount();
        int parked = 0;
        if (Hiding()) parked = ParkAll();   // new items (a refresh fills the view this way): parked before they paint
        if (g_log) {
            wchar_t last[300] = L"";
            if (after > 0) ItemName(after - 1, last, ARRAYSIZE(last));
            LogLine(L"LVM_SETITEMCOUNT %d (flags 0x%lx): %d -> %d, last item now \"%s\", parked %d", (int)wp, (unsigned long)lp, before,
                    after, last, parked);
        }
        return r;
    }
    case LVM_SETITEMPOSITION:
    case LVM_SETITEMPOSITION32: {
        if (g_inPark) break;
        DWORD slot = 0;
        if (Hiding() && IsHeld((int)wp, &slot)) {   // DefView placing a held icon: it stays parked
            POINT pt = SlotPos(slot);
            if (g_log) {
                wchar_t name[300];
                ItemName((int)wp, name, ARRAYSIZE(name));
                LogLine(L"%s [%d] %s: kept parked", msg == LVM_SETITEMPOSITION ? L"LVM_SETITEMPOSITION" : L"LVM_SETITEMPOSITION32", (int)wp, name);
            }
            return pDefSubclass(h, LVM_SETITEMPOSITION32, wp, (LPARAM)&pt);
        }
        if (g_log) {
            wchar_t name[300];
            ItemName((int)wp, name, ARRAYSIZE(name));
            POINT pt{};
            if (msg == LVM_SETITEMPOSITION) pt = POINT{(short)LOWORD(lp), (short)HIWORD(lp)};
            else if (lp) pt = *reinterpret_cast<const POINT*>(lp);
            LogLine(L"%s [%d] -> %ld,%ld  %s", msg == LVM_SETITEMPOSITION ? L"LVM_SETITEMPOSITION" : L"LVM_SETITEMPOSITION32", (int)wp, pt.x,
                    pt.y, name);
        }
        break;
    }
    case LVM_ARRANGE: {
        const LRESULT r = pDefSubclass(h, msg, wp, lp);
        const int parked = ParkAll();
        LogLine(L"LVM_ARRANGE 0x%lx, parked %d again", (unsigned long)wp, parked);
        return r;
    }
    case LVM_SETITEMSTATE: {
        const LRESULT r = pDefSubclass(h, msg, wp, lp);
        const LVITEMW* lvi = reinterpret_cast<const LVITEMW*>(lp);
        if (lvi && (lvi->stateMask & lvi->state & (LVIS_SELECTED | LVIS_FOCUSED))) {
            const int cleared = Hiding() ? Unselect((int)wp, (int)wp) : 0;
            LogLine(L"LVM_SETITEMSTATE [%d] mask 0x%x state 0x%x, unselected %d", (int)wp, lvi->stateMask, lvi->state, cleared);
        }
        return r;
    }
    case LVM_INSERTITEMW:
    case LVM_DELETEITEM:
    case LVM_DELETEALLITEMS:
        LogLine(L"list view message 0x%x [%d]", msg, (int)wp);
        break;
    case WM_NCDESTROY: {   // Explorer closes this desktop view (it is restarting it): let go
        LogLine(L"the desktop list view is destroyed");
        const LRESULT r = pDefSubclass(h, msg, wp, lp);
        Detach(false);
        return r;
    }
    default:
        break;
    }
    return pDefSubclass(h, msg, wp, lp);
}

// ---- DefView (notifications from the list view) -----------------------------------------------------------
LRESULT CALLBACK DefViewProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg != WM_NOTIFY || !lp) return pDefSubclass(h, msg, wp, lp);
    const NMHDR* nm = reinterpret_cast<const NMHDR*>(lp);
    if (nm->hwndFrom != g_list) return pDefSubclass(h, msg, wp, lp);
    switch (nm->code) {
    case NM_CUSTOMDRAW: {
        NMLVCUSTOMDRAW* cd = reinterpret_cast<NMLVCUSTOMDRAW*>(lp);
        if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) {
            const LRESULT r = pDefSubclass(h, msg, wp, lp);
            g_defViewItemDraw = (r & CDRF_NOTIFYITEMDRAW) != 0;
            return Hiding() ? (r | CDRF_NOTIFYITEMDRAW) : r;
        }
        if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT && Hiding()) {
            ++g_itemPaints;
            const int i = (int)cd->nmcd.dwItemSpec;
            if (Classify(i) == 2) {   // held: not drawn at all (and parked, if Explorer put it on the desktop)
                ++g_heldSkipped;
                if (!g_parkPosted && !IsParked(i)) {
                    g_parkPosted = true;
                    PostMessageW(g_list, g_msgPark, 0, 0);
                }
                return CDRF_SKIPDEFAULT;
            }
            if (!g_defViewItemDraw) return CDRF_DODEFAULT;
        }
        break;
    }
    case LVN_ITEMCHANGING: {
        const NMLISTVIEW* lv = reinterpret_cast<const NMLISTVIEW*>(lp);
        if (Hiding() && lv->iItem >= 0 && (lv->uChanged & LVIF_STATE) && (lv->uNewState & ~lv->uOldState & (LVIS_SELECTED | LVIS_FOCUSED)) &&
            Classify(lv->iItem) == 2) {
            LogLine(L"LVN_ITEMCHANGING [%d] 0x%x -> 0x%x: refused (held)", lv->iItem, lv->uOldState, lv->uNewState);
            return TRUE;
        }
        break;
    }
    case LVN_ITEMCHANGED: {
        const LRESULT r = pDefSubclass(h, msg, wp, lp);
        const NMLISTVIEW* lv = reinterpret_cast<const NMLISTVIEW*>(lp);
        if ((lv->uChanged & LVIF_STATE) && (lv->uNewState & ~lv->uOldState & (LVIS_SELECTED | LVIS_FOCUSED))) {
            const int cleared = Hiding() ? Unselect(lv->iItem, lv->iItem) : 0;
            LogLine(L"LVN_ITEMCHANGED [%d] 0x%x -> 0x%x, unselected %d", lv->iItem, lv->uOldState, lv->uNewState, cleared);
        }
        return r;
    }
    case LVN_ODSTATECHANGED: {
        const LRESULT r = pDefSubclass(h, msg, wp, lp);
        const NMLVODSTATECHANGE* od = reinterpret_cast<const NMLVODSTATECHANGE*>(lp);
        if (od->uNewState & ~od->uOldState & (LVIS_SELECTED | LVIS_FOCUSED)) {
            const int cleared = Hiding() ? Unselect(od->iFrom, od->iTo) : 0;
            LogLine(L"LVN_ODSTATECHANGED %d..%d 0x%x -> 0x%x, unselected %d", od->iFrom, od->iTo, od->uOldState, od->uNewState, cleared);
        }
        return r;
    }
    case LVN_ODFINDITEMW: {   // typing a name: never lands on a held icon
        NMLVFINDITEMW* fi = reinterpret_cast<NMLVFINDITEMW*>(lp);
        LRESULT r = pDefSubclass(h, msg, wp, lp);
        const int n = ItemCount();
        for (int lap = 0; Hiding() && r >= 0 && r < n && Classify((int)r) == 2 && lap < n; ++lap) {
            fi->iStart = (int)r + 1 < n ? (int)r + 1 : 0;
            r = pDefSubclass(h, msg, wp, lp);
        }
        if (Hiding() && r >= 0 && r < n && Classify((int)r) == 2) r = -1;
        LogLine(L"LVN_ODFINDITEM \"%s\" -> %d", (fi->lvfi.flags & (LVFI_STRING | LVFI_PARTIAL)) && fi->lvfi.psz ? fi->lvfi.psz : L"", (int)r);
        return r;
    }
    default:
        break;
    }
    return pDefSubclass(h, msg, wp, lp);
}

// ---- the watchdog -----------------------------------------------------------------------------------------
LRESULT CALLBACK WatchProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_TIMER && wp == kWatchTimer) {
        if (g_controller && WaitForSingleObject(g_controller, 0) == WAIT_OBJECT_0) {
            LogLine(L"DeskFrames is gone: letting go, every icon comes back");
            Detach(true);
        }
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// ---- attach / detach --------------------------------------------------------------------------------------
bool ResolveSubclassing() {
    // The comctl32 that owns the list view's window class (Explorer uses version 6): its SetWindowSubclass keeps
    // one chain with DefView's own subclasses.
    const LONG_PTR wndProc = GetClassLongPtrW(g_list, GCLP_WNDPROC);
    HMODULE cc = nullptr;
    if (!wndProc || !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                        reinterpret_cast<LPCWSTR>(wndProc), &cc) || !cc)
        return false;
    pSetSubclass = reinterpret_cast<SetSubclassFn>(GetProcAddress(cc, "SetWindowSubclass"));
    pRemoveSubclass = reinterpret_cast<RemoveSubclassFn>(GetProcAddress(cc, "RemoveWindowSubclass"));
    pDefSubclass = reinterpret_cast<DefSubclassFn>(GetProcAddress(cc, "DefSubclassProc"));
    return pSetSubclass && pRemoveSubclass && pDefSubclass;
}

// The desktop's IShellView (AddRef'ed), checked to be the one whose window is our DefView.
IShellView* FindDesktopShellView() {
    IShellView* sv = nullptr;
    // 1. The desktop window's browser - what file dialogs and Explorer windows answer (not AddRef'ed).
    IShellBrowser* browser = reinterpret_cast<IShellBrowser*>(SendMessageW(g_host, WM_GETISHELLBROWSER, 0, 0));
    HRESULT hr = browser ? browser->QueryActiveShellView(&sv) : E_NOINTERFACE;
    LogLine(L"attach: WM_GETISHELLBROWSER -> %p, active view 0x%08lx", (void*)browser, (unsigned long)hr);
    // 2. The shell's list of windows (the desktop is one of them) - as DeskFrames finds it from outside.
    if (!sv) {
        IShellWindows* windows = nullptr;
        IDispatch* disp = nullptr;
        IServiceProvider* sp = nullptr;
        IShellBrowser* top = nullptr;
        VARIANT loc{}, empty{};
        loc.vt = VT_I4;
        loc.lVal = CSIDL_DESKTOP;
        long hwnd = 0;
        hr = CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&windows));
        if (SUCCEEDED(hr)) hr = windows->FindWindowSW(&loc, &empty, SWC_DESKTOP, &hwnd, SWFO_NEEDDISPATCH, &disp);
        if (hr == S_OK && disp) hr = disp->QueryInterface(IID_PPV_ARGS(&sp));
        if (SUCCEEDED(hr) && sp) hr = sp->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&top));
        if (SUCCEEDED(hr) && top) hr = top->QueryActiveShellView(&sv);
        LogLine(L"attach: ShellWindows desktop -> 0x%08lx (view %p)", (unsigned long)hr, (void*)sv);
        if (top) top->Release();
        if (sp) sp->Release();
        if (disp) disp->Release();
        if (windows) windows->Release();
    }
    if (sv) {
        HWND w = nullptr;
        if (FAILED(sv->GetWindow(&w)) || w != g_defView) {
            LogLine(L"attach: that view's window is %p, not our DefView %p", (void*)w, (void*)g_defView);
            sv->Release();
            sv = nullptr;
        }
    }
    return sv;
}

void Attach(HWND list, DWORD controllerPid) {
    if (g_attached) {
        LogLine(L"attach: already attached");
        return;
    }
    // Never unloaded again: subclass procedures and the watchdog point into this module.
    HMODULE pinned = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, reinterpret_cast<LPCWSTR>(&Attach), &pinned);
    wchar_t mapName[64];
    swprintf_s(mapName, L"%s%lu", addin::kMappingPrefix, controllerPid);
    g_map = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, mapName);
    if (!g_map) return;   // (nothing to report to)
    g_hdr = static_cast<addin::Header*>(MapViewOfFile(g_map, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, addin::kMappingSize));
    if (!g_hdr || g_hdr->magic != addin::kMagic || g_hdr->abi != addin::kAbi) {
        if (g_hdr) UnmapViewOfFile(g_hdr);
        g_hdr = nullptr;
        CloseHandle(g_map);
        g_map = nullptr;
        return;
    }
    g_log = (g_hdr->flags & addin::FlagLog) != 0;
    g_list = list;
    g_defView = GetParent(list);
    g_host = g_defView ? GetParent(g_defView) : nullptr;
    wchar_t cls[64] = L"";
    if (g_defView) GetClassNameW(g_defView, cls, 64);
    LogLine(L"attach: list view %p (style 0x%08lx, %d items), DefView %p (%s), host %p, DeskFrames pid %lu, thread %lu", (void*)g_list,
            (unsigned long)GetWindowLongPtrW(g_list, GWL_STYLE), ItemCount(), (void*)g_defView, cls, (void*)g_host, controllerPid,
            GetCurrentThreadId());
    auto fail = [](LONG step, const wchar_t* why) {   // (the status stays "failed" in the shared block)
        Fail(step, why);
        Detach(false);
    };
    if (!g_defView || wcscmp(cls, L"SHELLDLL_DefView") != 0 || !g_host) return fail(2, L"the desktop's windows are not as expected");
    if (!(GetWindowLongPtrW(g_list, GWL_STYLE) & LVS_OWNERDATA)) return fail(3, L"the desktop list view is not a virtual list view");
    if (!ResolveSubclassing()) return fail(4, L"comctl32 subclassing not found");
    IShellView* sv = FindDesktopShellView();
    if (!sv) return fail(5, L"the desktop's shell view was not found");
    const HRESULT hrView = sv->QueryInterface(IID_PPV_ARGS(&g_view));
    sv->Release();
    if (FAILED(hrView) || !g_view || FAILED(g_view->GetFolder(IID_PPV_ARGS(&g_desk))) || !g_desk) return fail(6, L"IFolderView not available");
    int count = 0;
    g_view->ItemCount(SVGIO_ALLVIEW, &count);
    if (count != ItemCount()) LogLine(L"attach: DefView has %d items, the list view %d", count, ItemCount());
    g_controller = OpenProcess(SYNCHRONIZE, FALSE, controllerPid);
    if (!g_controller) return fail(7, L"DeskFrames' process cannot be watched");
    if (!LoadHeld()) return fail(8, L"the held set in the shared block is not valid");
    static bool registered = false;
    if (!registered) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = &WatchProc;
        wc.hInstance = g_self;
        wc.lpszClassName = L"DeskFrames.Addin.Watch";
        registered = RegisterClassW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    }
    g_watch = CreateWindowExW(0, L"DeskFrames.Addin.Watch", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, g_self, nullptr);
    if (!g_watch) return fail(9, L"the watchdog window was not created");
    if (!pSetSubclass(g_list, &ListProc, kSubclassId, 0)) return fail(10, L"the list view could not be subclassed");
    if (!pSetSubclass(g_defView, &DefViewProc, kSubclassId, 0)) return fail(11, L"DefView could not be subclassed");
    SetTimer(g_watch, kWatchTimer, kWatchMs, nullptr);
    g_attached = true;
    InterlockedExchange(&g_hdr->appliedSeq, g_hdr->seq);
    const int parked = ParkAll();
    Unselect(-1, -1);
    InvalidateRect(g_list, nullptr, TRUE);
    InterlockedExchange(&g_hdr->status, addin::StatusAttached);
    SetNote(L"attached");
    LogLine(L"attach: done, %lu held, parked %d", g_nameCount, parked);
}

void Detach(bool refresh) {
    const bool was = g_attached;
    g_attached = false;
    if (g_list && pRemoveSubclass) pRemoveSubclass(g_list, &ListProc, kSubclassId);
    if (g_defView && pRemoveSubclass) pRemoveSubclass(g_defView, &DefViewProc, kSubclassId);
    if (g_watch) {
        KillTimer(g_watch, kWatchTimer);
        DestroyWindow(g_watch);
        g_watch = nullptr;
    }
    IShellView* sv = nullptr;
    if (refresh && g_view && SUCCEEDED(g_view->QueryInterface(IID_PPV_ARGS(&sv))) && sv) {
        sv->Refresh();   // Explorer adds every icon again at the place it remembers
        sv->Release();
    } else if (was && g_list) {
        InvalidateRect(g_list, nullptr, TRUE);
    }
    if (g_desk) { g_desk->Release(); g_desk = nullptr; }
    if (g_view) { g_view->Release(); g_view = nullptr; }
    if (g_controller) { CloseHandle(g_controller); g_controller = nullptr; }
    FreeHeld();
    if (g_hdr) {
        if (g_hdr->status != addin::StatusFailed) InterlockedExchange(&g_hdr->status, addin::StatusDetached);
        UnmapViewOfFile(g_hdr);
        g_hdr = nullptr;
    }
    if (g_map) { CloseHandle(g_map); g_map = nullptr; }
    g_list = g_defView = g_host = nullptr;
    if (was) LogLine(L"detached");
}

}   // namespace

extern "C" __declspec(dllexport) LRESULT CALLBACK DfGetMsgProc(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION && wp == PM_REMOVE && lp) {
        if (!g_msgsReady) {
            g_msgAttach = RegisterWindowMessageW(addin::kMsgAttach);
            g_msgUpdate = RegisterWindowMessageW(addin::kMsgUpdate);
            g_msgDetach = RegisterWindowMessageW(addin::kMsgDetach);
            g_msgProbe = RegisterWindowMessageW(addin::kMsgProbe);
            g_msgPark = RegisterWindowMessageW(L"DeskFrames.Addin.Park");
            g_msgsReady = true;
        }
        const MSG* m = reinterpret_cast<const MSG*>(lp);
        if (m->message == g_msgAttach && m->hwnd) {
            wchar_t cls[32] = L"";
            GetClassNameW(m->hwnd, cls, 32);
            DWORD pid = 0;
            GetWindowThreadProcessId(m->hwnd, &pid);
            if (wcscmp(cls, L"SysListView32") == 0 && pid == GetCurrentProcessId()) Attach(m->hwnd, (DWORD)m->wParam);
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = inst;
        DisableThreadLibraryCalls(inst);
    }
    return TRUE;
}
