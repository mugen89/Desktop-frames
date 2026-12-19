#include "frame.h"
#include "app.h"
#include "jobs.h"
#include "dragdrop.h"
#include "fileops.h"
#include "foldersize.h"
#include "folderwatch.h"
#include "emoji.h"
#include "settings_window.h"
#include "rules.h"
#include "note_card.h"
#include "picture.h"
#include "ui.h"
#include "resource.h"

namespace {

constexpr wchar_t kFrameClass[] = L"DeskFrames.Frame";

enum TimerId : UINT_PTR { TmrRefresh = 1, TmrScroll, TmrPeekOpen, TmrPeekClose, TmrTip, TmrLoading, TmrAutoScroll, TmrPrune, TmrNotifyRetry,
                          TmrResort, TmrAnim, TmrIdle, TmrNoteHover, TmrNotifyCheck, TmrSlowRename };

// Fade while not used: the frame fades this long after the mouse left it (and nothing else uses it).
constexpr ULONGLONG kIdleDelayMs = 900;

// The folder watch saw a change (folderwatch.h): Windows' change notification for it must have come by this time
// (they come within about a second) - or Explorer no longer has the frame's registration.
constexpr UINT kNotifyCheckMs = 2500;

// Drag & drop feedback (drop targets, insert marker, frames that would take a frame as tabs).
constexpr COLORREF kDropAccent = RGB(120, 190, 255);

// Desktop item frames forget an item only after it has been gone from the desktop for a while:
// "safe save" (delete + rename) and slow copies bring it back within this time.
constexpr ULONGLONG kMissingGraceMs = 45000;
// A DeskFrames link that is gone: its original comes back on the desktop after this (unless the link went into
// another frame's folder, which takes it over).
constexpr ULONGLONG kLinkGraceMs = 3000;
// Typing in a frame: letters typed within this time make one name (as in Explorer).
constexpr ULONGLONG kTypeResetMs = 1000;
// A new item made with New (Frame::OnNewItem) is selected / renamed if it is listed within this time.
constexpr ULONGLONG kNewItemWaitMs = 10000;
// A folder's size (Details view) is kept this long across refreshes before it is measured again.
constexpr ULONGLONG kFolderSizeKeepMs = 60000;
constexpr wchar_t kDesktopItemsTitle[] = L"Desktop items";

constexpr UINT kShellFirst = 1, kShellLast = 0x6FFF;
enum MenuId : UINT {
    IdViewFirst = 0x7000,
    IdSortFirst = 0x7010,
    IdSortAsc = 0x7020, IdSortDesc, IdFoldersFirst,
    IdRefresh = 0x7030, IdOpenExplorer, IdBack, IdCollapse, IdSettings, IdNewFrame, IdRemove, IdChangeFolder,
    IdShowHidden, IdThumbnails, IdLock, IdBlur, IdRenameFrame, IdNewDesktopFrame, IdReturnToDesktop, IdReturnAll,
    IdNewTab, IdTabLeft, IdTabRight, IdDetachTab, IdRemoveGroup,
    IdColorFirst = 0x7100, IdColorCustom = 0x7180,
    IdOpacityFirst = 0x7200,
    IdTextFirst = 0x7300,
    IdLabelFirst = 0x7400,   // + 0 (none) .. kLabelColorCount
    IdNote = 0x7410,
    IdAlsoFolder = 0x7420,
    IdSmartFirst = 0x7430,   // + App::SmartFrame
    IdFolderOnFirst = 0x7440,   // + index in AllFolders(): turn that folder on / off
    IdFolderOnLast = 0x745F,
    IdGroupByFolder = 0x7460,
    IdFrameNote = 0x7461,
    IdFramePanel = 0x7462,
};

bool PrefersDarkText(COLORREF c, int alpha) {
    const double lum = (0.2126 * GetRValue(c) + 0.7152 * GetGValue(c) + 0.0722 * GetBValue(c)) / 255.0;
    return alpha >= 140 && lum > 0.6;
}

int BodyAlpha(int opacity) { return Clamp(opacity * 255 / 100, 1, 255); }   // >= 1 keeps the frame clickable
int TitleAlpha(int opacity) { return Clamp(BodyAlpha(opacity) + 60, 90, 255); }
COLORREF TitleColor(COLORREF c) { return MixColor(c, RGB(0, 0, 0), 0.22f); }

HBITMAP MakeSwatchBitmap(COLORREF color, int size) {
    Canvas c;
    if (!c.Resize(size, size)) return nullptr;
    c.Clear();
    c.FillRoundRect(1, 1, size - 1, size - 1, size * 0.22f, Premul(color, 255));
    c.StrokeRoundRect(1, 1, size - 1, size - 1, size * 0.22f, Premul(RGB(128, 128, 128), 220));
    return CreateHBITMAP(c.Snapshot());
}

bool CursorInside(const RECT& wr) {
    POINT pt;
    return GetCursorPos(&pt) && PtInRect(&wr, pt);
}

// The site of a frame's background menu. Windows' New menu asks its site for an INewMenuClient (SID_SNewMenuClient)
// and tells it which item it has just made - "select it" and, for a folder or a file (not a shortcut, which its wizard
// names), "and edit its name" - as it tells Explorer's folder windows and the file dialogs. Without a site the new item
// was just there, somewhere among the others. (The frame is looked up by its id: nothing is kept alive.)
class NewMenuSite final : public IServiceProvider, public IOleWindow, public INewMenuClient {
public:
    NewMenuSite(int frameId, HWND hwnd) : m_id(frameId), m_hwnd(hwnd) {}
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == IID_IUnknown || riid == IID_IServiceProvider) *ppv = static_cast<IServiceProvider*>(this);
        else if (riid == IID_IOleWindow) *ppv = static_cast<IOleWindow*>(this);
        else if (riid == IID_INewMenuClient) *ppv = static_cast<INewMenuClient*>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return (ULONG)InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() override {
        const LONG r = InterlockedDecrement(&m_ref);
        if (r == 0) delete this;
        return (ULONG)r;
    }
    // IServiceProvider: only the New menu's client (nothing else of a folder window is pretended).
    STDMETHODIMP QueryService(REFGUID service, REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        return service == SID_SNewMenuClient ? QueryInterface(riid, ppv) : E_NOINTERFACE;
    }
    // IOleWindow: the frame owns what the menu's commands show (errors, the shortcut wizard).
    STDMETHODIMP GetWindow(HWND* out) override {
        if (!out) return E_POINTER;
        *out = m_hwnd;
        return m_hwnd ? S_OK : E_FAIL;
    }
    STDMETHODIMP ContextSensitiveHelp(BOOL) override { return E_NOTIMPL; }
    // INewMenuClient
    STDMETHODIMP IncludeItems(NMCII_FLAGS* flags) override {
        if (!flags) return E_POINTER;
        *flags = NMCII_ITEMS | NMCII_FOLDERS;   // (everything, as without a site)
        return S_OK;
    }
    STDMETHODIMP SelectAndEditItem(PCIDLIST_ABSOLUTE pidl, NMCSAEI_FLAGS flags) override {
        if (!pidl) return E_INVALIDARG;
        if (Frame* f = App::Get().FindFrame(m_id)) f->OnNewItem(pidl, (flags & NMCSAEI_EDIT) != 0);
        return S_OK;
    }

private:
    LONG m_ref = 1;
    int m_id;
    HWND m_hwnd;
};

// DWM blur behind the window (SetWindowCompositionAttribute / WCA_ACCENT_POLICY).
struct AccentPolicy { int state; int flags; DWORD gradient; int animation; };
struct CompositionData { DWORD attribute; void* data; SIZE_T size; };
using SwcaFn = BOOL(WINAPI*)(HWND, CompositionData*);
void SetBlurBehind(HWND hwnd, bool on) {
    static const SwcaFn fn = reinterpret_cast<SwcaFn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetWindowCompositionAttribute"));
    if (!fn || !hwnd) return;
    AccentPolicy p{on ? 3 /* ACCENT_ENABLE_BLURBEHIND */ : 0, 0, 0, 0};
    CompositionData d{19 /* WCA_ACCENT_POLICY */, &p, sizeof(p)};
    fn(hwnd, &d);
}

} // namespace

// =============================================================================================
// Construction / window
// =============================================================================================
Frame::Frame(const FrameSettings& s)
    : m_s(s), m_tabHidden(s.group != 0 && !s.activeTab), m_token(std::make_shared<std::atomic<uint32_t>>(1u)) {}

Frame::~Frame() { Destroy(); }

bool Frame::Create() {
    HINSTANCE inst = App::Get().Inst();
    WNDCLASSEXW wc{sizeof(wc)};
    if (!GetClassInfoExW(inst, kFrameClass, &wc)) {
        wc = WNDCLASSEXW{sizeof(wc)};
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = &Frame::WndProcThunk;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(IDI_APP));
        wc.lpszClassName = kFrameClass;
        if (!RegisterClassExW(&wc)) return false;
    }

    // Keep the frame reachable on the current monitor layout.
    RECT r = m_s.rect;
    const UINT sysDpi = GetDpiForSystem();
    if (RcW(r) < Px(120, sysDpi) || RcH(r) < Px(60, sysDpi)) {
        r.right = r.left + Px(420, sysDpi);
        r.bottom = r.top + Px(260, sysDpi);
    }
    RECT probe{r.left, r.top, r.right, r.top + Px(28, sysDpi)};
    if (!MonitorFromRect(&probe, MONITOR_DEFAULTTONULL)) {
        const RECT wa = WorkAreaFromRect(r);
        const int w = std::min(RcW(r), RcW(wa)), h = std::min(RcH(r), RcH(wa));
        const int x = Clamp((int)r.left, (int)wa.left, (int)wa.right - w);
        const int y = Clamp((int)r.top, (int)wa.top, (int)wa.bottom - h);
        r = RECT{x, y, x + w, y + h};
    }
    m_s.rect = r;
    m_wr = r;

    m_hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW, kFrameClass, DF_PRODUCT_NAME, WS_POPUP,
                             r.left, r.top, RcW(r), RcH(r), nullptr, nullptr, inst, this);
    if (!m_hwnd) return false;
    m_dpi = GetDpiForWindow(m_hwnd);
    UpdateMetrics();
    m_wr = TargetWindowRect();

    m_tip = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
                            CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, m_hwnd, nullptr, inst, nullptr);
    if (m_tip) {
        TTTOOLINFOW ti{};
        ti.cbSize = sizeof(ti);
        ti.uFlags = TTF_TRACK | TTF_ABSOLUTE;
        ti.hwnd = m_hwnd;
        ti.uId = 1;
        ti.lpszText = const_cast<LPWSTR>(L"");
        SendMessageW(m_tip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
        SendMessageW(m_tip, TTM_SETMAXTIPWIDTH, 0, Px(420, m_dpi));
    }

    m_drop = new FrameDropTarget(this);
    RegisterDragDrop(m_hwnd, m_drop);
    m_blurOn = false;   // (blur behind comes on once the frame is fully there: UpdateBlur)

    InitFolder();
    Layout();
    App::Get().PlaceAboveDesktop(m_hwnd);
    if (IsShown()) {   // an inactive tab stays hidden until it is chosen
        if (FadeOn()) {   // (Effects: it fades in)
            m_show.Set(0.f);
            m_show.Start(1.f, AnimMs(110, 180, 300));
            StartAnim();
        }
        Render();
        ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
    }
    UpdateIdle();
    return true;
}

void Frame::Destroy() {
    if (!m_hwnd) return;
    notecard::Hide(m_s.id, false);   // (what was typed in its card is kept first)
    EndRename(false);
    HideTip();
    UnregisterNotify();
    RevokeDragDrop(m_hwnd);
    if (m_drop) {
        m_drop->Detach();
        m_drop->Release();
        m_drop = nullptr;
    }
    m_token->fetch_add(1);
    HWND h = m_hwnd;
    m_hwnd = nullptr;
    SetWindowLongPtrW(h, GWLP_USERDATA, 0);
    if (m_tip) { DestroyWindow(m_tip); m_tip = nullptr; }
    DestroyWindow(h);
}

LRESULT CALLBACK Frame::WndProcThunk(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    Frame* self = reinterpret_cast<Frame*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        self = static_cast<Frame*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        if (self) self->m_hwnd = hwnd;
    }
    if (self && self->m_hwnd == hwnd) return self->WndProc(msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void Frame::SetVisible(bool visible) {
    m_visible = visible;
    if (!m_hwnd) return;
    if (IsShown()) {
        App::Get().PlaceAboveDesktop(m_hwnd);
        FadeInWindow();
        Render();
        ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
    } else {
        HideTip();
        EndRename(false);
        notecard::Hide(m_s.id, false);
        HideWindow();   // (Effects: fades out first)
    }
}

// =============================================================================================
// Tabs
// =============================================================================================
void Frame::SetTabState(int group, int tab, bool active) {
    const bool wasTabbed = IsTabbed();
    m_s.group = group;
    m_s.tab = group ? tab : 0;
    m_s.activeTab = group != 0 && active;
    if (wasTabbed != IsTabbed()) {   // the title band may appear or go (title bar "never"), tabs <-> title
        UpdateMetrics();
        ClearTextCaches();
        m_wr = TargetWindowRect();
        Layout();
    }
    m_tabMasks.clear();
    Invalidate();
}

void Frame::SetTabHidden(bool hidden) {
    if (m_tabHidden == hidden) return;
    m_tabHidden = hidden;
    if (!m_hwnd) return;
    if (hidden) {
        CancelMode();
        HideTip();
        EndRename(true);
        m_mouseInside = false;
        m_tracking = false;
        m_hot = Hit{};
        m_peek = false;
        KillTimer(m_hwnd, TmrPeekOpen);
        KillTimer(m_hwnd, TmrPeekClose);
        notecard::Hide(m_s.id, false);
        HideWindow();   // (Effects: it fades out above the tab shown now)
    } else if (m_visible) {
        AdoptMonitorDpi();
        if (m_hideAfterFade) {   // (it was fading out: it stays)
            m_hideAfterFade = false;
            SetWindowLongPtrW(m_hwnd, GWL_EXSTYLE, GetWindowLongPtrW(m_hwnd, GWL_EXSTYLE) & ~WS_EX_TRANSPARENT);
        }
        m_show.Set(1.f);   // (shown at once, under the tab that fades out)
        ApplyGeometry();   // renders at the group's place
        ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
        if (m_peek) SetTimer(m_hwnd, TmrPeekClose, 450, nullptr);   // closes when the mouse is not over it
    }
}

// A tab that appears in its group's place (perhaps on a monitor with another DPI than where its window
// was) takes that DPI first, so the shared rectangle is never scaled a second time by WM_DPICHANGED.
void Frame::AdoptMonitorDpi() {
    UINT dx = 96, dy = 96;
    const HMONITOR mon = MonitorFromRect(&m_s.rect, MONITOR_DEFAULTTONEAREST);
    if (!mon || FAILED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy)) || !dx || dx == m_dpi) return;
    m_dpi = dx;
    m_tabMasks.clear();
    OnFontsChanged();
}

void Frame::SetGeometry(const RECT& rect, bool collapsed, bool peek) {
    const bool collapseChanged = m_s.collapsed != collapsed;
    m_s.rect = rect;
    m_s.collapsed = collapsed;
    m_peek = collapsed && peek;
    if (collapseChanged) UpdateMetrics();   // the title band of "never" frames
    if (IsShown()) {
        AdoptMonitorDpi();
        ApplyGeometry();
    } else {
        m_wr = TargetWindowRect();
        Layout();
    }
}

void Frame::ApplyLookFrom(const FrameSettings& src) {
    FrameSettings s = m_s;
    CopyLook(src, s);
    ApplySettings(s);
}

std::wstring Frame::TipText() const {
    if (IsItemsView()) {
        const size_t n = m_items.size();
        const std::wstring filters = HasFilters(m_s) ? L"\nFilters: " + FilterSummary() : std::wstring();
        if (HasOwnFolder()) return (n == 1 ? std::wstring(L"1 item") : std::to_wstring(n) + L" items") + L"\n" + m_s.folder + filters;
        return (n == 1 ? std::wstring(L"1 icon from the desktop") : std::to_wstring(n) + L" icons from the desktop") + filters;
    }
    if (m_state == State::NeedsFolder) return TitleText();
    std::wstring where = m_curPath.empty() ? TitleText() : m_curPath;
    if (m_library && m_history.empty()) {   // the folders it shows
        where.clear();
        for (const auto& f : ShownFolders()) where += (where.empty() ? L"" : L"\n") + f;
    }
    return m_history.empty() && HasFilters(m_s) ? where + L"\nFilters: " + FilterSummary() : where;
}

int Frame::TabSlotIndex(const std::vector<TabSlot>& slots, int frameId) const {
    for (size_t i = 0; i < slots.size(); ++i)
        if (slots[i].id == frameId) return (int)i;
    return -1;
}

RECT Frame::TabStripRect() const {
    return RECT{0, m_m.titleH, RcW(m_wr), m_m.titleH + m_m.tabsH};
}

// The strip of tabs under the title bar, like a browser's: tabs of one width - as wide as the longest name needs,
// within limits - or each as wide as its name (Settings → Tabs). They get narrower together when they don't fit;
// then "+" (a new tab). When they don't fit even at their narrowest, the strip shows the ones around the tab you see
// and "⌄" at the right end lists them all.
Frame::TabStrip Frame::LayoutTabStrip() const {
    TabStrip ts;
    if (!IsTabbed() || m_m.tabsH <= 0 || !m_hwnd) return ts;
    const std::vector<Frame*> members = App::Get().GroupMembers(m_s.group);
    const int n = (int)members.size();
    if (n == 0) return ts;
    const auto P = [this](int v) { return Px(v, m_dpi); };
    const int W = RcW(m_wr);
    const int top = m_m.titleH + m_m.tabGap, bottom = m_m.titleH + m_m.tabsH;
    const int left = P(8), right = std::max(left, W - P(8));
    const int btn = std::max(P(16), std::min(P(24), bottom - top - P(2)));   // "+" and "⌄"
    const int by = top + (bottom - top - btn) / 2;
    const int addRoom = m_s.tabAdd ? btn + P(8) : 0;
    const int minW = P(48), maxW = P(180);
    TextRenderer& tr = App::Get().Text();
    std::vector<int> want((size_t)n);   // what each tab needs: its icon, its name, room for the x
    for (int i = 0; i < n; ++i) {
        const ImagePtr icon = m_s.tabIcons ? members[i]->TitleIcon() : nullptr;
        const int w = P(12) + (icon ? icon->w + P(6) : 0) + tr.TextWidth(m_fontTab, members[i]->TabLabel()) + P(10) +
                      (m_s.tabClose ? P(16) + P(4) : 0);
        want[(size_t)i] = Clamp(w, P(m_s.tabWidth == 1 ? 56 : 96), maxW);
    }
    int avail = std::max(0, right - left - addRoom);
    int first = 0, count = n;
    if (avail < n * minW) {   // too many to fit: the ones around the tab you see, and the list of all
        ts.more = RECT{right - btn, by, right, by + btn};
        avail = std::max(0, avail - btn - P(4));
        count = Clamp(avail / minW, 1, n);
        int shown = 0;
        for (int i = 0; i < n; ++i)
            if (members[i] == this) shown = i;
        first = shown < count ? 0 : shown - count + 1;
    }
    std::vector<int> w((size_t)count);
    if (m_s.tabWidth == 1 && count == n) {   // each as wide as its name: when they don't fit, the narrow ones keep theirs
        std::vector<int> order((size_t)count);
        for (int i = 0; i < count; ++i) order[(size_t)i] = i;
        std::sort(order.begin(), order.end(), [&](int x, int y) { return want[(size_t)x] < want[(size_t)y]; });
        int remaining = avail, rest = count;
        for (int i : order) {
            const int share = remaining / std::max(1, rest);
            w[(size_t)i] = std::max(std::min(minW, share), std::min(want[(size_t)i], share));
            remaining -= w[(size_t)i];
            --rest;
        }
    } else {   // one width: what the longest name needs
        int need = 0;
        for (int i = first; i < first + count; ++i) need = std::max(need, want[(size_t)i]);
        std::fill(w.begin(), w.end(), std::max(std::min(need, avail / count), std::min(minW, avail)));
    }
    int x = left;
    for (int k = 0; k < count; ++k) {
        const int i = first + k;
        TabSlot s;
        s.id = members[i]->Id();
        s.frame = members[i];
        s.active = members[i] == this;
        s.rc = RECT{x, top, x + w[(size_t)k], bottom};
        ts.slots.push_back(s);
        x += w[(size_t)k];
    }
    if (m_s.tabAdd) ts.add = RECT{x + P(4), by, x + P(4) + btn, by + btn};
    return ts;
}

RECT Frame::TabCloseRect(const RECT& tab) const {
    const int s = Px(16, m_dpi), r = tab.right - Px(8, m_dpi), y = (tab.top + tab.bottom - s) / 2;
    return RECT{r - s, y, r, y + s};
}

bool Frame::TabCloseFits(const RECT& tab) const { return m_s.tabClose && RcW(tab) >= Px(64, m_dpi); }

// A tab being dragged is drawn where the mouse has it, along the strip.
RECT Frame::DraggedTabRect(const TabStrip& ts, const RECT& rc) const {
    if (ts.slots.empty()) return rc;
    const int l = ts.slots.front().rc.left, r = ts.slots.back().rc.right;
    RECT out = rc;
    OffsetRect(&out, Clamp(m_dragTabX - m_dragTabGrabX, l, std::max(l, r - (int)RcW(rc))) - rc.left, 0);
    return out;
}

int Frame::TabIdAt(POINT screenPt) const {
    if (!IsTabbed() || !m_hwnd || IsCollapsedNow()) return 0;
    POINT pt = screenPt;
    ScreenToClient(m_hwnd, &pt);
    const RECT strip = TabStripRect();
    if (!PtInRect(&strip, pt)) return 0;
    for (const TabSlot& s : TabSlots())
        if (PtInRect(&s.rc, pt)) return s.id;
    return 0;
}

void Frame::SetDropTab(int frameId) {
    if (m_dropTabId == frameId) return;
    m_dropTabId = frameId;
    Invalidate();
}

void Frame::SetMergeHover(bool on) {
    if (m_mergeHover == on) return;
    m_mergeHover = on;   // (no peek / raise: the frame being dragged must stay on top)
    Invalidate();
}

void Frame::ContinueMoveFrom(POINT screenPt) {
    if (!m_hwnd) return;
    m_mode = Mode::Moving;
    m_downScreen = screenPt;
    m_downRect = m_wr;
    m_pressTabId = 0;
    SetCapture(m_hwnd);
    App::Get().RaiseAmongFrames(m_hwnd);
    UpdateMergeTarget(screenPt);
    Invalidate();
}

void Frame::UpdateMergeTarget(POINT screenPt) {
    Frame* t = App::Get().MergeTargetAt(screenPt, this);
    const int id = t ? t->Id() : 0;
    if (id != m_mergeTargetId) {
        if (Frame* old = App::Get().FindFrame(m_mergeTargetId)) old->SetMergeHover(false);
        m_mergeTargetId = id;
        if (t) t->SetMergeHover(true);
        Invalidate();   // see-through while it would be dropped in as a tab
    }
    if (id) ShowTip(L"Drop to add as a tab");
    else if (m_tipShown) HideTip();
}

void Frame::ClearMergeTarget() {
    if (!m_mergeTargetId) return;
    if (Frame* old = App::Get().FindFrame(m_mergeTargetId)) old->SetMergeHover(false);
    m_mergeTargetId = 0;
    HideTip();
    Invalidate();
}

// Dragging a tab, as in a browser: along the strip it changes the tab order; pulled away from the strip (or out of
// the frame at a side) it leaves the group and becomes a frame of its own that follows the mouse.
void Frame::DragTab(POINT pt) {
    m_dragTabX = pt.x;
    const int away = Px(28, m_dpi);   // this far from the strip, the tab leaves the frame
    const int W = RcW(m_wr);
    Frame* tab = App::Get().FindFrame(m_dragTabId);
    if (!tab || !IsTabbed() || tab->Group() != m_s.group) { CancelMode(); return; }
    const RECT strip = TabStripRect();
    if (pt.y < strip.top - away || pt.y > strip.bottom + away || pt.x < -away || pt.x > W + away) {
        POINT sp = pt;
        ClientToScreen(m_hwnd, &sp);
        const int grab = m_dragTabGrabX;
        m_mode = Mode::None;
        m_dragTabId = 0;
        if (GetCapture() == m_hwnd) ReleaseCapture();
        Invalidate();
        App::Get().TearOffTab(tab, sp, grab);
        return;
    }
    const std::vector<TabSlot> slots = TabSlots();
    const int from = TabSlotIndex(slots, tab->Id());
    if (from < 0) return;
    const int center = pt.x - m_dragTabGrabX + RcW(slots[from].rc) / 2;
    int to = from;
    while (to > 0 && center < (slots[to - 1].rc.left + slots[to - 1].rc.right) / 2) --to;
    while (to + 1 < (int)slots.size() && center > (slots[to + 1].rc.left + slots[to + 1].rc.right) / 2) ++to;
    if (to != from) App::Get().MoveTab(tab, to);
    Invalidate();
}

void Frame::OnTitleChanged() {
    m_titleMaskW = -1;
    if (m_hwnd) SetWindowTextW(m_hwnd, TitleText().c_str());
    if (IsTabbed()) App::Get().RefreshTabStrip(m_s.group);
    Invalidate();
}

void Frame::ApplySettings(const FrameSettings& s) {
    const FrameSettings old = m_s;
    m_s = s;
    m_s.id = old.id;
    m_s.rect = old.rect;
    m_s.collapsed = old.collapsed;
    if (m_s.folder != old.folder || m_s.kind != old.kind || m_s.store != old.store || m_s.moreFolders != old.moreFolders ||
        m_s.offFolders != old.offFolders) {
        UpdateMetrics();
        ClearTextCaches();
        InitFolder();
        ApplyGeometry();
        return;
    }
    const bool metrics = m_s.view != old.view || m_s.iconSize != old.iconSize || m_s.spacing != old.spacing ||
                         m_s.labelFont != old.labelFont || m_s.labelSize != old.labelSize ||
                         m_s.labelLines != old.labelLines || m_s.titleFont != old.titleFont ||
                         m_s.titleSize != old.titleSize || m_s.titleBold != old.titleBold ||
                         m_s.titleMode != old.titleMode || m_s.radius != old.radius || m_s.titleItalic != old.titleItalic ||
                         m_s.titleBar != old.titleBar || m_s.titleSpacing != old.titleSpacing;
    if (metrics) {
        UpdateMetrics();
        ClearTextCaches();
    }
    if (m_s.view != old.view || m_s.iconSize != old.iconSize || m_s.thumbnails != old.thumbnails) ResetIcons();
    if (m_s.sort != old.sort || m_s.sortDesc != old.sortDesc || m_s.foldersFirst != old.foldersFirst ||
        m_s.groupByFolder != old.groupByFolder)
        SortItems();
    if (m_s.titleUpper != old.titleUpper || m_s.titleCount != old.titleCount || m_s.titleIcon != old.titleIcon) {
        m_titleMaskW = -1;   // (the title is drawn again)
        m_tabMasks.clear();
    }
    if (m_s.showHidden != old.showHidden || m_s.showExtensions != old.showExtensions || m_s.showOnly != old.showOnly ||
        m_s.hidePatterns != old.hidePatterns || m_s.hideOlderDays != old.hideOlderDays || m_s.minSizeMB != old.minSizeMB ||
        m_s.filesOnly != old.filesOnly)
        Refresh();
    if (m_s.folderSizes != old.folderSizes) RequestFolderSizes();
    if (m_s.blur != old.blur) UpdateBlur();
    if (metrics) m_tabMasks.clear();
    // Effects
    if (m_s.picture != old.picture) {
        m_picture.reset();
        m_pictureFile.clear();
        m_pictureFit = Image{};
    }
    if (!m_s.tint && old.tint)
        for (auto& it : m_items) {
            it->tinted.reset();
            it->tintSrc.reset();
        }
    if (!m_s.glow) m_glow.Set(0.f);
    else if (!old.glow) UpdateGlow();
    if (m_s.idleFade != old.idleFade || m_s.idleOpacity != old.idleOpacity) {
        m_idleSince = 0;
        UpdateIdle();
    }
    OnTitleChanged();
    ApplyGeometry();
    if (m_s.note != old.note || m_s.noteColor != old.noteColor || m_s.notePinned != old.notePinned) notecard::Refresh(m_s.id);
    if (m_s.titleMode != old.titleMode) App::Get().RequestIconSync();
}

RECT Frame::ReservedRect() const {
    RECT r = m_s.rect;
    if (m_s.collapsed) r.bottom = r.top + std::max(m_m.titleH, Px(28, m_dpi));
    return r;
}

int Frame::IconSizeDip() const {
    if (m_s.iconSize > 0) return m_s.iconSize;
    switch (m_s.view) {
    case ViewMode::XLarge: return 96;
    case ViewMode::Large: return 48;
    case ViewMode::Medium: return 32;
    case ViewMode::Tiles: return 48;
    default: return 16;
    }
}

// Ctrl+wheel: continuous icon sizes in the icon views, then Small icons -> List -> Details.
void Frame::Zoom(int steps) {
    static const int kSizes[] = {24, 32, 40, 48, 56, 64, 72, 80, 96, 112, 128, 144, 160, 192, 224, 256};
    const int nSizes = (int)ARRAYSIZE(kSizes);
    auto isIcons = [](ViewMode v) { return v == ViewMode::XLarge || v == ViewMode::Large || v == ViewMode::Medium; };
    auto setIcons = [&](int size) {
        m_s.iconSize = size;
        m_s.view = size <= 40 ? ViewMode::Medium : (size <= 72 ? ViewMode::Large : ViewMode::XLarge);
    };
    const FrameSettings before = m_s;
    for (; steps != 0; steps += steps > 0 ? -1 : 1) {
        const bool up = steps > 0;
        if (isIcons(m_s.view)) {
            const int cur = IconSizeDip();
            int idx = 0;
            for (int i = 0; i < nSizes; ++i)
                if (std::abs(kSizes[i] - cur) < std::abs(kSizes[idx] - cur)) idx = i;
            if (up) { if (idx + 1 < nSizes) setIcons(kSizes[idx + 1]); }
            else if (idx > 0) setIcons(kSizes[idx - 1]);
            else { m_s.view = ViewMode::Small; m_s.iconSize = 0; }
        } else {
            switch (m_s.view) {
            case ViewMode::Details: if (up) m_s.view = ViewMode::List; break;
            case ViewMode::List: m_s.view = up ? ViewMode::Small : ViewMode::Details; break;
            case ViewMode::Small: if (up) setIcons(kSizes[0]); else m_s.view = ViewMode::List; break;
            case ViewMode::Tiles: if (up) setIcons(48); else m_s.view = ViewMode::Small; break;
            default: break;
            }
        }
    }
    if (m_s.view != before.view || m_s.iconSize != before.iconSize) OnViewChanged();
}

void Frame::OnFontsChanged() {
    UpdateMetrics();
    ClearTextCaches();
    m_sourceMasks.clear();
    ResetIcons();
    m_titleIcon.reset();
    if (m_cur) PostTitleIconJob(m_s.id, m_folderGen, m_cur.get(), Px(16, m_dpi));
    if (m_tip) SendMessageW(m_tip, TTM_SETMAXTIPWIDTH, 0, Px(420, m_dpi));
    ApplyGeometry();
}

// =============================================================================================
// Folder state / navigation
// =============================================================================================
void Frame::InitFolder() {
    EndRename(false);
    CancelClickRename();
    HideTip();
    UnregisterNotify();
    m_history.clear();
    m_items.clear();
    m_typeHidden.clear();
    m_filterText.clear();
    m_typed.clear();
    m_byUid.clear();
    m_folder.Reset();
    m_deskDir.Reset();
    m_missingSince.clear();
    m_titleIcon.reset();
    m_scroll = m_scrollTarget = 0;
    m_anchor = m_focus = -1;
    m_token->fetch_add(1);
    ++m_navGen;
    ++m_folderGen;
    m_cur.reset();
    m_root.reset();
    m_curName.clear();
    m_curPath.clear();
    m_loading = m_showLoading = false;
    m_notLinks.clear();
    if (HasOwnFolder() && m_s.folder.empty()) {   // (a frame made while its folder could not be created)
        m_s.folder = fileops::CreateFrameFolder(m_s.title.empty() ? std::wstring(kDesktopItemsTitle) : m_s.title);
        if (!m_s.folder.empty()) App::Get().SaveSoon();
    }
    if (KeepsFilesOnDesktop()) {
        // The desktop namespace (own + public desktop + This PC, ...), filtered to the frame's items.
        // New items, pastes and other drops go to the user's Desktop folder, as on the desktop itself.
        m_root = shell::DesktopRoot();
        m_cur = ClonePidl(m_root.get());
        if (PidlPtr dir = shell::ParseName(KnownFolderPath(FOLDERID_Desktop))) shell::BindFolder(dir.get(), m_deskDir);
        m_state = m_cur ? State::Loading : State::Missing;
        if (m_cur) BeginLoad(true);
        return;
    }
    if (m_s.folder.empty()) {
        m_state = State::NeedsFolder;
        return;
    }
    const std::vector<std::wstring> on = ShownFolders();
    std::wstring shown = on.empty() ? m_s.folder : on.front();
    m_library = false;
    m_sourceMasks.clear();
    m_groupMasks.clear();
    if (on.size() >= 2) {   // several folders: a Windows library of them shows their items side by side
        const std::wstring lib = LibraryFile();
        if (shell::WriteLibrary(lib, on)) {
            shown = lib;
            m_library = true;
        } else {
            Log(L"frame %d: no library of its folders could be made - it shows %s only", m_s.id, shown.c_str());
        }
    }
    PidlPtr p = shell::ParseName(shown);
    if (!p) {
        m_state = State::Missing;
        return;
    }
    m_root = ClonePidl(p.get());
    m_cur = std::move(p);
    m_state = State::Loading;
    BeginLoad(true);
}

std::vector<std::wstring> Frame::AllFolders() const {
    std::vector<std::wstring> v;
    if (!m_s.folder.empty()) v.push_back(m_s.folder);
    if (m_s.kind == FrameKind::Folder)
        for (const auto& m : m_s.moreFolders)
            if (!m.empty()) v.push_back(m);
    return v;
}

std::vector<std::wstring> Frame::ShownFolders() const {
    std::vector<std::wstring> v;
    for (const auto& f : AllFolders())
        if (std::none_of(m_s.offFolders.begin(), m_s.offFolders.end(), [&](const std::wstring& o) { return fileops::SamePath(o, f); }))
            v.push_back(f);
    if (v.empty()) v = AllFolders();   // (never none: all of them then)
    return v;
}

std::wstring Frame::LibraryFile() const { return Config::Directory() + L"\\libraries\\Frame" + std::to_wstring(m_s.id) + L".library-ms"; }

int Frame::TitleSpacingPx() const { return m_s.titleSpacing <= 0 ? 0 : Px(m_s.titleSpacing == 1 ? 1 : 2, m_dpi); }

ImagePtr Frame::TitleIcon() const {
    if (m_s.titleIcon == L"-") return nullptr;           // no icon
    if (m_s.titleIcon.empty()) return m_titleIcon;      // the folder's own icon
    const int size = std::max(Px(14, m_dpi), std::min(m_titleLineH + Px(2, m_dpi), Px(24, m_dpi)));
    const COLORREF color = TitleTextRgb();
    const std::wstring key = m_s.titleIcon + L"|" + std::to_wstring(size) + L"|" + std::to_wstring(color);
    if (key != m_titleEmojiKey) {   // an emoji or symbol: drawn when it (or its size / color) changes
        m_titleEmoji = emoji::Render(m_s.titleIcon, size, color);
        m_titleEmojiKey = key;
    }
    return m_titleEmoji ? m_titleEmoji : m_titleIcon;
}

static std::wstring UpperCase(const std::wstring& t) {
    if (t.empty()) return t;
    std::wstring up(t.size() * 2 + 8, L'\0');
    const int n = LCMapStringEx(LOCALE_NAME_USER_DEFAULT, LCMAP_UPPERCASE | LCMAP_LINGUISTIC_CASING, t.c_str(), (int)t.size(), up.data(),
                                (int)up.size(), nullptr, nullptr, 0);
    return n > 0 ? std::wstring(up.c_str(), (size_t)n) : t;
}

std::wstring Frame::TitleLine() const {
    std::wstring t = TitleText();
    // (also while a refresh runs: the count does not blink)
    if (m_s.titleCount && m_state == State::Normal) t += L"  ·  " + std::to_wstring(m_items.size());
    return m_s.titleUpper ? UpperCase(t) : t;
}

std::wstring Frame::TabLabel() const { return m_s.titleUpper ? UpperCase(TitleText()) : TitleText(); }

std::wstring Frame::SeveralTitle() const {
    const std::vector<std::wstring> all = ShownFolders();
    auto nameOf = [](const std::wstring& path) {
        PidlPtr p = shell::ParseName(path);
        std::wstring n = p ? shell::NameOf(p.get(), SIGDN_NORMALDISPLAY) : std::wstring();
        return n.empty() ? fileops::FileNameOf(path) : n;
    };
    if (all.empty()) return std::wstring();
    if (all.size() == 1) return nameOf(all[0]);
    return nameOf(all[0]) + (all.size() == 2 ? L" + " + nameOf(all[1]) : L" + " + std::to_wstring(all.size() - 1) + L" more");
}

int Frame::SourceOf(const Item& it) const {
    if (it.full.empty()) return -1;
    const std::wstring parent = fileops::ParentOf(it.full);
    const std::vector<std::wstring> all = AllFolders();
    for (size_t i = 0; i < all.size(); ++i)
        if (fileops::SamePath(parent, all[i])) return (int)i;
    return -1;
}

void Frame::RenderSource(Canvas& c, Item& it, int ix, int iy, int icon) {
    // Several folders: a small badge with the folder's first letter, in a color of its own, shows where an item is.
    static const COLORREF kSourceColors[] = {RGB(0, 120, 212), RGB(202, 80, 16), RGB(16, 124, 16), RGB(136, 23, 152),
                                             RGB(0, 140, 170), RGB(194, 57, 140), RGB(100, 100, 100), RGB(164, 38, 44)};
    if (it.source == -2) it.source = SourceOf(it);
    if (it.source < 0) return;
    const auto P = [this](int v) { return Px(v, m_dpi); };
    const int d = Clamp(icon * 2 / 5, (int)P(11), (int)P(15));
    const int x1 = ix + icon + P(2), y1 = iy + icon + P(1), x0 = x1 - d, y0 = y1 - d;
    c.FillRoundRect(x0 - P(1), y0 - P(1), x1 + P(1), y1 + P(1), (float)P(3), Premul(RGB(255, 255, 255), 235));
    c.FillRoundRect(x0, y0, x1, y1, (float)P(2), Premul(kSourceColors[it.source % ARRAYSIZE(kSourceColors)], 255));
    if ((int)m_sourceMasks.size() <= it.source) m_sourceMasks.resize((size_t)it.source + 1);
    Mask& m = m_sourceMasks[it.source];
    if (m.Empty()) {
        const std::vector<std::wstring> all = AllFolders();
        if (it.source >= (int)all.size()) return;
        std::wstring name = fileops::FileNameOf(all[it.source]);
        if (name.empty()) name = all[it.source];
        const wchar_t letter[2] = {name.empty() ? L'?' : (wchar_t)towupper(name[0]), 0};
        const FontInfo& fi = App::Get().GetFont(m_s.labelFont, -std::max(6, d * 3 / 4), FW_BOLD);
        App::Get().Text().Render(fi.font, letter, d, 0, DT_SINGLELINE | DT_CENTER | DT_NOPREFIX, m);
    }
    c.DrawMask(m, x0 - 1, y0 + (d - (m.h - 2)) / 2 - 1, Premul(RGB(255, 255, 255), 255));
}

void Frame::BeginLoad(bool newFolder) {
    if (!m_cur || !m_hwnd) return;
    ++m_navGen;
    if (newFolder) {
        m_newItem = NewItem{};   // (made in the folder it showed before)
        ++m_folderGen;
        m_curName = shell::NameOf(m_cur.get(), SIGDN_NORMALDISPLAY);
        m_curPath = shell::NameOf(m_cur.get(), SIGDN_DESKTOPABSOLUTEEDITING);
        m_curFsPath = m_library && m_history.empty() ? std::wstring() : shell::NameOf(m_cur.get(), SIGDN_FILESYSPATH);
        PostTitleIconJob(m_s.id, m_folderGen, m_cur.get(), Px(16, m_dpi));
        OnTitleChanged();
    }
    m_loading = true;
    m_showLoading = false;
    SetTimer(m_hwnd, TmrLoading, 300, nullptr);
    // Watched from the moment it is listed. A refresh keeps the registration (each one is a call into Explorer; one
    // that Windows refused is tried again on its own timer).
    if (newFolder) RegisterNotify();
    PostEnumJob(m_s.id, m_navGen, m_cur.get(), m_s.showHidden, (KeepsFilesOnDesktop() && IsItemsView()) || (m_library && m_history.empty()));
    Invalidate();
}

void Frame::Refresh() {
    if (m_state == State::Missing) {
        InitFolder();
        Layout();
        Invalidate();
        return;
    }
    if (m_cur && m_state != State::NeedsFolder) BeginLoad(false);
}

void Frame::NavigateTo(PidlPtr target, bool pushHistory) {
    if (!target) return;
    EndRename(false);
    CancelClickRename();
    HideTip();
    if (pushHistory && m_cur) m_history.push_back(std::move(m_cur));
    m_cur = std::move(target);
    m_items.clear();
    m_typeHidden.clear();
    m_filterText.clear();
    m_typed.clear();
    m_byUid.clear();
    m_folder.Reset();
    m_titleIcon.reset();
    m_scroll = m_scrollTarget = 0;
    m_anchor = m_focus = -1;
    m_token->fetch_add(1);
    m_state = State::Loading;
    BeginLoad(true);
    Layout();
    Invalidate();
}

void Frame::GoBack() {
    if (m_history.empty()) return;
    PidlPtr prev = std::move(m_history.back());
    m_history.pop_back();
    NavigateTo(std::move(prev), false);
}

Frame::OpenKind Frame::OpenTargetOf(int index, PidlPtr& target) const {
    target.reset();
    if (!m_cur || !m_folder || index < 0 || index >= (int)m_items.size()) return OpenKind::Verb;
    const Item& it = *m_items[index];
    SFGAOF attrs = it.attrs;
    if (it.attrs & SFGAO_LINK) target = shell::LinkTarget(m_folder.Get(), it.child.get(), m_hwnd, attrs);
    else if (shell::IsBrowsableFolder(it.attrs)) target.reset(ILCombine(m_cur.get(), it.child.get()));
    if (target) {
        if (shell::OpensInFrame(attrs)) return OpenKind::InFrame;
        if (shell::IsVirtualFolder(attrs)) return OpenKind::OwnWindow;
        target.reset();
    }
    return OpenKind::Verb;   // files, .zip, shortcuts to them
}

bool Frame::TryNavigateInto(int index) {
    PidlPtr target;
    if (OpenTargetOf(index, target) != OpenKind::InFrame) return false;
    NavigateTo(std::move(target), true);
    return true;
}

bool Frame::OpenFolderItem(int index) {
    PidlPtr target;
    switch (OpenTargetOf(index, target)) {
    case OpenKind::InFrame:
        NavigateTo(std::move(target), true);
        return true;
    case OpenKind::OwnWindow:
        // Like a double-click on the desktop: the Recycle Bin opens its own window, and the frame never waits
        // for it (it looks at every drive - a sleeping external disk takes seconds to answer).
        return shell::OpenFolderWindow(target.get());
    default:
        return false;
    }
}

std::vector<std::wstring> Frame::WatchedFolders() const {
    // The file system folders behind what the frame shows.
    std::vector<std::wstring> v;
    if (KeepsFilesOnDesktop() && IsItemsView()) {   // the desktop merges two folders
        v.push_back(KnownFolderPath(FOLDERID_Desktop));
        v.push_back(KnownFolderPath(FOLDERID_PublicDesktop));
    } else if (m_library && m_history.empty()) {    // a library of several folders: each of them
        v = ShownFolders();
    } else if (!m_curFsPath.empty()) {
        v.push_back(m_curFsPath);
    }
    v.erase(std::remove_if(v.begin(), v.end(), [](const std::wstring& f) { return f.empty(); }), v.end());
    return v;
}

void Frame::RegisterNotify() {
    UnregisterNotify();
    if (!m_cur || !m_hwnd) return;
    m_notifyHeals = 0;
    RegisterShellNotify();
    // ... and its folders, watched without Explorer: they are what tells the frame when Explorer has lost the
    // registration (or never made it).
    FILETIME now{};
    GetSystemTimeAsFileTime(&now);
    const int id = m_s.id;
    folderwatch::Watch(id, WatchedFolders(), now, [id] {
        if (Frame* f = App::Get().FindFrame(id)) f->OnFolderTouched();
    });
}

void Frame::RegisterShellNotify() {
    if (m_notifyId) {
        SHChangeNotifyDeregister(m_notifyId);
        m_notifyId = 0;
    }
    KillTimer(m_hwnd, TmrNotifyRetry);
    if (!m_cur || !m_hwnd) return;
    std::vector<SHChangeNotifyEntry> e;
    e.push_back(SHChangeNotifyEntry{m_cur.get(), FALSE});
    std::vector<PidlPtr> watched;
    // The desktop and a library merge folders: they are watched directly too.
    if ((KeepsFilesOnDesktop() && IsItemsView()) || (m_library && m_history.empty()))
        for (const auto& f : WatchedFolders()) watched.push_back(shell::ParseName(f));
    for (const auto& w : watched)
        if (w) e.push_back(SHChangeNotifyEntry{w.get(), FALSE});
    SetLastError(0);
    m_notifyId = SHChangeNotifyRegister(m_hwnd, SHCNRF_ShellLevel | SHCNRF_InterruptLevel | SHCNRF_NewDelivery,
                                        SHCNE_ALLEVENTS, WM_DF_SHELLNOTIFY, (int)e.size(), e.data());
    m_notifyAt = GetTickCount64();
    if (m_notifyId) {
        m_notifyRetries = 0;
    } else {
        // (seen: error 8, "not enough memory", in bursts - the folder watch keeps the frame up to date meanwhile)
        const DWORD err = GetLastError(), wait = folderwatch::RetryWait(++m_notifyRetries);
        Log(L"frame %d: Windows refused its change notifications (error %lu) - tried again in %lu s", m_s.id, err, wait / 1000);
        SetTimer(m_hwnd, TmrNotifyRetry, wait, nullptr);
    }
}

void Frame::UnregisterNotify() {
    if (m_notifyId) {
        SHChangeNotifyDeregister(m_notifyId);
        m_notifyId = 0;
    }
    if (m_hwnd) {
        KillTimer(m_hwnd, TmrNotifyRetry);
        KillTimer(m_hwnd, TmrNotifyCheck);
    }
    m_touchedAt = 0;
    folderwatch::Unwatch(m_s.id);
}

void Frame::OnFolderTouched() {
    // A folder it shows changed (the folder watch): listed again - and if Windows' change notifications said nothing
    // about it, Explorer no longer has the frame's registration: it is made again.
    if (!m_hwnd || !m_cur || m_state == State::NeedsFolder) return;
    SetTimer(m_hwnd, TmrRefresh, 200, nullptr);
    // (checked once, a moment after the first change found - a folder that keeps changing is checked too)
    if (!m_touchedAt) {
        m_touchedAt = GetTickCount64();
        SetTimer(m_hwnd, TmrNotifyCheck, kNotifyCheckMs, nullptr);
    }
}

void Frame::OnExplorerRestarted() {
    // Explorer keeps the change notification registrations: a new Explorer has none of them. What changed meanwhile
    // is listed again.
    if (!m_hwnd || !m_cur || m_state == State::NeedsFolder) return;
    RegisterShellNotify();
    Refresh();
}

void Frame::OnEnumResult(uint32_t navGen, HRESULT hr, std::vector<ItemInfo>& infos) {
    if (!m_hwnd || navGen != m_navGen) return;
    m_loading = false;
    m_showLoading = false;
    KillTimer(m_hwnd, TmrLoading);
    if (FAILED(hr)) {
        if (!m_history.empty()) { GoBack(); return; }
        if (m_root && m_cur && !ILIsEqual(m_root.get(), m_cur.get())) { NavigateTo(ClonePidl(m_root.get()), false); return; }
        m_items.clear();
        m_typeHidden.clear();
        m_byUid.clear();
        m_folder.Reset();
        m_state = State::Missing;
        Layout();
        Invalidate();
        return;
    }
    if (!m_folder) shell::BindFolder(m_cur.get(), m_folder);

    if (IsItemsView() && HasOwnFolder()) {
        SyncFolderItems(infos);   // it shows its folder: the order list follows what is in there
    } else if (IsItemsView()) {
        // A desktop item frame lists only the desktop items it holds.
        std::unordered_set<std::wstring> held, present;
        for (const auto& k : m_s.items) held.insert(shell::FoldKey(k));
        infos.erase(std::remove_if(infos.begin(), infos.end(), [&](const ItemInfo& info) {
                        if (info.full.empty()) return true;
                        std::wstring f = shell::FoldKey(info.full);
                        if (!held.count(f)) return true;
                        present.insert(std::move(f));
                        return false;
                    }),
                    infos.end());
        PruneMissingItems(present);
    }
    // The frame's filters (Settings → Folder → Filters) apply at its top level; browsing a subfolder shows it all.
    if (m_history.empty() && HasFilters(m_s))
        infos.erase(std::remove_if(infos.begin(), infos.end(), [&](const ItemInfo& info) { return !PassesFilters(info); }), infos.end());

    // Merge with the previous listing so icons, labels and selection survive refreshes.
    std::wstring focusKey;
    if (m_focus >= 0 && m_focus < (int)m_items.size()) focusKey = m_items[m_focus]->key;
    std::unordered_map<std::wstring, std::unique_ptr<Item>> old;
    old.reserve(m_items.size() + m_typeHidden.size());
    for (auto* list : {&m_items, &m_typeHidden})
        for (auto& it : *list) {
            const std::wstring k = it->key;
            old.emplace(k, std::move(it));
        }
    m_typeHidden.clear();
    std::vector<std::unique_ptr<Item>> next;
    next.reserve(infos.size());
    for (auto& info : infos) {
        // "Always show file extensions": use the real file name instead of the display name.
        if (m_s.showExtensions && (info.attrs & SFGAO_FILESYSTEM) && !shell::IsBrowsableFolder(info.attrs) && !info.key.empty())
            info.name = info.key;
        auto it = std::make_unique<Item>();
        auto o = old.find(info.key);
        if (o != old.end() && o->second) {
            Item& prev = *o->second;
            if (CompareFileTime(&prev.mtime, &info.mtime) == 0 && prev.size == info.size && prev.attrs == info.attrs &&
                prev.iconState == Item::IconReady) {
                it->icon = prev.icon;
                it->iconState = Item::IconReady;
                it->binIcon = prev.binIcon;
            }
            if (prev.name == info.name) {
                it->label = std::move(prev.label);
                it->labelShadow = std::move(prev.labelShadow);
                it->labelKey = prev.labelKey;
            }
            it->selected = prev.selected;
        }
        it->uid = m_nextUid++;
        it->child = std::move(info.child);
        it->name = std::move(info.name);
        it->key = std::move(info.key);
        it->full = std::move(info.full);
        it->type = std::move(info.type);
        it->attrs = info.attrs;
        it->size = info.size;
        it->hasSize = info.hasSize;
        it->mtime = info.mtime;
        if (o != old.end() && o->second && o->second->sizePending) it->sizePending = true;
        if (o != old.end() && o->second && o->second->sizeAt && !info.hasSize && GetTickCount64() - o->second->sizeAt < kFolderSizeKeepMs) {
            it->size = o->second->size;   // a folder's size measured a moment ago is kept (measured again later)
            it->hasSize = true;
            it->sizePartial = o->second->sizePartial;
            it->sizeAt = o->second->sizeAt;
        }
        next.push_back(std::move(it));
    }
    m_items = std::move(next);
    m_token->fetch_add(1);   // in-flight icon jobs for the old list are now stale
    m_state = State::Normal;
    ApplyTypeFilter();       // (sorts; a typed filter keeps hiding what does not match)
    m_focus = m_anchor = -1;
    if (!focusKey.empty()) {
        for (int i = 0; i < (int)m_items.size(); ++i)
            if (m_items[i]->key == focusKey) { m_focus = m_anchor = i; break; }
    }
    Layout();
    Invalidate();
    RequestFolderSizes();
    ShowNewItem();   // an item New just made: selected, in view, its name typed
}

bool Frame::PassesFilters(const ItemInfo& info) const {
    const bool folder = shell::IsBrowsableFolder(info.attrs);
    const std::wstring& name = info.key.empty() ? info.name : info.key;   // (with its extension: patterns need it)
    if (folder && m_s.filesOnly) return false;
    if (!folder && !m_s.showOnly.empty() && !rules::Shows(m_s.showOnly, name, false)) return false;
    if (!m_s.hidePatterns.empty() && rules::Matches(m_s.hidePatterns, name, folder)) return false;
    if (!folder && m_s.minSizeMB > 0 && info.hasSize && info.size < ((uint64_t)m_s.minSizeMB << 20)) return false;
    if (m_s.hideOlderDays > 0) {
        // Not created or changed for that long (a download keeps the server's change time sometimes).
        const ULONGLONG m = ((ULONGLONG)info.mtime.dwHighDateTime << 32) | info.mtime.dwLowDateTime;
        const ULONGLONG c = ((ULONGLONG)info.ctime.dwHighDateTime << 32) | info.ctime.dwLowDateTime;
        const ULONGLONG newest = std::max(m, c);
        FILETIME nowFt;
        GetSystemTimeAsFileTime(&nowFt);
        const ULONGLONG now = ((ULONGLONG)nowFt.dwHighDateTime << 32) | nowFt.dwLowDateTime;
        if (newest && newest + (ULONGLONG)m_s.hideOlderDays * 864000000000ULL < now) return false;
    }
    return true;
}

std::wstring Frame::FilterSummary() const {
    std::wstring s;
    auto add = [&](const std::wstring& part) { s += (s.empty() ? L"" : L" · ") + part; };
    if (!m_s.showOnly.empty()) add(L"only " + m_s.showOnly);
    if (!m_s.hidePatterns.empty()) add(L"hides " + m_s.hidePatterns);
    if (m_s.hideOlderDays > 0) add(L"items changed in the last " + std::to_wstring(m_s.hideOlderDays) + (m_s.hideOlderDays == 1 ? L" day" : L" days"));
    if (m_s.minSizeMB > 0) add(L"files of " + std::to_wstring(m_s.minSizeMB) + L" MB or more");
    if (m_s.filesOnly) add(L"no folders");
    return s;
}

void Frame::RequestFolderSizes() {
    if (!m_s.folderSizes || m_s.view != ViewMode::Details || m_state != State::Normal || !m_cur) return;
    for (auto& it : m_items) {
        if (it->hasSize || it->sizePending || !shell::OpensInFrame(it->attrs)) continue;   // (folders on disk)
        PidlPtr abs(ILCombine(m_cur.get(), it->child.get()));
        const std::wstring path = abs ? shell::NameOf(abs.get(), SIGDN_FILESYSPATH) : std::wstring();
        if (path.empty()) continue;
        it->sizePending = true;
        const int id = m_s.id;
        const uint32_t gen = m_folderGen;
        const std::wstring key = it->key;   // (by name: the answer still finds its folder after a refresh)
        foldersize::Request(path, [id, gen, key](uint64_t bytes, bool partial) {
            if (Frame* f = App::Get().FindFrame(id)) f->OnFolderSize(gen, key, bytes, partial);
        });
    }
}

void Frame::OnFolderSize(uint32_t folderGen, const std::wstring& key, uint64_t bytes, bool partial) {
    if (!m_hwnd || folderGen != m_folderGen) return;   // (another folder is shown now)
    Item* found = nullptr;
    for (auto* list : {&m_items, &m_typeHidden})
        for (auto& p : *list)
            if (p->key == key) found = p.get();
    if (!found) return;
    Item& it = *found;
    it.size = bytes;
    it.hasSize = true;
    it.sizePartial = partial;
    it.sizePending = false;
    it.sizeAt = GetTickCount64();
    it.subKey = -1;
    if (m_s.sort == SortKey::Size) SetTimer(m_hwnd, TmrResort, 400, nullptr);   // (sizes arriving one by one: sorted once)
    Invalidate();
}

void Frame::SortItems() {
    if (IsManualOrder()) {   // the order in which the frame holds its icons
        std::unordered_map<std::wstring, size_t> pos;
        for (size_t i = 0; i < m_s.items.size(); ++i) pos.emplace(shell::FoldKey(m_s.items[i]), i);
        std::vector<std::pair<size_t, Item*>> keyed;
        for (auto& it : m_items) {
            auto p = pos.find(OrderKey(*it));
            keyed.emplace_back(p != pos.end() ? p->second : SIZE_MAX, it.get());
        }
        std::vector<size_t> idx(m_items.size());
        for (size_t i = 0; i < idx.size(); ++i) idx[i] = i;
        std::stable_sort(idx.begin(), idx.end(), [&](size_t a, size_t b) { return keyed[a].first < keyed[b].first; });
        std::vector<std::unique_ptr<Item>> sorted;
        sorted.reserve(m_items.size());
        for (size_t i : idx) sorted.push_back(std::move(m_items[i]));
        m_items = std::move(sorted);
        RebuildUidMap();
        return;
    }
    const SortKey key = m_s.sort == SortKey::Manual ? SortKey::Name : m_s.sort;
    const bool desc = m_s.sort == SortKey::Manual ? false : m_s.sortDesc, foldersFirst = m_s.foldersFirst;
    std::stable_sort(m_items.begin(), m_items.end(), [&](const std::unique_ptr<Item>& a, const std::unique_ptr<Item>& b) {
        const bool fa = shell::IsBrowsableFolder(a->attrs), fb = shell::IsBrowsableFolder(b->attrs);
        if (foldersFirst && fa != fb) return fa;
        int c = 0;
        switch (key) {
        case SortKey::Date: c = CompareFileTime(&a->mtime, &b->mtime); break;
        case SortKey::Type: c = _wcsicmp(a->type.c_str(), b->type.c_str()); break;
        case SortKey::Size: c = a->size < b->size ? -1 : (a->size > b->size ? 1 : 0); break;
        default: break;
        }
        if (c == 0) c = StrCmpLogicalW(a->name.c_str(), b->name.c_str());
        return desc ? c > 0 : c < 0;
    });
    if (GroupsShown())   // by folder first (in the frame's order), then as sorted
        std::stable_sort(m_items.begin(), m_items.end(), [this](const std::unique_ptr<Item>& a, const std::unique_ptr<Item>& b) {
            const unsigned sa = (unsigned)SourceIndex(*a), sb = (unsigned)SourceIndex(*b);   // (-1 = unknown: last)
            return sa < sb;
        });
    RebuildUidMap();
}

void Frame::RebuildUidMap() {
    m_byUid.clear();
    m_byUid.reserve(m_items.size() + m_typeHidden.size());
    for (auto& it : m_items) m_byUid[it->uid] = it.get();
    for (auto& it : m_typeHidden) m_byUid[it->uid] = it.get();   // (their icons still arrive)
}

std::wstring Frame::TitleText() const {
    if (m_state == State::NeedsFolder) return IsTabbed() ? L"New tab" : L"New frame";
    if (m_history.empty() && !m_s.title.empty()) return m_s.title;
    if (IsDesktopFrame() && m_history.empty()) return kDesktopItemsTitle;
    if (m_library && m_history.empty()) return SeveralTitle();
    if (!m_curName.empty()) return m_curName;
    const size_t slash = m_s.folder.find_last_of(L"\\/");
    return slash != std::wstring::npos && slash + 1 < m_s.folder.size() ? m_s.folder.substr(slash + 1) : m_s.folder;
}

void Frame::SetRootFolder(const std::wstring& path) {
    if (path.empty()) return;
    const bool wasNew = m_state == State::NeedsFolder;
    m_s.folder = path;
    m_enclosed.clear();
    InitFolder();
    Layout();
    Invalidate();
    App& app = App::Get();
    app.SaveSoon();
    if (wasNew) {
        app.OnFramesChanged();
        app.RequestIconSync();   // a new folder frame keeps the desktop icons out from under it
    }
}

// =============================================================================================
// Desktop item frames
// =============================================================================================
bool Frame::IsItemsView() const { return IsDesktopFrame() && m_history.empty() && m_state != State::NeedsFolder; }

void Frame::MakeDesktopFrame(const std::vector<std::wstring>& take) {
    App& app = App::Get();
    m_s.kind = FrameKind::DesktopItems;
    m_s.folder.clear();
    m_s.items.clear();
    m_s.links.clear();
    m_s.sort = SortKey::Manual;   // icons stay where they are put, as in a fence
    app.PrepareDesktopFrame(m_s);   // where it keeps its files (its own folder is made now)
    m_enclosed.clear();
    InitFolder();
    Layout();
    Invalidate();
    if (!take.empty()) {
        if (HasOwnFolder()) app.TakeIntoFolder(this, take);       // moves them into its folder (after this message)
        else app.AssignDesktopItems(this, take);                   // hides them on the desktop and saves
    }
    app.SaveSoon();
    app.OnFramesChanged();
    BeginTitleRename();   // name it right away (like a new folder)
}

void Frame::SetEnclosedItems(std::vector<std::wstring> names) {
    if (m_state != State::NeedsFolder) return;
    m_enclosed = std::move(names);
    LayoutActions();
    Invalidate();
}

bool Frame::HoldsItem(const std::wstring& folded) const {
    return std::any_of(m_s.items.begin(), m_s.items.end(), [&](const std::wstring& k) { return shell::FoldKey(k) == folded; });
}

bool Frame::AddItem(const std::wstring& name, const std::wstring& beforeFolded) {
    if (!IsDesktopFrame() || name.empty()) return false;
    const std::wstring f = shell::FoldKey(name);
    if (HoldsItem(f)) return false;
    auto pos = m_s.items.end();
    if (!beforeFolded.empty())
        pos = std::find_if(m_s.items.begin(), m_s.items.end(), [&](const std::wstring& k) { return shell::FoldKey(k) == beforeFolded; });
    m_s.items.insert(pos, name);
    m_missingSince.erase(f);
    return true;
}

std::wstring Frame::ItemKeyAt(int index) const {
    if (!IsItemsView() || index < 0 || index >= (int)m_items.size()) return std::wstring();
    return OrderKey(*m_items[index]);
}

std::wstring Frame::OrderKey(const Item& it) const {
    // Desktop store: the item's full parsing name. Own folder: its name in the folder.
    return shell::FoldKey(HasOwnFolder() ? it.key : it.full);
}

bool Frame::IsLinkFile(const std::wstring& name) const {
    return HasOwnFolder() && std::any_of(m_s.links.begin(), m_s.links.end(), [&](const LinkEntry& l) {
               return CompareStringOrdinal(l.file.c_str(), -1, name.c_str(), -1, TRUE) == CSTR_EQUAL;
           });
}

void Frame::SyncFolderItems(const std::vector<ItemInfo>& infos) {
    std::unordered_set<std::wstring> present, listed;
    for (const auto& k : m_s.items) listed.insert(shell::FoldKey(k));
    std::vector<const ItemInfo*> added;
    for (const auto& info : infos) {
        std::wstring f = shell::FoldKey(info.key);
        if (!listed.count(f)) added.push_back(&info);
        present.insert(std::move(f));
    }
    // Renamed with no word from Windows (its change notifications were lost, the folder watch saw the change - or the
    // listing came first): a new name for an item that went missing in the same moment, of the same kind, size and
    // time, takes its place. Only where that pairs them one way.
    if (!added.empty()) {
        std::vector<const Item*> gone;   // (in the listing so far, not in this one)
        for (auto* list : {&m_items, &m_typeHidden})
            for (const auto& it : *list) {
                const std::wstring f = shell::FoldKey(it->key);
                if (listed.count(f) && !present.count(f)) gone.push_back(it.get());
            }
        const auto same = [](const Item& o, const ItemInfo& n) {
            const bool folder = (o.attrs & SFGAO_FOLDER) != 0;
            return folder == ((n.attrs & SFGAO_FOLDER) != 0) && CompareFileTime(&o.mtime, &n.mtime) == 0 && (folder || o.size == n.size);
        };
        for (size_t a = 0; a < added.size() && !gone.empty();) {
            const Item* was = nullptr;
            int ways = 0;
            for (const Item* g : gone)
                if (same(*g, *added[a])) { was = g; ++ways; }
            if (ways == 1 && std::count_if(added.begin(), added.end(), [&](const ItemInfo* b) { return same(*was, *b); }) == 1) {
                Log(L"frame %d: \"%s\" was renamed \"%s\" (seen in its folder)", m_s.id, was->key.c_str(), added[a]->key.c_str());
                OnOwnItemRenamed(was->key, added[a]->key);
                gone.erase(std::find(gone.begin(), gone.end(), was));
                added.erase(added.begin() + (ptrdiff_t)a);
            } else {
                ++a;
            }
        }
    }
    // Items that appeared by themselves (saved there, New → ..., moved in with Explorer) go after the others.
    std::stable_sort(added.begin(), added.end(), [](const ItemInfo* a, const ItemInfo* b) { return StrCmpLogicalW(a->name.c_str(), b->name.c_str()) < 0; });
    for (const ItemInfo* info : added) m_s.items.push_back(info->key);
    // A DeskFrames link that arrived from another frame's folder: the frame keeps standing for its original.
    App& app = App::Get();
    for (const auto& info : infos) {
        if (!(info.attrs & SFGAO_LINK) || IsLinkFile(info.key)) continue;
        const std::wstring f = shell::FoldKey(info.key);
        if (m_notLinks.count(f)) continue;
        std::wstring original;
        if (fileops::ReadDeskFramesLink(m_s.folder + L"\\" + info.key, original)) app.AdoptLink(this, info.key, original);
        else m_notLinks.insert(f);
    }
    PruneMissingItems(present);
    if (!added.empty()) app.SaveSoon();
}

void Frame::AddLink(const std::wstring& file, const std::wstring& original) {
    if (!HasOwnFolder() || file.empty() || IsLinkFile(file)) return;
    m_s.links.push_back(LinkEntry{file, original});
}

bool Frame::RemoveLink(const std::wstring& file) {
    const auto it = std::find_if(m_s.links.begin(), m_s.links.end(), [&](const LinkEntry& l) {
        return CompareStringOrdinal(l.file.c_str(), -1, file.c_str(), -1, TRUE) == CSTR_EQUAL;
    });
    if (it == m_s.links.end()) return false;
    m_s.links.erase(it);
    return true;
}

bool Frame::InsertSlotAt(POINT screenPt, int& index, RECT& mark) const {
    index = -1;
    mark = RECT{};
    if (!m_hwnd || IsCollapsedNow()) return false;
    POINT pt = screenPt;
    ScreenToClient(m_hwnd, &pt);
    const RECT vr = ViewRect();
    if (!PtInRect(&vr, pt)) return false;
    const int n = (int)m_items.size();
    const int pad = m_m.pad, bar = std::max(2, Px(3, m_dpi));
    const int cx = pt.x - vr.left, cy = pt.y - vr.top + m_scroll;
    if (n == 0) { index = 0; return true; }
    if (m_m.grid) {
        const int cw = std::max(1, (int)RcW(m_items[0]->rc)), rowH = std::max(1, m_m.cellH);
        const int rows = (n + m_cols - 1) / m_cols;
        const int row = Clamp((int)std::floor((double)(cy - pad) / rowH), 0, rows - 1);
        const int inRow = std::min(m_cols, n - row * m_cols);
        const int slot = Clamp((int)std::floor((double)(cx - pad) / cw + 0.5), 0, inRow);
        index = row * m_cols + slot;
        const int x = pad + slot * cw;
        mark = RECT{x - bar / 2, pad + row * rowH + Px(6, m_dpi), x - bar / 2 + bar, pad + (row + 1) * rowH - Px(6, m_dpi)};
    } else {
        const int rowH = std::max(1, m_m.rowH);
        index = Clamp((int)std::floor((double)(cy - pad) / rowH + 0.5), 0, n);
        const int y = pad + index * rowH;
        mark = RECT{pad, y - bar / 2, pad + std::max(1, (int)RcW(vr) - 2 * pad), y - bar / 2 + bar};
    }
    return true;
}

void Frame::SetInsertMark(int index, const RECT& mark) {
    if (m_insertMark == index && EqualRect(&m_insertRc, &mark)) return;
    m_insertMark = index;
    m_insertRc = mark;
    Invalidate();
}

void Frame::ArrangeItems(const std::vector<std::wstring>& names, int at) {
    if (!IsManualOrder() || names.empty()) return;
    std::unordered_set<std::wstring> moving;
    for (const auto& n : names) moving.insert(shell::FoldKey(n));
    // They go in front of the first item shown at or after the drop position that is not one of them.
    std::wstring anchor;
    for (int i = std::max(0, at); i < (int)m_items.size(); ++i) {
        std::wstring k = OrderKey(*m_items[i]);
        if (!moving.count(k)) { anchor = std::move(k); break; }
    }
    std::vector<std::wstring> moved, rest;
    for (const auto& k : m_s.items) (moving.count(shell::FoldKey(k)) ? moved : rest).push_back(k);
    if (moved.empty()) return;
    auto pos = anchor.empty() ? rest.end()
                              : std::find_if(rest.begin(), rest.end(), [&](const std::wstring& k) { return shell::FoldKey(k) == anchor; });
    rest.insert(pos, moved.begin(), moved.end());
    if (rest == m_s.items) return;
    m_s.items = std::move(rest);
    const uint32_t focusUid = (m_focus >= 0 && m_focus < (int)m_items.size()) ? m_items[m_focus]->uid : 0;
    SortItems();
    m_focus = m_anchor = -1;
    for (int i = 0; i < (int)m_items.size(); ++i)
        if (m_items[i]->uid == focusUid) { m_focus = m_anchor = i; break; }
    Layout();
    Invalidate();
    App::Get().SaveSoon();
}

bool Frame::RemoveItem(const std::wstring& folded) {
    auto it = std::find_if(m_s.items.begin(), m_s.items.end(), [&](const std::wstring& k) { return shell::FoldKey(k) == folded; });
    if (it == m_s.items.end()) return false;
    m_s.items.erase(it);
    m_missingSince.erase(folded);
    return true;
}

bool Frame::RenameItem(const std::wstring& oldFolded, const std::wstring& newName) {
    for (auto& k : m_s.items) {
        if (shell::FoldKey(k) != oldFolded) continue;
        k = newName;
        m_missingSince.erase(oldFolded);
        return true;
    }
    return false;
}

void Frame::OnOwnItemRenamed(const std::wstring& oldName, const std::wstring& newName) {
    if (!HasOwnFolder() || oldName.empty() || newName.empty() || oldName == newName) return;
    bool changed = RenameItem(shell::FoldKey(oldName), newName);
    for (auto& l : m_s.links)
        if (CompareStringOrdinal(l.file.c_str(), -1, oldName.c_str(), -1, TRUE) == CSTR_EQUAL) {
            l.file = newName;
            changed = true;
        }
    m_notLinks.erase(shell::FoldKey(oldName));
    if (changed) App::Get().SaveSoon();
}

void Frame::RenameOwnFolder() {
    if (!HasOwnFolder() || m_s.folder.empty()) return;
    const std::wstring wanted = m_s.title.empty() ? std::wstring(kDesktopItemsTitle) : m_s.title;
    if (fileops::FileNameOf(m_s.folder) == fileops::SafeFolderName(wanted)) return;
    UnregisterNotify();   // (the frame's own watch must not keep the folder from being renamed)
    const std::wstring to = fileops::RenameFrameFolder(m_s.folder, wanted);
    if (fileops::SamePath(to, m_s.folder) && to == m_s.folder) {   // in use: the title and the folder name differ
        RegisterNotify();
        return;
    }
    m_s.folder = to;
    InitFolder();
    Layout();
    Invalidate();
    App::Get().SaveSoon();
    App::Get().OnFramesChanged();
}

void Frame::OnItemsChanged() {
    if (IsItemsView()) {
        SortItems();   // manual order: positions changed before the new listing arrives
        Layout();
        Refresh();
    }
    Invalidate();
    if (IsTabbed()) App::Get().RefreshTabStrip(m_s.group);
}

void Frame::ExpectDroppedFiles(IDataObject* data) {
    // The shell moves/copies the files to the desktop (asynchronously). Keep them in this frame: by the
    // names they will most likely get, and anything else that appears on the desktop in the next seconds.
    OpenAdoptWindow();
    const std::wstring desk = KnownFolderPath(FOLDERID_Desktop);
    if (desk.empty()) return;
    std::vector<std::wstring> expected;
    for (const auto& p : shell::FilePathsFromData(data)) {
        const wchar_t* name = PathFindFileNameW(p.c_str());
        if (name && *name) expected.push_back(desk + L"\\" + name);
    }
    if (!expected.empty()) App::Get().AssignDesktopItems(this, expected);
}

void Frame::ExpectFilesAt(IDataObject* data, int at) {
    // Files from another folder dropped onto a frame with a folder of its own: the shell moves or copies them in;
    // their names go into the order now, so they appear where they were dropped.
    if (!HasOwnFolder() || m_s.folder.empty()) return;
    const std::wstring before = at >= 0 ? ItemKeyAt(at) : std::wstring();
    bool any = false;
    for (const auto& p : shell::FilePathsFromData(data)) {
        const std::wstring name = fileops::FileNameOf(p);
        if (name.empty() || fileops::SamePath(fileops::ParentOf(p), m_s.folder)) continue;
        if (GetFileAttributesW((m_s.folder + L"\\" + name).c_str()) != INVALID_FILE_ATTRIBUTES) continue;   // a clash: it decides
        RemoveItem(shell::FoldKey(name));
        any |= AddItem(name, before);
    }
    if (any) App::Get().SaveSoon();
}

void Frame::OpenAdoptWindow() {
    m_adoptStart = GetTickCount64();
    m_adoptUntil = m_adoptStart + 8000;
}

void Frame::ExtendAdoptWindow() {
    // Long copies keep creating files; follow them for up to two minutes.
    const ULONGLONG now = GetTickCount64();
    m_adoptUntil = std::min(m_adoptStart + 120000, std::max(m_adoptUntil, now + 6000));
}

void Frame::PruneMissingItems(const std::unordered_set<std::wstring>& present) {
    const ULONGLONG now = GetTickCount64();
    bool pruned = false, linksGone = false;
    ULONGLONG nextLook = 0;   // ms until the next missing item's grace ends (0 = none waiting)
    std::unordered_map<std::wstring, ULONGLONG> still;
    for (size_t i = 0; i < m_s.items.size();) {
        std::wstring f = shell::FoldKey(m_s.items[i]);
        if (present.count(f)) { ++i; continue; }
        auto it = m_missingSince.find(f);
        const ULONGLONG since = it != m_missingSince.end() ? it->second : now;
        // A DeskFrames link that is gone (deleted, moved out) shows its original again soon; a link moved to another
        // frame is taken over there within that time.
        const bool link = IsLinkFile(m_s.items[i]);
        const ULONGLONG grace = link ? kLinkGraceMs : kMissingGraceMs;
        if (now - since >= grace) {
            Log(L"frame %d: \"%s\" is no longer %s", m_s.id, m_s.items[i].c_str(), HasOwnFolder() ? L"in its folder" : L"on the desktop");
            if (link && RemoveLink(m_s.items[i])) linksGone = true;
            m_s.items.erase(m_s.items.begin() + (ptrdiff_t)i);
            pruned = true;
            continue;
        }
        const ULONGLONG left = grace - (now - since);
        nextLook = nextLook ? std::min(nextLook, left) : left;
        still.emplace(std::move(f), since);
        ++i;
    }
    // Links whose file is not in the order list at all (it was never shown) are checked the same way.
    for (size_t i = 0; HasOwnFolder() && i < m_s.links.size();) {
        const std::wstring f = shell::FoldKey(m_s.links[i].file);
        const bool listed = std::any_of(m_s.items.begin(), m_s.items.end(), [&](const std::wstring& k) { return shell::FoldKey(k) == f; });
        if (listed || present.count(f)) { ++i; continue; }
        auto it = m_missingSince.find(f);
        const ULONGLONG since = it != m_missingSince.end() ? it->second : now;
        if (now - since >= kLinkGraceMs) {
            m_s.links.erase(m_s.links.begin() + (ptrdiff_t)i);
            linksGone = true;
            continue;
        }
        const ULONGLONG left = kLinkGraceMs - (now - since);
        nextLook = nextLook ? std::min(nextLook, left) : left;
        still.emplace(f, since);
        ++i;
    }
    m_missingSince = std::move(still);
    if (nextLook && m_hwnd) SetTimer(m_hwnd, TmrPrune, (UINT)std::min<ULONGLONG>(nextLook + 500, kMissingGraceMs + 1000), nullptr);
    if (pruned || linksGone) {
        App& app = App::Get();
        if (linksGone) app.ReconcileLinks();   // originals no link stands for any more come back
        app.OnDesktopItemsChanged();
        app.SaveSoon();
    }
}

std::vector<std::wstring> Frame::SelectedItemNames() const {
    std::vector<std::wstring> v;
    for (const auto& it : m_items) {
        if (!it->selected) continue;
        const std::wstring& n = HasOwnFolder() ? it->key : it->full;
        if (!n.empty()) v.push_back(n);
    }
    return v;
}

std::vector<std::wstring> Frame::ItemNames() const {
    if (!HasOwnFolder()) return m_s.items;
    // Everything in the folder - also what the frame does not show (hidden files) - but not Explorer's own files.
    std::vector<std::wstring> v;
    for (auto& n : fileops::FolderContents(m_s.folder))
        if (_wcsicmp(n.c_str(), L"desktop.ini") != 0 && _wcsicmp(n.c_str(), L"Thumbs.db") != 0) v.push_back(std::move(n));
    return v;
}

bool Frame::SelectionHasLinks() const {
    return std::any_of(m_items.begin(), m_items.end(), [&](const std::unique_ptr<Item>& it) { return it->selected && IsLinkFile(it->key); });
}

IShellFolder* Frame::BackgroundFolder() const {
    return (KeepsFilesOnDesktop() && IsItemsView() && m_deskDir) ? m_deskDir.Get() : m_folder.Get();
}

void Frame::ResetIcons() {
    // Keep the old images on screen until the new ones arrive (no blank flash while zooming).
    m_token->fetch_add(1);
    for (auto* list : {&m_items, &m_typeHidden})
        for (auto& it : *list) it->iconState = Item::IconNone;
    Invalidate();
}

void Frame::OnIconResult(uint32_t gen, uint32_t uid, ImagePtr img, bool bin) {
    if (!m_hwnd || gen != m_token->load()) return;
    auto f = m_byUid.find(uid);
    if (f == m_byUid.end()) return;
    Item& it = *f->second;
    it.icon = std::move(img);
    it.iconState = it.icon ? Item::IconReady : Item::IconFailed;
    it.binIcon = bin;
    Invalidate();
}

// The Recycle Bin went empty or full: the icons that show it are loaded again (each keeps its old picture until the
// new one is there) - also the title icon of a frame that shows the bin itself.
void Frame::RefreshBinIcons() {
    bool any = false;
    for (auto* list : {&m_items, &m_typeHidden})
        for (auto& it : *list)
            if (it->binIcon && it->iconState != Item::IconNone) {
                it->iconState = Item::IconNone;
                any = true;
            }
    if (m_cur && shell::IsRecycleBin(m_cur.get())) PostTitleIconJob(m_s.id, m_folderGen, m_cur.get(), Px(16, m_dpi));
    if (any) Invalidate();
}

void Frame::OnTitleIconResult(uint32_t folderGen, ImagePtr img) {
    if (!m_hwnd || folderGen != m_folderGen) return;
    m_titleIcon = std::move(img);
    OnTitleChanged();   // the tab strip of the group shows it too
}

void Frame::OnInfoTipResult(uint32_t folderGen, uint32_t uid, const std::wstring& tip) {
    if (!m_hwnd || folderGen != m_folderGen || !m_mouseInside) return;
    if (m_hot.kind != HitKind::Item || m_hot.index < 0 || m_hot.index >= (int)m_items.size()) return;
    const Item& it = *m_items[m_hot.index];
    if (it.uid != uid) return;
    std::wstring text = it.name;
    if (m_library && m_history.empty()) {
        const int s = it.source >= -1 ? it.source : SourceOf(it);
        const std::vector<std::wstring> all = AllFolders();
        if (s >= 0 && s < (int)all.size()) text += L"\nIn " + all[s];
    }
    if (it.tagNote)
        if (const ItemLabel* l = App::Get().LabelOf(ItemPath(it))) text += L"\nNote: " + l->note;
    ShowTip(tip.empty() ? text : text + L"\n" + tip);
}

std::wstring Frame::ItemPath(const Item& it) const {
    if (!it.full.empty()) return it.full;   // (desktop item frames)
    if (m_curFsPath.empty() || it.key.empty() || !(it.attrs & SFGAO_FILESYSTEM)) return std::wstring();
    return m_curFsPath.back() == L'\\' ? m_curFsPath + it.key : m_curFsPath + L"\\" + it.key;
}

void Frame::UpdateTag(Item& it) {
    App& app = App::Get();
    if (it.tagGen == app.LabelsGen()) return;
    it.tagGen = app.LabelsGen();
    const ItemLabel* l = app.Global().labels ? app.LabelOf(ItemPath(it)) : nullptr;
    it.tagColor = l ? l->color : 0;
    it.tagNote = l && !l->note.empty();
}

void Frame::RenderTag(Canvas& c, const Item& it, int ix, int iy, int icon) {
    const auto P = [this](int v) { return Px(v, m_dpi); };
    const int d = Clamp(icon / 4, (int)P(7), (int)P(12));
    if (it.tagColor > 0 && it.tagColor <= kLabelColorCount) {   // a colored dot at the icon's top-right corner
        const int x0 = ix + icon - d + P(2), y0 = iy - P(2);
        c.FillRoundRect(x0 - P(1), y0 - P(1), x0 + d + P(1), y0 + d + P(1), (d + P(2)) / 2.f, Premul(RGB(255, 255, 255), 235));
        c.FillRoundRect(x0, y0, x0 + d, y0 + d, d / 2.f, Premul(kLabelColors[it.tagColor].rgb, 255));
    }
    if (it.tagNote) {   // a small yellow note at the bottom-left corner
        const int x0 = ix - P(2), y1 = iy + icon + P(1), y0 = y1 - d, x1 = x0 + d;
        c.FillRoundRect(x0 - P(1), y0 - P(1), x1 + P(1), y1 + P(1), (float)P(2), Premul(RGB(110, 85, 0), 220));
        c.FillRoundRect(x0, y0, x1, y1, (float)P(1), Premul(RGB(255, 222, 110), 255));
        const int lh = std::max(1, (int)P(1));
        for (int k = 1; k <= 2; ++k) {   // two lines of "writing"
            const int ly = y0 + k * d / 3;
            c.FillRect(x0 + d / 5, ly, x1 - d / 5, ly + lh, Premul(RGB(150, 115, 20), 230));
        }
    }
}

void Frame::AppendLabelMenu(HMENU menu, std::vector<HBITMAP>& bitmaps) {
    const auto sel = SelectedIndices();
    if (sel.empty()) return;
    int current = -1;   // the color every selected item has (-2 = not all the same)
    for (int i : sel) {
        const std::wstring path = ItemPath(*m_items[i]);
        if (path.empty()) return;   // (not for items of virtual folders)
        const ItemLabel* l = App::Get().LabelOf(path);
        const int col = l ? l->color : 0;
        current = current == -1 ? col : (current == col ? current : -2);
    }
    HMENU sub = CreatePopupMenu();
    if (!sub) return;
    const int sw = Px(14, m_dpi);
    for (int col = 1; col <= kLabelColorCount; ++col) {
        AppendMenuW(sub, MF_STRING | (current == col ? MF_CHECKED : 0), IdLabelFirst + col, kLabelColors[col].name);
        if (HBITMAP bmp = MakeSwatchBitmap(kLabelColors[col].rgb, sw)) {
            MENUITEMINFOW mii{};
            mii.cbSize = sizeof(mii);
            mii.fMask = MIIM_BITMAP;
            mii.hbmpItem = bmp;
            SetMenuItemInfoW(sub, IdLabelFirst + col, FALSE, &mii);
            bitmaps.push_back(bmp);
        }
    }
    AppendMenuW(sub, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(sub, MF_STRING | (current == 0 ? MF_GRAYED : 0), IdLabelFirst, L"No label");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(sub), L"La&bel");
    if (sel.size() == 1) {
        const ItemLabel* l = App::Get().LabelOf(ItemPath(*m_items[sel[0]]));
        AppendMenuW(menu, MF_STRING, IdNote, l && !l->note.empty() ? L"Edit &note…" : L"Add a &note…");
    }
}

void Frame::RequestIcon(Item& it) {
    if (!m_cur) return;
    it.iconState = Item::IconPending;
    PidlPtr abs(ILCombine(m_cur.get(), it.child.get()));
    if (!abs) { it.iconState = Item::IconFailed; return; }
    const bool thumbs = m_s.thumbnails && m_m.icon >= Px(32, m_dpi);
    // A DeskFrames link stands for the item itself (This PC, the Recycle Bin ...): no shortcut arrow.
    const bool arrow = (it.attrs & SFGAO_LINK) && !(IsItemsView() && IsLinkFile(it.key));
    // (only shortcuts and items that are not files can be the Recycle Bin, whose icon shows whether it is empty)
    const bool maybeBin = (it.attrs & SFGAO_LINK) || !(it.attrs & SFGAO_FILESYSTEM);
    PostIconJob(m_s.id, m_token, m_token->load(), it.uid, std::move(abs), m_m.icon, thumbs, arrow, maybeBin);
}

void Frame::RequestInfoTip(int index) {
    if (!m_cur || index < 0 || index >= (int)m_items.size()) return;
    const Item& it = *m_items[index];
    PidlPtr abs(ILCombine(m_cur.get(), it.child.get()));
    if (abs) PostInfoTipJob(m_s.id, m_folderGen, it.uid, std::move(abs));
}

// =============================================================================================
// Geometry / layout
// =============================================================================================
void Frame::UpdateMetrics() {
    const auto P = [this](int v) { return Px(v, m_dpi); };
    App& app = App::Get();

    // Fonts (per frame: title and label face/size are configurable)
    const LOGFONTW base = app.IconTitleFont(m_dpi);
    const int labelH = m_s.labelSize > 0 ? -MulDiv(m_s.labelSize, (int)m_dpi, 72) : base.lfHeight;
    const FontInfo& lf = app.GetFont(m_s.labelFont, labelH, FW_NORMAL);
    const FontInfo& lb = app.GetFont(m_s.labelFont, labelH, FW_SEMIBOLD);
    const int titleH = m_s.titleSize > 0 ? -MulDiv(m_s.titleSize, (int)m_dpi, 72) : labelH;
    const FontInfo& tf = app.GetFont(m_s.titleFont, titleH, m_s.titleBold ? FW_SEMIBOLD : FW_NORMAL, m_s.titleItalic);
    m_fontLabel = lf.font;
    m_fontLabelBold = lb.font;
    m_fontTitle = tf.font;
    m_titleLineH = tf.lineH;
    m_fontTab = (m_s.titleBold ? app.GetFont(m_s.titleFont, titleH, FW_NORMAL, m_s.titleItalic) : tf).font;

    Metrics& m = m_m;
    m.lineH = lf.lineH;
    // A tabbed frame always has a title band: its tabs live there (shown on hover with "never").
    const bool titleBand = m_s.titleMode != TitleMode::Never || m_s.collapsed || IsTabbed();
    // Title bar height: slim / normal / tall.
    const int barMin = m_s.titleBar == 0 ? P(22) : m_s.titleBar == 2 ? P(36) : P(28);
    const int barPad = m_s.titleBar == 0 ? P(6) : m_s.titleBar == 2 ? P(20) : P(12);
    m.titleH = titleBand ? std::max(barMin, tf.lineH + barPad) : 0;
    // Tabs: their strip under the title bar (slim / normal / tall like it), the tabs a little below its top.
    m.tabGap = IsTabbed() ? (m_s.titleBar == 0 ? P(3) : P(5)) : 0;
    m.tabsH = IsTabbed() ? m.tabGap + std::max(m_s.titleBar == 0 ? P(22) : m_s.titleBar == 2 ? P(30) : P(26),
                                               tf.lineH + (m_s.titleBar == 0 ? P(6) : m_s.titleBar == 2 ? P(14) : P(10)))
                         : 0;
    m.edge = P(6);
    m.radius = P(Clamp(m_s.radius, 0, 20));
    const float sp = m_s.spacing == 0 ? 0.6f : (m_s.spacing == 2 ? 1.45f : 1.0f);
    const auto S = [&](int dip) { return std::max(1, (int)std::lround(P(dip) * sp)); };
    m.pad = S(6);
    m.gap = P(4);
    m.headerH = 0;
    m.grid = true;
    m.horizontal = false;
    m.lines = Clamp(m_s.labelLines, 1, 3);
    switch (m_s.view) {
    case ViewMode::XLarge:
    case ViewMode::Large:
    case ViewMode::Medium: {
        const int dip = IconSizeDip();
        m.icon = P(dip);
        m.cellW = m.icon + S(Clamp(52 - dip / 4, 24, 46));
        break;
    }
    case ViewMode::Small:  m.icon = P(16); m.cellW = P(176) + S(14); m.horizontal = true; m.lines = 1; break;
    case ViewMode::Tiles:  m.icon = P(48); m.cellW = P(236) + S(14); m.horizontal = true; m.lines = 1; break;
    case ViewMode::List:   m.icon = P(16); m.grid = false; m.horizontal = true; m.lines = 1; break;
    case ViewMode::Details:
        m.icon = P(16); m.grid = false; m.horizontal = true; m.lines = 1;
        m.headerH = std::max(P(24), m.lineH + P(8));
        break;
    default: break;
    }
    m.iconTop = S(6);
    if (!m.horizontal) m.cellH = m.iconTop + m.icon + m.gap + m.lines * m.lineH + S(8);
    else if (m_s.view == ViewMode::Tiles) m.cellH = std::max(m.icon + S(14), 3 * m.lineH + S(14));
    else m.cellH = std::max(P(20), m.lineH + S(8));
    m.rowH = std::max(P(20), m.lineH + S(8));
    m.colDate = P(140);
    m.colSize = P(80);
    m.colType = P(130);
}

RECT Frame::TargetWindowRect() const {
    RECT r = m_s.rect;
    if (IsCollapsedNow()) r.bottom = r.top + m_m.titleH;
    return r;
}

RECT Frame::ViewRect() const {
    const int W = RcW(m_wr), H = RcH(m_wr);
    const int top = std::min(H, BandH() + m_noteH + m_m.headerH);
    return RECT{1, top, std::max(1, W - 1), std::max(top, H - 1)};
}

RECT Frame::HeaderRect() const {
    const int W = RcW(m_wr), H = RcH(m_wr);
    return RECT{1, std::min(H, BandH() + m_noteH), std::max(1, W - 1), std::min(H, BandH() + m_noteH + m_m.headerH)};
}

RECT Frame::NoteRect() const {
    const int W = RcW(m_wr), H = RcH(m_wr);
    return RECT{1, std::min(H, BandH()), std::max(1, W - 1), std::min(H, BandH() + m_noteH)};
}

bool Frame::NoteShown() const {
    return m_s.notePinned && !m_s.note.empty() && !IsCollapsedNow() && m_state != State::NeedsFolder;
}

constexpr int kNoteMaxLines = 4;   // a longer note is cut (the whole note: its card)

void Frame::UpdateNoteHeight() {
    m_noteH = 0;
    if (!NoteShown() || !m_hwnd) return;
    const auto P = [this](int v) { return Px(v, m_dpi); };
    const int tw = RcW(m_wr) - P(12) - (P(11) + P(10) + P(7));   // (as RenderNote lays it out)
    if (tw <= P(20)) return;
    if (m_noteMaskText != m_s.note || m_noteMaskW != tw) {
        App::Get().Text().Render(m_fontLabel, m_s.note, tw, kNoteMaxLines * m_m.lineH, DT_WORDBREAK | DT_NOPREFIX | DT_EDITCONTROL | DT_LEFT,
                                 m_noteMask);
        m_noteMaskText = m_s.note;
        m_noteMaskW = tw;
    }
    m_noteH = std::max(m_m.lineH, m_noteMask.h - 2) + P(12);
}

void Frame::RenderNote(Canvas& c) {
    if (m_noteH <= 0) return;
    const auto P = [this](int v) { return Px(v, m_dpi); };
    const RECT r = NoteRect();
    const COLORREF ink = UseDarkText() ? RGB(0, 0, 0) : RGB(255, 255, 255);
    const bool hot = m_hot.kind == HitKind::Note;
    c.FillRoundRect(r.left + P(5), r.top + P(3), r.right - P(5), r.bottom - P(3), (float)P(5), Premul(ink, hot ? 36 : 22));
    const int ms = P(10), mx = r.left + P(11), my = r.top + P(6) + (m_m.lineH - ms) / 2;   // a small note in the note's color
    const NoteColor& nc = kNoteColors[Clamp(m_s.noteColor, 0, kNoteColorCount - 1)];
    c.FillRoundRect(mx, my, mx + ms, my + ms, (float)P(2), Premul(nc.band, 245));
    const int lh = std::max(1, (int)P(1));
    for (int k = 1; k <= 2; ++k) c.FillRect(mx + P(2), my + k * ms / 3, mx + ms - P(2), my + k * ms / 3 + lh, Premul(nc.text, 150));
    if (!m_noteMask.Empty()) c.DrawMask(m_noteMask, mx + ms + P(7) - 1, r.top + P(6) - 1, TextColor(235));
}

void Frame::Layout() {
    UpdateNoteHeight();
    const RECT vr = ViewRect();
    const int pad = m_m.pad;
    const int avail = std::max(1, RcW(vr) - 2 * pad);
    m_groups.clear();
    if (m_state == State::NeedsFolder || m_state == State::Missing) {
        LayoutActions();
        m_contentH = 0;
        m_scroll = m_scrollTarget = 0;
        return;
    }
    m_actions.clear();
    const int n = (int)m_items.size();
    if (GroupsShown() && n > 0) {
        LayoutGroups(avail);
    } else if (m_m.grid) {
        m_cols = std::max(1, avail / m_m.cellW);
        const int cw = avail / m_cols;
        for (int i = 0; i < n; ++i) {
            const int col = i % m_cols, row = i / m_cols;
            m_items[i]->rc = RECT{pad + col * cw, pad + row * m_m.cellH, pad + (col + 1) * cw, pad + (row + 1) * m_m.cellH};
        }
        m_contentH = ((n + m_cols - 1) / m_cols) * m_m.cellH + 2 * pad;
    } else {
        m_cols = 1;
        for (int i = 0; i < n; ++i)
            m_items[i]->rc = RECT{pad, pad + i * m_m.rowH, pad + avail, pad + (i + 1) * m_m.rowH};
        m_contentH = n * m_m.rowH + 2 * pad;
    }
    const int maxS = MaxScroll();
    m_scroll = Clamp(m_scroll, 0, maxS);
    m_scrollTarget = Clamp(m_scrollTarget, 0, maxS);
}

void Frame::LayoutActions() {
    m_actions.clear();
    std::vector<std::pair<int, std::wstring>> defs;
    if (m_state == State::NeedsFolder) {
        // Drawn around desktop icons: keeping them is the first choice (like "Create Fence here").
        const size_t n = m_enclosed.size();
        if (n) defs.push_back({ActKeepEnclosed, n == 1 ? std::wstring(L"Keep this icon here") : L"Keep these " + std::to_wstring(n) + L" icons here"});
        else defs.push_back({ActDesktopItems, L"Desktop icons"});
        defs.insert(defs.end(), {{ActBrowse, L"Choose folder…"}, {ActDesktop, L"Desktop folder"}, {ActDocuments, L"Documents"},
                                 {ActDownloads, L"Downloads"}, {ActPictures, L"Pictures"}, {ActMore, L"…"}, {ActCancel, L"Cancel"}});
    } else if (HasOwnFolder()) {   // its own folder is gone: made again (empty), or the frame goes - no other folder
        defs = {{ActRetry, L"Make the folder again"}, {ActRemove, IsTabbed() ? L"Remove tab" : L"Remove frame"}};
    } else {
        defs = {{ActRetry, L"Retry"}, {ActBrowse, L"Choose folder…"}, {ActRemove, IsTabbed() ? L"Remove tab" : L"Remove frame"}};
    }
    const auto P = [this](int v) { return Px(v, m_dpi); };
    const RECT vr = ViewRect();
    const int h = m_m.lineH + P(12), gapX = P(8), gapY = P(8);
    const int maxW = std::max(P(60), RcW(vr) - 2 * P(12));
    int y = vr.top + P(14) + 2 * m_m.lineH + P(14);
    std::vector<Action> row;
    int rowW = 0;
    auto flush = [&]() {
        int x = vr.left + (RcW(vr) - rowW) / 2;
        for (auto& a : row) {
            const int w = RcW(a.rc);
            a.rc = RECT{x, y, x + w, y + h};
            x += w + gapX;
            m_actions.push_back(std::move(a));
        }
        row.clear();
        rowW = 0;
        y += h + gapY;
    };
    for (auto& d : defs) {
        Action a;
        a.id = d.first;
        a.text = d.second;
        a.primary = a.id == ActKeepEnclosed;
        const int w = App::Get().Text().TextWidth(m_fontLabel, a.text) + P(24);
        if (!row.empty() && rowW + gapX + w > maxW) flush();
        rowW += (row.empty() ? 0 : gapX) + w;
        a.rc = RECT{0, 0, w, h};
        row.push_back(std::move(a));
    }
    if (!row.empty()) flush();
}

bool Frame::GroupsShown() const { return m_s.groupByFolder && m_library && m_history.empty(); }

int Frame::SourceIndex(Item& it) const {
    if (it.source == -2) it.source = SourceOf(it);
    return it.source;
}

void Frame::LayoutGroups(int avail) {
    // A header over each folder's items; every group starts a new row.
    const auto P = [this](int v) { return Px(v, m_dpi); };
    const int pad = m_m.pad, n = (int)m_items.size();
    const int headerH = m_m.lineH + P(10), groupGap = P(6);
    const bool grid = m_m.grid;
    m_cols = grid ? std::max(1, avail / m_m.cellW) : 1;
    const int cw = grid ? avail / m_cols : avail;
    const int rowH = grid ? m_m.cellH : m_m.rowH;
    int y = pad;
    for (int i = 0; i < n;) {
        const int src = SourceIndex(*m_items[i]);
        int j = i;
        while (j < n && SourceIndex(*m_items[j]) == src) ++j;
        FolderGroup g;
        g.source = src;
        g.first = i;
        g.count = j - i;
        g.rc = RECT{pad, y, pad + avail, y + headerH};
        m_groups.push_back(g);
        y += headerH;
        for (int k = i; k < j; ++k) {
            const int col = grid ? (k - i) % m_cols : 0, row = grid ? (k - i) / m_cols : k - i;
            m_items[k]->rc = RECT{pad + col * cw, y + row * rowH, pad + (col + 1) * cw, y + (row + 1) * rowH};
        }
        y += (grid ? (g.count + m_cols - 1) / m_cols : g.count) * rowH + groupGap;
        i = j;
    }
    m_contentH = y - groupGap + pad;
}

void Frame::RenderGroups(Canvas& c, const RECT& vr) {
    static const COLORREF kColors[] = {RGB(0, 120, 212), RGB(202, 80, 16), RGB(16, 124, 16), RGB(136, 23, 152),
                                       RGB(0, 140, 170), RGB(194, 57, 140), RGB(100, 100, 100), RGB(164, 38, 44)};
    const auto P = [this](int v) { return Px(v, m_dpi); };
    const std::vector<std::wstring> all = AllFolders();
    for (const FolderGroup& g : m_groups) {
        RECT r = g.rc;
        OffsetRect(&r, vr.left, vr.top - m_scroll);
        if (r.bottom < vr.top || r.top > vr.bottom) continue;
        const int cy = (r.top + r.bottom) / 2;
        const int dot = P(8);
        if (g.source >= 0) c.FillRoundRect(r.left + P(4), cy - dot / 2, r.left + P(4) + dot, cy + dot / 2, (float)P(2),
                                           Premul(kColors[g.source % ARRAYSIZE(kColors)], 255));
        std::wstring name = g.source >= 0 && g.source < (int)all.size() ? fileops::FileNameOf(all[g.source]) : std::wstring(L"Other");
        if (name.empty() && g.source >= 0 && g.source < (int)all.size()) name = all[g.source];
        const std::wstring text = name + L"  ·  " + std::to_wstring(g.count);
        Mask& m = m_groupMasks[text];
        if (m.Empty()) App::Get().Text().Render(m_fontLabelBold, text, std::max(1, (int)RcW(r) - P(24)), 0,
                                                DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS | DT_LEFT, m);
        const int tx = r.left + P(4) + dot + P(7);
        c.DrawMask(m, tx - 1, cy - (m.h - 2) / 2 - 1, TextColor(235));
        const int lineX = tx + std::max(0, m.w - 2) + P(10);
        if (lineX < r.right - P(4)) c.FillRect(lineX, cy, r.right - P(4), cy + std::max(1, (int)P(1)), TextColor(60));
    }
}

int Frame::NavigateGrouped(int cur, UINT vk) const {
    // Up / down: the nearest item in the row above / below (by position), across group headers.
    const int n = (int)m_items.size();
    if (cur < 0 || cur >= n) return 0;
    const RECT& a = m_items[cur]->rc;
    const int ax = (a.left + a.right) / 2;
    if (vk == VK_PRIOR || vk == VK_NEXT) {   // a page: the item nearest to one view height away
        const int dy = RcH(ViewRect()) * (vk == VK_PRIOR ? -1 : 1);
        const int ty = (a.top + a.bottom) / 2 + dy;
        int best = cur, bestD = INT_MAX;
        for (int i = 0; i < n; ++i) {
            const RECT& r = m_items[i]->rc;
            const int d = std::abs((r.top + r.bottom) / 2 - ty) * 4 + std::abs((r.left + r.right) / 2 - ax);
            if (d < bestD) { bestD = d; best = i; }
        }
        return best;
    }
    const bool up = vk == VK_UP;
    int rowY = -1;   // the nearest row in that direction
    for (int i = 0; i < n; ++i) {
        const int t = m_items[i]->rc.top;
        if (up ? t < a.top : t > a.top)
            if (rowY < 0 || (up ? t > rowY : t < rowY)) rowY = t;
    }
    if (rowY < 0) return cur;
    int best = cur, bestD = INT_MAX;
    for (int i = 0; i < n; ++i) {
        const RECT& r = m_items[i]->rc;
        if (r.top != rowY) continue;
        const int d = std::abs((r.left + r.right) / 2 - ax);
        if (d < bestD) { bestD = d; best = i; }
    }
    return best;
}

int Frame::MaxScroll() const {
    const int viewH = std::max(0, RcH(ViewRect()));
    return std::max(0, m_contentH - viewH);
}

void Frame::ScrollTo(int y, bool smooth) {
    const int t = Clamp(y, 0, MaxScroll());
    m_scrollTarget = t;
    if (!smooth || !m_hwnd) {
        m_scroll = t;
        if (m_hwnd) KillTimer(m_hwnd, TmrScroll);
        Invalidate();
        return;
    }
    if (m_scroll != t) SetTimer(m_hwnd, TmrScroll, 12, nullptr);
}

void Frame::EnsureVisible(int index) {
    if (index < 0 || index >= (int)m_items.size()) return;
    const RECT& rc = m_items[index]->rc;
    const int viewH = RcH(ViewRect());
    int target = m_scrollTarget;
    int top = rc.top;
    for (const FolderGroup& g : m_groups)   // (grouped: the first row of a group comes with its header)
        if (index >= g.first && index < g.first + g.count && rc.top - g.rc.bottom < Px(4, m_dpi)) top = g.rc.top;
    if (top - m_m.pad < target) target = top - m_m.pad;
    else if (rc.bottom + m_m.pad > target + viewH) target = rc.bottom + m_m.pad - viewH;
    ScrollTo(target, true);
}

bool Frame::ScrollbarRects(RECT& track, RECT& thumb) const {
    const int maxS = MaxScroll();
    if (maxS <= 0 || m_contentH <= 0) return false;
    const RECT vr = ViewRect();
    const bool wide = m_hot.kind == HitKind::ScrollThumb || m_hot.kind == HitKind::ScrollTrack || m_mode == Mode::ScrollDrag;
    const int w = Px(wide ? 8 : 5, m_dpi), m = Px(3, m_dpi);
    track = RECT{vr.right - m - w, vr.top + m, vr.right - m, vr.bottom - m};
    const int trackH = RcH(track);
    if (trackH <= 0) return false;
    const int viewH = RcH(vr);
    const int thumbH = std::min(trackH, std::max(Px(24, m_dpi), (int)((int64_t)trackH * viewH / m_contentH)));
    const int thumbY = track.top + (int)((int64_t)(trackH - thumbH) * m_scroll / maxS);
    thumb = RECT{track.left, thumbY, track.right, thumbY + thumbH};
    return true;
}

void Frame::DetailsColumns(int left, int right, int x[5]) const {
    int dateW = m_m.colDate, typeW = m_m.colType, sizeW = m_m.colSize;
    const int total = right - left, minName = Px(110, m_dpi);
    if (total - dateW - typeW - sizeW < minName) typeW = 0;
    if (total - dateW - typeW - sizeW < minName) dateW = 0;
    if (total - dateW - typeW - sizeW < minName) sizeW = 0;
    x[0] = left;
    x[4] = right;
    x[3] = right - sizeW;
    x[2] = x[3] - typeW;
    x[1] = x[2] - dateW;
}

void Frame::ApplyGeometry() {
    if (m_rolling) {   // (a roll in between ends at once)
        m_rolling = false;
        m_roll.Set(0.f);
    }
    m_wr = TargetWindowRect();
    Layout();
    Render();
    notecard::Follow(m_s.id);
}

void Frame::ToggleCollapse() {
    const RECT from = m_wr;
    const int oldTitleH = m_m.titleH;
    m_s.collapsed = !m_s.collapsed;
    m_peek = false;
    if (m_hwnd) {
        KillTimer(m_hwnd, TmrPeekOpen);
        KillTimer(m_hwnd, TmrPeekClose);
    }
    HideTip();
    UpdateMetrics();   // the title band may appear/disappear ("never show title" frames)
    StartRoll(from, oldTitleH);
    App::Get().OnFrameGeometryChanged(this);
    App::Get().SaveSoon();
    App::Get().RequestIconSync();
}

void Frame::SetPeek(bool on) {
    if (m_peek == on) return;
    const RECT from = m_wr;
    m_peek = on;
    if (!on) {
        HideTip();
        m_hot = Hit{};
    } else {
        App::Get().RaiseAmongFrames(m_hwnd);
    }
    StartRoll(from, m_m.titleH);
}

// =============================================================================================
// Effects (Settings → Effects): fading in and out, rolling, fading while not used, the glow
// =============================================================================================
void Frame::Anim::Start(float target, int durationMs) {
    from = value;
    to = target;
    start = GetTickCount64();
    ms = durationMs;
    if (durationMs <= 0 || std::abs(from - to) < 0.0001f) {
        value = to;
        ms = 0;
    }
}

void Frame::Anim::Step(ULONGLONG now) {
    if (ms <= 0) return;
    const float t = std::min(1.f, (float)(now - start) / (float)ms);
    const float e = 1.f - (1.f - t) * (1.f - t) * (1.f - t);   // ease out
    value = from + (to - from) * e;
    if (t >= 1.f) {
        value = to;
        ms = 0;
    }
}

bool Frame::FadeOn() const { return App::Get().Global().animFade; }
bool Frame::RollOn() const { return App::Get().Global().animRoll; }

int Frame::AnimMs(int fast, int normal, int slow) const {
    const int sp = App::Get().Global().animSpeed;
    return sp == 0 ? fast : sp == 2 ? slow : normal;
}

void Frame::StartAnim() {
    if (m_hwnd) SetTimer(m_hwnd, TmrAnim, 15, nullptr);
}

int Frame::EffectiveAlpha() const {
    float a = Clamp(m_show.value, 0.f, 1.f) * Clamp(m_idle.value, 0.f, 1.f);
    if (m_mergeTargetId) a *= 150.f / 255.f;   // (see-through while it is dragged onto a frame that would take it as a tab)
    return Clamp((int)std::lround(a * 255.f), 0, 255);
}

void Frame::PushAlpha() {
    if (!m_hwnd || !IsWindowVisible(m_hwnd)) return;
    const int W = RcW(m_wr), H = RcH(m_wr);
    if (m_canvas.Width() != W || m_canvas.Height() != H) {
        Render();
        return;
    }
    POINT dst{m_wr.left, m_wr.top};
    SIZE sz{W, H};
    POINT src{0, 0};
    BLENDFUNCTION bf{AC_SRC_OVER, 0, (BYTE)EffectiveAlpha(), AC_SRC_ALPHA};
    UpdateLayeredWindow(m_hwnd, nullptr, &dst, &sz, m_canvas.DC(), &src, 0, &bf, ULW_ALPHA);   // (the picture it has)
    UpdateBlur();
}

void Frame::UpdateBlur() {
    if (!m_hwnd) return;
    // Windows' blur does not fade with the window: on only while the frame is fully there.
    const bool want = m_s.blur && EffectiveAlpha() >= 255;
    if (want == m_blurOn) return;
    m_blurOn = want;
    SetBlurBehind(m_hwnd, want);
}

void Frame::FadeInWindow() {
    if (!m_hwnd) return;
    if (m_hideAfterFade) {   // (it was fading out: it comes back from there)
        m_hideAfterFade = false;
        SetWindowLongPtrW(m_hwnd, GWL_EXSTYLE, GetWindowLongPtrW(m_hwnd, GWL_EXSTYLE) & ~WS_EX_TRANSPARENT);
    }
    if (!FadeOn()) {
        m_show.Set(1.f);
        return;
    }
    if (!IsWindowVisible(m_hwnd)) m_show.Set(0.f);
    m_show.Start(1.f, AnimMs(110, 180, 300));
    StartAnim();
}

void Frame::HideWindow() {
    if (!m_hwnd) return;
    if (!FadeOn() || !IsWindowVisible(m_hwnd)) {
        if (m_hideAfterFade) SetWindowLongPtrW(m_hwnd, GWL_EXSTYLE, GetWindowLongPtrW(m_hwnd, GWL_EXSTYLE) & ~WS_EX_TRANSPARENT);
        m_hideAfterFade = false;
        m_show.Set(1.f);
        ShowWindow(m_hwnd, SW_HIDE);
        return;
    }
    m_hideAfterFade = true;
    // (clicks go through it while it fades out)
    SetWindowLongPtrW(m_hwnd, GWL_EXSTYLE, GetWindowLongPtrW(m_hwnd, GWL_EXSTYLE) | WS_EX_TRANSPARENT);
    m_show.Start(0.f, AnimMs(110, 180, 300));
    StartAnim();
}

void Frame::StartRoll(const RECT& from, int oldTitleH) {
    if (m_rolling) {
        m_rolling = false;
        m_roll.Set(0.f);
    }
    const RECT to = TargetWindowRect();
    const bool can = RollOn() && m_hwnd && IsShown() && IsWindowVisible(m_hwnd) && oldTitleH == m_m.titleH && m_mode == Mode::None &&
                     from.left == to.left && from.top == to.top && RcW(from) == RcW(to) && RcH(from) != RcH(to);
    if (!can) {
        ApplyGeometry();
        return;
    }
    m_rollFromH = RcH(from);
    m_rollToH = RcH(to);
    m_rolling = true;   // drawn open while it rolls ...
    m_wr = m_s.rect;    // ... laid out open: the items stay where they are
    Layout();
    m_wr = from;
    m_roll.Set(0.f);
    m_roll.Start(1.f, AnimMs(120, 200, 320));
    StartAnim();
    Render();
}

void Frame::FinishRoll() {
    if (!m_rolling) return;
    m_rolling = false;
    m_roll.Set(0.f);
    ApplyGeometry();
}

void Frame::OnAnimTick() {
    const ULONGLONG now = GetTickCount64();
    bool alpha = false, render = false;
    if (m_show.Running()) { m_show.Step(now); alpha = true; }
    if (m_idle.Running()) { m_idle.Step(now); alpha = true; }
    if (m_glow.Running()) { m_glow.Step(now); render = true; }
    if (m_rolling) {
        m_roll.Step(now);
        const int h = (int)std::lround(m_rollFromH + (m_rollToH - m_rollFromH) * m_roll.value);
        m_wr.bottom = m_wr.top + std::max(1, h);
        render = true;
        if (!m_roll.Running()) {
            FinishRoll();   // (lays out and draws it at its new size)
            render = false;
        }
    }
    if (render && IsShown()) Render();
    else if (alpha || render) PushAlpha();
    if (m_hideAfterFade && !m_show.Running()) {   // faded out: hidden now
        m_hideAfterFade = false;
        SetWindowLongPtrW(m_hwnd, GWL_EXSTYLE, GetWindowLongPtrW(m_hwnd, GWL_EXSTYLE) & ~WS_EX_TRANSPARENT);
        ShowWindow(m_hwnd, SW_HIDE);
        m_show.Set(1.f);
    }
    if (!m_show.Running() && !m_idle.Running() && !m_glow.Running() && !m_rolling) KillTimer(m_hwnd, TmrAnim);
}

bool Frame::InUse() const {
    if (m_mouseInside || m_active || m_menuOpen || m_renameEdit || m_dragOver || m_mergeHover || m_mode != Mode::None || m_peek || m_rolling)
        return true;
    return App::Get().Peeking() || SettingsWindow::PanelShown(m_s.id) || notecard::Shown(m_s.id);
}

void Frame::StartIdle(float target) {
    const int ms = target < m_idle.value ? AnimMs(350, 600, 900) : AnimMs(90, 140, 220);
    m_idle.Start(target, ms);
    StartAnim();
}

// Fade while not used: a frame nobody uses fades to its "not used" opacity a moment after the mouse left it; using it
// in any way brings it back. (Polled while in use: menus, the panel, the card and Peek end without telling the frame.)
void Frame::UpdateIdle() {
    if (!m_hwnd) return;
    if (!m_s.idleFade || InUse()) {
        m_idleSince = 0;
        if (m_idle.to < 1.f) StartIdle(1.f);
        if (m_s.idleFade) SetTimer(m_hwnd, TmrIdle, 400, nullptr);
        else KillTimer(m_hwnd, TmrIdle);
        return;
    }
    const float target = Clamp(m_s.idleOpacity, 10, 90) / 100.f;
    if (m_idle.to < 1.f) {   // faded (or fading): follows a new opacity; the mouse wakes it
        if (std::abs(m_idle.to - target) > 0.001f) StartIdle(target);
        KillTimer(m_hwnd, TmrIdle);
        return;
    }
    const ULONGLONG now = GetTickCount64();
    if (!m_idleSince) m_idleSince = now;
    if (now - m_idleSince >= kIdleDelayMs) {
        StartIdle(target);
        KillTimer(m_hwnd, TmrIdle);
    } else {
        SetTimer(m_hwnd, TmrIdle, 400, nullptr);
    }
}

void Frame::UpdateGlow() {
    const float target = m_s.glow && (m_mouseInside || m_dragOver) ? 1.f : 0.f;
    if (std::abs(m_glow.to - target) < 0.001f && (m_glow.Running() || std::abs(m_glow.value - target) < 0.001f)) return;
    m_glow.Start(target, AnimMs(120, 180, 280));
    StartAnim();
}

COLORREF Frame::GlowRgb() const { return m_s.glowAuto ? ui::T().accent : m_s.glowColor; }

COLORREF Frame::Color2() const { return m_s.color2Auto ? MixColor(m_s.color, RGB(0, 0, 0), 0.45f) : m_s.color2; }

void Frame::RefreshEffects() {
    UpdateIdle();
    UpdateGlow();
    Invalidate();
}

bool Frame::EnsurePicture(int w, int h) {
    if (m_s.picture.empty() || w <= 0 || h <= 0) return false;
    if (m_pictureFile != m_s.picture) {   // (read once; a file that cannot be read: the frame color)
        m_pictureFile = m_s.picture;
        m_picture = picture::Load(m_s.picture);
        m_pictureFit = Image{};
    }
    if (!m_picture) return false;
    if (m_pictureFit.w != w || m_pictureFit.h != h) m_pictureFit = picture::Cover(*m_picture, w, h);
    return !m_pictureFit.Empty();
}

void Frame::FillBody(Canvas& c, int top, int bottom, unsigned corners, int bodyA) {
    const int W = c.Width(), h = bottom - top;
    const float r = (float)m_m.radius;
    if (h <= 0 || W <= 0) return;
    if (m_s.background == FrameBackground::Gradient) {   // the frame color at the top, the second color at the bottom
        const COLORREF c1 = m_s.color, c2 = Color2();
        const int full = std::max(h, (int)RcH(m_s.rect) - top);   // (the whole body, also while it rolls)
        std::vector<uint32_t> rows((size_t)h);
        for (int i = 0; i < h; ++i) rows[(size_t)i] = Premul(MixColor(c1, c2, full > 1 ? (float)i / (full - 1) : 0.f), bodyA);
        c.FillRoundRectFn(0, top, W, bottom, r, [&](int, int y) { return rows[(size_t)Clamp(y - top, 0, h - 1)]; }, corners);
        return;
    }
    if (m_s.background == FrameBackground::Picture) {
        const int full = std::max(h, (int)RcH(m_s.rect) - top);
        if (EnsurePicture(W, full)) {   // (fitted to the whole body: rolling only shows less of it)
            const Image& pic = m_pictureFit;
            c.FillRoundRectFn(0, top, W, bottom, r, [&](int x, int y) {
                const uint32_t px = pic.px[(size_t)Clamp(y - top, 0, pic.h - 1) * pic.w + Clamp(x, 0, pic.w - 1)];
                return ScalePixel(px, bodyA);
            }, corners);
            return;
        }
    }
    c.FillRoundRect(0, top, W, bottom, r, Premul(m_s.color, bodyA), corners);
}

// Glass shine: a soft shine over the top, a light edge and a fine grain (over the background, under the text).
void Frame::RenderGlass(Canvas& c, int H) {
    const int W = c.Width();
    const float r = (float)m_m.radius;
    const int sh = std::min(H, std::max(Px(36, m_dpi), H * 45 / 100));
    if (sh > 0) {
        std::vector<uint32_t> rows((size_t)sh);
        for (int i = 0; i < sh; ++i) {
            const float t = 1.f - (float)i / sh;
            rows[(size_t)i] = Premul(RGB(255, 255, 255), (int)std::lround(46.f * t * t));
        }
        c.FillRoundRectFn(0, 0, W, sh, r, [&](int, int y) { return rows[(size_t)Clamp(y, 0, sh - 1)]; }, CornerTop);
    }
    c.StrokeRoundRect(1, 1, W - 1, H - 1, std::max(0.f, r - 1.f), Premul(RGB(255, 255, 255), 34));
    c.Grain(RECT{0, 0, W, H}, 10);
}

void Frame::Snap(RECT& r, bool moving, int edge) const {
    if (!App::Get().Global().snap || m_mergeTargetId) return;   // over a frame it would join: no snapping
    const int th = Px(12, m_dpi), gap = Px(8, m_dpi);
    const RECT wa = WorkAreaFromRect(r);
    std::vector<int> leftC{wa.left}, rightC{wa.right}, topC{wa.top}, bottomC{wa.bottom};
    for (const RECT& o : App::Get().FrameRects(this)) {
        const bool vOverlap = r.top < o.bottom + th && r.bottom > o.top - th;
        const bool hOverlap = r.left < o.right + th && r.right > o.left - th;
        if (vOverlap) {
            leftC.push_back(o.right + gap); leftC.push_back(o.left);
            rightC.push_back(o.left - gap); rightC.push_back(o.right);
        }
        if (hOverlap) {
            topC.push_back(o.bottom + gap); topC.push_back(o.top);
            bottomC.push_back(o.top - gap); bottomC.push_back(o.bottom);
        }
    }
    auto best = [th](int v, const std::vector<int>& cands, int& out) {
        int bestD = th + 1;
        for (int c : cands) {
            const int d = std::abs(v - c);
            if (d < bestD) { bestD = d; out = c; }
        }
        return bestD <= th;
    };
    int p = 0;
    if (moving) {
        int dx = INT_MAX, dy = INT_MAX;
        if (best(r.left, leftC, p)) dx = p - r.left;
        if (best(r.right, rightC, p) && std::abs(p - r.right) < std::abs(dx)) dx = p - r.right;
        if (best(r.top, topC, p)) dy = p - r.top;
        if (best(r.bottom, bottomC, p) && std::abs(p - r.bottom) < std::abs(dy)) dy = p - r.bottom;
        OffsetRect(&r, dx == INT_MAX ? 0 : dx, dy == INT_MAX ? 0 : dy);
        return;
    }
    const bool L = edge == WMSZ_LEFT || edge == WMSZ_TOPLEFT || edge == WMSZ_BOTTOMLEFT;
    const bool R = edge == WMSZ_RIGHT || edge == WMSZ_TOPRIGHT || edge == WMSZ_BOTTOMRIGHT;
    const bool T = edge == WMSZ_TOP || edge == WMSZ_TOPLEFT || edge == WMSZ_TOPRIGHT;
    const bool B = edge == WMSZ_BOTTOM || edge == WMSZ_BOTTOMLEFT || edge == WMSZ_BOTTOMRIGHT;
    if (L && best(r.left, leftC, p)) r.left = p;
    if (R && best(r.right, rightC, p)) r.right = p;
    if (T && best(r.top, topC, p)) r.top = p;
    if (B && best(r.bottom, bottomC, p)) r.bottom = p;
}

// =============================================================================================
// Rendering
// =============================================================================================
void Frame::Invalidate() {
    if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
}

COLORREF Frame::LabelColor() const {
    switch (m_s.text) {
    case TextMode::Light: return RGB(255, 255, 255);
    case TextMode::Dark: return RGB(24, 24, 24);
    case TextMode::Custom: return m_s.textColor;
    default: return PrefersDarkText(m_s.color, BodyAlpha(m_s.opacity)) ? RGB(24, 24, 24) : RGB(255, 255, 255);
    }
}

bool Frame::UseDarkText() const {
    const COLORREF c = LabelColor();
    return (0.2126 * GetRValue(c) + 0.7152 * GetGValue(c) + 0.0722 * GetBValue(c)) / 255.0 < 0.5;
}

uint32_t Frame::TextColor(int alpha) const { return Premul(LabelColor(), alpha); }

COLORREF Frame::TitleBg() const { return m_s.titleColorAuto ? TitleColor(m_s.color) : m_s.titleColor; }

COLORREF Frame::TitleTextRgb() const {
    if (!m_s.titleTextAuto) return m_s.titleTextColor;
    return PrefersDarkText(TitleBg(), TitleAlpha(m_s.opacity)) ? RGB(24, 24, 24) : RGB(255, 255, 255);
}

uint32_t Frame::TitleTextColor() const { return Premul(TitleTextRgb(), 255); }

bool Frame::TitleShown() const {
    if (m_m.titleH <= 0) return false;
    if (IsCollapsedNow() || m_s.titleMode == TitleMode::Always) return true;
    // On mouse-over (and "never" for a tabbed frame, which still needs its tabs)
    return m_mouseInside || m_menuOpen || m_dragOver || m_mergeHover || m_mode == Mode::TabDrag ||
           (m_renameEdit && m_renameTitle);
}

RECT Frame::ButtonRect(HitKind kind) const {
    const int W = RcW(m_wr), th = m_m.titleH;
    const int s = th - Px(8, m_dpi), y = (th - s) / 2, m = Px(4, m_dpi), g = Px(2, m_dpi);
    switch (kind) {
    case HitKind::BtnBack: return RECT{m, y, m + s, y + s};
    case HitKind::BtnClose: return RECT{W - m - s, y, W - m, y + s};
    case HitKind::BtnCollapse: return RECT{W - m - 2 * s - g, y, W - m - s - g, y + s};
    case HitKind::BtnMenu: return RECT{W - m - 3 * s - 2 * g, y, W - m - 2 * s - 2 * g, y + s};
    case HitKind::BtnPanel: return RECT{W - m - 4 * s - 3 * g, y, W - m - 3 * s - 3 * g, y + s};
    case HitKind::BtnNote: {   // at the left (after Back)
        const int x = !m_history.empty() ? m + s + g : m;
        return RECT{x, y, x + s, y + s};
    }
    default: return RECT{};
    }
}

// The note button: always there when the frame has a note; to write one, it shows with the other buttons.
bool Frame::NoteButtonShown() const {
    if (m_m.titleH <= 0 || m_state == State::NeedsFolder || !TitleShown()) return false;
    return !m_s.note.empty() || m_mouseInside || m_menuOpen || notecard::Shown(m_s.id);
}

void Frame::RenderNoteButton(Canvas& c, uint32_t fg, COLORREF ink) {
    const auto P = [this](int v) { return Px(v, m_dpi); };
    const RECT b = ButtonRect(HitKind::BtnNote);
    const bool hot = m_hot.kind == HitKind::BtnNote, open = notecard::Shown(m_s.id);
    if (hot || open) c.FillRoundRect(b.left, b.top, b.right, b.bottom, (float)P(4), Premul(ink, (hot && m_mode == Mode::Button) || open ? 70 : 42));
    const int sz = std::max(8, (int)std::min(RcW(b), RcH(b)) * 11 / 20);
    const int x = b.left + (RcW(b) - sz) / 2, y = b.top + (RcH(b) - sz) / 2;
    const int lh = std::max(1, (int)P(1));
    const NoteColor& nc = kNoteColors[Clamp(m_s.noteColor, 0, kNoteColorCount - 1)];
    if (!m_s.note.empty()) {   // a small sticky note in the note's color
        c.FillRoundRect(x, y, x + sz, y + sz, (float)P(2), Premul(nc.band, 250));
        for (int k = 1; k <= 3; ++k) {
            const int ly = y + k * sz / 4;
            c.FillRect(x + P(2), ly, x + sz - P(2) - (k == 3 ? sz / 4 : 0), ly + lh, Premul(nc.text, 150));
        }
    } else {   // an empty one with a plus: write a note
        const uint32_t col = (fg & 0x00FFFFFFu) | 0xFF000000u;
        c.StrokeRoundRect(x, y, x + sz, y + sz, (float)P(2), ScalePixel(col, 190));
        const int cx = x + sz / 2, cy = y + sz / 2, arm = std::max(2, sz / 4);
        c.FillRect(cx - arm, cy - lh / 2, cx + arm + (lh % 2), cy - lh / 2 + lh, ScalePixel(col, 220));
        c.FillRect(cx - lh / 2, cy - arm, cx - lh / 2 + lh, cy + arm + (lh % 2), ScalePixel(col, 220));
    }
}

void Frame::DrawGlyph(Canvas& c, Glyph g, const RECT& rc, uint32_t color, bool isSmall) {
    const Mask& m = App::Get().Fonts(m_dpi).GlyphMask(App::Get().GlyphChar(g), isSmall);
    if (m.Empty()) return;
    const int x = rc.left + (RcW(rc) - (m.w - 2)) / 2 - 1;
    const int y = rc.top + (RcH(rc) - (m.h - 2)) / 2 - 1;
    c.DrawMask(m, x, y, color);
}

void Frame::Render() {
    if (!m_hwnd || !IsShown()) return;
    const int W = RcW(m_wr), H = RcH(m_wr);
    if (W <= 0 || H <= 0 || !m_canvas.Resize(W, H)) return;
    Canvas& c = m_canvas;
    // Alpha 1/255 everywhere: invisible, but keeps the rounded corners clickable (layered windows
    // pass clicks through fully transparent pixels), so the corner resize grips work.
    c.Clear(0x01000000u);
    int bodyA = BodyAlpha(m_s.opacity);
    const int titleA = TitleAlpha(m_s.opacity);
    // Fade while not used: the faded frame still has to notice the mouse (Windows lets it through where it is clear).
    if (m_s.idleFade) bodyA = std::max(bodyA, (int)std::ceil(150.0 / Clamp(m_s.idleOpacity, 10, 90)));
    const COLORREF titleColor = TitleBg();
    const float r = (float)m_m.radius;
    const int th = std::min(H, m_m.titleH);
    const bool titleShown = TitleShown();
    if (IsCollapsedNow() || H <= th) {
        c.FillRoundRect(0, 0, W, H, r, Premul(titleColor, titleA), CornerAll);
    } else if (!titleShown || th <= 0) {
        FillBody(c, 0, H, CornerAll, bodyA);
    } else {
        c.FillRoundRect(0, 0, W, th, r, Premul(titleColor, titleA), CornerTop);
        FillBody(c, th, H, CornerBottom, bodyA);
        if (m_m.tabsH > 0) RenderTabStripBack(c, Premul(titleColor, titleA));   // (the tab you see keeps the body's background)
    }
    if (m_s.glass) RenderGlass(c, H);
    if (m_mergeHover) {   // a frame dragged over this one would become a tab here
        c.StrokeRoundRect(0, 0, W, H, r, Premul(kDropAccent, 255));
        c.StrokeRoundRect(1, 1, W - 1, H - 1, std::max(0.f, r - 1), Premul(kDropAccent, 150));
    } else if (m_dragOver && m_dropHighlight == -1) {
        c.StrokeRoundRect(0, 0, W, H, r, Premul(kDropAccent, 230));
    } else {
        if (m_s.border) c.StrokeRoundRect(0, 0, W, H, r, Premul(RGB(255, 255, 255), m_mouseInside ? 64 : 36));
        const float g = m_glow.value;
        if (g > 0.004f) {   // hover glow: the edge in the glow color, fading inwards
            const COLORREF gc = GlowRgb();
            const int band = std::max(2, (int)Px(7, m_dpi));
            for (int i = 1; i < band && 2 * i < std::min(W, H); ++i) {
                const float k = (float)(band - i) / band;
                c.StrokeRoundRect(i, i, W - i, H - i, std::max(0.f, r - i), Premul(gc, (int)std::lround(g * 120.f * k * k)));
            }
            c.StrokeRoundRect(0, 0, W, H, r, Premul(gc, (int)std::lround(g * 235.f)));
        }
    }

    if (titleShown) {
        RenderTitle(c);
        if (m_m.tabsH > 0 && !IsCollapsedNow() && H > th) RenderTabs(c);
    } else if (m_m.titleH <= 0 && m_mouseInside && !App::Get().Global().locked) {
        // No title bar: show a small grip so the frame can still be dragged around.
        const int gw = Px(36, m_dpi), gh = Px(4, m_dpi), gy = Px(4, m_dpi);
        const COLORREF ink = UseDarkText() ? RGB(0, 0, 0) : RGB(255, 255, 255);
        c.FillRoundRect((W - gw) / 2, gy, (W + gw) / 2, gy + gh, gh / 2.f, Premul(ink, m_hot.kind == HitKind::Title ? 150 : 90));
    }
    if (!IsCollapsedNow() && H > th) {
        RenderNote(c);
        RenderContent(c);
    }

    POINT dst{m_wr.left, m_wr.top};
    SIZE sz{W, H};
    POINT src{0, 0};
    // Fading (Effects), and see-through while it is dragged over a frame that would take it as a tab.
    BLENDFUNCTION bf{AC_SRC_OVER, 0, (BYTE)EffectiveAlpha(), AC_SRC_ALPHA};
    UpdateLayeredWindow(m_hwnd, nullptr, &dst, &sz, c.DC(), &src, 0, &bf, ULW_ALPHA);
    UpdateBlur();
}

void Frame::RenderTitle(Canvas& c) {
    const int W = RcW(m_wr), th = m_m.titleH;
    const auto P = [this](int v) { return Px(v, m_dpi); };
    c.SetClip(RECT{0, 0, W, std::min(th, RcH(m_wr))});
    const uint32_t fg = TitleTextColor();
    const bool dark = (((fg >> 16) & 255) * 2126 + ((fg >> 8) & 255) * 7152 + (fg & 255) * 722) / 10000 < 128;
    const COLORREF ink = dark ? RGB(0, 0, 0) : RGB(255, 255, 255);
    const float br = (float)P(4);

    const bool canBack = !m_history.empty();
    if (canBack) {
        const RECT b = ButtonRect(HitKind::BtnBack);
        if (m_hot.kind == HitKind::BtnBack) c.FillRoundRect(b.left, b.top, b.right, b.bottom, br, Premul(ink, m_mode == Mode::Button ? 70 : 42));
        DrawGlyph(c, Glyph::Back, b, fg);
    }
    const bool noteButton = NoteButtonShown();
    if (noteButton) RenderNoteButton(c, fg, ink);
    const bool buttons = m_mouseInside || m_menuOpen;
    if (buttons) {
        const RECT bc = ButtonRect(HitKind::BtnCollapse), bm = ButtonRect(HitKind::BtnMenu), bx = ButtonRect(HitKind::BtnClose);
        const RECT bp = ButtonRect(HitKind::BtnPanel);
        if (m_hot.kind == HitKind::BtnPanel) c.FillRoundRect(bp.left, bp.top, bp.right, bp.bottom, br, Premul(ink, m_mode == Mode::Button ? 70 : 42));
        DrawGlyph(c, Glyph::Panel, bp, fg);
        if (m_hot.kind == HitKind::BtnCollapse) c.FillRoundRect(bc.left, bc.top, bc.right, bc.bottom, br, Premul(ink, m_mode == Mode::Button ? 70 : 42));
        if (m_hot.kind == HitKind::BtnMenu || m_menuOpen) c.FillRoundRect(bm.left, bm.top, bm.right, bm.bottom, br, Premul(ink, m_menuOpen ? 70 : 42));
        const bool closeHot = m_hot.kind == HitKind::BtnClose;
        if (closeHot) c.FillRoundRect(bx.left, bx.top, bx.right, bx.bottom, br, Premul(m_mode == Mode::Button ? RGB(180, 20, 30) : RGB(225, 35, 45), 235));
        DrawGlyph(c, m_s.collapsed ? Glyph::Expand : Glyph::Collapse, bc, fg);
        DrawGlyph(c, Glyph::More, bm, fg);
        DrawGlyph(c, Glyph::Close, bx, closeHot ? Premul(RGB(255, 255, 255), 255) : fg);
    }
    // Title: folder icon + text, kept clear of the buttons; aligned left / center / right.
    const int left = noteButton ? ButtonRect(HitKind::BtnNote).right + P(4) : canBack ? ButtonRect(HitKind::BtnBack).right + P(4) : P(10);
    const int right = buttons ? ButtonRect(HitKind::BtnPanel).left - P(4) : W - P(10);
    const bool centered = m_s.titleAlign == TitleAlign::Center;
    const int margin = std::max(left, W - right);
    const int maxW = centered ? W - 2 * margin : right - left;
    const ImagePtr icon = TitleIcon();
    const int iconW = icon ? icon->w + P(6) : 0;
    const int textMax = maxW - iconW;
    if (textMax > P(12)) {
        const std::wstring text = TitleLine();
        if (m_titleMaskText != text || m_titleMaskW != textMax) {
            App::Get().Text().Render(m_fontTitle, text, textMax, 0, DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS | DT_LEFT, m_titleMask,
                                     TitleSpacingPx());
            m_titleMaskText = text;
            m_titleMaskW = textMax;
        }
        const int textW = std::max(0, m_titleMask.w - 2);
        const int x = centered ? (W - (iconW + textW)) / 2
                    : (m_s.titleAlign == TitleAlign::Left ? left : right - (iconW + textW));
        if (icon) c.DrawImage(*icon, x, (th - icon->h) / 2);
        const int ty = (th - (m_titleMask.h - 2)) / 2;
        c.DrawMask(m_titleMask, x + iconW - 1, ty - 1, fg);
    }
    c.ResetClip();
}

// The tab strip's background: the title bar's color - but the tab you see is cut out of it, so it keeps the body's
// background and joins the contents, like a browser's tab: rounded at the top with feet curving out into the body,
// or square (hard edges). Flat tabs: the whole strip in the title bar's color (a line marks the tab you see).
void Frame::RenderTabStripBack(Canvas& c, uint32_t chrome) {
    const TabStrip ts = LayoutTabStrip();
    RECT a{};
    if (m_s.tabShape != 2)
        for (const TabSlot& s : ts.slots)
            if (s.active) a = s.rc;
    if (m_mode == Mode::TabDrag && m_dragTabId == m_s.id && !IsRectEmpty(&a)) a = DraggedTabRect(ts, a);
    const bool cut = !IsRectEmpty(&a);
    const bool rounded = m_s.tabShape == 0;
    const float rt = rounded ? (float)Px(7, m_dpi) : 0.f, rf = rounded ? (float)Px(6, m_dpi) : 0.f;
    auto cover = [](float v) { return (int)std::lround(Clamp(v + 0.5f, 0.f, 1.f) * 255.f); };
    c.ReplaceFill(TabStripRect(), chrome, [&](int x, int y) -> int {
        if (!cut) return 0;
        const float fx = x + 0.5f, fy = y + 0.5f;
        if (fy < a.top) return 0;
        if (fx >= a.left && fx < a.right) {   // the tab, rounded at the top
            if (fy < a.top + rt) {
                const float cx = fx < a.left + rt ? a.left + rt : (fx > a.right - rt ? a.right - rt : fx);
                if (cx != fx) return cover(rt - std::hypot(fx - cx, fy - (a.top + rt)));
            }
            return 255;
        }
        if (rf > 0.f && fy >= a.bottom - rf) {   // its feet
            if (fx >= a.left - rf && fx < a.left) return cover(std::hypot(fx - (a.left - rf), fy - (a.bottom - rf)) - rf);
            if (fx >= a.right && fx < a.right + rf) return cover(std::hypot(fx - (a.right + rf), fy - (a.bottom - rf)) - rf);
        }
        return 0;
    });
}

// The tabs: icon and name, thin lines between the tabs in the strip, the x of the tab under the mouse; "+" (a new tab)
// and, when not all tabs fit, the list of all tabs. The tab being dragged follows the mouse. The tab you see: its
// accent line at the top (rounded, square) - flat tabs: a line under it, in the accent or the title's color.
void Frame::RenderTabs(Canvas& c) {
    const TabStrip ts = LayoutTabStrip();
    if (ts.slots.empty()) return;
    const auto P = [this](int v) { return Px(v, m_dpi); };
    const RECT strip = TabStripRect();
    c.SetClip(strip);
    const bool square = m_s.tabShape == 1, flat = m_s.tabShape == 2;
    const COLORREF accent = m_s.tabAccentAuto ? ui::T().accent : m_s.tabAccentColor;
    const COLORREF chromeText = TitleTextRgb();
    const bool darkChrome = (GetRValue(chromeText) * 2126 + GetGValue(chromeText) * 7152 + GetBValue(chromeText) * 722) / 10000 < 128;
    const COLORREF ink = darkChrome ? RGB(0, 0, 0) : RGB(255, 255, 255);
    const COLORREF bodyInk = UseDarkText() ? RGB(0, 0, 0) : RGB(255, 255, 255);
    const bool dragging = m_mode == Mode::TabDrag;
    const int hot = !dragging && (m_hot.kind == HitKind::Tab || m_hot.kind == HitKind::TabClose) ? m_hot.index : -1;
    const int n = (int)ts.slots.size();
    auto plain = [&](int i) {
        const TabSlot& s = ts.slots[i];
        return !s.active && i != hot && !(dragging && s.id == m_dragTabId) && m_dropTabId != s.id;
    };
    for (int i = 0; m_s.tabLines && i + 1 < n; ++i) {
        if (!plain(i) || !plain(i + 1)) continue;
        const RECT& r = ts.slots[i].rc;
        const int h = RcH(r);
        c.FillRect(r.right, r.top + h / 4, r.right + std::max(1, (int)P(1)), r.bottom - h / 4 - P(1), Premul(chromeText, 64));
    }
    std::vector<TabMask> masks;
    masks.reserve(ts.slots.size());
    auto draw = [&](const TabSlot& s, const RECT& rc, int i, bool moving) {
        const bool isHot = i == hot, drop = m_dropTabId == s.id;
        const float rad = square ? 0.f : (float)P(6);
        if (drop) {
            c.FillRoundRect(rc.left + P(2), rc.top, rc.right - P(2), rc.bottom - P(2), rad, Premul(RGB(80, 150, 255), 130));
            c.StrokeRoundRect(rc.left + P(2), rc.top, rc.right - P(2), rc.bottom - P(2), rad, Premul(RGB(160, 205, 255), 230));
        } else if ((!s.active || flat) && (isHot || moving)) {
            c.FillRoundRect(rc.left + P(2), rc.top, rc.right - P(2), rc.bottom - P(3), rad, Premul(ink, moving ? 56 : 30));
        }
        if (s.active && flat) {   // the tab you see: a line under it
            c.FillRoundRect(rc.left + P(10), rc.bottom - P(4), rc.right - P(10), rc.bottom - P(1), (float)P(1),
                            m_s.tabAccent ? Premul(accent, 255) : Premul(chromeText, 225));
        } else if (s.active && m_s.tabAccent) {   // ... its accent line, along its top edge
            RECT top{rc.left, rc.top, rc.right, rc.top + std::max(2, (int)P(2))};
            IntersectRect(&top, &top, &strip);
            c.SetClip(top);
            c.FillRoundRect(rc.left, rc.top, rc.right, rc.bottom, square ? 0.f : (float)P(7), Premul(accent, 255), CornerTop);
            c.SetClip(strip);
        }
        const bool closeShown = isHot && !moving && TabCloseFits(rc);
        const uint32_t textColor = s.active && !flat ? TextColor(255)
                                                     : Premul(chromeText, s.active || isHot || moving || drop ? 240 : 170);
        int x = rc.left + P(12);
        const int right = closeShown ? TabCloseRect(rc).left - P(4) : rc.right - P(10);
        const ImagePtr icon = m_s.tabIcons ? s.frame->TitleIcon() : nullptr;
        if (icon && right - x >= icon->w + P(14)) {
            c.DrawImage(*icon, x, (rc.top + rc.bottom - icon->h) / 2, s.active || isHot || moving ? 255 : 190);
            x += icon->w + P(6);
        }
        const int textW = right - x;
        if (textW > P(8)) {
            const std::wstring label = s.frame->TabLabel();
            auto old = std::find_if(m_tabMasks.begin(), m_tabMasks.end(), [&](const TabMask& t) { return t.id == s.id; });
            TabMask tm;
            if (old != m_tabMasks.end() && old->text == label && old->width == textW) {
                tm = std::move(*old);
            } else {
                tm.id = s.id;
                tm.text = label;
                tm.width = textW;
                App::Get().Text().Render(m_fontTab, label, textW, 0, DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS | DT_LEFT, tm.mask);
            }
            c.DrawMask(tm.mask, x - 1, (rc.top + rc.bottom - (tm.mask.h - 2)) / 2 - 1, textColor);
            masks.push_back(std::move(tm));
        }
        if (closeShown) {
            const RECT b = TabCloseRect(rc);
            if (m_hot.kind == HitKind::TabClose && m_hot.index == i)
                c.FillRoundRect(b.left, b.top, b.right, b.bottom, square ? 0.f : RcW(b) / 2.f,
                                Premul(s.active && !flat ? bodyInk : ink, m_mode == Mode::Button ? 72 : 44));
            DrawGlyph(c, Glyph::Close, b, textColor, true);
        }
    };
    int lifted = -1;
    for (int i = 0; i < n; ++i) {
        if (dragging && ts.slots[i].id == m_dragTabId) { lifted = i; continue; }
        draw(ts.slots[i], ts.slots[i].rc, i, false);
    }
    if (lifted >= 0) draw(ts.slots[lifted], DraggedTabRect(ts, ts.slots[lifted].rc), lifted, !ts.slots[lifted].active);
    const uint32_t glyph = Premul(chromeText, 215);
    auto button = [&](const RECT& b, HitKind kind, Glyph g) {
        if (IsRectEmpty(&b)) return;
        if (m_hot.kind == kind) c.FillRoundRect(b.left, b.top, b.right, b.bottom, (float)P(4), Premul(ink, m_mode == Mode::Button ? 70 : 42));
        DrawGlyph(c, g, b, glyph, true);
    };
    button(ts.add, HitKind::TabAdd, Glyph::Add);
    button(ts.more, HitKind::TabMore, Glyph::Expand);
    m_tabMasks = std::move(masks);
    c.ResetClip();
}

void Frame::RenderMessage(Canvas& c, const std::wstring& text, int y) {
    const RECT vr = ViewRect();
    const int m = Px(12, m_dpi);
    const int w = RcW(vr) - 2 * m;
    if (w <= 0) return;
    if (m_msgText != text || m_msgW != w) {
        App::Get().Text().Render(m_fontLabel, text, w, 3 * m_m.lineH,
                                 DT_CENTER | DT_WORDBREAK | DT_EDITCONTROL | DT_END_ELLIPSIS | DT_NOPREFIX, m_msgMask);
        m_msgText = text;
        m_msgW = w;
    }
    c.DrawMask(m_msgMask, vr.left + m - 1, y - 1, TextColor(200));
}

void Frame::RenderHeader(Canvas& c) {
    const RECT hr = HeaderRect();
    if (RcH(hr) <= 0) return;
    c.SetClip(hr);
    const auto P = [this](int v) { return Px(v, m_dpi); };
    const COLORREF ink = UseDarkText() ? RGB(0, 0, 0) : RGB(255, 255, 255);
    c.FillRect(hr.left, hr.top, hr.right, hr.bottom, Premul(ink, 14));
    c.FillRect(hr.left + m_m.pad, hr.bottom - 1, hr.right - m_m.pad, hr.bottom, Premul(ink, 44));
    int x[5];
    DetailsColumns(hr.left + m_m.pad, hr.right - m_m.pad, x);
    static const wchar_t* const names[4] = {L"Name", L"Date modified", L"Type", L"Size"};
    for (int i = 0; i < 4; ++i) {
        if (x[i + 1] - x[i] <= P(8)) continue;
        if (m_hot.kind == HitKind::Header && m_hot.index == i)
            c.FillRect(x[i], hr.top, x[i + 1], hr.bottom - 1, Premul(ink, 22));
        const int textX = x[i] + (i == 0 ? P(6) + m_m.icon + P(6) : P(6));
        const int avail = x[i + 1] - textX - P(16);
        if (avail <= 0) continue;
        if (m_headerW[i] != avail) {
            App::Get().Text().Render(m_fontLabel, names[i], avail, 0, DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS | DT_LEFT, m_headerMasks[i]);
            m_headerW[i] = avail;
        }
        const bool active = (int)m_s.sort == i;
        const int ty = hr.top + (RcH(hr) - (m_headerMasks[i].h - 2)) / 2;
        c.DrawMask(m_headerMasks[i], textX - 1, ty - 1, TextColor(active ? 240 : 175));
        if (active) {
            const int gx = textX + m_headerMasks[i].w;
            DrawGlyph(c, m_s.sortDesc ? Glyph::SortDown : Glyph::SortUp, RECT{gx, hr.top, gx + P(14), hr.bottom}, TextColor(200), true);
        }
    }
    c.ResetClip();
}

void Frame::EnsureLabel(Item& it, int width) {
    width = std::max(1, width);
    const int key = (width << 4) | (int)m_s.view;
    if (it.labelKey == key) return;
    it.labelKey = key;
    UINT fmt;
    int maxH = 0;
    if (!m_m.horizontal) {
        fmt = DT_CENTER | DT_WORDBREAK | DT_EDITCONTROL | DT_END_ELLIPSIS | DT_NOPREFIX;
        maxH = m_m.lines * m_m.lineH;
    } else {
        fmt = DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX;
    }
    App::Get().Text().Render(LabelFont(), it.name, width, maxH, fmt, it.label);
    MakeShadowMask(it.label, it.labelShadow);
}

void Frame::EnsureSubText(Item& it, int w0, int w1, int w2) {
    const int64_t key = ((int64_t)m_s.view << 54) ^ ((int64_t)(w0 & 0xFFFF) << 32) ^ ((int64_t)(w1 & 0xFFFF) << 16) ^ (int64_t)(w2 & 0xFFFF);
    if (it.subKey == key) return;
    it.subKey = key;
    TextRenderer& tr = App::Get().Text();
    std::wstring t[3];
    if (m_s.view == ViewMode::Tiles) {
        t[0] = it.type;
        t[1] = it.hasSize ? (it.sizePartial ? L"≥ " : L"") + FormatByteSize(it.size) : FormatDateTime(it.mtime);
    } else {
        t[0] = FormatDateTime(it.mtime);
        t[1] = it.type;
        t[2] = it.hasSize ? (it.sizePartial ? L"≥ " : L"") + FormatKBSize(it.size) : std::wstring();
    }
    const int ws[3] = {w0, w1, w2};
    for (int i = 0; i < 3; ++i) {
        if (ws[i] > 0 && !t[i].empty())
            tr.Render(m_fontLabel, t[i], ws[i], 0, DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS | DT_LEFT, it.sub[i]);
        else
            it.sub[i] = Mask{};
    }
}

void Frame::ClearTextCaches() {
    for (auto* list : {&m_items, &m_typeHidden})
        for (auto& it : *list) {
            it->labelKey = -1;
            it->subKey = -1;
        }
    m_titleMaskW = -1;
    m_msgW = -1;
    for (int& w : m_headerW) w = -1;
    for (auto& a : m_actions) a.mask = Mask{};
    m_tabMasks.clear();   // (the tabs' names, in the title font)
}

void Frame::RenderItem(Canvas& c, Item& it, int index, int x, int y) {
    const int w = RcW(it.rc), h = RcH(it.rc);
    const auto P = [this](int v) { return Px(v, m_dpi); };
    const bool dark = UseDarkText();
    const bool hot = m_hot.kind == HitKind::Item && m_hot.index == index &&
                     (m_mode == Mode::None || m_mode == Mode::PendingItem);
    const bool drop = m_dropHighlight == index;
    if (it.selected || hot || drop) {
        const COLORREF ink = dark ? RGB(0, 0, 0) : RGB(255, 255, 255);
        uint32_t fill, border = 0;
        if (drop) { fill = Premul(RGB(80, 150, 255), 120); border = Premul(RGB(160, 205, 255), 230); }
        else if (it.selected) { fill = Premul(ink, m_active ? (hot ? 80 : 64) : 40); border = Premul(ink, m_active ? 110 : 60); }
        else fill = Premul(ink, 30);
        const int inset = m_m.grid ? P(2) : P(1);
        c.FillRoundRect(x + inset, y + P(1), x + w - inset, y + h - P(1), (float)P(4), fill);
        if (border) c.StrokeRoundRect(x + inset, y + P(1), x + w - inset, y + h - P(1), (float)P(4), border);
    }

    const int icon = m_m.icon;
    int ix, iy;
    if (!m_m.horizontal) { ix = x + (w - icon) / 2; iy = y + m_m.iconTop; }
    else { ix = x + P(6); iy = y + (h - icon) / 2; }
    if (it.iconState == Item::IconNone) RequestIcon(it);
    // While a new size loads after zooming, keep showing the previous image if it fits.
    if (it.icon && it.icon->w <= icon && it.icon->h <= icon) {
        const Image* img = it.icon.get();
        if (m_s.tint) {   // icon tint (Effects): made once per icon and tint
            const uint32_t key = ((uint32_t)m_s.tintColor & 0xFFFFFFu) | ((uint32_t)Clamp(m_s.tintStrength, 0, 100) << 24);
            if (!it.tinted || it.tintSrc != it.icon || it.tintKey != key) {
                it.tinted = std::make_shared<const Image>(TintImage(*it.icon, m_s.tintColor, m_s.tintStrength));
                it.tintSrc = it.icon;
                it.tintKey = key;
            }
            img = it.tinted.get();
        }
        c.DrawImage(*img, ix + (icon - img->w) / 2, iy + (icon - img->h) / 2, (it.attrs & SFGAO_GHOSTED) ? 120 : 255);
    } else if (it.iconState == Item::IconFailed) {
        c.StrokeRoundRect(ix + icon / 6, iy + icon / 6, ix + icon - icon / 6, iy + icon - icon / 6, (float)P(3), TextColor(90));
    }
    UpdateTag(it);
    if (it.tagColor > 0 || it.tagNote) RenderTag(c, it, ix, iy, icon);
    if (m_library && m_history.empty()) RenderSource(c, it, ix, iy, icon);

    const uint32_t fg = TextColor(255), dim = TextColor(185), shadow = Premul(RGB(0, 0, 0), 150);
    const bool useShadow = m_s.labelShadow && !dark;
    auto text = [&](const Mask& m, const Mask* sh, int tx, int ty, uint32_t col) {
        if (useShadow && sh && !sh->Empty()) c.DrawMask(*sh, tx - 1, ty - 1, shadow);
        c.DrawMask(m, tx - 1, ty - 1, col);
    };

    if (!m_m.horizontal) {
        const int lw = w - P(8);
        EnsureLabel(it, lw);
        text(it.label, &it.labelShadow, x + (w - lw) / 2, iy + icon + m_m.gap, fg);
    } else if (m_s.view == ViewMode::Tiles) {
        const int tx = ix + icon + P(8), tw = x + w - tx - P(6);
        if (tw > P(10)) {
            EnsureLabel(it, tw);
            EnsureSubText(it, tw, tw, 0);
            const int lines = 1 + (it.sub[0].Empty() ? 0 : 1) + (it.sub[1].Empty() ? 0 : 1);
            int ty = y + (h - lines * m_m.lineH) / 2;
            text(it.label, &it.labelShadow, tx, ty, fg);
            ty += m_m.lineH;
            if (!it.sub[0].Empty()) { text(it.sub[0], nullptr, tx, ty, dim); ty += m_m.lineH; }
            if (!it.sub[1].Empty()) text(it.sub[1], nullptr, tx, ty, dim);
        }
    } else if (m_s.view == ViewMode::Details) {
        int cx[5];
        DetailsColumns(x, x + w, cx);
        const int tx = ix + icon + P(6), tw = cx[1] - tx - P(6);
        const int ty = y + (h - m_m.lineH) / 2;
        if (tw > P(8)) {
            EnsureLabel(it, tw);
            text(it.label, &it.labelShadow, tx, ty, fg);
        }
        EnsureSubText(it, cx[2] - cx[1] - P(12), cx[3] - cx[2] - P(12), cx[4] - cx[3] - P(12));
        if (!it.sub[0].Empty()) text(it.sub[0], nullptr, cx[1] + P(6), ty, dim);
        if (!it.sub[1].Empty()) text(it.sub[1], nullptr, cx[2] + P(6), ty, dim);
        if (!it.sub[2].Empty()) text(it.sub[2], nullptr, cx[4] - P(6) - (it.sub[2].w - 2), ty, dim);
    } else {
        const int tx = ix + icon + P(6), tw = x + w - tx - P(6);
        if (tw > P(8)) {
            EnsureLabel(it, tw);
            text(it.label, &it.labelShadow, tx, y + (h - m_m.lineH) / 2, fg);
        }
    }
}

void Frame::RenderContent(Canvas& c) {
    const RECT vr = ViewRect();
    const auto P = [this](int v) { return Px(v, m_dpi); };
    if (m_state == State::Normal && m_m.headerH > 0) RenderHeader(c);
    c.SetClip(vr);
    const COLORREF ink = UseDarkText() ? RGB(0, 0, 0) : RGB(255, 255, 255);

    if (m_state == State::NeedsFolder || m_state == State::Missing) {
        std::wstring msg = (HasOwnFolder() ? L"This frame's folder is gone:\n" : L"This folder is not available:\n") + m_s.folder;
        if (m_state == State::NeedsFolder)
            msg = !m_enclosed.empty() ? L"Keep the icons inside, or show a folder"
                                      : L"Show a folder in this frame, or keep icons from the desktop in it";
        RenderMessage(c, msg, vr.top + P(14));
        for (size_t i = 0; i < m_actions.size(); ++i) {
            Action& a = m_actions[i];
            const bool hot = m_hot.kind == HitKind::Action && m_hot.index == (int)i;
            const bool down = hot && m_mode == Mode::Button;
            const uint32_t fill = a.primary ? Premul(RGB(0, 103, 192), down ? 255 : hot ? 245 : 225)
                                            : Premul(ink, down ? 96 : hot ? 66 : 38);
            c.FillRoundRect(a.rc.left, a.rc.top, a.rc.right, a.rc.bottom, RcH(a.rc) / 2.f, fill);
            if (a.mask.Empty())
                App::Get().Text().Render(m_fontLabel, a.text, RcW(a.rc), 0, DT_SINGLELINE | DT_CENTER | DT_NOPREFIX, a.mask);
            c.DrawMask(a.mask, a.rc.left - 1, a.rc.top + (RcH(a.rc) - (a.mask.h - 2)) / 2 - 1,
                       a.primary ? Premul(RGB(255, 255, 255), 255) : TextColor(255));
        }
        c.ResetClip();
        return;
    }

    if (m_items.empty()) {
        if (m_state == State::Loading || m_loading) {
            if (m_showLoading) RenderMessage(c, L"Loading…", vr.top + P(16));
        } else if (TypeFilterActive()) {
            RenderMessage(c, L"Nothing here has “" + m_filterText + L"” in its name", vr.top + P(16));
        } else if (m_history.empty() && HasFilters(m_s)) {
            RenderMessage(c, L"Nothing here matches this frame's filters", vr.top + P(16));
        } else {
            RenderMessage(c, IsItemsView() ? L"Drag icons here from the desktop" : L"This folder is empty", vr.top + P(16));
        }
        RenderFilterPill(c);
        c.ResetClip();
        return;
    }

    if (!m_groups.empty()) {   // grouped by folder: headers, and the items that can be seen
        RenderGroups(c, vr);
        for (int i = 0; i < (int)m_items.size(); ++i) {
            Item& it = *m_items[i];
            if (it.rc.bottom < m_scroll || it.rc.top > m_scroll + RcH(vr)) continue;
            RenderItem(c, it, i, vr.left + it.rc.left, vr.top + it.rc.top - m_scroll);
        }
    } else {
        const int rowH = m_m.grid ? m_m.cellH : m_m.rowH;
        const int first = std::max(0, (m_scroll - m_m.pad) / rowH) * m_cols;
        const int last = std::min((int)m_items.size(), ((m_scroll + RcH(vr) - m_m.pad) / rowH + 1) * m_cols);
        for (int i = first; i < last; ++i) {
            Item& it = *m_items[i];
            RenderItem(c, it, i, vr.left + it.rc.left, vr.top + it.rc.top - m_scroll);
        }
    }

    if (m_mode == Mode::Marquee) {
        RECT mr = m_marquee;
        OffsetRect(&mr, vr.left, vr.top - m_scroll);
        c.FillRect(mr.left, mr.top, mr.right, mr.bottom, Premul(RGB(90, 160, 255), 50));
        c.StrokeRoundRect(mr.left, mr.top, mr.right, mr.bottom, 0.f, Premul(RGB(150, 200, 255), 210));
    }
    if (m_insertMark >= 0 && m_dragOver && RcW(m_insertRc) > 0 && RcH(m_insertRc) > 0) {   // manual order: where a drop goes
        RECT mr = m_insertRc;
        OffsetRect(&mr, vr.left, vr.top - m_scroll);
        const float rr = std::min(RcW(mr), RcH(mr)) / 2.f;
        c.FillRoundRect(mr.left, mr.top, mr.right, mr.bottom, rr, Premul(kDropAccent, 255));
    }

    RECT track, thumb;
    if (!m_rolling && (m_mouseInside || m_mode == Mode::ScrollDrag) && ScrollbarRects(track, thumb)) {
        const bool hotBar = m_hot.kind == HitKind::ScrollThumb || m_hot.kind == HitKind::ScrollTrack || m_mode == Mode::ScrollDrag;
        if (hotBar) c.FillRoundRect(track.left, track.top, track.right, track.bottom, RcW(track) / 2.f, Premul(ink, 26));
        c.FillRoundRect(thumb.left, thumb.top, thumb.right, thumb.bottom, RcW(thumb) / 2.f, Premul(ink, hotBar ? 170 : 120));
    }
    RenderFilterPill(c);
    c.ResetClip();
}

void Frame::RenderFilterPill(Canvas& c) {
    // What was typed to filter the frame, at the bottom right (Esc clears it).
    if (!TypeFilterActive()) return;
    const RECT vr = ViewRect();
    const auto P = [this](int v) { return Px(v, m_dpi); };
    const std::wstring text = L"Filter: " + m_filterText + L"   ·   Esc clears";
    const int maxW = RcW(vr) - P(28);
    if (maxW <= 0) return;
    if (m_filterMaskText != text || m_filterMaskW != maxW) {
        App::Get().Text().Render(m_fontLabel, text, maxW, 0, DT_SINGLELINE | DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS, m_filterMask);
        m_filterMaskText = text;
        m_filterMaskW = maxW;
    }
    const int w = std::min(m_filterMask.w + P(16), maxW + P(16)), h = m_m.lineH + P(8);
    const int x = vr.right - P(6) - w, y = vr.bottom - P(6) - h;
    c.FillRoundRect(x, y, x + w, y + h, h / 2.f, Premul(RGB(0, 103, 192), 235));
    c.DrawMask(m_filterMask, x + P(8) - 1, y + (h - (m_filterMask.h - 2)) / 2 - 1, Premul(RGB(255, 255, 255), 255));
}

// =============================================================================================
// Hit testing / input
// =============================================================================================
int Frame::ItemAt(POINT pt) const {
    const RECT vr = ViewRect();
    if (!PtInRect(&vr, pt) || m_items.empty()) return -1;
    const int cx = pt.x - vr.left, cy = pt.y - vr.top + m_scroll;
    if (!m_groups.empty()) {   // (grouped: rows do not line up with the item numbers)
        for (int i = 0; i < (int)m_items.size(); ++i) {
            const RECT& rc = m_items[i]->rc;
            if (cx >= rc.left && cx < rc.right && cy >= rc.top && cy < rc.bottom) return i;
        }
        return -1;
    }
    const int rowH = m_m.grid ? m_m.cellH : m_m.rowH;
    if (cy < m_m.pad || cx < m_m.pad) return -1;
    const int row = (cy - m_m.pad) / rowH;
    const int cw = std::max(1, (int)RcW(m_items[0]->rc));
    const int col = m_m.grid ? (cx - m_m.pad) / cw : 0;
    if (col >= m_cols) return -1;
    const int idx = row * m_cols + col;
    if (idx < 0 || idx >= (int)m_items.size()) return -1;
    const RECT& rc = m_items[idx]->rc;
    return (cx >= rc.left && cx < rc.right && cy >= rc.top && cy < rc.bottom) ? idx : -1;
}

RECT Frame::LabelRect(int index) const {
    if (index < 0 || index >= (int)m_items.size()) return RECT{};
    const Item& it = *m_items[index];
    const auto P = [this](int v) { return Px(v, m_dpi); };
    const RECT vr = ViewRect();
    const int x = vr.left + it.rc.left, y = vr.top + it.rc.top - m_scroll, w = RcW(it.rc), h = RcH(it.rc), icon = m_m.icon;
    // Where RenderItem draws the name (its mask goes at tx - 1, ty - 1) ...
    int tx, ty, right, bottom;
    if (!m_m.horizontal) {
        const int lw = w - P(8);
        tx = x + (w - lw) / 2;
        ty = y + m_m.iconTop + icon + m_m.gap;
        right = tx + lw;
        bottom = ty + m_m.lines * m_m.lineH;
    } else {
        const int ix = x + P(6);
        tx = ix + icon + P(6);
        ty = y + (h - m_m.lineH) / 2;
        right = x + w - P(6);
        if (m_s.view == ViewMode::Tiles) {
            tx = ix + icon + P(8);
            const int lines = 1 + (it.sub[0].Empty() ? 0 : 1) + (it.sub[1].Empty() ? 0 : 1);
            ty = y + (h - lines * m_m.lineH) / 2;
        } else if (m_s.view == ViewMode::Details) {
            int cx[5];
            DetailsColumns(x, x + w, cx);
            right = cx[1] - P(6);
        }
        bottom = ty + m_m.lineH;
    }
    RECT r{tx, ty, std::max(tx, right), bottom};
    // ... and only where there is text: the inked part of its mask (a short name under a wide cell).
    const Mask& m = it.label;
    if (!m.Empty() && m.a.size() >= (size_t)m.w * m.h) {
        int x0 = m.w, x1 = -1, y0 = m.h, y1 = -1;
        for (int my = 0; my < m.h; ++my) {
            const uint8_t* row = &m.a[(size_t)my * m.w];
            for (int mx = 0; mx < m.w; ++mx)
                if (row[mx] > 24) {
                    x0 = std::min(x0, mx);
                    x1 = std::max(x1, mx);
                    y0 = std::min(y0, my);
                    y1 = std::max(y1, my);
                }
        }
        if (x1 >= x0) r = RECT{tx - 1 + x0, ty - 1 + y0, tx + x1, ty + y1};
    }
    InflateRect(&r, P(3), P(2));   // (a click right at the edge of a letter counts)
    return r;
}

void Frame::CancelClickRename() {
    m_clickRenameKey.clear();
    if (m_hwnd) KillTimer(m_hwnd, TmrSlowRename);
}

Frame::Hit Frame::HitTest(POINT pt) const {
    Hit h;
    const int W = RcW(m_wr), H = RcH(m_wr);
    if (pt.x < 0 || pt.y < 0 || pt.x >= W || pt.y >= H) return h;
    const auto P = [this](int v) { return Px(v, m_dpi); };

    if (!App::Get().Global().locked) {
        const int e = m_m.edge, k = P(14);
        bool L = pt.x < e, R = pt.x >= W - e, T = pt.y < P(4), B = pt.y >= H - e;
        if (IsCollapsedNow()) {
            T = B = false;
        } else {
            if ((L || R) && !T && !B) { if (pt.y < k) T = true; else if (pt.y >= H - k) B = true; }
            else if ((T || B) && !L && !R) { if (pt.x < k) L = true; else if (pt.x >= W - k) R = true; }
        }
        int edge = 0;
        if (T && L) edge = WMSZ_TOPLEFT;
        else if (T && R) edge = WMSZ_TOPRIGHT;
        else if (B && L) edge = WMSZ_BOTTOMLEFT;
        else if (B && R) edge = WMSZ_BOTTOMRIGHT;
        else if (L) edge = WMSZ_LEFT;
        else if (R) edge = WMSZ_RIGHT;
        else if (T) edge = WMSZ_TOP;
        else if (B) edge = WMSZ_BOTTOM;
        if (edge) { h.kind = HitKind::Resize; h.edge = edge; return h; }
    }

    if (m_m.titleH <= 0 && pt.y < P(10) && !App::Get().Global().locked) {
        h.kind = HitKind::Title;   // no title bar: the top strip (grip) moves the frame
        return h;
    }
    if (pt.y < m_m.titleH) {
        auto in = [&](HitKind k) { const RECT r = ButtonRect(k); return PtInRect(&r, pt) != FALSE; };
        if (!m_history.empty() && in(HitKind::BtnBack)) { h.kind = HitKind::BtnBack; return h; }
        if (NoteButtonShown() && in(HitKind::BtnNote)) { h.kind = HitKind::BtnNote; return h; }
        if (m_mouseInside || m_menuOpen) {
            if (in(HitKind::BtnClose)) { h.kind = HitKind::BtnClose; return h; }
            if (in(HitKind::BtnCollapse)) { h.kind = HitKind::BtnCollapse; return h; }
            if (in(HitKind::BtnMenu)) { h.kind = HitKind::BtnMenu; return h; }
            if (in(HitKind::BtnPanel)) { h.kind = HitKind::BtnPanel; return h; }
        }
        h.kind = HitKind::Title;
        return h;
    }
    if (IsCollapsedNow()) return h;
    if (m_m.tabsH > 0 && pt.y < BandH()) {   // the tab strip; its free part moves the frame, like the title bar
        if (TitleShown()) {
            const TabStrip ts = LayoutTabStrip();
            if (PtInRect(&ts.more, pt)) { h.kind = HitKind::TabMore; return h; }
            if (PtInRect(&ts.add, pt)) { h.kind = HitKind::TabAdd; return h; }
            for (size_t i = 0; i < ts.slots.size(); ++i) {
                if (!PtInRect(&ts.slots[i].rc, pt)) continue;
                const RECT x = TabCloseRect(ts.slots[i].rc);
                h.kind = TabCloseFits(ts.slots[i].rc) && PtInRect(&x, pt) ? HitKind::TabClose : HitKind::Tab;
                h.index = (int)i;
                return h;
            }
        }
        h.kind = HitKind::Title;
        return h;
    }
    if (m_noteH > 0) {   // the frame's note: a click edits it
        const RECT nr = NoteRect();
        if (PtInRect(&nr, pt)) { h.kind = HitKind::Note; return h; }
    }

    if (m_state == State::Normal && m_m.headerH > 0) {
        const RECT hr = HeaderRect();
        if (PtInRect(&hr, pt)) {
            int x[5];
            DetailsColumns(hr.left + m_m.pad, hr.right - m_m.pad, x);
            for (int i = 0; i < 4; ++i)
                if (x[i + 1] - x[i] > 0 && pt.x >= x[i] && pt.x < x[i + 1]) { h.kind = HitKind::Header; h.index = i; return h; }
            h.kind = HitKind::Empty;
            return h;
        }
    }
    if (m_state == State::NeedsFolder || m_state == State::Missing) {
        for (size_t i = 0; i < m_actions.size(); ++i)
            if (PtInRect(&m_actions[i].rc, pt)) { h.kind = HitKind::Action; h.index = (int)i; return h; }
        h.kind = HitKind::Empty;
        return h;
    }
    RECT track, thumb;
    if (ScrollbarRects(track, thumb)) {
        RECT zone = track;
        zone.left -= P(6);
        if (PtInRect(&zone, pt)) {
            h.kind = (pt.y >= thumb.top && pt.y < thumb.bottom) ? HitKind::ScrollThumb : HitKind::ScrollTrack;
            return h;
        }
    }
    const int idx = ItemAt(pt);
    if (idx >= 0) { h.kind = HitKind::Item; h.index = idx; return h; }
    h.kind = HitKind::Empty;
    return h;
}

void Frame::UpdateHot(const Hit& h) {
    if (h == m_hot) return;
    HideTip();
    m_hot = h;
    if (h.kind == HitKind::Item) SetTimer(m_hwnd, TmrTip, 650, nullptr);
    else if (h.kind == HitKind::Title || h.kind == HitKind::Tab) SetTimer(m_hwnd, TmrTip, 900, nullptr);
    else if (h.kind == HitKind::BtnPanel || h.kind == HitKind::Note || h.kind == HitKind::TabAdd || h.kind == HitKind::TabMore ||
             h.kind == HitKind::TabClose)
        SetTimer(m_hwnd, TmrTip, 700, nullptr);
    else if (h.kind == HitKind::BtnNote) {   // pointed at: the note shows in its card (or what the button does)
        if (!m_s.note.empty() && App::Get().Global().noteHover) SetTimer(m_hwnd, TmrNoteHover, 250, nullptr);
        else SetTimer(m_hwnd, TmrTip, 600, nullptr);
    }
    if (h.kind != HitKind::BtnNote) KillTimer(m_hwnd, TmrNoteHover);
    Invalidate();
}

void Frame::ActivateWindow() {
    // Clicks don't activate frames (WM_MOUSEACTIVATE); take focus explicitly so keyboard works,
    // while WM_WINDOWPOSCHANGING keeps the frame at desktop level in the z-order.
    if (GetForegroundWindow() != m_hwnd) SetForegroundWindow(m_hwnd);
    if (GetFocus() != m_hwnd) SetFocus(m_hwnd);
}

void Frame::CancelMode() {
    const Mode mode = m_mode;
    m_mode = Mode::None;
    m_dragTabId = 0;
    m_pressTabId = 0;
    if (m_hwnd) KillTimer(m_hwnd, TmrAutoScroll);
    ClearMergeTarget();
    if (mode == Mode::Moving || mode == Mode::Resizing) {
        App::Get().OnFrameGeometryChanged(this);
        App::Get().SaveSoon();
    }
    if (mode == Mode::TabDrag) App::Get().SaveSoon();
    Invalidate();
}

void Frame::OnMouseMove(POINT pt) {
    if (!m_tracking) {
        TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
        m_tracking = TrackMouseEvent(&tme) != FALSE;
    }
    if (!m_mouseInside) {
        m_mouseInside = true;
        KillTimer(m_hwnd, TmrPeekClose);
        if (m_s.collapsed && !m_peek && App::Get().Global().hoverExpand) SetTimer(m_hwnd, TmrPeekOpen, 350, nullptr);
        m_titleMaskW = -1;   // title area changes when the buttons appear
        UpdateGlow();
        UpdateIdle();
        Invalidate();
    }
    POINT sp = pt;
    ClientToScreen(m_hwnd, &sp);
    const int dx = sp.x - m_downScreen.x, dy = sp.y - m_downScreen.y;
    const bool beyondDrag = std::abs(dx) > GetSystemMetrics(SM_CXDRAG) || std::abs(dy) > GetSystemMetrics(SM_CYDRAG);

    switch (m_mode) {
    case Mode::PendingMove:
        if (!beyondDrag) break;
        m_mode = Mode::Moving;
        notecard::Hide(m_s.id, false);   // (its note card does not travel along)
        [[fallthrough]];
    case Mode::Moving: {
        UpdateMergeTarget(sp);   // dropped onto another frame, it becomes a tab there
        RECT r{m_downRect.left + dx, m_downRect.top + dy, 0, 0};
        r.right = r.left + RcW(m_wr);
        r.bottom = r.top + RcH(m_wr);
        Snap(r, true, 0);
        if (r.left != m_wr.left || r.top != m_wr.top) {
            OffsetRect(&m_s.rect, r.left - m_s.rect.left, r.top - m_s.rect.top);
            m_wr = TargetWindowRect();
            SetWindowPos(m_hwnd, nullptr, m_wr.left, m_wr.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        break;
    }
    case Mode::PendingTabDrag:
        if (!beyondDrag) break;
        m_mode = Mode::TabDrag;
        [[fallthrough]];
    case Mode::TabDrag:
        DragTab(pt);
        break;
    case Mode::Resizing: {
        RECT r = m_downRect;
        const int e = m_resizeEdge;
        const int minW = Px(140, m_dpi), minH = BandH() + m_noteH + m_m.headerH + Px(48, m_dpi);
        if (e == WMSZ_LEFT || e == WMSZ_TOPLEFT || e == WMSZ_BOTTOMLEFT) r.left = std::min(r.left + dx, r.right - minW);
        if (e == WMSZ_RIGHT || e == WMSZ_TOPRIGHT || e == WMSZ_BOTTOMRIGHT) r.right = std::max(r.right + dx, r.left + minW);
        if (e == WMSZ_TOP || e == WMSZ_TOPLEFT || e == WMSZ_TOPRIGHT) r.top = std::min(r.top + dy, r.bottom - minH);
        if (e == WMSZ_BOTTOM || e == WMSZ_BOTTOMLEFT || e == WMSZ_BOTTOMRIGHT) r.bottom = std::max(r.bottom + dy, r.top + minH);
        Snap(r, false, e);
        if (RcW(r) < minW || RcH(r) < minH) break;
        if (!EqualRect(&r, &m_s.rect)) {
            m_s.rect = r;
            ApplyGeometry();
        }
        break;
    }
    case Mode::PendingItem:
    case Mode::PendingRItem:
        if (beyondDrag) {
            const bool right = m_mode == Mode::PendingRItem;
            m_mode = Mode::None;
            if (GetCapture() == m_hwnd) ReleaseCapture();
            BeginItemDrag(right);
        }
        break;
    case Mode::PendingMarquee:
        if (!beyondDrag) break;
        m_mode = Mode::Marquee;
        m_marqueeBase.assign(m_items.size(), 0);
        for (size_t i = 0; i < m_items.size(); ++i) m_marqueeBase[i] = m_items[i]->selected ? 1 : 0;
        SetTimer(m_hwnd, TmrAutoScroll, 30, nullptr);
        [[fallthrough]];
    case Mode::Marquee:
        UpdateMarquee(pt);
        break;
    case Mode::ScrollDrag: {
        RECT track, thumb;
        if (ScrollbarRects(track, thumb)) {
            const int range = RcH(track) - RcH(thumb);
            if (range > 0) ScrollTo(m_downScroll + (int)((int64_t)(pt.y - m_downPt.y) * MaxScroll() / range), false);
        }
        break;
    }
    case Mode::Button: {
        const Hit h = HitTest(pt);
        const Hit want = (h == m_press) ? m_press : Hit{};
        if (want != m_hot) { m_hot = want; Invalidate(); }
        break;
    }
    case Mode::None:
        UpdateHot(HitTest(pt));
        break;
    }
}

void Frame::OnLButtonDown(POINT pt, WPARAM keys) {
    m_noteWasOpen = notecard::Editing(m_s.id);   // (taking the focus closes the card: a click on its button only closes it)
    // (the first click into a frame, and the click that ends a rename, never start one)
    const bool wasInUse = m_active && !m_renameEdit;
    CancelClickRename();
    ActivateWindow();
    App::Get().RaiseAmongFrames(m_hwnd);
    HideTip();
    if (m_renameEdit) EndRename(true);
    const Hit h = HitTest(pt);
    m_downPt = pt;
    m_downScreen = pt;   // where the button went down (from the message, not the current cursor)
    ClientToScreen(m_hwnd, &m_downScreen);
    m_downScroll = m_scroll;
    m_press = h;
    m_hot = h;
    m_pressTabId = 0;
    const bool ctrl = (keys & MK_CONTROL) != 0, shift = (keys & MK_SHIFT) != 0;
    switch (h.kind) {
    case HitKind::Resize:
        m_mode = Mode::Resizing;
        m_resizeEdge = h.edge;
        m_downRect = m_s.rect;
        break;
    case HitKind::Title:
        if (App::Get().Global().locked) { m_mode = Mode::None; return; }
        m_mode = Mode::PendingMove;
        m_downRect = m_wr;
        break;
    case HitKind::Tab: {
        // Like a browser's tabs: a click shows the tab; dragging it moves it along the strip, or out of the frame (a
        // frame of its own). The frame moves with its title bar (or the free part of the strip).
        const std::vector<TabSlot> slots = TabSlots();
        if (h.index < 0 || h.index >= (int)slots.size()) { m_mode = Mode::None; return; }
        m_pressTabId = slots[h.index].id;
        if (App::Get().Global().locked) {
            m_mode = Mode::Button;   // locked frames still switch tabs
        } else {
            m_mode = Mode::PendingTabDrag;
            m_dragTabId = m_pressTabId;
            m_dragTabGrabX = pt.x - slots[h.index].rc.left;
            m_dragTabX = pt.x;
        }
        Invalidate();
        break;
    }
    case HitKind::BtnBack:
    case HitKind::BtnCollapse:
    case HitKind::BtnMenu:
    case HitKind::BtnPanel:
    case HitKind::Note:
    case HitKind::BtnNote:
    case HitKind::BtnClose:
    case HitKind::Action:
    case HitKind::Header:
    case HitKind::TabClose:
    case HitKind::TabAdd:
    case HitKind::TabMore:
        m_mode = Mode::Button;
        Invalidate();
        break;
    case HitKind::ScrollThumb:
        m_mode = Mode::ScrollDrag;
        Invalidate();
        break;
    case HitKind::ScrollTrack: {
        RECT track, thumb;
        if (ScrollbarRects(track, thumb)) {
            const int page = std::max(m_m.rowH, RcH(ViewRect()) - m_m.cellH / 2);
            ScrollTo(m_scrollTarget + (pt.y < thumb.top ? -page : page), true);
        }
        m_mode = Mode::None;
        return;
    }
    case HitKind::Item: {
        const int i = h.index;
        Item& it = *m_items[i];
        m_deferSelect = false;
        // Its name clicked again, the only selected item: renamed when the button comes up and no double-click follows.
        if (!ctrl && !shift && wasInUse && App::Get().Global().clickToRename && it.selected && m_focus == i && SelectionCount() == 1 &&
            (it.attrs & SFGAO_CANRENAME)) {
            const RECT lr = LabelRect(i);
            if (PtInRect(&lr, pt)) m_clickRenameKey = it.key;
        }
        if (ctrl) {
            it.selected = !it.selected;
            m_anchor = i;
        } else if (shift && m_anchor >= 0) {
            SelectRange(m_anchor, i, false);
        } else if (it.selected) {
            m_deferSelect = true;     // keep a multi-selection intact so it can be dragged
            m_anchor = i;
        } else {
            SelectOnly(i);
        }
        m_focus = i;
        m_pressedItem = i;
        m_mode = Mode::PendingItem;
        Invalidate();
        break;
    }
    case HitKind::Empty:
        if (!ctrl && !shift) SelectAll(false);
        m_marqueeToggle = ctrl;
        m_mode = Mode::PendingMarquee;
        Invalidate();
        break;
    default:
        m_mode = Mode::None;
        return;
    }
    SetCapture(m_hwnd);
}

void Frame::OnLButtonUp(POINT pt) {
    const Mode mode = m_mode;
    m_mode = Mode::None;
    const int pressedTab = m_pressTabId, mergeId = m_mergeTargetId;
    m_pressTabId = 0;
    m_dragTabId = 0;
    if (GetCapture() == m_hwnd) ReleaseCapture();
    KillTimer(m_hwnd, TmrAutoScroll);
    App& app = App::Get();
    switch (mode) {
    case Mode::Moving:
        ClearMergeTarget();
        if (mergeId) {   // dropped onto another frame: it becomes a tab there
            if (Frame* target = app.FindFrame(mergeId)) {
                app.MergeInto(this, target);
                return;
            }
        }
        app.OnFrameGeometryChanged(this);
        app.SaveSoon();
        app.RequestIconSync();
        break;
    case Mode::Resizing:
        app.OnFrameGeometryChanged(this);
        app.SaveSoon();
        app.RequestIconSync();
        break;
    case Mode::PendingMove:
    case Mode::PendingTabDrag:
        if (pressedTab && pressedTab != m_s.id) {   // a click on a tab shows it (this window is hidden then)
            app.SwitchTab(app.FindFrame(pressedTab));
            return;
        }
        break;
    case Mode::TabDrag:
        app.SaveSoon();
        break;
    case Mode::PendingItem:
        if (m_deferSelect && m_pressedItem >= 0 && m_pressedItem < (int)m_items.size()) SelectOnly(m_pressedItem);
        if (!m_clickRenameKey.empty()) {   // (released on the name it was pressed on: renamed unless a double-click follows)
            const int i = ItemAt(pt);
            const RECT lr = LabelRect(i);
            if (i >= 0 && i == m_pressedItem && m_items[i]->key == m_clickRenameKey && PtInRect(&lr, pt))
                SetTimer(m_hwnd, TmrSlowRename, GetDoubleClickTime(), nullptr);
            else
                m_clickRenameKey.clear();
        }
        break;
    case Mode::Button: {
        const Hit h = HitTest(pt);
        const Hit pressed = m_press;
        m_press = Hit{};
        if (pressed.kind == HitKind::Tab) {   // locked frames: a click still shows the tab
            if (h == pressed && pressedTab && pressedTab != m_s.id) {
                app.SwitchTab(app.FindFrame(pressedTab));
                return;
            }
            break;
        }
        if (h == pressed) HandleButton(pressed);
        break;
    }
    default:
        break;
    }
    m_deferSelect = false;
    if (m_hwnd) {
        m_hot = HitTest(pt);
        Invalidate();
    }
}

void Frame::OnLButtonDblClk(POINT pt, WPARAM keys) {
    CancelClickRename();   // (it was a double-click: it opens)
    const Hit h = HitTest(pt);
    m_mode = Mode::None;
    if (h.kind == HitKind::Title) {
        ToggleCollapse();
    } else if (h.kind == HitKind::Item) {
        SelectOnly(h.index);
        OpenItem(h.index);
    } else if (h.kind == HitKind::Empty && m_state == State::Normal) {
        // A plain double-click on empty space opens the folder this frame shows in Explorer - not on the column
        // header of the details view, and not with Ctrl or Shift (those add to the selection).
        const RECT header = HeaderRect();
        const bool onHeader = m_m.headerH > 0 && PtInRect(&header, pt);
        if (!onHeader && !(keys & (MK_CONTROL | MK_SHIFT)) && OpensFolderOnDoubleClick()) {
            SelectAll(false);
            OpenShownFolder();
        }
    }
}

bool Frame::OpensFolderOnDoubleClick() const {
    if (!m_cur || !App::Get().Global().openOnDoubleClick) return false;
    // A desktop item frame that keeps its files on the desktop shows a part of the Desktop folder: opening that
    // would open the whole Desktop folder. (Its subfolders, browsed inside the frame, are fine.)
    return !(KeepsFilesOnDesktop() && IsItemsView());
}

void Frame::OpenShownFolder() {
    if (m_cur) shell::OpenFolderWindow(m_cur.get());   // (from a thread of its own: a sleeping disk never stalls the frame)
}

void Frame::OnRButtonDown(POINT pt) {
    CancelClickRename();
    ActivateWindow();
    App::Get().RaiseAmongFrames(m_hwnd);
    HideTip();
    if (m_renameEdit) EndRename(true);
    const Hit h = HitTest(pt);
    m_press = h;
    if (h.kind == HitKind::Item) {
        if (!m_items[h.index]->selected) SelectOnly(h.index);
        m_focus = h.index;
        m_pressedItem = h.index;
        m_mode = Mode::PendingRItem;
        m_downPt = pt;
        m_downScreen = pt;
        ClientToScreen(m_hwnd, &m_downScreen);
        SetCapture(m_hwnd);
    } else if (h.kind == HitKind::Empty) {
        SelectAll(false);
    }
    Invalidate();
}

void Frame::OnRButtonUp(POINT pt) {
    const Mode mode = m_mode;
    m_mode = Mode::None;
    if (GetCapture() == m_hwnd) ReleaseCapture();
    POINT sp = pt;
    ClientToScreen(m_hwnd, &sp);
    const Hit h = HitTest(pt);
    if (h.kind == HitKind::Tab) {   // the menu of that tab (shown first)
        const std::vector<TabSlot> slots = TabSlots();
        Frame* tab = (h.index >= 0 && h.index < (int)slots.size()) ? slots[h.index].frame : this;
        if (tab != this) {
            App::Get().SwitchTab(tab);
            tab->ShowContextMenu(sp, false);
            return;
        }
        ShowContextMenu(sp, false);
        return;
    }
    if (mode == Mode::PendingRItem || h.kind == HitKind::Item) ShowContextMenu(sp, true);
    else if (h.kind != HitKind::None && h.kind != HitKind::Resize) ShowContextMenu(sp, false);
}

void Frame::OnMouseWheel(int delta, WPARAM keys, POINT screenPt) {
    if (IsTabbed() && App::Get().Global().wheelTabs && !(keys & MK_CONTROL)) {   // over the title bar or the tabs: through the tabs
        POINT pt = screenPt;
        ScreenToClient(m_hwnd, &pt);
        if (pt.y >= 0 && pt.y < (IsCollapsedNow() ? m_m.titleH : BandH()) && TitleShown()) {
            HideTip();
            m_wheelAccum += delta;
            const int steps = m_wheelAccum / WHEEL_DELTA;
            m_wheelAccum -= steps * WHEEL_DELTA;
            if (steps) App::Get().SwitchTabBy(this, -steps);   // wheel up = previous tab
            return;
        }
    }
    if (IsCollapsedNow()) return;
    if (keys & MK_CONTROL) {   // Ctrl+wheel zooms, one step per notch (high-resolution wheels accumulate)
        HideTip();
        m_zoomAccum += delta;
        const int steps = m_zoomAccum / WHEEL_DELTA;
        m_zoomAccum -= steps * WHEEL_DELTA;
        if (steps) Zoom(steps);
        return;
    }
    if (MaxScroll() <= 0) return;
    HideTip();
    UINT lines = 3;
    SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
    if (lines == WHEEL_PAGESCROLL) lines = 6;
    lines = std::max(1u, std::min(lines, 10u));
    const int step = m_m.grid ? (m_m.horizontal ? m_m.cellH * (int)lines : m_m.cellH * std::max(1, (int)lines / 2))
                              : m_m.rowH * (int)lines;
    ScrollTo(m_scrollTarget - (int)((int64_t)delta * step / WHEEL_DELTA), true);
}

void Frame::OnKeyDown(WPARAM vk) {
    CancelClickRename();   // (a key after the click: the keyboard decides)
    const bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
    if (TypeFilterActive() && !ctrl) {   // typing a filter: Backspace takes a letter back, Esc clears it
        if (vk == VK_BACK) { SetTypeFilter(m_filterText.substr(0, m_filterText.size() - 1)); return; }
        if (vk == VK_ESCAPE) { SetTypeFilter(std::wstring()); return; }
    }
    switch (vk) {
    case VK_RETURN: OpenSelection(); return;
    case VK_BACK: GoBack(); return;
    case VK_F5: Refresh(); return;
    case VK_F2: {   // the selected item - or, with nothing selected, the frame itself
        const auto sel = SelectedIndices();
        if (sel.size() == 1) BeginRename(sel[0]);
        else if (sel.empty()) BeginTitleRename();
        return;
    }
    case VK_DELETE: InvokeOnSelection("delete"); return;
    case VK_ESCAPE:
        if (App::Get().Peeking() && SelectedIndices().empty()) { App::Get().EndPeek(); return; }   // Esc ends Peek
        SelectAll(false);
        return;
    case VK_TAB: if (ctrl && IsTabbed()) App::Get().SwitchTabBy(this, shift ? -1 : 1); return;   // Ctrl+(Shift+)Tab
    case VK_PRIOR: case VK_NEXT:
        if (ctrl && IsTabbed()) { App::Get().SwitchTabBy(this, vk == VK_PRIOR ? -1 : 1); return; }
        break;
    case VK_APPS: return;   // WM_CONTEXTMENU follows
    case 'A': if (ctrl) SelectAll(true); return;
    case 'C': if (ctrl) InvokeOnSelection("copy"); return;
    case 'X': if (ctrl) InvokeOnSelection("cut"); return;
    case 'V': if (ctrl) InvokeOnBackground("paste"); return;
    case 'N': if (ctrl && shift) InvokeOnBackground("NewFolder"); return;   // a new folder, its name typed (as in Explorer)
    case VK_OEM_PLUS: case VK_ADD: if (ctrl) Zoom(1); return;
    case VK_OEM_MINUS: case VK_SUBTRACT: if (ctrl) Zoom(-1); return;
    case '0': case VK_NUMPAD0:
        if (ctrl && m_s.iconSize != 0) { m_s.iconSize = 0; OnViewChanged(); }
        return;
    default: break;
    }
    const int n = (int)m_items.size();
    if (!n || IsCollapsedNow()) return;
    const int cur = (m_focus >= 0 && m_focus < n) ? m_focus : -1;
    const int perPage = std::max(1, RcH(ViewRect()) / (m_m.grid ? m_m.cellH : m_m.rowH)) * m_cols;
    int next = cur;
    if (!m_groups.empty() && cur >= 0 && (vk == VK_UP || vk == VK_DOWN || vk == VK_PRIOR || vk == VK_NEXT)) {
        next = NavigateGrouped(cur, (UINT)vk);
        vk = 0;   // (done)
    }
    switch (vk) {
    case 0: break;
    case VK_LEFT: next = cur < 0 ? 0 : (m_cols > 1 ? cur - 1 : cur); break;
    case VK_RIGHT: next = cur < 0 ? 0 : (m_cols > 1 ? cur + 1 : cur); break;
    case VK_UP: next = cur < 0 ? 0 : cur - m_cols; break;
    case VK_DOWN: next = cur < 0 ? 0 : cur + m_cols; break;
    case VK_HOME: next = 0; break;
    case VK_END: next = n - 1; break;
    case VK_PRIOR: next = cur < 0 ? 0 : cur - perPage; break;
    case VK_NEXT: next = cur < 0 ? 0 : cur + perPage; break;
    default: return;
    }
    next = Clamp(next, 0, n - 1);
    if (shift) {
        if (m_anchor < 0) m_anchor = cur < 0 ? next : cur;
        SelectRange(m_anchor, next, ctrl);
    } else {
        SelectOnly(next);
    }
    m_focus = next;
    EnsureVisible(next);
    Invalidate();
}

void Frame::OnChar(wchar_t ch) {
    // (Enter, Esc, Backspace and Ctrl+letters arrive as control characters: handled by OnKeyDown.)
    if (ch < 32 || ch == 127 || m_renameEdit || m_state != State::Normal || IsCollapsedNow()) return;
    if (GetKeyState(VK_CONTROL) < 0 || GetKeyState(VK_MENU) < 0) return;
    if (App::Get().Global().typeToFilter) {
        if (ch == L' ' && m_filterText.empty()) return;
        SetTypeFilter(m_filterText + ch);
        return;
    }
    const ULONGLONG now = GetTickCount64();
    if (now - m_typedAt > kTypeResetMs) m_typed.clear();   // a pause starts a new name
    m_typedAt = now;
    if (ch == L' ' && m_typed.empty()) return;             // (a space on its own is not a name)
    m_typed += ch;
    JumpToTyped();
}

void Frame::JumpToTyped() {
    const int n = (int)m_items.size();
    if (!n || m_typed.empty()) return;
    // The same letter again and again goes from one item that starts with it to the next, as in Explorer.
    bool repeat = m_typed.size() > 1;
    for (size_t i = 1; repeat && i < m_typed.size(); ++i)
        repeat = CompareStringOrdinal(&m_typed[i], 1, &m_typed[0], 1, TRUE) == CSTR_EQUAL;
    const std::wstring prefix = repeat ? m_typed.substr(0, 1) : m_typed;
    auto startsWith = [&](const std::wstring& name) {
        return name.size() >= prefix.size() &&
               CompareStringOrdinal(name.c_str(), (int)prefix.size(), prefix.c_str(), (int)prefix.size(), TRUE) == CSTR_EQUAL;
    };
    const int cur = (m_focus >= 0 && m_focus < n) ? m_focus : -1;
    // A new letter looks after the current item; more letters of the same name may stay on it.
    const int start = (m_typed.size() == 1 || repeat) ? cur + 1 : std::max(cur, 0);
    for (int k = 0; k < n; ++k) {
        const int i = ((start < 0 ? 0 : start) + k) % n;
        if (!startsWith(m_items[i]->name)) continue;
        SelectOnly(i);
        m_focus = m_anchor = i;
        EnsureVisible(i);
        Invalidate();
        return;
    }
}

void Frame::SetTypeFilter(const std::wstring& text) {
    if (text == m_filterText) return;
    m_filterText = text;
    ApplyTypeFilter();
    // The first item that matches is selected: Enter opens it.
    m_focus = m_anchor = -1;
    if (TypeFilterActive() && !m_items.empty()) {
        SelectOnly(0);
        m_focus = m_anchor = 0;
    }
    m_scroll = m_scrollTarget = 0;
    Layout();
    Invalidate();
}

void Frame::ApplyTypeFilter() {
    // Everything back first, then the items whose name does not contain the text go aside.
    for (auto& it : m_typeHidden) m_items.push_back(std::move(it));
    m_typeHidden.clear();
    if (TypeFilterActive()) {
        std::vector<std::unique_ptr<Item>> shown;
        for (auto& it : m_items) {
            const bool match = FindStringOrdinal(FIND_FROMSTART, it->name.c_str(), (int)it->name.size(), m_filterText.c_str(),
                                                 (int)m_filterText.size(), TRUE) >= 0;
            if (!match) it->selected = false;
            (match ? shown : m_typeHidden).push_back(std::move(it));
        }
        m_items = std::move(shown);
    }
    SortItems();   // (also the map of item ids)
}

void Frame::OnTimer(UINT_PTR id) {
    switch (id) {
    case TmrRefresh:
        // (not while an item's name is typed: a new listing would lose the item being renamed and move the others
        // under the box - the timer keeps coming until the rename is over)
        if (m_renameEdit && !m_renameTitle && !m_renameNote) break;
        KillTimer(m_hwnd, TmrRefresh);
        Refresh();
        break;
    case TmrScroll: {
        const int d = m_scrollTarget - m_scroll;
        if (std::abs(d) <= 1) {
            m_scroll = m_scrollTarget;
            KillTimer(m_hwnd, TmrScroll);
        } else {
            int step = (int)std::lround(d * 0.35);
            if (step == 0) step = d > 0 ? 1 : -1;
            m_scroll += step;
        }
        Invalidate();
        break;
    }
    case TmrPeekOpen:
        KillTimer(m_hwnd, TmrPeekOpen);
        if (m_s.collapsed && !m_peek && CursorInside(m_wr)) SetPeek(true);
        break;
    case TmrPeekClose:
        if (!m_peek) { KillTimer(m_hwnd, TmrPeekClose); break; }
        if (m_menuOpen || m_dragOver || m_mode != Mode::None || m_renameEdit || !IsWindowEnabled(m_hwnd) || CursorInside(m_wr)) break;
        KillTimer(m_hwnd, TmrPeekClose);
        SetPeek(false);
        break;
    case TmrTip:
        KillTimer(m_hwnd, TmrTip);
        if (m_hot.kind == HitKind::Item && m_hot.index >= 0 && m_hot.index < (int)m_items.size()) RequestInfoTip(m_hot.index);
        else if (m_hot.kind == HitKind::Tab) {
            const std::vector<TabSlot> slots = TabSlots();
            if (m_hot.index >= 0 && m_hot.index < (int)slots.size())
                ShowTip(slots[m_hot.index].frame->TipText() +
                        (slots[m_hot.index].active ? L"\nDrag the tab to move it, or out of the frame to make it a frame of its own."
                                                   : L"\nClick to show this tab. Drag it to move it, or out of the frame."));
        } else if (m_hot.kind == HitKind::TabClose) {
            ShowTip(L"Remove this tab");
        } else if (m_hot.kind == HitKind::TabAdd) {
            ShowTip(L"New tab");
        } else if (m_hot.kind == HitKind::TabMore) {
            ShowTip(L"All tabs");
        } else if (m_hot.kind == HitKind::Title && IsItemsView()) {
            ShowTip(TipText() + L"\nDrag icons here from the desktop, or drag them out to put them back.");
        } else if (m_hot.kind == HitKind::Title && !m_curPath.empty()) {
            ShowTip(TipText());
        } else if (m_hot.kind == HitKind::BtnPanel) {
            ShowTip(L"This frame: its folders, layout and sort - and its settings");
        } else if (m_hot.kind == HitKind::Note) {
            ShowTip(m_s.note + L"\n\nClick to edit the note");
        } else if (m_hot.kind == HitKind::BtnNote) {
            ShowTip(m_s.note.empty() ? std::wstring(L"Add a note to this frame") : m_s.note + L"\n\nClick to edit the note");
        }
        break;
    case TmrNoteHover:
        KillTimer(m_hwnd, TmrNoteHover);
        if (m_hot.kind == HitKind::BtnNote && !m_s.note.empty() && m_mode == Mode::None) ShowNote(false);
        break;
    case TmrAnim:
        OnAnimTick();
        break;
    case TmrIdle:
        UpdateIdle();
        break;
    case TmrPrune:
        KillTimer(m_hwnd, TmrPrune);
        if (IsItemsView()) Refresh();   // the enumeration result forgets items that stayed missing
        break;
    case TmrResort:
        KillTimer(m_hwnd, TmrResort);
        SortItems();
        Layout();
        Invalidate();
        break;
    case TmrSlowRename: {   // no double-click came after the slow click on the selected item's name
        const std::wstring key = m_clickRenameKey;
        CancelClickRename();
        // (still the only selected item, in a frame still in use, with nothing else going on)
        if (key.empty() || !m_active || m_mode != Mode::None || m_menuOpen || m_renameEdit || !App::Get().Global().clickToRename) break;
        const std::vector<int> sel = SelectedIndices();
        if (sel.size() == 1 && m_items[sel[0]]->key == key) BeginRename(sel[0]);
        break;
    }
    case TmrNotifyRetry:   // the registration failed: once more
        KillTimer(m_hwnd, TmrNotifyRetry);
        if (!m_notifyId && m_cur) RegisterShellNotify();
        break;
    case TmrNotifyCheck: {
        KillTimer(m_hwnd, TmrNotifyCheck);
        const ULONGLONG touched = m_touchedAt;
        m_touchedAt = 0;
        // The watch sees a change up to kIntervalMs after it; its notification would have come within about a second
        // of it - nothing since well before: Explorer has lost the registration. Made again - and if that one stays
        // quiet too, the next time only after a longer quiet (no churn in a folder that keeps changing).
        // (no registration at all: its retry is already waiting)
        const ULONGLONG quiet = (folderwatch::kIntervalMs + 1000ULL) << std::min(m_notifyHeals, 4);
        if (touched && m_cur && m_notifyId && m_notifyAt + quiet < touched) {
            ++m_notifyHeals;
            Log(L"frame %d: its folder changed and Windows' change notifications said nothing - registered again", m_s.id);
            RegisterShellNotify();
        }
        break;
    }
    case TmrLoading:
        KillTimer(m_hwnd, TmrLoading);
        if (m_loading) { m_showLoading = true; Invalidate(); }
        break;
    case TmrAutoScroll: {
        if (m_mode != Mode::Marquee) { KillTimer(m_hwnd, TmrAutoScroll); break; }
        POINT pt;
        GetCursorPos(&pt);
        ScreenToClient(m_hwnd, &pt);
        const RECT vr = ViewRect();
        int dy = 0;
        if (pt.y < vr.top) dy = -std::max(Px(4, m_dpi), (int)(vr.top - pt.y) / 2);
        else if (pt.y > vr.bottom) dy = std::max(Px(4, m_dpi), (int)(pt.y - vr.bottom) / 2);
        if (dy) {
            ScrollTo(m_scroll + dy, false);
            UpdateMarquee(pt);
        }
        break;
    }
    default:
        break;
    }
}

void Frame::HandleButton(const Hit& h) {
    switch (h.kind) {
    case HitKind::BtnBack: GoBack(); break;
    case HitKind::BtnCollapse: ToggleCollapse(); break;
    case HitKind::BtnClose: App::Get().CloseFromTitleBar(this); break;   // asks first
    case HitKind::BtnMenu: {
        const RECT b = ButtonRect(HitKind::BtnMenu);
        POINT p{b.left, b.bottom};
        ClientToScreen(m_hwnd, &p);
        ShowContextMenu(p, false);
        break;
    }
    case HitKind::BtnPanel: {   // this frame's settings, in a panel under the button
        const RECT b = ButtonRect(HitKind::BtnPanel);
        POINT p{b.right, b.bottom};
        ClientToScreen(m_hwnd, &p);
        SettingsWindow::ShowPanel(m_s.id, p);
        break;
    }
    case HitKind::Note: ShowNote(true); break;
    case HitKind::BtnNote:
        if (m_noteWasOpen) notecard::Hide(m_s.id);   // (it was open for writing: the click closes it)
        else ShowNote(true);
        break;
    case HitKind::Action:
        if (h.index >= 0 && h.index < (int)m_actions.size()) DoAction(m_actions[h.index].id);
        break;
    case HitKind::TabClose: {   // asks first, as Remove tab in the frame menu does
        const std::vector<TabSlot> slots = TabSlots();
        if (h.index >= 0 && h.index < (int)slots.size()) App::Get().RemoveFrame(slots[h.index].frame, true, m_hwnd);
        break;
    }
    case HitKind::TabAdd: App::Get().NewTab(this); break;
    case HitKind::TabMore: ShowTabList(); break;
    case HitKind::Header: {
        const SortKey k = (SortKey)h.index;
        if (m_s.sort == k) m_s.sortDesc = !m_s.sortDesc;
        else { m_s.sort = k; m_s.sortDesc = (k == SortKey::Date || k == SortKey::Size); }
        OnSortChanged();
        break;
    }
    default:
        break;
    }
}

void Frame::DoAction(int id) {
    switch (id) {
    case ActBrowse: ChangeFolderInteractive(); break;
    case ActDesktop: SetRootFolder(KnownFolderPath(FOLDERID_Desktop)); break;
    case ActDocuments: SetRootFolder(KnownFolderPath(FOLDERID_Documents)); break;
    case ActDownloads: SetRootFolder(KnownFolderPath(FOLDERID_Downloads)); break;
    case ActPictures: SetRootFolder(KnownFolderPath(FOLDERID_Pictures)); break;
    case ActRetry:
        // A frame's own folder that is gone (deleted in Explorer) is made again - empty.
        if (HasOwnFolder() && !m_s.folder.empty() && !fileops::FolderExists(m_s.folder))
            SHCreateDirectoryExW(nullptr, m_s.folder.c_str(), nullptr);
        InitFolder();
        Layout();
        Invalidate();
        break;
    case ActCancel: App::Get().RemoveFrame(this, false); break;   // removal is deferred
    case ActRemove: App::Get().RemoveFrame(this, true); break;
    case ActDesktopItems: MakeDesktopFrame(); break;
    case ActKeepEnclosed: {
        const std::vector<std::wstring> take = m_enclosed;
        MakeDesktopFrame(take);
        break;
    }
    case ActMore: ShowMoreChoices(); break;
    default: break;
    }
}

// The new frame's "…": it becomes a smart frame (Added this week, Recent downloads, Large files, Screenshots).
void Frame::ShowMoreChoices() {
    const auto a = std::find_if(m_actions.begin(), m_actions.end(), [](const Action& x) { return x.id == ActMore; });
    if (a == m_actions.end()) return;
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, L"Smart frames");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    for (int i = 0; i < App::SmartCount; ++i) AppendMenuW(menu, MF_STRING, 1 + i, App::SmartFrameName(i));
    POINT p{(a->rc.left + a->rc.right) / 2, a->rc.bottom + Px(2, m_dpi)};
    ClientToScreen(m_hwnd, &p);
    m_menuOpen = true;
    Invalidate();
    const UINT cmd = App::Get().TrackMenu(menu, TPM_CENTERALIGN | TPM_TOPALIGN, p, m_hwnd);
    m_menuOpen = false;
    DestroyMenu(menu);
    if (!m_hwnd) return;
    Invalidate();
    if (cmd >= 1 && cmd <= (UINT)App::SmartCount) App::Get().MakeSmartFrame(this, (int)cmd - 1);
}

// "⌄" at the end of a strip with more tabs than fit: all the tabs, the one you see checked.
void Frame::ShowTabList() {
    std::vector<int> ids;
    HMENU menu = CreatePopupMenu();
    for (Frame* f : App::Get().GroupMembers(m_s.group)) {
        std::wstring t = f->TabLabel();
        for (size_t i = t.find(L'&'); i != std::wstring::npos; i = t.find(L'&', i + 2)) t.insert(i, 1, L'&');   // (no underlines)
        ids.push_back(f->Id());
        AppendMenuW(menu, MF_STRING | (f == this ? MF_CHECKED : 0), ids.size(), t.empty() ? L"(no name)" : t.c_str());
    }
    const RECT b = LayoutTabStrip().more;
    POINT p{b.right, b.bottom + Px(2, m_dpi)};
    ClientToScreen(m_hwnd, &p);
    m_menuOpen = true;
    Invalidate();
    const UINT cmd = App::Get().TrackMenu(menu, TPM_RIGHTALIGN | TPM_TOPALIGN, p, m_hwnd);
    m_menuOpen = false;
    DestroyMenu(menu);
    if (!m_hwnd) return;
    Invalidate();
    if (cmd >= 1 && cmd <= ids.size())
        if (Frame* f = App::Get().FindFrame(ids[cmd - 1])) App::Get().SwitchTab(f);
}

void Frame::OnViewChanged() {
    UpdateMetrics();
    ClearTextCaches();
    ResetIcons();
    Layout();
    EnsureVisible(m_focus);
    Invalidate();
    RequestFolderSizes();   // (Details view)
    App::Get().SaveSoon();
}

void Frame::OnSortChanged() {
    SortItems();
    Layout();
    Invalidate();
    App::Get().SaveSoon();
}

void Frame::OnAppearanceChanged() {
    m_titleMaskW = -1;
    Invalidate();
    App::Get().OnFrameLookChanged(this);   // the tabs of a frame share its look
    App::Get().SaveSoon();
}

void Frame::PickCustomColor() {
    CHOOSECOLORW cc{};
    cc.lStructSize = sizeof(cc);
    cc.hwndOwner = m_hwnd;
    cc.rgbResult = m_s.color;
    cc.lpCustColors = App::Get().CustomColors();
    cc.Flags = CC_FULLOPEN | CC_RGBINIT | CC_ANYCOLOR;
    if (ChooseColorW(&cc)) {
        m_s.color = cc.rgbResult;
        OnAppearanceChanged();
    }
}

// =============================================================================================
// Selection
// =============================================================================================
void Frame::SelectOnly(int index) {
    for (int i = 0; i < (int)m_items.size(); ++i) m_items[i]->selected = (i == index);
    m_anchor = m_focus = index;
    Invalidate();
}

void Frame::SelectAll(bool on) {
    for (auto& it : m_items) it->selected = on;
    Invalidate();
}

void Frame::SelectRange(int a, int b, bool add) {
    if (a > b) std::swap(a, b);
    for (int i = 0; i < (int)m_items.size(); ++i) {
        const bool in = i >= a && i <= b;
        m_items[i]->selected = in || (add && m_items[i]->selected);
    }
    Invalidate();
}

void Frame::UpdateMarquee(POINT pt) {
    const RECT vr = ViewRect();
    const POINT a{m_downPt.x - vr.left, m_downPt.y - vr.top + m_downScroll};
    const POINT b{Clamp((int)pt.x, (int)vr.left, (int)vr.right) - vr.left, pt.y - vr.top + m_scroll};
    m_marquee = RECT{std::min(a.x, b.x), std::min(a.y, b.y), std::max(a.x, b.x), std::max(a.y, b.y)};
    for (size_t i = 0; i < m_items.size(); ++i) {
        RECT inter;
        const bool hit = IntersectRect(&inter, &m_items[i]->rc, &m_marquee) != FALSE;
        const bool base = i < m_marqueeBase.size() && m_marqueeBase[i];
        m_items[i]->selected = m_marqueeToggle ? (base != hit) : hit;
    }
    Invalidate();
}

std::vector<int> Frame::SelectedIndices() const {
    std::vector<int> v;
    for (int i = 0; i < (int)m_items.size(); ++i)
        if (m_items[i]->selected) v.push_back(i);
    return v;
}

std::vector<LPCITEMIDLIST> Frame::SelectedPidls() const {
    std::vector<LPCITEMIDLIST> v;
    for (const auto& it : m_items)
        if (it->selected) v.push_back(it->child.get());
    return v;
}

int Frame::SelectionCount() const {
    int n = 0;
    for (const auto& it : m_items) n += it->selected ? 1 : 0;
    return n;
}

// =============================================================================================
// Shell operations
// =============================================================================================
void Frame::OpenItem(int index) {
    if (index < 0 || index >= (int)m_items.size()) return;
    if (OpenFolderItem(index)) return;
    InvokeDefaultOnSelection();
}

void Frame::OpenSelection() {
    const auto sel = SelectedIndices();
    if (sel.size() == 1) OpenItem(sel[0]);
    else if (!sel.empty()) InvokeDefaultOnSelection();
}

void Frame::InvokeDefaultOnSelection() {
    if (!m_folder) return;
    auto pidls = SelectedPidls();
    if (pidls.empty()) return;
    ComPtr<IContextMenu> cm;
    if (FAILED(m_folder->GetUIObjectOf(m_hwnd, (UINT)pidls.size(), pidls.data(), IID_IContextMenu, nullptr,
                                       reinterpret_cast<void**>(cm.GetAddressOf()))))
        return;
    HMENU m = CreatePopupMenu();
    if (!m) return;
    if (SUCCEEDED(cm->QueryContextMenu(m, 0, kShellFirst, kShellLast, CMF_DEFAULTONLY))) {
        const UINT id = GetMenuDefaultItem(m, FALSE, 0);
        if (id != (UINT)-1 && id >= kShellFirst && id <= kShellLast) {
            POINT pt;
            GetCursorPos(&pt);
            InvokeShellCommand(cm.Get(), id - kShellFirst, pt, false);
        }
    }
    DestroyMenu(m);
}

void Frame::ShowContextMenu(POINT screen, bool onSelection) {
    if (!m_hwnd) return;
    ActivateWindow();
    HideTip();
    if (m_renameEdit) EndRename(true);
    const bool hasFolder = m_state == State::Normal && m_folder;
    const bool shift = GetKeyState(VK_SHIFT) < 0;
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    std::vector<HBITMAP> bitmaps;
    ComPtr<IContextMenu> cm;
    bool itemMenu = false;
    if (onSelection && hasFolder && SelectionCount() > 0) {
        auto pidls = SelectedPidls();
        if (SUCCEEDED(m_folder->GetUIObjectOf(m_hwnd, (UINT)pidls.size(), pidls.data(), IID_IContextMenu, nullptr,
                                              reinterpret_cast<void**>(cm.GetAddressOf()))) &&
            SUCCEEDED(cm->QueryContextMenu(menu, 0, kShellFirst, kShellLast,
                                           CMF_NORMAL | CMF_CANRENAME | (shift ? CMF_EXTENDEDVERBS : 0)))) {
            itemMenu = true;
            if (IsItemsView()) {
                InsertMenuW(menu, 0, MF_BYPOSITION | MF_STRING, IdReturnToDesktop, L"Put back on the des&ktop");
                InsertMenuW(menu, 1, MF_BYPOSITION | MF_SEPARATOR, 0, nullptr);
            }
            if (App::Get().Global().labels) AppendLabelMenu(menu, bitmaps);
        } else {
            cm.Reset();
        }
    }
    if (!itemMenu) BuildFrameMenu(menu, cm, bitmaps, hasFolder, shift);
    if (cm) {
        cm.As(&m_cm3);
        if (!m_cm3) cm.As(&m_cm2);
    }
    m_menuOpen = true;
    Invalidate();
    const UINT cmd = (UINT)TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, screen.x, screen.y, m_hwnd, nullptr);
    m_menuOpen = false;
    m_cm2.Reset();
    m_cm3.Reset();
    if (cmd) HandleMenuCommand(cmd, cm.Get(), screen, itemMenu);
    if (cm && !itemMenu) IUnknown_SetSite(cm.Get(), nullptr);   // (the background menu's site: done)
    DestroyMenu(menu);
    for (HBITMAP b : bitmaps) DeleteObject(b);
    if (m_hwnd) {
        if (m_peek) SetTimer(m_hwnd, TmrPeekClose, 450, nullptr);
        Invalidate();
    }
}

void Frame::BuildFrameMenu(HMENU menu, ComPtr<IContextMenu>& cm, std::vector<HBITMAP>& bitmaps, bool hasFolder, bool shift) {
    HMENU view = CreatePopupMenu();
    for (int v = 0; v < (int)ViewMode::Count; ++v) AppendMenuW(view, MF_STRING, IdViewFirst + v, ViewModeName((ViewMode)v));
    CheckMenuRadioItem(view, IdViewFirst, IdViewFirst + (int)ViewMode::Count - 1, IdViewFirst + (int)m_s.view, MF_BYCOMMAND);

    HMENU sort = CreatePopupMenu();
    const bool items = IsItemsView();   // "Manual" is for desktop item frames: drag the icons to arrange them
    if (items) {
        AppendMenuW(sort, MF_STRING, IdSortFirst + (int)SortKey::Manual, L"Manual (drag icons to arrange)");
        AppendMenuW(sort, MF_SEPARATOR, 0, nullptr);
    }
    for (int k = 0; k < (int)SortKey::Manual; ++k) AppendMenuW(sort, MF_STRING, IdSortFirst + k, SortKeyName((SortKey)k));
    const SortKey shown = (m_s.sort == SortKey::Manual && !items) ? SortKey::Name : m_s.sort;
    CheckMenuRadioItem(sort, IdSortFirst, IdSortFirst + (int)SortKey::Count - 1, IdSortFirst + (int)shown, MF_BYCOMMAND);
    const bool manual = shown == SortKey::Manual;
    AppendMenuW(sort, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(sort, MF_STRING | (manual ? MF_GRAYED : 0), IdSortAsc, L"Ascending");
    AppendMenuW(sort, MF_STRING | (manual ? MF_GRAYED : 0), IdSortDesc, L"Descending");
    if (!manual) CheckMenuRadioItem(sort, IdSortAsc, IdSortDesc, m_s.sortDesc ? IdSortDesc : IdSortAsc, MF_BYCOMMAND);
    AppendMenuW(sort, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(sort, MF_STRING | (m_s.foldersFirst && !manual ? MF_CHECKED : 0) | (manual ? MF_GRAYED : 0), IdFoldersFirst, L"Folders first");

    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(view), L"&View");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(sort), L"&Sort by");
    AppendMenuW(menu, MF_STRING | (hasFolder ? 0 : MF_GRAYED), IdRefresh, L"&Refresh\tF5");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    // Shell background items: New, Paste, Paste shortcut, Undo, Properties, extensions...
    // (A desktop item frame offers those of the Desktop folder: new and pasted items land on the desktop.)
    if (hasFolder && SUCCEEDED(BackgroundMenu(cm))) {
        const int pos = GetMenuItemCount(menu);
        if (SUCCEEDED(cm->QueryContextMenu(menu, pos, kShellFirst, kShellLast, CMF_NORMAL | (shift ? CMF_EXTENDEDVERBS : 0)))) {
            SetMenuDefaultItem(menu, (UINT)-1, FALSE);   // a shell extension's default makes no sense here
            if (GetMenuItemCount(menu) > pos) AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        } else {
            IUnknown_SetSite(cm.Get(), nullptr);
            cm.Reset();
        }
    }
    if (!m_history.empty()) AppendMenuW(menu, MF_STRING, IdBack, L"&Back\tBackspace");
    if (m_cur) AppendMenuW(menu, MF_STRING, IdOpenExplorer, L"Open in &Explorer");
    if (!m_history.empty() || m_cur) AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    HMENU colors = CreatePopupMenu();
    const int sw = Px(14, m_dpi);
    for (int i = 0; i < kColorPresetCount; ++i) {
        AppendMenuW(colors, MF_STRING | (m_s.color == kColorPresets[i].color ? MF_CHECKED : 0), IdColorFirst + i, kColorPresets[i].name);
        if (HBITMAP bmp = MakeSwatchBitmap(kColorPresets[i].color, sw)) {
            MENUITEMINFOW mii{};
            mii.cbSize = sizeof(mii);
            mii.fMask = MIIM_BITMAP;
            mii.hbmpItem = bmp;
            SetMenuItemInfoW(colors, IdColorFirst + i, FALSE, &mii);
            bitmaps.push_back(bmp);
        }
    }
    AppendMenuW(colors, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(colors, MF_STRING, IdColorCustom, L"Custom color…");

    HMENU opacity = CreatePopupMenu();
    for (int p = 10; p >= 0; --p) {
        wchar_t buf[16];
        swprintf_s(buf, L"%d%%", p * 10);
        AppendMenuW(opacity, MF_STRING, IdOpacityFirst + p, buf);
    }
    CheckMenuRadioItem(opacity, IdOpacityFirst, IdOpacityFirst + 10, IdOpacityFirst + Clamp((m_s.opacity + 5) / 10, 0, 10), MF_BYCOMMAND);

    HMENU textc = CreatePopupMenu();
    AppendMenuW(textc, MF_STRING, IdTextFirst + 0, L"Automatic");
    AppendMenuW(textc, MF_STRING, IdTextFirst + 1, L"Light");
    AppendMenuW(textc, MF_STRING, IdTextFirst + 2, L"Dark");
    CheckMenuRadioItem(textc, IdTextFirst, IdTextFirst + 2, IdTextFirst + (int)m_s.text, MF_BYCOMMAND);

    HMENU appearance = CreatePopupMenu();
    AppendMenuW(appearance, MF_POPUP, reinterpret_cast<UINT_PTR>(colors), L"&Color");
    AppendMenuW(appearance, MF_POPUP, reinterpret_cast<UINT_PTR>(opacity), L"&Opacity");
    AppendMenuW(appearance, MF_POPUP, reinterpret_cast<UINT_PTR>(textc), L"&Text color");
    AppendMenuW(appearance, MF_STRING | (m_s.blur ? MF_CHECKED : 0), IdBlur, L"&Blur background");
    AppendMenuW(appearance, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(appearance, MF_STRING | (m_s.thumbnails ? MF_CHECKED : 0), IdThumbnails, L"Show t&humbnails");
    AppendMenuW(appearance, MF_STRING | (m_s.showHidden ? MF_CHECKED : 0), IdShowHidden, L"Show hi&dden items");

    const bool tabbed = IsTabbed();
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(appearance), L"&Appearance");
    AppendMenuW(menu, MF_STRING, IdCollapse, m_s.collapsed ? L"E&xpand" : L"Colla&pse");
    AppendMenuW(menu, MF_STRING | (m_state == State::NeedsFolder ? MF_GRAYED : 0), IdRenameFrame, tabbed ? L"Rena&me tab…" : L"Rena&me frame…");
    if (HasOwnFolder())
        AppendMenuW(menu, MF_STRING | (ItemNames().empty() ? MF_GRAYED : 0), IdReturnAll, L"Put everything back on the des&ktop");
    else if (IsDesktopFrame())
        AppendMenuW(menu, MF_STRING | (m_s.items.empty() ? MF_GRAYED : 0), IdReturnAll, L"Put all icons back on the des&ktop");
    else {
        AppendMenuW(menu, MF_STRING, IdChangeFolder, L"C&hange folder…");
        AppendMenuW(menu, MF_STRING | (m_state == State::NeedsFolder ? MF_GRAYED : 0), IdAlsoFolder, L"Show another &folder here too…");
        if (HasSeveralFolders()) {   // turn its folders on and off (they stay in the list; nothing in them changes)
            HMENU folders = CreatePopupMenu();
            const std::vector<std::wstring> all = AllFolders(), on = ShownFolders();
            for (size_t i = 0; i < all.size() && IdFolderOnFirst + i <= IdFolderOnLast; ++i) {
                std::wstring text;   // (an "&" in a path is shown as it is)
                for (wchar_t ch : all[i]) {
                    if (ch == L'&') text += L'&';
                    text += ch;
                }
                const bool isOn = std::any_of(on.begin(), on.end(), [&](const std::wstring& f) { return fileops::SamePath(f, all[i]); });
                AppendMenuW(folders, MF_STRING | (isOn ? MF_CHECKED : 0), IdFolderOnFirst + (UINT)i, text.c_str());
            }
            AppendMenuW(folders, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(folders, MF_STRING | (m_s.groupByFolder ? MF_CHECKED : 0) | (on.size() < 2 ? MF_GRAYED : 0), IdGroupByFolder,
                        L"&Group by folder");
            AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(folders), L"Folders in this frame");
        }
    }
    AppendMenuW(menu, MF_STRING | (m_state == State::NeedsFolder ? MF_GRAYED : 0), IdFrameNote,
                m_s.note.empty() ? L"Add a note to this frame…" : L"Edit the frame's note…");
    AppendMenuW(menu, MF_STRING, IdSettings, L"Frame se&ttings…");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    // Tabs: frames dropped onto each other become tabs of one frame.
    const bool canTab = m_state != State::NeedsFolder;
    AppendMenuW(menu, MF_STRING | (canTab ? 0 : MF_GRAYED), IdNewTab, L"New ta&b");
    if (tabbed) {
        const auto members = App::Get().GroupMembers(m_s.group);
        const bool first = !members.empty() && members.front() == this, last = !members.empty() && members.back() == this;
        AppendMenuW(menu, MF_STRING | (first ? MF_GRAYED : 0), IdTabLeft, L"Move tab &left");
        AppendMenuW(menu, MF_STRING | (last ? MF_GRAYED : 0), IdTabRight, L"Move tab ri&ght");
        AppendMenuW(menu, MF_STRING, IdDetachTab, L"Move tab to its &own frame");
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IdNewFrame, L"&New frame…");
    AppendMenuW(menu, MF_STRING, IdNewDesktopFrame, L"New desktop &items frame");
    HMENU smart = CreatePopupMenu();
    for (int i = 0; i < App::SmartCount; ++i) AppendMenuW(smart, MF_STRING, IdSmartFirst + i, App::SmartFrameName(i));
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(smart), L"New s&mart frame");
    AppendMenuW(menu, MF_STRING | (App::Get().Global().locked ? MF_CHECKED : 0), IdLock, L"&Lock frames");
    AppendMenuW(menu, MF_STRING, IdRemove, tabbed ? L"Re&move tab" : L"Re&move frame");
    if (tabbed) AppendMenuW(menu, MF_STRING, IdRemoveGroup, L"Remove the &whole frame (all tabs)");
}

void Frame::HandleMenuCommand(UINT cmd, IContextMenu* cm, POINT pt, bool itemMenu) {
    if (cmd >= kShellFirst && cmd <= kShellLast) {
        if (cm) {
            // New / Paste: what they create on the desktop stays in this frame
            if (!itemMenu && KeepsFilesOnDesktop() && IsItemsView()) OpenAdoptWindow();
            InvokeShellCommand(cm, cmd - kShellFirst, pt, itemMenu);
        }
        return;
    }
    App& app = App::Get();
    if (cmd >= IdLabelFirst && cmd <= IdLabelFirst + (UINT)kLabelColorCount) {
        std::vector<std::wstring> paths;
        for (int i : SelectedIndices()) paths.push_back(ItemPath(*m_items[i]));
        app.SetLabelColor(paths, (int)(cmd - IdLabelFirst));
        return;
    }
    if (cmd >= IdSmartFirst && cmd < IdSmartFirst + (UINT)App::SmartCount) {
        app.NewSmartFrame((int)(cmd - IdSmartFirst));
        return;
    }
    if (cmd >= IdFolderOnFirst && cmd <= IdFolderOnLast) {
        const int i = (int)(cmd - IdFolderOnFirst);
        const std::vector<std::wstring> all = AllFolders(), on = ShownFolders();
        if (i < (int)all.size()) {
            const bool shown = std::any_of(on.begin(), on.end(), [&](const std::wstring& f) { return fileops::SamePath(f, all[i]); });
            app.SetFolderShown(this, i, !shown);
        }
        return;
    }
    if (cmd == IdGroupByFolder) {
        const bool on = !m_s.groupByFolder;
        app.UpdateFrames(m_s.id, [on](FrameSettings& s) { s.groupByFolder = on; });
        app.SaveSoon();
        return;
    }
    if (cmd == IdFrameNote) {
        ShowNote(true);
        return;
    }
    if (cmd == IdAlsoFolder) {   // several folders in this frame
        std::wstring path;
        if (PickFolder(m_hwnd, KnownFolderPath(FOLDERID_Downloads), L"Choose a folder to show in this frame too", path))
            app.AddFolderTo(this, path);
        return;
    }
    if (cmd == IdNote) {
        const auto sel = SelectedIndices();
        if (sel.size() == 1) BeginRename(sel[0], true);
        return;
    }
    if (cmd >= IdViewFirst && cmd < IdViewFirst + (UINT)ViewMode::Count) {
        m_s.view = (ViewMode)(cmd - IdViewFirst);
        m_s.iconSize = 0;   // a menu pick resets any Ctrl+wheel zoom
        OnViewChanged();
        return;
    }
    if (cmd >= IdSortFirst && cmd < IdSortFirst + (UINT)SortKey::Count) {
        m_s.sort = (SortKey)(cmd - IdSortFirst);
        OnSortChanged();
        return;
    }
    if (cmd >= IdColorFirst && cmd < IdColorFirst + (UINT)kColorPresetCount) {
        m_s.color = kColorPresets[cmd - IdColorFirst].color;
        OnAppearanceChanged();
        return;
    }
    if (cmd >= IdOpacityFirst && cmd <= IdOpacityFirst + 10) {
        m_s.opacity = (int)(cmd - IdOpacityFirst) * 10;
        OnAppearanceChanged();
        return;
    }
    if (cmd >= IdTextFirst && cmd <= IdTextFirst + 2) {
        m_s.text = (TextMode)(cmd - IdTextFirst);
        OnAppearanceChanged();
        return;
    }
    switch (cmd) {
    case IdSortAsc: m_s.sortDesc = false; OnSortChanged(); break;
    case IdSortDesc: m_s.sortDesc = true; OnSortChanged(); break;
    case IdFoldersFirst: m_s.foldersFirst = !m_s.foldersFirst; OnSortChanged(); break;
    case IdRefresh: Refresh(); break;
    case IdBack: GoBack(); break;
    case IdOpenExplorer: OpenInExplorer(); break;
    case IdColorCustom: PickCustomColor(); break;
    case IdBlur: m_s.blur = !m_s.blur; UpdateBlur(); OnAppearanceChanged(); break;
    case IdThumbnails: m_s.thumbnails = !m_s.thumbnails; ResetIcons(); app.SaveSoon(); break;
    case IdShowHidden: m_s.showHidden = !m_s.showHidden; Refresh(); app.SaveSoon(); break;
    case IdCollapse: ToggleCollapse(); break;
    case IdChangeFolder: ChangeFolderInteractive(); break;
    case IdSettings: app.OpenSettings(m_s.id); break;
    case IdNewFrame: app.NewFrameInteractive(m_hwnd); break;
    case IdNewDesktopFrame: app.NewDesktopFrame(); break;
    case IdLock: app.Global().locked = !app.Global().locked; app.SaveSoon(); break;
    case IdRemove: app.RemoveFrame(this, true); break;
    case IdRemoveGroup: app.RemoveGroup(this, true); break;
    case IdRenameFrame: BeginTitleRename(); break;
    case IdReturnToDesktop: app.PutBackOnDesktop(this, SelectedItemNames(), nullptr); break;
    case IdReturnAll: app.PutBackOnDesktop(this, ItemNames(), nullptr); break;
    case IdNewTab: app.NewTab(this); break;
    case IdTabLeft: app.MoveTab(this, m_s.tab - 1); app.SaveSoon(); break;
    case IdTabRight: app.MoveTab(this, m_s.tab + 1); app.SaveSoon(); break;
    case IdDetachTab: app.DetachTab(this); break;
    default: break;
    }
}

void Frame::InvokeShellCommand(IContextMenu* cm, UINT offset, POINT pt, bool itemMenu) {
    wchar_t verb[96] = {};
    if (FAILED(cm->GetCommandString(offset, GCS_VERBW, nullptr, reinterpret_cast<LPSTR>(verb), ARRAYSIZE(verb)))) verb[0] = 0;
    if (itemMenu) {
        if (_wcsicmp(verb, L"rename") == 0) {
            const auto sel = SelectedIndices();
            if (sel.size() == 1) BeginRename(sel[0]);
            return;
        }
        if (_wcsicmp(verb, L"open") == 0 && SelectionCount() == 1 && OpenFolderItem(SelectedIndices()[0])) return;
    }
    CMINVOKECOMMANDINFOEX ici{};
    ici.cbSize = sizeof(ici);
    ici.fMask = CMIC_MASK_UNICODE | CMIC_MASK_PTINVOKE |
                (GetKeyState(VK_CONTROL) < 0 ? CMIC_MASK_CONTROL_DOWN : 0) |
                (GetKeyState(VK_SHIFT) < 0 ? CMIC_MASK_SHIFT_DOWN : 0);
    ici.hwnd = m_hwnd;
    ici.lpVerb = MAKEINTRESOURCEA(offset);
    ici.lpVerbW = MAKEINTRESOURCEW(offset);
    ici.nShow = SW_SHOWNORMAL;
    ici.ptInvoke = pt;
    const std::wstring dir = m_cur ? shell::NameOf(m_cur.get(), SIGDN_FILESYSPATH) : std::wstring();
    if (!dir.empty()) ici.lpDirectoryW = dir.c_str();
    cm->InvokeCommand(reinterpret_cast<LPCMINVOKECOMMANDINFO>(&ici));
    if (!itemMenu) AfterNewItem();   // New → ...: the item it made (if the frame was told of one)
}

void Frame::InvokeVerb(IContextMenu* cm, const char* verb, DWORD mask) {
    HMENU m = CreatePopupMenu();
    if (!m) return;
    if (SUCCEEDED(cm->QueryContextMenu(m, 0, kShellFirst, kShellLast, CMF_NORMAL))) {
        wchar_t wverb[64] = {};
        MultiByteToWideChar(CP_ACP, 0, verb, -1, wverb, ARRAYSIZE(wverb));
        CMINVOKECOMMANDINFOEX ici{};
        ici.cbSize = sizeof(ici);
        ici.fMask = CMIC_MASK_UNICODE | mask;
        ici.hwnd = m_hwnd;
        ici.lpVerb = verb;
        ici.lpVerbW = wverb;
        ici.nShow = SW_SHOWNORMAL;
        cm->InvokeCommand(reinterpret_cast<LPCMINVOKECOMMANDINFO>(&ici));
    }
    DestroyMenu(m);
}

void Frame::InvokeOnSelection(const char* verb) {
    if (!m_folder) return;
    auto pidls = SelectedPidls();
    if (pidls.empty()) return;
    ComPtr<IContextMenu> cm;
    if (FAILED(m_folder->GetUIObjectOf(m_hwnd, (UINT)pidls.size(), pidls.data(), IID_IContextMenu, nullptr,
                                       reinterpret_cast<void**>(cm.GetAddressOf()))))
        return;
    const bool permanent = strcmp(verb, "delete") == 0 && GetKeyState(VK_SHIFT) < 0;
    InvokeVerb(cm.Get(), verb, permanent ? CMIC_MASK_SHIFT_DOWN : 0);
}

void Frame::InvokeOnBackground(const char* verb) {
    if (!m_folder) return;
    ComPtr<IContextMenu> cm;
    if (SUCCEEDED(BackgroundMenu(cm))) {
        if (KeepsFilesOnDesktop() && IsItemsView()) OpenAdoptWindow();   // pasted / new files land on the desktop and stay in this frame
        InvokeVerb(cm.Get(), verb, 0);
        IUnknown_SetSite(cm.Get(), nullptr);
        AfterNewItem();   // (NewFolder: Ctrl+Shift+N)
    }
}

HRESULT Frame::BackgroundMenu(ComPtr<IContextMenu>& out) {
    out.Reset();
    IShellFolder* bg = BackgroundFolder();
    if (!bg || !m_hwnd) return E_FAIL;
    const HRESULT hr = bg->CreateViewObject(m_hwnd, IID_PPV_ARGS(&out));
    if (FAILED(hr) || !out) return FAILED(hr) ? hr : E_FAIL;
    NewMenuSite* site = new NewMenuSite(m_s.id, m_hwnd);
    IUnknown_SetSite(out.Get(), static_cast<IServiceProvider*>(site));   // (set back to none when the menu is done)
    site->Release();
    return S_OK;
}

void Frame::OnNewItem(PCIDLIST_ABSOLUTE pidl, bool edit) {
    // (called while the New menu runs - from InvokeCommand: only noted here, shown by AfterNewItem / OnEnumResult)
    std::wstring path = shell::NameOf(pidl, SIGDN_FILESYSPATH);
    if (path.empty()) path = shell::NameOf(pidl, SIGDN_DESKTOPABSOLUTEPARSING);
    if (path.empty()) return;
    if (!fileops::SamePath(m_newItem.path, path)) m_newItem = NewItem{};   // (it says "select", then "and edit")
    m_newItem.path = path;
    m_newItem.edit = m_newItem.edit || edit;
    m_newItem.until = GetTickCount64() + kNewItemWaitMs;
}

void Frame::AfterNewItem() {
    if (m_newItem.path.empty() || !m_hwnd) return;
    // A desktop item frame keeps what New made on the desktop for it: taken in now, not when Windows reports the new
    // desktop item (that lists the frame again: OnEnumResult shows it).
    if (KeepsFilesOnDesktop() && IsItemsView() && shell::IsDesktopItem(m_newItem.path) && !HoldsItem(shell::FoldKey(m_newItem.path))) {
        App::Get().AssignDesktopItems(this, {m_newItem.path});
        return;
    }
    if (!ShowNewItem()) Refresh();   // listed now (Windows' change notification comes a moment later)
}

bool Frame::ShowNewItem() {
    if (m_newItem.path.empty()) return false;
    if (GetTickCount64() > m_newItem.until || m_state != State::Normal) {
        m_newItem = NewItem{};
        return false;
    }
    const std::wstring name = fileops::FileNameOf(m_newItem.path);
    const auto isNew = [&](const Item& it) {
        if (_wcsicmp(fileops::FileNameOf(it.key).c_str(), name.c_str()) != 0) return false;
        const std::wstring p = ItemPath(it);
        return p.empty() ? m_curFsPath.empty() : fileops::SamePath(p, m_newItem.path);   // (a virtual folder: by its name)
    };
    // Hidden by what was typed to filter the frame: the filter goes.
    if (TypeFilterActive() && std::any_of(m_typeHidden.begin(), m_typeHidden.end(), [&](const auto& it) { return isNew(*it); }))
        SetTypeFilter(std::wstring());
    for (int i = 0; i < (int)m_items.size(); ++i) {
        if (!isNew(*m_items[i])) continue;
        const bool edit = m_newItem.edit;
        m_newItem = NewItem{};
        CancelClickRename();
        SelectOnly(i);
        if (edit && !m_renameEdit) BeginRename(i);   // (scrolls it into view)
        else EnsureVisible(i);
        return true;
    }
    return false;
}

void Frame::BeginRename(int index, bool note) {
    if (!m_folder || index < 0 || index >= (int)m_items.size()) return;
    Item& it = *m_items[index];
    if (!note && !(it.attrs & SFGAO_CANRENAME)) return;
    const std::wstring path = note ? ItemPath(it) : std::wstring();
    if (note && path.empty()) return;
    EndRename(false);
    HideTip();
    EnsureVisible(index);
    m_scroll = m_scrollTarget;   // finish any scroll animation so the edit lines up
    Render();

    std::wstring name;
    if (note) {   // the item's note (an empty edit: a new one)
        const ItemLabel* l = App::Get().LabelOf(path);
        if (l) name = l->note;
    } else {
        name = shell::NameOf(m_folder.Get(), it.child.get(), SHGDN_INFOLDER | SHGDN_FOREDITING);
        if (name.empty()) name = it.name;
    }
    m_renameOriginal = name;

    const auto P = [this](int v) { return Px(v, m_dpi); };
    const RECT vr = ViewRect();
    RECT cell = it.rc;
    OffsetRect(&cell, vr.left, vr.top - m_scroll);
    RECT er;
    if (!m_m.horizontal) {
        const int ly = cell.top + m_m.iconTop + m_m.icon + m_m.gap;
        er = RECT{cell.left + P(2), ly - P(3), cell.right - P(2), ly + m_m.lineH + P(5)};
    } else {
        const int tx = cell.left + P(6) + m_m.icon + P(3);
        const int cy = (cell.top + cell.bottom) / 2;
        er = RECT{tx, cy - m_m.lineH / 2 - P(4), std::max(tx + P(140), (int)cell.right - P(2)), cy + m_m.lineH / 2 + P(4)};
    }
    const int minW = note ? P(220) : P(140);   // (a note gets room to type)
    if (RcW(er) < minW) {
        const int c = (er.left + er.right) / 2;
        er.left = c - minW / 2;
        er.right = c + minW / 2;
    }
    MapWindowPoints(m_hwnd, nullptr, reinterpret_cast<POINT*>(&er), 2);

    m_renameEdit = CreateWindowExW(WS_EX_TOOLWINDOW, L"EDIT", name.c_str(), WS_POPUP | WS_BORDER | ES_AUTOHSCROLL,
                                   er.left, er.top, RcW(er), RcH(er), m_hwnd, nullptr, App::Get().Inst(), nullptr);
    if (!m_renameEdit) return;
    m_renameUid = it.uid;
    m_renameTitle = false;
    m_renameNote = note;
    m_notePath = path;
    UpdateRenameFont();   // (the label's font, as the name is shown)
    if (note) SendMessageW(m_renameEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"A note on this item"));
    ++m_renameSession;
    SetWindowSubclass(m_renameEdit, &Frame::RenameEditProc, 1, reinterpret_cast<DWORD_PTR>(this));
    int selEnd = (int)name.size();
    if (!note && !shell::IsBrowsableFolder(it.attrs)) {
        const size_t dot = name.rfind(L'.');
        if (dot != std::wstring::npos && dot > 0) selEnd = (int)dot;
    }
    ShowWindow(m_renameEdit, SW_SHOW);
    SetForegroundWindow(m_renameEdit);
    SetFocus(m_renameEdit);
    SendMessageW(m_renameEdit, EM_SETSEL, 0, selEnd);
}

void Frame::ShowNote(bool edit) {
    if (!m_hwnd || m_state == State::NeedsFolder || !IsShown()) return;
    HideTip();
    KillTimer(m_hwnd, TmrNoteHover);
    notecard::Show(this, edit);
    Invalidate();
}

void Frame::SetNoteText(const std::wstring& text) {
    if (text == m_s.note) return;
    m_s.note = text;
    App::Get().SaveSoon();
    Layout();   // (pinned: the strip under the title bar)
    Invalidate();
    SettingsWindow::OnFramesChanged();
}

void Frame::SetNoteLook(int color, bool pinned) {
    color = Clamp(color, 0, kNoteColorCount - 1);
    if (color == m_s.noteColor && pinned == m_s.notePinned) return;
    m_s.noteColor = color;
    m_s.notePinned = pinned;
    App::Get().SaveSoon();
    Layout();
    Invalidate();
    SettingsWindow::OnFramesChanged();
}

RECT Frame::NoteButtonScreenRect() const {
    RECT r = m_m.titleH > 0 ? ButtonRect(HitKind::BtnNote) : RECT{Px(6, m_dpi), 0, Px(26, m_dpi), Px(20, m_dpi)};
    OffsetRect(&r, m_wr.left, m_wr.top);
    return r;
}

LRESULT CALLBACK Frame::RenameEditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR ref) {
    Frame* self = reinterpret_cast<Frame*>(ref);
    switch (msg) {
    case WM_GETDLGCODE:
        return DefSubclassProc(hwnd, msg, wp, lp) | DLGC_WANTALLKEYS;
    case WM_KEYDOWN:
        if (wp == VK_RETURN || wp == VK_ESCAPE) {
            if (self->m_hwnd) PostMessageW(self->m_hwnd, WM_DF_RENAMEDONE, wp == VK_RETURN ? 1 : 0, self->m_renameSession);
            return 0;
        }
        break;
    case WM_CHAR:
        if (wp == VK_RETURN || wp == VK_ESCAPE || wp == L'\n') return 0;   // no beep
        break;
    case WM_KILLFOCUS:
        if (self->m_hwnd) PostMessageW(self->m_hwnd, WM_DF_RENAMEDONE, 1, self->m_renameSession);
        break;
    case WM_NCDESTROY:
        RemoveWindowSubclass(hwnd, &Frame::RenameEditProc, 1);
        break;
    default:
        break;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

void Frame::UpdateRenameFont() {
    if (!m_renameEdit) return;
    const int len = GetWindowTextLengthW(m_renameEdit);
    std::wstring text((size_t)len + 1, L'\0');
    GetWindowTextW(m_renameEdit, text.data(), len + 1);
    text.resize((size_t)len);
    // The font the text is shown in: the title's, an item note's (the label font) or the name's (its label's) - or the
    // font standing in for letters it lacks (canvas.h), so typed Cyrillic looks as it will in the frame.
    const HFONT base = m_renameTitle ? m_fontTitle : (m_renameNote ? m_fontLabel : LabelFont());
    const HFONT shown = base ? App::Get().Text().FontFor(base, text) : nullptr;
    if (m_renameFont && shown == m_renameFontOf) return;
    LOGFONTW lf{};
    if (!shown || !GetObjectW(shown, sizeof(lf), &lf)) lf = App::Get().IconTitleFont(m_dpi);
    lf.lfQuality = DEFAULT_QUALITY;   // (an edit box: drawn as Windows draws its text)
    HFONT f = CreateFontIndirectW(&lf);
    if (!f) return;
    SendMessageW(m_renameEdit, WM_SETFONT, reinterpret_cast<WPARAM>(f), TRUE);
    if (m_renameFont) DeleteObject(m_renameFont);
    m_renameFont = f;
    m_renameFontOf = shown;
}

void Frame::BeginTitleRename() {
    if (!m_hwnd || m_state == State::NeedsFolder) return;
    EndRename(false);
    HideTip();
    const auto P = [this](int v) { return Px(v, m_dpi); };
    const int W = RcW(m_wr);
    const int eh = m_titleLineH + P(8);
    const int band = m_m.titleH > 0 ? m_m.titleH : eh + P(4);
    RECT er{P(6), std::max(0, (band - eh) / 2), std::max((int)P(6) + P(60), W - P(6)), 0};
    er.bottom = er.top + eh;
    if (IsTabbed()) {   // edit the name over this tab's header
        const std::vector<TabSlot> slots = TabSlots();
        const int i = TabSlotIndex(slots, m_s.id);
        if (i >= 0) {
            const RECT& t = slots[i].rc;
            const int w = std::max((int)RcW(t), (int)P(150));
            er.left = Clamp((int)(t.left + t.right) / 2 - w / 2, (int)P(2), std::max((int)P(2), W - P(2) - w));
            er.right = er.left + w;
        }
    }
    MapWindowPoints(m_hwnd, nullptr, reinterpret_cast<POINT*>(&er), 2);

    std::wstring text = m_s.title;
    if (text.empty()) {
        if (IsDesktopFrame()) text = kDesktopItemsTitle;
        else if (m_root) text = shell::NameOf(m_root.get(), SIGDN_NORMALDISPLAY);
    }
    m_renameOriginal = text;
    const DWORD align = IsTabbed() ? ES_CENTER
                      : m_s.titleAlign == TitleAlign::Center ? ES_CENTER : (m_s.titleAlign == TitleAlign::Right ? ES_RIGHT : ES_LEFT);
    m_renameEdit = CreateWindowExW(WS_EX_TOOLWINDOW, L"EDIT", text.c_str(), WS_POPUP | WS_BORDER | ES_AUTOHSCROLL | align,
                                   er.left, er.top, RcW(er), RcH(er), m_hwnd, nullptr, App::Get().Inst(), nullptr);
    if (!m_renameEdit) return;
    SendMessageW(m_renameEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Frame name"));
    m_renameUid = 0;
    m_renameTitle = true;
    m_renameNote = false;
    UpdateRenameFont();   // (the title's font)
    ++m_renameSession;
    SetWindowSubclass(m_renameEdit, &Frame::RenameEditProc, 1, reinterpret_cast<DWORD_PTR>(this));
    ShowWindow(m_renameEdit, SW_SHOW);
    SetForegroundWindow(m_renameEdit);
    SetFocus(m_renameEdit);
    SendMessageW(m_renameEdit, EM_SETSEL, 0, -1);
}

void Frame::EndRename(bool commit) {
    if (!m_renameEdit) return;
    HWND edit = m_renameEdit;
    m_renameEdit = nullptr;
    std::wstring text;
    if (commit) {
        const int len = GetWindowTextLengthW(edit);
        text.resize((size_t)len + 1);
        GetWindowTextW(edit, text.data(), len + 1);
        text.resize((size_t)len);
    }
    const bool hadFocus = GetFocus() == edit;
    DestroyWindow(edit);
    if (m_renameFont) { DeleteObject(m_renameFont); m_renameFont = nullptr; }
    m_renameFontOf = nullptr;
    if (hadFocus && m_hwnd) SetFocus(m_hwnd);
    const uint32_t uid = m_renameUid;
    m_renameUid = 0;
    if (m_renameNote) {    // an item's note ("" removes it)
        m_renameNote = false;
        if (commit && m_hwnd && text != m_renameOriginal) App::Get().SetLabelNote(m_notePath, text);
        Invalidate();
        return;
    }
    if (m_renameTitle) {   // the frame's own name
        m_renameTitle = false;
        if (!commit || !m_hwnd) { Invalidate(); return; }
        while (!text.empty() && iswspace(text.back())) text.pop_back();
        while (!text.empty() && iswspace(text.front())) text.erase(0, 1);
        // Typing the default name back (or nothing) means "use the default".
        const bool isDefault = text.empty() || (m_s.title.empty() && text == m_renameOriginal) ||
                               (IsDesktopFrame() && text == kDesktopItemsTitle);
        m_s.title = isDefault ? std::wstring() : text;
        OnTitleChanged();
        RenameOwnFolder();   // a frame with a folder of its own: the folder is named after it
        App::Get().SaveSoon();
        App::Get().OnFramesChanged();
        return;
    }
    if (!commit || text.empty() || text == m_renameOriginal || !m_folder) return;
    auto f = m_byUid.find(uid);
    if (f == m_byUid.end()) return;
    Item& it = *f->second;
    const std::wstring oldKey = it.key;
    const std::wstring oldPath = ItemPath(it);
    LPITEMIDLIST newChild = nullptr;
    const HRESULT hr = m_folder->SetNameOf(m_hwnd, it.child.get(), text.c_str(), SHGDN_INFOLDER | SHGDN_FOREDITING, &newChild);
    if (SUCCEEDED(hr) && newChild) {
        it.child.reset(newChild);
        it.name = shell::NameOf(m_folder.Get(), newChild, SHGDN_INFOLDER | SHGDN_NORMAL);
        it.key = shell::NameOf(m_folder.Get(), newChild, SHGDN_INFOLDER | SHGDN_FORPARSING);
        if (IsItemsView() && HasOwnFolder()) {   // its place in the frame and, for a link, what it stands for
            OnOwnItemRenamed(oldKey, it.key);
        } else if (IsItemsView() && !it.full.empty()) {   // keep holding it under its new name
            const std::wstring full = shell::NameOf(m_folder.Get(), newChild, SHGDN_FORPARSING);
            if (!full.empty()) {
                App::Get().OnDesktopItemRenamed(it.full, full);
                it.full = full;
            }
        }
        it.labelKey = -1;
        it.subKey = -1;
        const std::wstring newPath = ItemPath(it);   // its label and note go with it
        if (!oldPath.empty() && !newPath.empty() && newPath != oldPath) App::Get().MoveLabel(oldPath, newPath);
        const uint32_t renamed = it.uid;
        const bool wasSelected = it.selected;   // (not when the rename ended with a click on another item)
        SortItems();
        Layout();
        // Its new name may put it elsewhere in the order: it stays the focused item, in view (not left to be found).
        for (int i = 0; wasSelected && i < (int)m_items.size(); ++i)
            if (m_items[i]->uid == renamed) {
                m_focus = m_anchor = i;
                EnsureVisible(i);
                break;
            }
        Invalidate();
    } else if (newChild) {
        CoTaskMemFree(newChild);
    }
}

void Frame::BeginItemDrag(bool rightButton) {
    CancelClickRename();   // (dragged, not clicked)
    if (!m_folder) return;
    auto pidls = SelectedPidls();
    if (pidls.empty()) return;
    ComPtr<IDataObject> data;
    if (FAILED(m_folder->GetUIObjectOf(m_hwnd, (UINT)pidls.size(), pidls.data(), IID_IDataObject, nullptr,
                                       reinterpret_cast<void**>(data.GetAddressOf()))))
        return;
    SFGAOF attrs = SFGAO_CANCOPY | SFGAO_CANMOVE | SFGAO_CANLINK;
    if (FAILED(m_folder->GetAttributesOf((UINT)pidls.size(), pidls.data(), &attrs))) attrs = SFGAO_CANCOPY;
    const DWORD allowed = attrs & (DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK);
    if (!allowed) return;

    ComPtr<IDragSourceHelper> helper;
    if (SUCCEEDED(CoCreateInstance(CLSID_DragDropHelper, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&helper)))) {
        const int lead = (m_pressedItem >= 0 && m_pressedItem < (int)m_items.size()) ? m_pressedItem : SelectedIndices().front();
        const Item& it = *m_items[lead];
        if (it.icon && !it.icon->Empty()) {
            SHDRAGIMAGE di{};
            di.sizeDragImage = SIZE{it.icon->w, it.icon->h};
            di.ptOffset = POINT{it.icon->w / 2, it.icon->h / 2};
            di.hbmpDragImage = CreateHBITMAP(*it.icon);
            di.crColorKey = CLR_NONE;
            if (di.hbmpDragImage && FAILED(helper->InitializeFromBitmap(&di, data.Get()))) DeleteObject(di.hbmpDragImage);
        }
    }
    // Desktop item frames: a drop on an empty spot of the desktop puts the icons back there. (A frame with a folder of
    // its own lets Explorer move real files onto the desktop, as from any folder - only DeskFrames links need it:
    // their originals are shown again instead.)
    const bool catchDesktop = IsItemsView() && (KeepsFilesOnDesktop() || SelectionHasLinks());
    const std::vector<std::wstring> names = (catchDesktop || HasOwnFolder()) ? SelectedItemNames() : std::vector<std::wstring>();
    FrameDropSource* src = new FrameDropSource(rightButton, catchDesktop);
    m_dragSource = true;
    DWORD effect = DROPEFFECT_NONE;
    DoDragDrop(data.Get(), src, allowed, &effect);
    m_dragSource = false;
    POINT at{};
    const bool onDesktop = src->DroppedOnDesktop(at);
    src->Release();
    // Files Explorer moved out of a frame's own folder onto the desktop are not new there: no sorting rule takes
    // them straight back.
    if (!onDesktop && IsItemsView() && HasOwnFolder() && !names.empty()) App::Get().NoteReturnedToDesktop(names);
    if (onDesktop && !names.empty()) {
        Log(L"drag: %zu item(s) out of frame %d onto the desktop at %ld,%ld", names.size(), m_s.id, at.x, at.y);
        App::Get().PutBackOnDesktop(this, names, &at);
    }
    if (m_hwnd) {
        POINT pt;
        GetCursorPos(&pt);
        ScreenToClient(m_hwnd, &pt);
        m_hot = HitTest(pt);
        Invalidate();
    }
}

void Frame::OpenInExplorer() {
    if (!m_cur) return;
    auto pidls = SelectedPidls();
    if (pidls.empty() && KeepsFilesOnDesktop() && IsItemsView())   // the Desktop folder, with this frame's items selected
        for (const auto& it : m_items) pidls.push_back(it->child.get());
    shell::OpenFolderWindow(m_cur.get(), pidls);   // (from a thread of its own: a sleeping disk never stalls the frame)
}

void Frame::ChangeFolderInteractive() {
    std::wstring path;
    const std::wstring initial = m_s.folder.empty() ? KnownFolderPath(FOLDERID_Desktop) : m_s.folder;
    if (PickFolder(m_hwnd, initial, L"Choose a folder for this frame", path)) SetRootFolder(path);
}

void Frame::ShowTip(const std::wstring& text) {
    if (!m_tip || text.empty()) return;
    TTTOOLINFOW ti{};
    ti.cbSize = sizeof(ti);
    ti.hwnd = m_hwnd;
    ti.uId = 1;
    POINT pt;
    GetCursorPos(&pt);
    const LPARAM at = MAKELPARAM((WORD)(SHORT)(pt.x + Px(12, m_dpi)), (WORD)(SHORT)(pt.y + Px(20, m_dpi)));
    if (m_tipShown && text == m_tipText) {   // same tip (e.g. while dragging): just follow the mouse
        SendMessageW(m_tip, TTM_TRACKPOSITION, 0, at);
        return;
    }
    m_tipText = text;
    ti.lpszText = m_tipText.data();
    SendMessageW(m_tip, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&ti));
    SendMessageW(m_tip, TTM_TRACKPOSITION, 0, at);
    SendMessageW(m_tip, TTM_TRACKACTIVATE, TRUE, reinterpret_cast<LPARAM>(&ti));
    m_tipShown = true;
}

void Frame::HideTip() {
    if (m_hwnd) KillTimer(m_hwnd, TmrTip);
    if (m_tip && m_tipShown) {
        TTTOOLINFOW ti{};
        ti.cbSize = sizeof(ti);
        ti.hwnd = m_hwnd;
        ti.uId = 1;
        SendMessageW(m_tip, TTM_TRACKACTIVATE, FALSE, reinterpret_cast<LPARAM>(&ti));
        m_tipShown = false;
    }
}

// =============================================================================================
// Drag & drop target support
// =============================================================================================
int Frame::DropIndexAt(POINT screenPt) const {
    POINT pt = screenPt;
    ScreenToClient(m_hwnd, &pt);
    const int i = ItemAt(pt);
    if (i >= 0) {
        const Item& it = *m_items[i];
        if (!(it.attrs & SFGAO_DROPTARGET) || (m_dragSource && it.selected)) return -1;
        if (IsManualOrder()) {   // manual order: the edges of a cell are for arranging (between the icons)
            const RECT vr = ViewRect();
            RECT rc = it.rc;
            OffsetRect(&rc, vr.left, vr.top - m_scroll);
            if (m_m.grid) {
                const int q = RcW(rc) / 4;
                if (pt.x < rc.left + q || pt.x >= rc.right - q) return -1;
            } else {
                const int q = RcH(rc) / 4;
                if (pt.y < rc.top + q || pt.y >= rc.bottom - q) return -1;
            }
        }
        return i;
    }
    return -1;
}

HRESULT Frame::GetDropTarget(int index, ComPtr<IDropTarget>& out) {
    out.Reset();
    if (!m_folder) return E_FAIL;
    if (index >= 0 && index < (int)m_items.size()) {
        LPCITEMIDLIST c = m_items[index]->child.get();
        return m_folder->GetUIObjectOf(m_hwnd, 1, &c, IID_IDropTarget, nullptr, reinterpret_cast<void**>(out.GetAddressOf()));
    }
    IShellFolder* bg = BackgroundFolder();
    return bg ? bg->CreateViewObject(m_hwnd, IID_PPV_ARGS(&out)) : E_FAIL;
}

void Frame::SetDropHighlight(int index) {
    if (m_dropHighlight == index) return;
    m_dropHighlight = index;
    Invalidate();
}

void Frame::DragAutoScroll(POINT screenPt) {
    POINT pt = screenPt;
    ScreenToClient(m_hwnd, &pt);
    const RECT vr = ViewRect();
    const int zone = Px(28, m_dpi), step = Px(14, m_dpi);
    if (pt.x < vr.left || pt.x >= vr.right) return;
    if (pt.y >= vr.top && pt.y < vr.top + zone) ScrollTo(m_scroll - step, false);
    else if (pt.y < vr.bottom && pt.y >= vr.bottom - zone) ScrollTo(m_scroll + step, false);
}

void Frame::OnDragEnterFrame() {
    m_dragOver = true;
    KillTimer(m_hwnd, TmrPeekClose);
    if (m_s.collapsed && !m_peek) SetPeek(true);
    UpdateGlow();
    UpdateIdle();
    Invalidate();
}

void Frame::OnDragLeaveFrame() {
    m_dragOver = false;
    SetDropHighlight(-2);
    m_dropTabId = 0;
    m_insertMark = -1;
    if (m_peek && m_hwnd) SetTimer(m_hwnd, TmrPeekClose, 600, nullptr);
    UpdateGlow();
    UpdateIdle();
    Invalidate();
}

// =============================================================================================
// Window procedure
// =============================================================================================
LRESULT Frame::WndProc(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(m_hwnd, &ps);
        EndPaint(m_hwnd, &ps);
        Render();
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_NCHITTEST:
        return HTCLIENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_WINDOWPOSCHANGING: {
        // Frames live at desktop level: never let activation or other apps reorder them.
        auto* pos = reinterpret_cast<WINDOWPOS*>(lp);
        if (!App::Get().ZOrderAllowed()) pos->flags |= SWP_NOZORDER;
        return 0;
    }
    case WM_ACTIVATE:
        m_active = LOWORD(wp) != WA_INACTIVE;
        if (!m_active) CancelClickRename();   // (another window came first: no rename starts behind it)
        if (!m_active && m_mode != Mode::None && GetCapture() != m_hwnd) CancelMode();
        UpdateIdle();
        // Left for another window (an item was opened, a click elsewhere): a typed filter ends - the frame never
        // stays half empty on the desktop. (Its own rename box does not count.)
        if (!m_active && TypeFilterActive() && !(m_renameEdit && reinterpret_cast<HWND>(lp) == m_renameEdit)) SetTypeFilter(std::wstring());
        Invalidate();
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(m_hwnd, &pt);
            int edge = 0;
            if (m_mode == Mode::Resizing) edge = m_resizeEdge;
            else if (m_mode == Mode::None) {
                const Hit h = HitTest(pt);
                if (h.kind == HitKind::Resize) edge = h.edge;
            }
            LPCWSTR cur = IDC_ARROW;
            switch (edge) {
            case WMSZ_LEFT: case WMSZ_RIGHT: cur = IDC_SIZEWE; break;
            case WMSZ_TOP: case WMSZ_BOTTOM: cur = IDC_SIZENS; break;
            case WMSZ_TOPLEFT: case WMSZ_BOTTOMRIGHT: cur = IDC_SIZENWSE; break;
            case WMSZ_TOPRIGHT: case WMSZ_BOTTOMLEFT: cur = IDC_SIZENESW; break;
            default: if (m_mode == Mode::Moving) cur = IDC_SIZEALL; break;
            }
            SetCursor(LoadCursorW(nullptr, cur));
            return TRUE;
        }
        break;
    case WM_MOUSEMOVE:
        OnMouseMove(POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
        return 0;
    case WM_MOUSELEAVE:
        m_tracking = false;
        m_mouseInside = false;
        m_titleMaskW = -1;
        KillTimer(m_hwnd, TmrPeekOpen);
        KillTimer(m_hwnd, TmrNoteHover);
        HideTip();
        if (m_mode == Mode::None) m_hot = Hit{};
        if (m_peek) SetTimer(m_hwnd, TmrPeekClose, 450, nullptr);
        UpdateGlow();
        UpdateIdle();
        Invalidate();
        return 0;
    case WM_LBUTTONDOWN:
        OnLButtonDown(POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}, wp);
        return 0;
    case WM_LBUTTONUP:
        OnLButtonUp(POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
        return 0;
    case WM_LBUTTONDBLCLK:
        OnLButtonDblClk(POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}, wp);
        return 0;
    case WM_RBUTTONDOWN:
        OnRButtonDown(POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
        return 0;
    case WM_RBUTTONUP:
        OnRButtonUp(POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
        return 0;
    case WM_XBUTTONUP:
        if (GET_XBUTTON_WPARAM(wp) == XBUTTON1) GoBack();
        return TRUE;
    case WM_MOUSEWHEEL:
        OnMouseWheel(GET_WHEEL_DELTA_WPARAM(wp), GET_KEYSTATE_WPARAM(wp), POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
        return 0;
    case WM_CAPTURECHANGED:
        if (reinterpret_cast<HWND>(lp) != m_hwnd && m_mode != Mode::None) CancelMode();
        return 0;
    case WM_KEYDOWN:
        OnKeyDown(wp);
        return 0;
    case WM_CHAR:
        OnChar((wchar_t)wp);
        return 0;
    case WM_SYSKEYDOWN:
        if (wp == VK_RETURN) { InvokeOnSelection("properties"); return 0; }
        if (wp == VK_LEFT || wp == VK_UP) { GoBack(); return 0; }
        break;
    case WM_CONTEXTMENU: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        if (pt.x == -1 && pt.y == -1) {   // keyboard: Shift+F10 / menu key
            if (m_focus >= 0 && m_focus < (int)m_items.size() && m_items[m_focus]->selected) {
                const RECT vr = ViewRect();
                const RECT& rc = m_items[m_focus]->rc;
                pt = POINT{vr.left + rc.left + RcW(rc) / 2, vr.top + rc.top - m_scroll + RcH(rc) / 2};
                ClientToScreen(m_hwnd, &pt);
                ShowContextMenu(pt, true);
            } else {
                pt = POINT{Px(20, m_dpi), m_m.titleH};
                ClientToScreen(m_hwnd, &pt);
                ShowContextMenu(pt, false);
            }
        }
        return 0;
    }
    case WM_TIMER:
        OnTimer(wp);
        return 0;
    case WM_DF_SHELLNOTIFY: {
        PIDLIST_ABSOLUTE* pidls = nullptr;
        LONG ev = 0;
        std::wstring from, to;
        HANDLE lock = SHChangeNotification_Lock(reinterpret_cast<HANDLE>(wp), static_cast<DWORD>(lp), &pidls, &ev);
        m_notifyAt = GetTickCount64();   // (the registration works)
        ++m_notifyCount;
        m_notifyHeals = 0;
        if (lock) {
            // An item of a frame's own folder renamed (here or in Explorer): it keeps its place in the frame.
            const LONG what = ev & ~SHCNE_INTERRUPT;
            if (HasOwnFolder() && IsItemsView() && (what == SHCNE_RENAMEITEM || what == SHCNE_RENAMEFOLDER) && pidls && pidls[0] && pidls[1]) {
                from = shell::ParsingName(pidls[0]);
                to = shell::ParsingName(pidls[1]);
            }
            SHChangeNotification_Unlock(lock);
        }
        if (!from.empty() && !to.empty() && fileops::SamePath(fileops::ParentOf(from), m_s.folder) &&
            fileops::SamePath(fileops::ParentOf(to), m_s.folder))
            OnOwnItemRenamed(fileops::FileNameOf(from), fileops::FileNameOf(to));
        if (ev & SHCNE_ASSOCCHANGED) ResetIcons();
        SetTimer(m_hwnd, TmrRefresh, 200, nullptr);
        return 0;
    }
    case WM_DF_RENAMEDONE:
        if ((uint32_t)lp == m_renameSession) EndRename(wp != 0);
        return 0;
    case WM_COMMAND:
        // The name being typed: letters its font lacks switch the box to the font they are shown in.
        if (m_renameEdit && reinterpret_cast<HWND>(lp) == m_renameEdit && HIWORD(wp) == EN_CHANGE) {
            UpdateRenameFont();
            return 0;
        }
        break;
    case WM_DPICHANGED: {
        const UINT newDpi = HIWORD(wp);
        const RECT* sug = reinterpret_cast<const RECT*>(lp);
        if (newDpi && newDpi != m_dpi) {
            const UINT old = m_dpi;
            m_dpi = newDpi;
            const int w = MulDiv(RcW(m_s.rect), (int)newDpi, (int)old), h = MulDiv(RcH(m_s.rect), (int)newDpi, (int)old);
            m_s.rect = RECT{sug->left, sug->top, sug->left + w, sug->top + h};
            m_tabMasks.clear();
            OnFontsChanged();
            App::Get().OnFrameGeometryChanged(this);
        }
        return 0;
    }
    case WM_INITMENUPOPUP:
    case WM_DRAWITEM:
    case WM_MEASUREITEM:
    case WM_MENUCHAR:
        if (m_cm3) {
            LRESULT res = 0;
            if (SUCCEEDED(m_cm3->HandleMenuMsg2(msg, wp, lp, &res))) return res;
        } else if (m_cm2) {
            if (SUCCEEDED(m_cm2->HandleMenuMsg(msg, wp, lp))) return msg == WM_INITMENUPOPUP ? 0 : TRUE;
        }
        break;
    case WM_CLOSE:
        return 0;   // frames are removed through their menu, not Alt+F4
    default:
        break;
    }
    return DefWindowProcW(m_hwnd, msg, wp, lp);
}
