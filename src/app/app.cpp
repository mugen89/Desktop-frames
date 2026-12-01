#include "app.h"
#include "frame.h"
#include "jobs.h"
#include "shell.h"
#include "desktopicons.h"
#include "settings_window.h"
#include "updater.h"
#include "hotkeys.h"
#include "rules.h"
#include "layouts.h"
#include "resource.h"
#include <ctime>

const ColorPreset kColorPresets[] = {
    {L"Graphite", RGB(22, 30, 40)},
    {L"Black", RGB(0, 0, 0)},
    {L"Teal", RGB(0, 78, 82)},
    {L"Ocean", RGB(20, 60, 125)},
    {L"Violet", RGB(74, 42, 125)},
    {L"Wine", RGB(112, 28, 46)},
    {L"Forest", RGB(28, 84, 50)},
    {L"Amber", RGB(150, 96, 20)},
    {L"Slate", RGB(84, 92, 106)},
    {L"Snow", RGB(240, 242, 245)},
};
const int kColorPresetCount = (int)(sizeof(kColorPresets) / sizeof(kColorPresets[0]));

namespace {

enum CtrlTimer : UINT_PTR { TmrSave = 1, TmrZCheck, TmrZSoon, TmrSync, TmrSyncVerify, TmrUpdate, TmrMonitors };
enum TrayCmd : UINT {
    CmdNewFrame = 1, CmdNewDesktopFrame, CmdSettings, CmdToggleVisible, CmdLock, CmdDrawToCreate, CmdHoverExpand, CmdSnap,
    CmdPushIcons, CmdAutostart, CmdSaveIcons, CmdRestoreIcons, CmdOpenConfig, CmdAbout, CmdExit, CmdUpdate,
    CmdPeek, CmdRecoverIcons, CmdSortDesktop, CmdLayouts, CmdQuickHideIcons,
    CmdLayoutFirst = 1000   // + index: restore that saved layout
};

constexpr int kHotkeyBase = 0x4446;   // RegisterHotKey ids: base + App::HotkeyId

// Quick-hide may hide the desktop's icon view; if DeskFrames ever crashes, it must not stay hidden.
std::atomic<HWND> g_hiddenDesktopList{nullptr};

LONG WINAPI CrashFilter(EXCEPTION_POINTERS*) {
    if (HWND lv = g_hiddenDesktopList.load()) ShowWindow(lv, SW_SHOWNA);
    return EXCEPTION_CONTINUE_SEARCH;
}

constexpr UINT kFirstUpdateCheckMs = 45 * 1000;        // after start: let the desktop settle first
constexpr UINT kUpdateTimerMs = 60 * 60 * 1000;        // then look every hour whether a check is due
constexpr int64_t kUpdateIntervalSec = 20 * 60 * 60;   // checks are ~daily

// Read by icon jobs when they run (see App::ManagedSnapshot).
deskicons::ManagedFn HeldIcons() {
    return []() { return App::Get().ManagedSnapshot(); };
}

int CALLBACK EnumFontProc(const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM lp) {
    *reinterpret_cast<bool*>(lp) = true;
    return 0;
}

UINT MonitorDpi(POINT pt) {
    UINT x = 96, y = 96;
    if (FAILED(GetDpiForMonitor(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), MDT_EFFECTIVE_DPI, &x, &y))) x = 96;
    return x;
}

} // namespace

// =============================================================================================
// FontSet
// =============================================================================================
FontSet::~FontSet() {
    for (HFONT f : {label, bold, glyph, glyphSmall})
        if (f) DeleteObject(f);
}

const Mask& FontSet::GlyphMask(wchar_t ch, bool isSmall) {
    const uint32_t key = (uint32_t)ch | (isSmall ? 0x10000u : 0u);
    auto it = glyphs.find(key);
    if (it != glyphs.end()) return it->second;
    Mask& m = glyphs[key];
    App::Get().Text().Render(isSmall ? glyphSmall : glyph, std::wstring(1, ch), Px(64, dpi), 0, DT_SINGLELINE | DT_NOPREFIX | DT_LEFT, m);
    return m;
}

// =============================================================================================
// App lifetime
// =============================================================================================
App& App::Get() {
    static App app;
    return app;
}

bool App::Init(HINSTANCE inst) {
    m_inst = inst;
    for (COLORREF& c : m_customColors) c = RGB(255, 255, 255);
    m_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = &App::CtrlProc;
    wc.hInstance = inst;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(IDI_APP));
    const std::wstring ctrlClass = ControllerClassName();
    wc.lpszClassName = ctrlClass.c_str();
    if (!RegisterClassExW(&wc)) return false;
    // A hidden top-level window (not message-only) so it receives TaskbarCreated / setting broadcasts.
    m_ctrl = CreateWindowExW(WS_EX_TOOLWINDOW, ctrlClass.c_str(), DF_PRODUCT_NAME, WS_POPUP, 0, 0, 0, 0,
                             nullptr, nullptr, inst, nullptr);
    if (!m_ctrl) return false;
    if (m_msgTaskbarCreated) ChangeWindowMessageFilterEx(m_ctrl, m_msgTaskbarCreated, MSGFLT_ALLOW, nullptr);

    m_glyphFont = CheckGlyphFont();
    if (!m_workers.Start(2, m_ctrl)) return false;
    m_cfg.Load();
    deskicons::SetParkedListFile(Config::Directory() + L"\\parked-icons.txt");   // the icons DeskFrames hid

    // The running marker exists while DeskFrames runs. Left behind, the last run did not end normally
    // (crash, ended by force): desktop icons it hid may still be hidden - bring them back first.
    const std::wstring marker = RunningMarker();
    m_crashed = GetFileAttributesW(marker.c_str()) != INVALID_FILE_ATTRIBUTES;
    SHCreateDirectoryExW(nullptr, Config::Directory().c_str(), nullptr);
    HANDLE mf = CreateFileW(marker.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (mf != INVALID_HANDLE_VALUE) {
        const std::string pid = std::to_string(GetCurrentProcessId());
        DWORD written = 0;
        WriteFile(mf, pid.data(), (DWORD)pid.size(), &written, nullptr);
        CloseHandle(mf);
    }
    SetUnhandledExceptionFilter(&CrashFilter);

    RefreshDesktopWindows();
    if (m_crashed) {
        Log(L"the last run did not end normally: checking the desktop icons");
        m_desktopFramesUsed = true;                 // the first sync puts back icons that no frame holds
        ShowDesktopIcons(m_desk.listView, true);    // quick-hide may have hidden them
    }
    m_ready = true;

    for (const auto& fs : m_cfg.frames) {
        auto f = std::make_unique<Frame>(fs);
        f->Create();
        m_frames.push_back(std::move(f));   // kept even if creation failed so its settings are not lost
    }
    // Started with other monitors than last time: frames go where they were with these monitors.
    m_monitorSetup = layouts::MonitorSetup();
    if (m_cfg.global.monitorLayouts && !m_cfg.global.monitorSetup.empty() && m_cfg.global.monitorSetup != m_monitorSetup) {
        std::vector<layouts::FramePlace> places;
        if (layouts::LoadPlaces(m_monitorSetup, places)) ApplyPlaces(places);
    }
    UpdateManagedSnapshot();

    const bool firstRun = !m_cfg.global.welcomed;
    AddTrayIcon();
    if (m_crashed) {
        ShowBalloon(Balloon::Info, L"DeskFrames was not closed properly",
                    L"Desktop icons that it had hidden are shown again. Your frames are as they were.");
        m_cfg.global.welcomed = true;
        SaveSoon();
    } else if (firstRun) {
        m_cfg.global.welcomed = true;
        ShowBalloon(Balloon::Welcome, L"DeskFrames is running",
                    L"Right-click and drag on an empty part of the desktop to draw a frame. Right-click this icon for options.");
        SaveSoon();
    } else {
        // LastVersion is saved since 1.3.0: missing means DeskFrames was updated from an older version.
        const update::Version last = update::ParseVersion(m_cfg.global.lastVersion);
        if (!last.valid || update::CompareVersions(update::CurrentVersion(), last) > 0)
            ShowBalloon(Balloon::Updated, L"DeskFrames was updated", L"You are now using DeskFrames " DF_VERSION_STR L".");
    }
    if (m_cfg.global.lastVersion != DF_VERSION_STR) {
        m_cfg.global.lastVersion = DF_VERSION_STR;
        SaveSoon();
    }
    update::Updater::Get().Init(m_ctrl, [this](update::Change c) { OnUpdateChanged(c); });
    SetTimer(m_ctrl, TmrUpdate, kFirstUpdateCheckMs, nullptr);
    UpdateDesktopHook();
    RegisterHotkeys();
    m_fgHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, &App::WinEventProc, 0, 0,
                               WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    SetTimer(m_ctrl, TmrZCheck, 2000, nullptr);
    EnsureZOrder();
    RegisterDesktopNotify();
    HookDesktopList();
    RequestIconSync(300);   // hide the icons that desktop item frames hold
    return true;
}

int App::Run() {
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (SettingsWindow::PreTranslate(&msg)) continue;   // keyboard navigation in the settings window
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return (int)msg.wParam;
}

void App::Shutdown() {
    EndPeek();
    m_shuttingDown = true;
    m_stopping = true;   // ends the icon watcher (worker thread)
    update::Updater::Get().Shutdown();   // stops a running check or download
    SettingsWindow::Close();
    if (m_ctrl)
        for (int i = 0; i < HotkeyCount; ++i) UnregisterHotKey(m_ctrl, kHotkeyBase + i);
    if (m_fgHook) { UnhookWinEvent(m_fgHook); m_fgHook = nullptr; }
    if (m_listHook) { UnhookWinEvent(m_listHook); m_listHook = nullptr; }
    if (m_desktopNotify) { SHChangeNotifyDeregister(m_desktopNotify); m_desktopNotify = 0; }
    m_gesture.Stop();
    m_overlay.Hide();
    if (m_ctrl) {
        KillTimer(m_ctrl, TmrSave);
        KillTimer(m_ctrl, TmrZCheck);
        KillTimer(m_ctrl, TmrZSoon);
        KillTimer(m_ctrl, TmrSync);
        KillTimer(m_ctrl, TmrSyncVerify);
        KillTimer(m_ctrl, TmrUpdate);
        KillTimer(m_ctrl, TmrMonitors);
    }
    SaveNow();
    if (m_ready) ReleaseAllForExit();   // icons held by frames come back to the desktop while DeskFrames is not running
    if (m_hiddenList) {                 // quick-hide: the other desktop icons too
        ShowDesktopIcons(m_hiddenList, true);
        m_hiddenList = nullptr;
        g_hiddenDesktopList = nullptr;
    }
    for (auto& f : m_frames) f->Destroy();
    m_frames.clear();
    if (m_peekOverlay) {
        DestroyWindow(m_peekOverlay);
        m_peekOverlay = nullptr;
    }
    m_workers.Stop();
    if (m_ready) DeleteFileW(RunningMarker().c_str());   // ended normally
    if (m_ctrl) {
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = m_ctrl;
        nid.uID = 1;
        Shell_NotifyIconW(NIM_DELETE, &nid);
        DestroyWindow(m_ctrl);
        m_ctrl = nullptr;
    }
    if (m_trayIcon) { DestroyIcon(m_trayIcon); m_trayIcon = nullptr; }
    m_fonts.clear();
    for (auto& kv : m_fontCache)
        if (kv.second.font) DeleteObject(kv.second.font);
    m_fontCache.clear();
    m_ready = false;
}

// =============================================================================================
// Shared resources
// =============================================================================================
bool App::CheckGlyphFont() {
    LOGFONTW lf{};
    lf.lfCharSet = DEFAULT_CHARSET;
    wcscpy_s(lf.lfFaceName, L"Segoe MDL2 Assets");
    bool found = false;
    HDC dc = GetDC(nullptr);
    EnumFontFamiliesExW(dc, &lf, &EnumFontProc, reinterpret_cast<LPARAM>(&found), 0);
    ReleaseDC(nullptr, dc);
    return found;
}

FontSet& App::Fonts(UINT dpi) {
    if (!dpi) dpi = 96;
    auto it = m_fonts.find(dpi);
    if (it != m_fonts.end()) return *it->second;
    auto fs = std::make_unique<FontSet>();
    fs->dpi = dpi;
    LOGFONTW lf{};
    if (!SystemParametersInfoForDpi(SPI_GETICONTITLELOGFONT, sizeof(lf), &lf, 0, dpi)) {
        lf.lfHeight = -MulDiv(9, (int)dpi, 72);
        lf.lfWeight = FW_NORMAL;
        wcscpy_s(lf.lfFaceName, L"Segoe UI");
    }
    lf.lfQuality = ANTIALIASED_QUALITY;   // grayscale AA: we composite text ourselves
    fs->label = CreateFontIndirectW(&lf);
    LOGFONTW b = lf;
    b.lfWeight = FW_SEMIBOLD;
    fs->bold = CreateFontIndirectW(&b);
    LOGFONTW g{};
    g.lfHeight = -Px(12, dpi);
    g.lfWeight = FW_NORMAL;
    g.lfCharSet = DEFAULT_CHARSET;
    g.lfQuality = ANTIALIASED_QUALITY;
    wcscpy_s(g.lfFaceName, m_glyphFont ? L"Segoe MDL2 Assets" : L"Segoe UI Symbol");
    fs->glyph = CreateFontIndirectW(&g);
    g.lfHeight = -Px(9, dpi);
    fs->glyphSmall = CreateFontIndirectW(&g);
    fs->lineH = std::max(1, m_text.LineHeight(fs->label));
    FontSet& ref = *fs;
    m_fonts[dpi] = std::move(fs);
    return ref;
}

LOGFONTW App::IconTitleFont(UINT dpi) const {
    LOGFONTW lf{};
    if (!SystemParametersInfoForDpi(SPI_GETICONTITLELOGFONT, sizeof(lf), &lf, 0, dpi ? dpi : 96)) {
        lf.lfHeight = -MulDiv(9, (int)(dpi ? dpi : 96), 72);
        lf.lfWeight = FW_NORMAL;
        wcscpy_s(lf.lfFaceName, L"Segoe UI");
    }
    return lf;
}

const FontInfo& App::GetFont(const std::wstring& face, int heightPx, int weight) {
    std::wstring realFace = face;
    if (realFace.empty()) realFace = IconTitleFont(96).lfFaceName;
    const std::wstring key = realFace + L"|" + std::to_wstring(heightPx) + L"|" + std::to_wstring(weight);
    auto it = m_fontCache.find(key);
    if (it != m_fontCache.end()) return it->second;
    LOGFONTW lf{};
    lf.lfHeight = heightPx;
    lf.lfWeight = weight;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = ANTIALIASED_QUALITY;   // grayscale AA: frames composite text themselves
    lf.lfOutPrecision = OUT_TT_PRECIS;
    wcsncpy_s(lf.lfFaceName, realFace.c_str(), _TRUNCATE);
    FontInfo fi;
    fi.font = CreateFontIndirectW(&lf);
    if (!fi.font) {
        wcscpy_s(lf.lfFaceName, L"Segoe UI");
        fi.font = CreateFontIndirectW(&lf);
    }
    fi.lineH = std::max(1, m_text.LineHeight(fi.font));
    return m_fontCache.emplace(key, fi).first->second;
}

wchar_t App::GlyphChar(Glyph g) const {
    if (m_glyphFont) {
        switch (g) {
        case Glyph::Back: return 0xE74A;       // Up
        case Glyph::Collapse: return 0xE70E;   // ChevronUp
        case Glyph::Expand: return 0xE70D;     // ChevronDown
        case Glyph::More: return 0xE712;       // More
        case Glyph::Close: return 0xE8BB;      // ChromeClose
        case Glyph::SortUp: return 0xE70E;
        case Glyph::SortDown: return 0xE70D;
        }
    }
    switch (g) {
    case Glyph::Back: return 0x2191;
    case Glyph::Collapse: return 0x25B4;
    case Glyph::Expand: return 0x25BE;
    case Glyph::More: return 0x2026;
    case Glyph::Close: return 0x2715;
    case Glyph::SortUp: return 0x25B4;
    case Glyph::SortDown: return 0x25BE;
    }
    return L'?';
}

void App::OnFontsChanged() {
    m_fonts.clear();
    for (auto& f : m_frames) f->OnFontsChanged();
}

// =============================================================================================
// Desktop integration
// =============================================================================================
void App::RefreshDesktopWindows() {
    m_desk = FindDesktopWindows();
    m_gesture.SetDesktop(m_desk);
    if (m_ready && m_desk.listView != m_hookedList) {   // new desktop (Explorer restarted): watch it, re-hide icons
        HookDesktopList();
        RequestIconSync(1500);
        if (m_quickHidden) {   // the new desktop shows its icons: show the frames as well
            m_hiddenList = nullptr;
            g_hiddenDesktopList = nullptr;
            SetQuickHidden(false);
        }
    }
}

// A desktop refresh (F5, Explorer reloading the view) deletes and re-adds every icon of the desktop list
// view, at the positions Explorer remembers - which brings parked icons back. The list view reports that
// with accessibility events (EVENT_OBJECT_CREATE/REORDER...); moving icons with LVM_SETITEMPOSITION does
// not raise any, so there is no feedback loop. An out-of-context hook is cheap: Explorer posts the events.
void App::HookDesktopList() {
    if (m_listHook && m_hookedList == m_desk.listView && m_hookedList && IsWindow(m_hookedList)) return;
    if (m_listHook) { UnhookWinEvent(m_listHook); m_listHook = nullptr; }
    m_hookedList = m_desk.listView;
    if (!m_hookedList) return;
    DWORD pid = 0;
    const DWORD tid = GetWindowThreadProcessId(m_hookedList, &pid);
    if (tid)
        m_listHook = SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_REORDER, nullptr, &App::DeskListEventProc, pid, tid,
                                     WINEVENT_OUTOFCONTEXT);
    Log(L"desktop list view %p hooked=%d", (void*)m_hookedList, m_listHook ? 1 : 0);
}

void CALLBACK App::DeskListEventProc(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG obj, LONG child, DWORD, DWORD) {
    App& app = Get();
    if (app.m_shuttingDown || !app.m_ready || hwnd != app.m_hookedList || obj != OBJID_CLIENT) return;
    if (LogEnabled()) {   // one line per burst
        static ULONGLONG last = 0;
        const ULONGLONG now = GetTickCount64();
        if (now - last > 500) Log(L"desktop list view changed (event 0x%04lx, item %ld)", event, child);
        last = now;
    }
    app.RequestIconSync(250);
    // After a rebuild, Explorer (or another desktop tool) may put icons back more than once during the next
    // second or two, without any event: watch them closely for a moment.
    app.SettleIcons();
}

void App::SettleIcons(bool afterRelease) {
    m_settleUntil = GetTickCount64() + 3500;
    if (!afterRelease && ManagedSnapshot()->empty()) return;   // nothing parked to look after
    if (m_settling.exchange(true)) return;                     // a running watcher sees the new end
    const bool push = m_cfg.global.pushIcons && m_framesVisible;
    std::vector<RECT> frames = VisibleFrameRects();
    std::vector<RECT> others = OtherDesktopWindows();
    const std::wstring snapshot = Config::Directory() + L"\\desktop-icons-before-deskframes.txt";
    RunOnWorker([frames, others, push, snapshot]() {
        App& app = App::Get();
        int fixes = 0;
        while (!app.m_stopping && GetTickCount64() < app.m_settleUntil) {
            Sleep(150);
            if (!app.m_stopping && deskicons::HeldIconsDisturbed() &&
                deskicons::Sync(frames, others, push, HeldIcons(), snapshot) > 0)
                ++fixes;
        }
        if (fixes) Log(L"icons: settled (%d correction(s))", fixes);
        app.m_settling = false;
    });
}

HWND App::DesktopHost() {
    if (!m_desk.host || !IsWindow(m_desk.host) || !m_desk.defView || !IsWindow(m_desk.defView) ||
        GetParent(m_desk.defView) != m_desk.host)
        RefreshDesktopWindows();
    return m_desk.host;
}

bool App::IsOwnWindow(HWND h) const {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    return pid == GetCurrentProcessId();
}

bool App::IsFrameWindow(HWND h) const {
    for (const auto& f : m_frames)
        if (f->Hwnd() == h) return true;
    return false;
}

// A real application window (as opposed to desktop widgets such as other frames, Rainmeter skins, ...).
static bool IsAppWindow(HWND w) {
    if (!IsWindowVisible(w) || IsIconic(w)) return false;
    const LONG_PTR style = GetWindowLongPtrW(w, GWL_STYLE), ex = GetWindowLongPtrW(w, GWL_EXSTYLE);
    if (ex & WS_EX_TOOLWINDOW) return false;
    if ((style & WS_CAPTION) != WS_CAPTION && !(ex & WS_EX_APPWINDOW)) return false;
    BOOL cloaked = FALSE;
    if (SUCCEEDED(DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return false;
    return true;
}

bool App::IsAboveDesktop(HWND hwnd, HWND host) const {
    // Walk down the z-order from the frame. It is placed correctly if it is above the desktop and
    // does not cover any application window. Other desktop-level widgets in between are fine, so
    // DeskFrames never fights with them over the z-order.
    int guard = 0;
    for (HWND w = GetWindow(hwnd, GW_HWNDNEXT); w && guard < 4096; w = GetWindow(w, GW_HWNDNEXT), ++guard) {
        if (w == host) return true;
        if (!IsOwnWindow(w) && IsAppWindow(w)) return false;
    }
    return false;   // the desktop is above us ("Show desktop")
}

void App::PlaceAboveDesktop(HWND hwnd) {
    if (!hwnd) return;
    HWND host = DesktopHost();
    HWND after = HWND_BOTTOM;
    if (host && IsWindow(host)) {
        HWND above = GetWindow(host, GW_HWNDPREV);
        if (above == hwnd) return;
        if (!above || (GetWindowLongW(above, GWL_EXSTYLE) & WS_EX_TOPMOST)) after = HWND_TOP;
        else after = above;
    }
    const bool prev = m_allowZ;
    m_allowZ = true;
    SetWindowPos(hwnd, after, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    m_allowZ = prev;
}

void App::EnsureZOrder() {
    if (m_inZOrder || m_shuttingDown || !m_ready || m_peeking) return;   // (Peek keeps them above the windows)
    HWND host = DesktopHost();
    if (!host) return;
    m_inZOrder = true;
    for (auto& f : m_frames) {
        HWND h = f->Hwnd();
        if (!h || !IsWindowVisible(h)) continue;
        if (!IsAboveDesktop(h, host)) PlaceAboveDesktop(h);
    }
    m_inZOrder = false;
}

void App::RaiseAmongFrames(HWND hwnd) {
    if (!hwnd || m_frames.size() < 2) return;
    HWND top = nullptr;
    for (HWND w = GetTopWindow(nullptr); w; w = GetWindow(w, GW_HWNDNEXT)) {
        if (w == hwnd) return;   // already above every other frame
        if (IsFrameWindow(w) && IsWindowVisible(w)) { top = w; break; }
    }
    if (!top) return;
    HWND above = GetWindow(top, GW_HWNDPREV);
    HWND after = (above && !(GetWindowLongW(above, GWL_EXSTYLE) & WS_EX_TOPMOST)) ? above : HWND_TOP;
    const bool prev = m_allowZ;
    m_allowZ = true;
    SetWindowPos(hwnd, after, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    m_allowZ = prev;
}

void CALLBACK App::WinEventProc(HWINEVENTHOOK, DWORD event, HWND, LONG, LONG, DWORD, DWORD) {
    if (event != EVENT_SYSTEM_FOREGROUND) return;
    App& app = Get();
    if (app.m_shuttingDown || !app.m_ctrl) return;
    // Another program came to the front (e.g. something opened from a frame): Peek is over.
    if (app.m_peeking) app.EndPeek();
    // "Show desktop" raises the desktop window; keep the frames directly above it.
    app.EnsureZOrder();
    SetTimer(app.m_ctrl, TmrZSoon, 250, nullptr);
}

void App::OnDeskDrag(WPARAM phase, POINT pt) {
    auto norm = [](POINT a, POINT b) {
        return RECT{std::min(a.x, b.x), std::min(a.y, b.y), std::max(a.x, b.x), std::max(a.y, b.y)};
    };
    switch (phase) {
    case DesktopGesture::Begin:
        m_dragStart = pt;
        m_overlay.Show(RECT{pt.x, pt.y, pt.x + 2, pt.y + 2});
        break;
    case DesktopGesture::Move:
        m_overlay.Show(norm(m_dragStart, DesktopGestureTakeLatestPoint()));
        break;
    case DesktopGesture::End: {
        m_overlay.Hide();
        const RECT drawn = norm(m_dragStart, pt);
        RECT r = drawn;
        const UINT dpi = MonitorDpi(pt);
        if (RcW(r) < Px(48, dpi) || RcH(r) < Px(32, dpi)) break;   // tiny drag: probably accidental
        r.right = std::max((int)r.right, (int)r.left + Px(180, dpi));
        r.bottom = std::max((int)r.bottom, (int)r.top + Px(120, dpi));
        // The new frame asks what to show. Drawn around desktop icons, it offers to keep them (like a fence).
        if (Frame* f = CreateFrame(r, std::wstring())) FindEnclosedIcons(f->Id(), drawn);
        break;
    }
    case DesktopGesture::Cancel:
        m_overlay.Hide();
        break;
    case DesktopGesture::Click:
        DesktopGesture::ReplayRightClick();   // plain right click: let the desktop show its menu
        break;
    case DesktopGesture::DoubleClick:         // on an empty spot of the desktop: quick-hide
        if (m_cfg.global.quickHide && !m_frames.empty()) SetQuickHidden(!m_quickHidden);
        break;
    default:
        break;
    }
}

// =============================================================================================
// Frames
// =============================================================================================
Frame* App::FindFrame(int id) const {
    for (const auto& f : m_frames)
        if (f->Id() == id) return f.get();
    return nullptr;
}

void App::FindEnclosedIcons(int frameId, RECT drawn) {
    RunOnWorker([frameId, drawn]() {
        std::vector<std::wstring> names = deskicons::ItemsInRect(drawn);
        Log(L"frame %d: drawn around %zu desktop icon(s)", frameId, names.size());
        if (names.empty()) return;
        RunOnUi([frameId, names]() {
            if (Frame* f = App::Get().FindFrame(frameId)) f->SetEnclosedItems(names);
        });
    }, true);
}

Frame* App::CreateFrame(const RECT& rc, const std::wstring& folder, FrameKind kind) {
    FrameSettings s;
    if (!m_frames.empty()) CopyStyle(m_frames.back()->Settings(), s);   // inherit the look of the newest frame
    s.collapsed = false;
    s.id = m_cfg.global.nextId++;
    s.kind = kind;
    s.folder = kind == FrameKind::Folder ? folder : std::wstring();
    s.items.clear();
    s.title.clear();
    s.rect = rc;
    if (kind == FrameKind::DesktopItems) s.sort = SortKey::Manual;   // icons stay where they are put
    auto f = std::make_unique<Frame>(s);
    if (!f->Create()) return nullptr;
    Frame* p = f.get();
    m_frames.push_back(std::move(f));
    if (kind == FrameKind::DesktopItems) m_desktopFramesUsed = true;
    if (m_quickHidden) SetQuickHidden(false);
    else if (!m_framesVisible) SetFramesVisible(true);
    EnsureZOrder();
    SaveSoon();
    RequestIconSync();
    OnFramesChanged();
    return p;
}

void App::RemoveFrame(Frame* f, bool confirm) {
    if (!f) return;
    if (confirm) {
        const std::wstring ask = f->IsTabbed() ? L"Remove the tab “" + f->DisplayTitle() + L"” from this frame?"
                                               : std::wstring(L"Remove this frame from the desktop?");
        std::wstring msg = ask + L"\n\nThe folder and its files are not affected.";
        if (f->IsDesktopFrame()) {
            const size_t n = f->Settings().items.size();
            msg = n == 0 ? ask
                : n == 1 ? ask + L"\n\nThe icon in it goes back to the desktop. No files are deleted."
                         : ask + L"\n\nThe " + std::to_wstring(n) + L" icons in it go back to the desktop. No files are deleted.";
        }
        if (MessageBoxW(f->Hwnd(), msg.c_str(), DF_PRODUCT_NAME, MB_OKCANCEL | MB_ICONQUESTION) != IDOK) return;
    }
    DetachFromGroup(f);   // a tab: the frame shows its next tab
    f->SetVisible(false);
    // Destroyed later from the controller so we never delete a frame inside its own window procedure.
    PostMessageW(m_ctrl, WM_DF_REMOVEFRAME, (WPARAM)f->Id(), 0);
}

void App::RemoveGroup(Frame* f, bool confirm) {
    if (!f) return;
    if (!f->IsTabbed()) { RemoveFrame(f, confirm); return; }
    const std::vector<Frame*> members = GroupMembers(f->Group());
    if (confirm) {
        size_t icons = 0;
        for (const Frame* m : members) icons += m->IsDesktopFrame() ? m->Settings().items.size() : 0;
        std::wstring msg = L"Remove this frame and all its " + std::to_wstring(members.size()) +
                           L" tabs from the desktop?\n\nFolders and files are not affected.";
        if (icons == 1) msg += L" The desktop icon in it goes back to the desktop.";
        else if (icons > 1) msg += L" The " + std::to_wstring(icons) + L" desktop icons in it go back to the desktop.";
        if (MessageBoxW(f->Hwnd(), msg.c_str(), DF_PRODUCT_NAME, MB_OKCANCEL | MB_ICONQUESTION) != IDOK) return;
    }
    for (Frame* m : members) {
        m->SetTabState(0, 0, false);
        m->SetVisible(false);
        PostMessageW(m_ctrl, WM_DF_REMOVEFRAME, (WPARAM)m->Id(), 0);
    }
}

void App::CloseFromTitleBar(Frame* f) {
    if (!f) return;
    if (f->NeedsFolder()) { RemoveFrame(f, false); return; }   // nothing chosen yet: just close it
    if (!f->IsTabbed()) { RemoveFrame(f, true); return; }
    const size_t n = GroupMembers(f->Group()).size();
    const std::wstring tabText = L"Remove this tab\n“" + f->DisplayTitle() + L"” - the other tabs stay";
    const std::wstring allText = L"Remove the whole frame\nAll " + std::to_wstring(n) + L" tabs";
    TASKDIALOG_BUTTON buttons[] = {{101, tabText.c_str()}, {102, allText.c_str()}};
    TASKDIALOGCONFIG tdc{};
    tdc.cbSize = sizeof(tdc);
    tdc.hwndParent = f->Hwnd();
    tdc.hInstance = m_inst;
    tdc.dwFlags = TDF_USE_COMMAND_LINKS | TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    tdc.dwCommonButtons = TDCBF_CANCEL_BUTTON;
    tdc.pszWindowTitle = DF_PRODUCT_NAME;
    tdc.pszMainInstruction = L"Remove a tab or the whole frame?";
    tdc.pszContent = L"Folders and files are not affected. Desktop icons in what you remove go back to the desktop.";
    tdc.cButtons = ARRAYSIZE(buttons);
    tdc.pButtons = buttons;
    tdc.nDefaultButton = IDCANCEL;
    int pressed = IDCANCEL;
    if (FAILED(TaskDialogIndirect(&tdc, &pressed, nullptr, nullptr))) pressed = IDCANCEL;
    if (pressed == 101) RemoveFrame(f, false);
    else if (pressed == 102) RemoveGroup(f, false);
}

void App::NewFrameInteractive(HWND owner) {
    if (owner) ForceForeground(owner);
    std::wstring path;
    if (!PickFolder(owner, KnownFolderPath(FOLDERID_Desktop), L"Choose a folder for the new frame", path)) return;
    CreateFrame(DefaultFrameRect(), path);
}

void App::NewDesktopFrame() {
    if (Frame* f = CreateFrame(DefaultFrameRect(), std::wstring(), FrameKind::DesktopItems)) {
        ForceForeground(f->Hwnd());
        f->BeginTitleRename();
    }
}

RECT App::DefaultFrameRect() const {
    POINT pt;
    GetCursorPos(&pt);
    const RECT wa = WorkAreaFromPoint(pt);
    const UINT dpi = MonitorDpi(pt);
    const int w = Px(440, dpi), h = Px(280, dpi), step = Px(36, dpi);
    const int k = (int)(m_frames.size() % 8);
    const int x = std::max((int)wa.left, std::min((int)wa.left + Px(80, dpi) + k * step, (int)wa.right - w));
    const int y = std::max((int)wa.top, std::min((int)wa.top + Px(80, dpi) + k * step, (int)wa.bottom - h));
    return RECT{x, y, x + w, y + h};
}

void App::UpdateFrames(int id, const std::function<void(FrameSettings&)>& change) {
    bool renamed = false;
    for (auto& f : m_frames) {
        if (id != 0 && f->Id() != id) continue;
        FrameSettings s = f->Settings();
        change(s);
        renamed |= s.title != f->Settings().title || s.folder != f->Settings().folder;
        f->ApplySettings(s);
        if (id != 0) OnFrameLookChanged(f.get());   // the other tabs of a frame share its look
    }
    SaveSoon();
    if (renamed) OnFramesChanged();
}

void App::SetFramesVisible(bool visible) {
    m_framesVisible = visible;
    for (auto& f : m_frames) f->SetVisible(visible);
    if (visible) {
        EnsureZOrder();
        RequestIconSync();
    }
}

void App::SetDrawToCreate(bool on) {
    m_cfg.global.drawToCreate = on;
    UpdateDesktopHook();
    SaveSoon();
}

void App::UpdateDesktopHook() {
    m_gesture.SetEnabled(m_cfg.global.drawToCreate);
    m_gesture.SetDoubleClickEnabled(m_cfg.global.quickHide);
    const bool needed = m_cfg.global.drawToCreate || m_cfg.global.quickHide;
    if (needed && !m_gesture.Running()) m_gesture.Start(m_ctrl);
    else if (!needed && m_gesture.Running()) m_gesture.Stop();
}

void App::SetPushIcons(bool on) {
    m_cfg.global.pushIcons = on;
    if (on) RequestIconSync();
    SaveSoon();
}

std::vector<RECT> App::FrameRects(const Frame* except) const {
    std::vector<RECT> v;
    for (const auto& f : m_frames)
        if (f.get() != except && f->Hwnd() && f->IsShown()) v.push_back(f->WindowRect());
    return v;
}

void App::SaveSoon() {
    if (m_ctrl) SetTimer(m_ctrl, TmrSave, 800, nullptr);
}

void App::SaveNow() {
    if (!m_ready) return;   // never overwrite the config with a half-initialized state
    m_cfg.frames.clear();
    for (const auto& f : m_frames) {
        FrameSettings s = f->Settings();
        if (IsUnfinished(s)) continue;   // folder not chosen yet
        if (s.group) {   // the tabs of a frame are where its shown tab is
            if (const Frame* a = ActiveTab(s.group)) {
                s.rect = a->Settings().rect;
                s.collapsed = a->Settings().collapsed;
            }
        }
        m_cfg.frames.push_back(s);
    }
    m_cfg.global.monitorSetup = m_monitorSetup;   // the monitors these frame places belong to
    m_cfg.Save();
    // Frame places per monitor setup - not while a monitor change is still being handled (the frames are
    // still placed for the old monitors then).
    if (m_cfg.global.monitorLayouts && !m_monitorSetup.empty() && layouts::MonitorSetup() == m_monitorSetup) {
        std::vector<layouts::FramePlace> places;
        for (const auto& s : m_cfg.frames) places.push_back(layouts::FramePlace{s.id, s.rect, s.collapsed});
        layouts::SavePlaces(m_monitorSetup, places);
    }
}

// =============================================================================================
// Tabs
// =============================================================================================
std::vector<Frame*> App::GroupMembers(int group) const {
    std::vector<Frame*> v;
    if (!group) return v;
    for (const auto& f : m_frames)
        if (f->Group() == group) v.push_back(f.get());
    std::stable_sort(v.begin(), v.end(), [](const Frame* a, const Frame* b) { return a->Settings().tab < b->Settings().tab; });
    return v;
}

Frame* App::ActiveTab(int group) const {
    if (!group) return nullptr;
    Frame* first = nullptr;
    for (const auto& f : m_frames) {
        if (f->Group() != group) continue;
        if (f->Settings().activeTab) return f.get();
        if (!first || f->Settings().tab < first->Settings().tab) first = f.get();
    }
    return first;
}

void App::PlaceBelow(HWND h, HWND ref) {
    if (!h || !ref || h == ref) return;
    const bool prev = m_allowZ;
    m_allowZ = true;
    SetWindowPos(h, ref, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    m_allowZ = prev;
}

void App::SwitchTab(Frame* to) {
    if (!to || !to->IsTabbed() || to->IsActiveTab()) return;
    const int gid = to->Group();
    Frame* from = ActiveTab(gid);
    if (!from || from == to) return;
    const bool hadFocus = from->Hwnd() && GetForegroundWindow() == from->Hwnd();
    for (Frame* m : GroupMembers(gid)) m->SetTabState(gid, m->Settings().tab, m == to);
    to->SetPrevTabId(from->Id());
    // The new tab appears right under the shown one, in the same place; then the old one goes away.
    to->SetGeometry(from->Settings().rect, from->Settings().collapsed, from->IsPeeking());
    PlaceBelow(to->Hwnd(), from->Hwnd());
    to->SetTabHidden(false);
    from->SetTabHidden(true);
    if (hadFocus && to->Hwnd()) {
        SetForegroundWindow(to->Hwnd());
        SetFocus(to->Hwnd());
    }
    Log(L"tabs: group %d shows frame %d", gid, to->Id());
    SaveSoon();
}

void App::SwitchTabBy(Frame* from, int delta, bool wrap) {
    if (!from || !from->IsTabbed() || !delta) return;
    const std::vector<Frame*> members = GroupMembers(from->Group());
    const int n = (int)members.size();
    if (n < 2) return;
    const auto it = std::find(members.begin(), members.end(), ActiveTab(from->Group()));
    const int i = it == members.end() ? 0 : (int)(it - members.begin());
    const int j = wrap ? ((i + delta) % n + n) % n : Clamp(i + delta, 0, n - 1);
    if (j != i) SwitchTab(members[j]);
}

void App::DetachFromGroup(Frame* f) {
    if (!f || !f->IsTabbed()) return;
    const int gid = f->Group();
    std::vector<Frame*> members = GroupMembers(gid);
    const bool wasActive = f->IsActiveTab();
    const auto it = std::find(members.begin(), members.end(), f);
    const int pos = it == members.end() ? 0 : (int)(it - members.begin());
    if (it != members.end()) members.erase(it);
    const RECT rect = f->Settings().rect;
    const bool collapsed = f->Settings().collapsed, peek = f->IsPeeking();
    f->SetTabState(0, 0, false);
    if (members.empty()) return;
    // The shown tab went away: show the one that was shown before it (if it is still there), else its neighbor.
    Frame* next = nullptr;
    if (wasActive) {
        Frame* prev = f->PrevTabId() ? FindFrame(f->PrevTabId()) : nullptr;
        next = (prev && std::find(members.begin(), members.end(), prev) != members.end())
                   ? prev : members[std::min(pos, (int)members.size() - 1)];
    } else {
        next = ActiveTab(gid);
    }
    if (!next) next = members.front();
    const bool single = members.size() == 1;   // one tab left: a plain frame again
    for (size_t i = 0; i < members.size(); ++i) members[i]->SetTabState(single ? 0 : gid, (int)i, members[i] == next);
    if (wasActive) {
        next->SetGeometry(rect, collapsed, peek);
        PlaceBelow(next->Hwnd(), f->Hwnd());
        next->SetTabHidden(false);
    }
    Log(L"tabs: frame %d left group %d (%zu tab(s) left)", f->Id(), gid, members.size());
}

void App::MergeInto(Frame* src, Frame* dst) {
    if (!src || !dst || src == dst || src->NeedsFolder() || dst->NeedsFolder()) return;
    if (src->IsTabbed() && src->Group() == dst->Group()) return;
    Frame* shown = dst->IsTabbed() ? ActiveTab(dst->Group()) : dst;
    if (!shown) return;
    const std::vector<Frame*> incoming = src->IsTabbed() ? GroupMembers(src->Group()) : std::vector<Frame*>{src};
    std::vector<Frame*> members = dst->IsTabbed() ? GroupMembers(dst->Group()) : std::vector<Frame*>{dst};
    const int gid = dst->IsTabbed() ? dst->Group() : m_cfg.global.nextId++;
    members.insert(members.end(), incoming.begin(), incoming.end());
    const RECT rect = shown->Settings().rect;
    const bool collapsed = shown->Settings().collapsed;
    const FrameSettings look = shown->Settings();
    // The frame that was dropped becomes the shown tab, in the place of the frame it was dropped on,
    // with that frame's look. Every tab keeps its own contents and view.
    for (size_t i = 0; i < members.size(); ++i) members[i]->SetTabState(gid, (int)i, members[i] == src);
    src->SetPrevTabId(shown->Id());
    for (Frame* m : incoming) m->ApplyLookFrom(look);
    src->SetGeometry(rect, collapsed);
    for (Frame* m : members) {
        if (m == src) continue;
        m->SetTabHidden(true);
        m->SetGeometry(rect, collapsed);
    }
    RaiseAmongFrames(src->Hwnd());
    Log(L"tabs: frame %d (%zu tab(s)) dropped onto frame %d - group %d has %zu tabs", src->Id(), incoming.size(), dst->Id(),
        gid, members.size());
    OnFramesChanged();
    SaveSoon();
    RequestIconSync();   // the place it came from is free again
}

void App::TearOffTab(Frame* tab, POINT cursor, int grabX) {
    if (!tab || !tab->IsTabbed()) return;
    Frame* shown = ActiveTab(tab->Group());
    const RECT g = shown ? shown->Settings().rect : tab->Settings().rect;
    const bool collapsed = shown ? shown->Settings().collapsed : tab->Settings().collapsed;
    const UINT dpi = MonitorDpi(cursor);
    const int w = RcW(g), h = RcH(g);
    // The mouse stays on the new frame's title bar, about where it held the tab.
    const int dx = Clamp(grabX + Px(8, dpi), Px(16, dpi), std::max(Px(16, dpi), w - Px(40, dpi)));
    const RECT r{cursor.x - dx, cursor.y - Px(14, dpi), cursor.x - dx + w, cursor.y - Px(14, dpi) + h};
    DetachFromGroup(tab);
    tab->SetGeometry(r, collapsed);
    tab->SetTabHidden(false);
    RaiseAmongFrames(tab->Hwnd());
    tab->ContinueMoveFrom(cursor);   // keeps following the mouse until the button is released
    OnFramesChanged();
    SaveSoon();
}

void App::DetachTab(Frame* tab) {
    if (!tab || !tab->IsTabbed()) return;
    Frame* shown = ActiveTab(tab->Group());
    const RECT g = shown ? shown->Settings().rect : tab->Settings().rect;
    const bool collapsed = shown ? shown->Settings().collapsed : tab->Settings().collapsed;
    const POINT c{(g.left + g.right) / 2, (g.top + g.bottom) / 2};
    const UINT dpi = MonitorDpi(c);
    const RECT wa = WorkAreaFromRect(g);
    RECT r = g;
    OffsetRect(&r, Px(36, dpi), Px(36, dpi));   // right next to the frame it came from, still on the screen
    if (r.right > wa.right) OffsetRect(&r, std::max((int)wa.left - (int)r.left, (int)wa.right - (int)r.right), 0);
    if (r.bottom > wa.bottom) OffsetRect(&r, 0, std::max((int)wa.top - (int)r.top, (int)wa.bottom - (int)r.bottom));
    DetachFromGroup(tab);
    tab->SetGeometry(r, collapsed);
    tab->SetTabHidden(false);
    RaiseAmongFrames(tab->Hwnd());
    OnFramesChanged();
    SaveSoon();
    RequestIconSync();
}

void App::MoveTab(Frame* tab, int index) {
    if (!tab || !tab->IsTabbed()) return;
    const int gid = tab->Group();
    std::vector<Frame*> members = GroupMembers(gid);
    const auto it = std::find(members.begin(), members.end(), tab);
    if (it == members.end()) return;
    members.erase(it);
    index = Clamp(index, 0, (int)members.size());
    members.insert(members.begin() + index, tab);
    for (size_t i = 0; i < members.size(); ++i) members[i]->SetTabState(gid, (int)i, members[i]->IsActiveTab());
    RefreshTabStrip(gid);
    OnFramesChanged();
    SaveSoon();
}

Frame* App::NewTab(Frame* host) {
    if (!host || host->NeedsFolder()) return nullptr;
    Frame* shown = host->IsTabbed() ? ActiveTab(host->Group()) : host;
    if (!shown) return nullptr;
    const int gid = host->IsTabbed() ? host->Group() : m_cfg.global.nextId++;
    if (!host->IsTabbed()) host->SetTabState(gid, 0, true);
    std::vector<Frame*> members = GroupMembers(gid);
    RECT rect = shown->Settings().rect;
    if (shown->Settings().collapsed) {   // the new tab asks what to show: open the frame
        for (Frame* m : members) m->SetGeometry(rect, false);
    }
    FrameSettings s;
    CopyStyle(shown->Settings(), s);   // the group's look, and the view of the tab it was made from
    s.id = m_cfg.global.nextId++;
    s.kind = FrameKind::Folder;
    s.folder.clear();
    s.items.clear();
    s.title.clear();
    s.rect = rect;
    s.collapsed = false;
    s.group = gid;
    s.tab = (int)members.size();
    s.activeTab = true;
    for (Frame* m : members) m->SetTabState(gid, m->Settings().tab, false);
    auto f = std::make_unique<Frame>(s);
    if (!f->Create()) {
        shown->SetTabState(members.size() > 1 ? gid : 0, shown->Settings().tab, true);
        return nullptr;
    }
    Frame* p = f.get();
    p->SetPrevTabId(shown->Id());   // cancelled, it goes back to the tab it was made from
    m_frames.push_back(std::move(f));
    PlaceBelow(p->Hwnd(), shown->Hwnd());
    shown->SetTabHidden(true);
    RaiseAmongFrames(p->Hwnd());
    ForceForeground(p->Hwnd());
    OnFramesChanged();
    SaveSoon();
    return p;
}

Frame* App::MergeTargetAt(POINT pt, const Frame* moving) const {
    if (!moving || moving->NeedsFolder() || m_cfg.global.locked) return nullptr;
    std::vector<Frame*> hits;
    for (const auto& f : m_frames) {
        Frame* p = f.get();
        if (p == moving || !p->Hwnd() || !p->IsShown() || p->NeedsFolder()) continue;
        if (moving->IsTabbed() && p->Group() == moving->Group()) continue;
        const RECT r = p->WindowRect();
        if (PtInRect(&r, pt)) hits.push_back(p);
    }
    if (hits.size() <= 1) return hits.empty() ? nullptr : hits.front();
    for (HWND w = GetTopWindow(nullptr); w; w = GetWindow(w, GW_HWNDNEXT))   // overlapping frames: the topmost
        for (Frame* p : hits)
            if (p->Hwnd() == w) return p;
    return hits.front();
}

void App::OnFrameGeometryChanged(Frame* f) {
    if (!f || !f->IsTabbed() || !f->IsActiveTab()) return;
    for (Frame* m : GroupMembers(f->Group()))
        if (m != f) m->SetGeometry(f->Settings().rect, f->Settings().collapsed);
}

void App::OnFrameLookChanged(Frame* f) {
    if (!f || !f->IsTabbed()) return;
    for (Frame* m : GroupMembers(f->Group()))
        if (m != f) m->ApplyLookFrom(f->Settings());
}

void App::RefreshTabStrip(int group) {
    if (Frame* a = ActiveTab(group)) a->Redraw();
}

void App::OpenSettings(int frameId, int page) { SettingsWindow::Show(frameId, page); }

void App::OnFramesChanged() { SettingsWindow::OnFramesChanged(); }

// =============================================================================================
// Desktop icons
// =============================================================================================
std::wstring App::IconLayoutFile() { return Config::Directory() + L"\\desktop-icons.txt"; }

void App::RequestIconSync(UINT delayMs) {
    if (!m_ready || !m_ctrl || m_shuttingDown) return;
    // Debounced, but never postponed for more than ~1.5 s by a steady stream of requests.
    const ULONGLONG now = GetTickCount64();
    if (!m_syncFirstAsked) m_syncFirstAsked = now;
    const ULONGLONG waited = now - m_syncFirstAsked;
    const UINT delay = waited >= 1500 ? 0 : std::min<UINT>(delayMs, (UINT)(1500 - waited));
    SetTimer(m_ctrl, TmrSync, std::max<UINT>(delay, USER_TIMER_MINIMUM), nullptr);
}

std::vector<RECT> App::VisibleFrameRects() const {
    std::vector<RECT> v;
    if (!m_framesVisible) return v;
    // A frame that was just drawn and has nothing chosen yet does not push icons away: it may have been
    // drawn around them to keep them.
    for (const auto& f : m_frames)
        if (f->Hwnd() && f->IsShown() && !f->NeedsFolder()) v.push_back(f->ReservedRect());
    return v;
}

void App::SyncIconsNow() {
    m_syncFirstAsked = 0;
    if (!m_ready || m_shuttingDown) return;
    const bool push = m_cfg.global.pushIcons && m_framesVisible;
    const auto held = ManagedSnapshot();
    if (!push && held->empty() && !m_desktopFramesUsed) return;   // nothing to park, push or bring back
    if (m_syncBusy) {   // one job at a time; run again when it is done
        m_syncAgain = true;
        return;
    }
    std::vector<RECT> frames = VisibleFrameRects();
    std::vector<RECT> others = OtherDesktopWindows();
    const std::wstring snapshot = Config::Directory() + L"\\desktop-icons-before-deskframes.txt";
    m_syncBusy = true;
    RunOnWorker([frames, others, push, snapshot]() {
        const int n = deskicons::Sync(frames, others, push, HeldIcons(), snapshot);
        if (n != 0) Log(L"icons: sync moved %d (%zu frames, %zu other desktop windows)", n, frames.size(), others.size());
        RunOnUi([n]() {
            App& app = App::Get();
            app.m_syncBusy = false;
            // Icons had to be moved: make sure they stay put (something may move them back shortly after).
            // Capped, so DeskFrames never ends up in an endless tug of war with another program.
            if (n > 0 && ++app.m_moveStreak <= 4) SetTimer(app.m_ctrl, TmrSyncVerify, 500, nullptr);
            else if (n <= 0) app.m_moveStreak = 0;
            if (app.m_syncAgain) {
                app.m_syncAgain = false;
                app.RequestIconSync(100);
            }
        });
    });
}

void App::PostRelease(std::vector<deskicons::Group> groups) {
    if (groups.empty()) return;
    std::vector<RECT> frames = VisibleFrameRects();
    std::vector<RECT> others = OtherDesktopWindows();
    RunOnWorker([groups = std::move(groups), frames, others]() {
        const int n = deskicons::Release(groups, frames, others, HeldIcons());
        Log(L"icons: released %d", n);
    }, true);
    SettleIcons(true);   // keep them where they were put if Explorer re-applies older positions right after
}

void App::ReleaseAllForExit() {
    std::vector<deskicons::Group> groups;
    for (const auto& f : m_frames) {
        if (!f->IsDesktopFrame() || f->Settings().items.empty()) continue;
        deskicons::Group g;
        for (const auto& k : f->Settings().items) g.keys.push_back(shell::FoldKey(k));
        g.target = f->Settings().rect;   // where the frame was
        g.inside = true;
        groups.push_back(std::move(g));
    }
    {
        std::lock_guard<std::mutex> lock(m_managedLock);
        m_managed = std::make_shared<deskicons::KeySet>();   // nothing is held any more
    }
    if (groups.empty()) return;
    const std::vector<RECT> others = OtherDesktopWindows();
    for (auto& f : m_frames) f->SetVisible(false);
    // Synchronous (the process is about to end); the icon lock waits for a job that may be running.
    const int n = deskicons::Release(groups, std::vector<RECT>(), others, nullptr);
    Log(L"icons: %d icon(s) put back on the desktop at exit", n);
}

std::shared_ptr<const deskicons::KeySet> App::ManagedSnapshot() {
    std::lock_guard<std::mutex> lock(m_managedLock);
    return m_managed;
}

void App::UpdateManagedSnapshot() {
    auto set = std::make_shared<deskicons::KeySet>();
    for (const auto& f : m_frames) {
        if (!f->IsDesktopFrame()) continue;
        m_desktopFramesUsed = true;
        for (const auto& k : f->Settings().items) set->insert(shell::FoldKey(k));
    }
    std::lock_guard<std::mutex> lock(m_managedLock);
    m_managed = std::move(set);
}

void App::OnDesktopItemsChanged() {
    UpdateManagedSnapshot();
    RequestIconSync(150);
    SettingsWindow::OnFramesChanged();
}

void App::AssignDesktopItems(Frame* to, const std::vector<std::wstring>& names, int at) {
    if (!to || !to->IsDesktopFrame() || names.empty()) return;
    const std::wstring before = at >= 0 ? to->ItemKeyAt(at) : std::wstring();   // dropped in front of this icon
    std::vector<Frame*> touched{to};
    for (const auto& name : names) {
        const std::wstring folded = shell::FoldKey(name);
        for (auto& f : m_frames) {   // an item lives in one frame only: take it from any other
            if (f.get() == to || !f->IsDesktopFrame() || !f->RemoveItem(folded)) continue;
            if (std::find(touched.begin(), touched.end(), f.get()) == touched.end()) touched.push_back(f.get());
        }
        to->AddItem(name, before);
    }
    Log(L"frame %d: now holds %zu desktop item(s)", to->Id(), to->Settings().items.size());
    for (Frame* f : touched) f->OnItemsChanged();
    UpdateManagedSnapshot();
    RequestIconSync(0);   // hide them on the desktop right away
    SaveSoon();
    SettingsWindow::OnFramesChanged();
}

void App::ReleaseDesktopItems(Frame* from, std::vector<std::wstring> names, const POINT* at) {
    if (!from || !from->IsDesktopFrame()) return;
    deskicons::Group g;
    for (const auto& name : names) {
        const std::wstring folded = shell::FoldKey(name);
        if (from->RemoveItem(folded)) g.keys.push_back(folded);
    }
    if (g.keys.empty()) return;
    if (at) g.target = RECT{at->x, at->y, at->x + 1, at->y + 1};   // where they were dropped
    else g.target = from->ReservedRect();                         // next to the frame
    g.inside = false;
    from->OnItemsChanged();
    UpdateManagedSnapshot();
    PostRelease({std::move(g)});
    SaveSoon();
    SettingsWindow::OnFramesChanged();
}

void App::OnDesktopItemRenamed(const std::wstring& oldName, const std::wstring& newName) {
    if (oldName.empty()) return;
    const std::wstring folded = shell::FoldKey(oldName);
    for (auto& f : m_frames) {
        if (!f->IsDesktopFrame() || !f->HoldsItem(folded)) continue;
        // Renamed on the desktop: keep it. Moved somewhere else: it is no longer a desktop item.
        if (!newName.empty() && shell::IsDesktopItem(newName)) f->RenameItem(folded, newName);
        else f->RemoveItem(folded);
        Log(L"frame %d: \"%s\" -> \"%s\"", f->Id(), oldName.c_str(), newName.c_str());
        f->OnItemsChanged();
        UpdateManagedSnapshot();
        RequestIconSync(150);
        SaveSoon();
        return;
    }
}

void App::OnDesktopItemCreated(const std::wstring& name) {
    if (name.empty() || !shell::IsDesktopItem(name)) return;
    const ULONGLONG now = GetTickCount64();
    const std::wstring folded = shell::FoldKey(name);
    Frame* best = nullptr;
    for (auto& f : m_frames) {
        if (!f->IsDesktopFrame()) continue;
        if (f->HoldsItem(folded)) return;   // already held (expected by name)
        if (f->AdoptWindowOpen(now) && (!best || f->AdoptWindowStart() > best->AdoptWindowStart())) best = f.get();
    }
    if (best) {   // dropped onto / created in a frame a moment ago
        best->AddItem(name);
        best->ExtendAdoptWindow();
        Log(L"frame %d: adopted new desktop item \"%s\"", best->Id(), name.c_str());
    } else {      // a new desktop item: the frames' sorting rules decide
        const DWORD attrs = GetFileAttributesW(name.c_str());
        if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM))) return;   // e.g. ~$ temp files
        best = RuleTarget(name, attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY));
        if (!best) return;
        best->AddItem(name);
        Log(L"frame %d: sorting rule took new desktop item \"%s\"", best->Id(), name.c_str());
    }
    best->OnItemsChanged();
    UpdateManagedSnapshot();
    RequestIconSync(150);
    SaveSoon();
    SettingsWindow::OnFramesChanged();
}

// Other desktop-level windows (other fence programs, desktop widgets) sit between the desktop and
// the first real application window. Icons moved under them would be just as hidden, so they
// are obstacles too - but only for choosing destinations, not a reason to move icons.
std::vector<RECT> App::OtherDesktopWindows() {
    std::vector<RECT> others;
    if (HWND host = DesktopHost()) {
        int guard = 0;
        for (HWND w = GetWindow(host, GW_HWNDPREV); w && guard < 4096; w = GetWindow(w, GW_HWNDPREV), ++guard) {
            if (GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_TOPMOST) break;
            if (!IsWindowVisible(w) || IsIconic(w) || IsOwnWindow(w)) continue;
            if (IsAppWindow(w)) break;   // reached the normal application windows
            BOOL cloaked = FALSE;
            if (SUCCEEDED(DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) continue;
            RECT r;
            if (GetWindowRect(w, &r) && RcW(r) > 0 && RcH(r) > 0) {
                others.push_back(r);
                if (LogEnabled()) {
                    wchar_t cls[64] = L"";
                    GetClassNameW(w, cls, 64);
                    Log(L"icons: other desktop window %s (%ld,%ld)-(%ld,%ld)", cls, r.left, r.top, r.right, r.bottom);
                }
            }
        }
    }
    return others;
}

void App::SaveIconLayout(HWND owner) {
    const std::wstring file = IconLayoutFile();
    RunOnWorker([owner, file]() {
        const int n = deskicons::SaveLayout(file);
        RunOnUi([owner, n]() {
            if (n < 0) MessageBoxW(owner, L"Could not read the desktop icon positions.", DF_PRODUCT_NAME, MB_OK | MB_ICONWARNING);
            else {
                const std::wstring msg = L"Saved the positions of " + std::to_wstring(n) + L" desktop icons.";
                MessageBoxW(owner, msg.c_str(), DF_PRODUCT_NAME, MB_OK | MB_ICONINFORMATION);
            }
        });
    });
}

void App::RestoreIconLayout(HWND owner) {
    std::wstring file = IconLayoutFile();
    if (GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES)
        file = Config::Directory() + L"\\desktop-icons-before-deskframes.txt";
    if (GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES) {
        MessageBoxW(owner, L"There is no saved desktop icon layout yet.", DF_PRODUCT_NAME, MB_OK | MB_ICONINFORMATION);
        return;
    }
    const bool pushing = m_cfg.global.pushIcons;
    RunOnWorker([owner, file, pushing]() {
        const int n = deskicons::RestoreLayout(file, HeldIcons());   // icons in desktop item frames stay there
        RunOnUi([owner, n, pushing]() {
            if (n < 0) {
                MessageBoxW(owner, L"Could not move the desktop icons.", DF_PRODUCT_NAME, MB_OK | MB_ICONWARNING);
                return;
            }
            std::wstring msg = L"Restored " + std::to_wstring(n) + L" desktop icons.";
            if (pushing) msg += L"\n\nIcons that are now under a frame will be moved aside again. Turn off "
                                L"\"Keep desktop icons out from under frames\" to leave them where they are.";
            MessageBoxW(owner, msg.c_str(), DF_PRODUCT_NAME, MB_OK | MB_ICONINFORMATION);
        });
    });
}

void App::RegisterDesktopNotify() {
    if (m_desktopNotify) {
        SHChangeNotifyDeregister(m_desktopNotify);
        m_desktopNotify = 0;
    }
    PidlPtr user = shell::ParseName(KnownFolderPath(FOLDERID_Desktop));
    PidlPtr pub = shell::ParseName(KnownFolderPath(FOLDERID_PublicDesktop));
    SHChangeNotifyEntry e[2]{};
    int n = 0;
    if (user) e[n++] = SHChangeNotifyEntry{user.get(), FALSE};
    if (pub) e[n++] = SHChangeNotifyEntry{pub.get(), FALSE};
    if (n)
        m_desktopNotify = SHChangeNotifyRegister(m_ctrl, SHCNRF_ShellLevel | SHCNRF_InterruptLevel | SHCNRF_NewDelivery,
                                                 SHCNE_CREATE | SHCNE_MKDIR | SHCNE_RENAMEITEM | SHCNE_RENAMEFOLDER,
                                                 WM_DF_DESKTOPNOTIFY, n, e);
}

// =============================================================================================
// Tray icon / controller window
// =============================================================================================
void App::AddTrayIcon() {
    if (!m_trayIcon) LoadIconMetric(m_inst, MAKEINTRESOURCEW(IDI_APP), LIM_SMALL, &m_trayIcon);
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = m_ctrl;
    nid.uID = 1;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    nid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE | NIF_SHOWTIP;
    nid.uCallbackMessage = WM_DF_TRAY;
    nid.hIcon = m_trayIcon;
    wcscpy_s(nid.szTip, DF_PRODUCT_NAME);
    if (!Shell_NotifyIconW(NIM_ADD, &nid)) return;
    nid.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &nid);
}

void App::ShowBalloon(Balloon kind, const std::wstring& title, const std::wstring& text) {
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = m_ctrl;
    nid.uID = 1;
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = NIIF_INFO;
    wcsncpy_s(nid.szInfoTitle, title.c_str(), _TRUNCATE);
    wcsncpy_s(nid.szInfo, text.c_str(), _TRUNCATE);
    m_lastBalloon = title;
    Log(L"notification: %s", title.c_str());
    if (Shell_NotifyIconW(NIM_MODIFY, &nid)) m_balloon = kind;
}

// =============================================================================================
// Updates
// =============================================================================================
bool App::UpdateCheckDue() const {
    const int64_t now = (int64_t)_time64(nullptr), last = m_cfg.global.lastUpdateCheck;
    return last <= 0 || now < last || now - last >= kUpdateIntervalSec;
}

void App::SetAutoUpdate(bool on) {
    m_cfg.global.autoUpdate = on;
    SaveSoon();
    if (on && UpdateCheckDue() && m_ctrl) SetTimer(m_ctrl, TmrUpdate, 3000, nullptr);
}

void App::OnUpdateChanged(update::Change change) {
    update::Updater& up = update::Updater::Get();
    if (change == update::Change::CheckDone && up.GetState() != update::State::Failed) {
        m_cfg.global.lastUpdateCheck = (int64_t)_time64(nullptr);
        if (up.GetState() == update::State::Available) {
            // Announce each new version once - unless the user is looking at it in the settings window.
            const std::wstring v = update::VersionText(up.Latest().version);
            if (v != m_cfg.global.updateNotified) {
                m_cfg.global.updateNotified = v;
                if (!up.UserInitiated())
                    ShowBalloon(Balloon::UpdateAvailable, L"DeskFrames " + v + L" is available",
                                L"Click here to see what's new and install it.");
            }
        }
        SaveSoon();
    } else if (change == update::Change::SetupStarted) {
        // The setup replaces DeskFrames.exe: save and exit now. It starts the new version when it is done.
        SaveNow();
        PostMessageW(m_ctrl, WM_CLOSE, 0, 0);
    }
    SettingsWindow::OnUpdateChanged();
}

// =============================================================================================
// Quick-hide, Peek, shortcuts
// =============================================================================================
void App::SetQuickHidden(bool hidden) {
    if (hidden == m_quickHidden) return;
    if (m_peeking) EndPeek();
    if (hidden) {
        DesktopHost();   // (refreshes the desktop windows if Explorer restarted)
        m_quickHidden = true;
        SetFramesVisible(false);
        HWND lv = m_desk.listView;
        if (m_cfg.global.quickHideIcons && lv && IsWindowVisible(lv)) {
            g_hiddenDesktopList = lv;   // (shown again even if DeskFrames crashes)
            ShowDesktopIcons(lv, false);
            m_hiddenList = lv;
        }
        Log(L"quick-hide: on");
        if (!m_cfg.global.quickHideTipShown) {   // the first time, say how to get everything back
            m_cfg.global.quickHideTipShown = true;
            SaveSoon();
            std::wstring how = m_cfg.global.quickHide ? L"Double-click an empty spot of the desktop again"
                                                      : L"Use the DeskFrames icon in the notification area";
            const hotkeys::Combo key = hotkeys::Parse(m_cfg.global.quickHideKey);
            if (key.Valid()) how += L" or press " + hotkeys::Display(key);
            ShowBalloon(Balloon::Info, m_hiddenList ? L"Frames and icons hidden" : L"Frames hidden", how + L" to show them.");
        }
    } else {
        m_quickHidden = false;
        if (m_hiddenList) {
            ShowDesktopIcons(m_hiddenList, true);
            m_hiddenList = nullptr;
            g_hiddenDesktopList = nullptr;
        }
        SetFramesVisible(true);
        Log(L"quick-hide: off");
    }
}

void App::SetQuickHideOptions(bool doubleClick, bool icons) {
    m_cfg.global.quickHide = doubleClick;
    m_cfg.global.quickHideIcons = icons;
    UpdateDesktopHook();
    if (m_quickHidden && !icons && m_hiddenList) {   // hidden right now: follow the new option
        ShowDesktopIcons(m_hiddenList, true);
        m_hiddenList = nullptr;
        g_hiddenDesktopList = nullptr;
    } else if (m_quickHidden && icons && !m_hiddenList && m_desk.listView && IsWindowVisible(m_desk.listView)) {
        g_hiddenDesktopList = m_desk.listView;
        ShowDesktopIcons(m_desk.listView, false);
        m_hiddenList = m_desk.listView;
    }
    SaveSoon();
}

LRESULT CALLBACK App::PeekProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:   // a click anywhere but on a frame
        Get().EndPeek();
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) {
            Get().EndPeek();
            return 0;
        }
        break;
    case WM_WINDOWPOSCHANGING:   // being activated must not lift the veil above the frames
        if (!Get().m_allowZ) reinterpret_cast<WINDOWPOS*>(lp)->flags |= SWP_NOZORDER;
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) != WA_INACTIVE && Get().m_peeking) Get().PlaceVeil();
        break;
    default:
        break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// The veil goes directly below the lowest frame: above every window, under every frame.
void App::PlaceVeil() {
    if (!m_peekOverlay) return;
    HWND lowest = nullptr;
    for (HWND w = GetTopWindow(nullptr); w; w = GetWindow(w, GW_HWNDNEXT))
        if (IsFrameWindow(w) && IsWindowVisible(w)) lowest = w;
    if (!lowest) return;
    m_allowZ = true;
    SetWindowPos(m_peekOverlay, lowest, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    m_allowZ = false;
}

void App::StartPeek() {
    if (m_peeking || !m_ready || m_frames.empty()) return;
    m_peeking = true;
    m_peekShowedFrames = m_quickHidden;
    if (m_quickHidden) SetFramesVisible(true);   // for the Peek only
    if (!m_peekOverlay) {
        WNDCLASSEXW wc{sizeof(wc)};
        if (!GetClassInfoExW(m_inst, L"DeskFrames.Peek", &wc)) {
            wc = WNDCLASSEXW{sizeof(wc)};
            wc.lpfnWndProc = &App::PeekProc;
            wc.hInstance = m_inst;
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
            wc.lpszClassName = L"DeskFrames.Peek";
            RegisterClassExW(&wc);
        }
        // A dark veil over everything, under the frames; clicking it (or Esc) ends the Peek.
        m_peekOverlay = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED, L"DeskFrames.Peek", L"DeskFrames Peek",
                                        WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, m_inst, nullptr);
        if (m_peekOverlay) SetLayeredWindowAttributes(m_peekOverlay, 0, 110, LWA_ALPHA);
    }
    if (m_peekOverlay) {
        m_allowZ = true;
        SetWindowPos(m_peekOverlay, HWND_TOPMOST, GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN),
                     GetSystemMetrics(SM_CXVIRTUALSCREEN), GetSystemMetrics(SM_CYVIRTUALSCREEN), SWP_SHOWWINDOW | SWP_NOACTIVATE);
        m_allowZ = false;
        // In front, so Esc reaches it - and Windows only lets the foreground program put windows on top.
        ForceForeground(m_peekOverlay);
    }
    auto raiseFrames = [this]() {
        bool all = true;
        m_allowZ = true;   // frames above the veil
        for (auto& f : m_frames) {
            if (!f->Hwnd() || !f->IsShown()) continue;
            SetWindowPos(f->Hwnd(), HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            all &= (GetWindowLongW(f->Hwnd(), GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
        }
        m_allowZ = false;
        return all;
    };
    if (!raiseFrames()) {   // not in front yet: once more
        if (m_peekOverlay) ForceForeground(m_peekOverlay);
        if (!raiseFrames()) {
            Log(L"peek: Windows did not let the frames come in front of the windows");
            EndPeek();   // never leave the veil over frames that stayed behind it
            return;
        }
    }
    PlaceVeil();
    Log(L"peek: on");
}

void App::EndPeek() {
    if (!m_peeking) return;
    m_peeking = false;
    m_allowZ = true;
    for (auto& f : m_frames)
        if (f->Hwnd()) SetWindowPos(f->Hwnd(), HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    m_allowZ = false;
    if (m_peekOverlay) ShowWindow(m_peekOverlay, SW_HIDE);
    if (m_peekShowedFrames && m_quickHidden) SetFramesVisible(false);
    m_peekShowedFrames = false;
    EnsureZOrder();   // back down to the desktop
    Log(L"peek: off");
}

void App::SetHotkey(int which, const std::wstring& text) {
    if (which == HotkeyPeek) m_cfg.global.peekKey = text;
    else if (which == HotkeyQuickHide) m_cfg.global.quickHideKey = text;
    else return;
    RegisterHotkeys();
    SaveSoon();
}

void App::RegisterHotkeys() {
    if (!m_ctrl) return;
    const std::wstring keys[HotkeyCount] = {m_cfg.global.peekKey, m_cfg.global.quickHideKey};
    for (int i = 0; i < HotkeyCount; ++i) UnregisterHotKey(m_ctrl, kHotkeyBase + i);
    for (int i = 0; i < HotkeyCount; ++i) {
        m_hotkeyTaken[i] = false;
        const hotkeys::Combo c = hotkeys::Parse(keys[i]);
        if (!c.Valid()) continue;
        if (!RegisterHotKey(m_ctrl, kHotkeyBase + i, c.mods | MOD_NOREPEAT, c.vk)) {
            m_hotkeyTaken[i] = true;
            Log(L"shortcut %s: taken by another program (%lu)", keys[i].c_str(), GetLastError());
        }
    }
}

// =============================================================================================
// Sorting rules
// =============================================================================================
Frame* App::RuleTarget(const std::wstring& name, bool isFolder) const {
    const size_t slash = name.find_last_of(L"\\/");
    const std::wstring file = slash == std::wstring::npos ? name : name.substr(slash + 1);
    for (const auto& f : m_frames)
        if (f->IsDesktopFrame() && !f->Settings().rules.empty() && rules::Matches(f->Settings().rules, file, isFolder)) return f.get();
    return nullptr;
}

int App::SortDesktopNow() {
    const auto held = ManagedSnapshot();
    std::vector<std::pair<Frame*, std::vector<std::wstring>>> plan;
    int n = 0;
    for (const auto& item : rules::DesktopFiles()) {
        if (held->count(shell::FoldKey(item.path))) continue;   // already in a frame
        Frame* to = RuleTarget(item.path, item.folder);
        if (!to) continue;
        auto it = std::find_if(plan.begin(), plan.end(), [to](const auto& p) { return p.first == to; });
        if (it == plan.end()) {
            plan.emplace_back(to, std::vector<std::wstring>());
            it = plan.end() - 1;
        }
        it->second.push_back(item.path);
        ++n;
    }
    for (auto& [frame, names] : plan) AssignDesktopItems(frame, names);
    Log(L"rules: sorted %d desktop item(s) into %zu frame(s)", n, plan.size());
    return n;
}

// =============================================================================================
// Layouts
// =============================================================================================
bool App::SaveLayoutAs(const std::wstring& name, std::wstring& error) {
    if (!layouts::ValidName(name, &error)) return false;
    SaveNow();
    if (!m_cfg.SaveTo(layouts::ConfigFile(name))) {
        error = L"The layout could not be saved in " + layouts::Dir() + L".";
        return false;
    }
    deskicons::SaveLayout(layouts::IconsFile(name));   // (a moment of cross-process calls; the user is waiting anyway)
    Log(L"layout \"%s\" saved", name.c_str());
    return true;
}

bool App::RestoreSavedLayout(const std::wstring& name, std::wstring& error) {
    Config saved;
    if (!saved.LoadFrom(layouts::ConfigFile(name))) {
        error = L"The layout could not be read.";
        return false;
    }
    if (_wcsicmp(name.c_str(), layouts::kBeforeRestore) != 0) {   // so this restore can be undone
        std::wstring ignored;
        SaveLayoutAs(layouts::kBeforeRestore, ignored);
    }
    ReplaceFrames(std::move(saved.frames));
    const std::wstring icons = layouts::IconsFile(name);
    RunOnWorker([icons]() {   // icons that no frame holds go back to their saved places
        const int n = deskicons::RestoreLayout(icons, HeldIcons());
        Log(L"layout: %d desktop icon(s) moved back", n);
        RunOnUi([]() { App::Get().RequestIconSync(0); });
    }, true);
    Log(L"layout \"%s\" restored", name.c_str());
    return true;
}

void App::ReplaceFrames(std::vector<FrameSettings> list) {
    if (m_peeking) EndPeek();
    if (m_quickHidden) SetQuickHidden(false);
    m_frames.clear();   // (destroys the windows)
    int maxId = 0;
    for (auto& s : list) {
        maxId = std::max({maxId, s.id, s.group});
        auto f = std::make_unique<Frame>(s);
        f->Create();
        m_frames.push_back(std::move(f));
    }
    m_cfg.global.nextId = std::max(m_cfg.global.nextId, maxId + 1);
    m_desktopFramesUsed = true;   // icons that the old frames held come back if no frame holds them now
    UpdateManagedSnapshot();
    EnsureZOrder();
    SaveSoon();
    OnFramesChanged();
    RequestIconSync();
}

void App::SetMonitorLayouts(bool on) {
    m_cfg.global.monitorLayouts = on;
    SaveSoon();
}

void App::OnMonitorsChanged() {
    const std::wstring now = layouts::MonitorSetup();
    if (now.empty() || now == m_monitorSetup) return;
    Log(L"monitors: %s -> %s", m_monitorSetup.c_str(), now.c_str());
    m_monitorSetup = now;
    std::vector<layouts::FramePlace> places;
    if (m_cfg.global.monitorLayouts && layouts::LoadPlaces(now, places)) ApplyPlaces(places);   // seen these monitors before
    else EnsureFramesOnScreen();
    SaveSoon();
}

void App::ApplyPlaces(const std::vector<layouts::FramePlace>& places) {
    for (auto& f : m_frames) {
        auto it = std::find_if(places.begin(), places.end(), [&](const layouts::FramePlace& p) { return p.id == f->Id(); });
        if (it != places.end()) f->SetGeometry(it->rect, it->collapsed);
    }
    EnsureFramesOnScreen();   // frames made since then
    RequestIconSync();
}

void App::EnsureFramesOnScreen() {
    for (auto& f : m_frames) {
        const RECT r = f->Settings().rect;
        const UINT dpi = MonitorDpi(POINT{r.left, r.top});
        const RECT title{r.left, r.top, r.right, r.top + Px(28, dpi)};   // the title band must be reachable
        if (MonitorFromRect(&title, MONITOR_DEFAULTTONULL)) continue;
        const RECT wa = WorkAreaFromRect(r);
        const int w = std::min(RcW(r), RcW(wa)), h = std::min(RcH(r), RcH(wa));
        const int x = Clamp((int)r.left, (int)wa.left, (int)wa.right - w), y = Clamp((int)r.top, (int)wa.top, (int)wa.bottom - h);
        f->SetGeometry(RECT{x, y, x + w, y + h}, f->Settings().collapsed);
    }
}

// =============================================================================================
// Crash safety
// =============================================================================================
std::wstring App::RunningMarker() const { return Config::Directory() + L"\\running.marker"; }

void App::RecoverDesktopIcons(bool report) {
    if (m_quickHidden) SetQuickHidden(false);
    RefreshDesktopWindows();
    if (m_desk.listView && !IsWindowVisible(m_desk.listView)) ShowDesktopIcons(m_desk.listView, true);
    m_desktopFramesUsed = true;   // a pass also when no frame holds icons: parked icons come back
    const bool push = m_cfg.global.pushIcons && m_framesVisible;
    std::vector<RECT> frames = VisibleFrameRects();
    std::vector<RECT> others = OtherDesktopWindows();
    const std::wstring snapshot = Config::Directory() + L"\\desktop-icons-before-deskframes.txt";
    RunOnWorker([frames, others, push, snapshot, report]() {
        const int n = deskicons::Sync(frames, others, push, HeldIcons(), snapshot);
        Log(L"icons: recovery pass moved %d", n);
        if (!report) return;
        RunOnUi([n]() {
            const std::wstring text = n < 0    ? std::wstring(L"The desktop icons could not be read. Press F5 on the desktop to show them all.")
                                      : n == 0 ? std::wstring(L"All desktop icons are where they belong.")
                                      : n == 1 ? std::wstring(L"1 desktop icon was put where it belongs.")
                                               : std::to_wstring(n) + L" desktop icons were put where they belong.";
            App::Get().ShowBalloon(Balloon::Info, L"Desktop icons checked", text);
        });
    }, true);
}

void App::ShowTrayMenu(POINT pt) {
    HMENU m = CreatePopupMenu();
    if (!m) return;
    const GlobalSettings& g = m_cfg.global;
    const update::Updater& up = update::Updater::Get();
    if (up.GetState() == update::State::Available) {
        AppendMenuW(m, MF_STRING, CmdUpdate, (L"&Update to version " + update::VersionText(up.Latest().version) + L"…").c_str());
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    }
    AppendMenuW(m, MF_STRING, CmdNewFrame, L"&New frame…");
    AppendMenuW(m, MF_STRING, CmdNewDesktopFrame, L"New des&ktop items frame");
    AppendMenuW(m, MF_STRING, CmdSettings, L"&Settings…");
    const UINT noFrames = m_frames.empty() ? MF_GRAYED : 0;
    std::wstring hideText = m_quickHidden          ? L"Show &frames again"
                            : g.quickHideIcons     ? L"&Hide frames and desktop icons (quick-hide)"
                                                   : L"&Hide all frames (quick-hide)";
    const hotkeys::Combo hideKey = hotkeys::Parse(g.quickHideKey), peekKey = hotkeys::Parse(g.peekKey);
    if (hideKey.Valid()) hideText += L"\t" + hotkeys::Display(hideKey);
    AppendMenuW(m, MF_STRING | noFrames, CmdToggleVisible, hideText.c_str());
    std::wstring peekText = L"&Peek: frames above all windows";
    if (peekKey.Valid()) peekText += L"\t" + hotkeys::Display(peekKey);
    AppendMenuW(m, MF_STRING | noFrames, CmdPeek, peekText.c_str());
    HMENU lay = CreatePopupMenu();
    const std::vector<std::wstring> saved = layouts::Names();
    for (size_t i = 0; i < saved.size() && i < 50; ++i) AppendMenuW(lay, MF_STRING, CmdLayoutFirst + (UINT)i, saved[i].c_str());
    if (saved.empty()) AppendMenuW(lay, MF_STRING | MF_GRAYED, 0, L"No saved layouts yet");
    AppendMenuW(lay, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(lay, MF_STRING, CmdLayouts, L"Save or manage layouts…");
    AppendMenuW(m, MF_POPUP, reinterpret_cast<UINT_PTR>(lay), L"La&youts");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | (g.locked ? MF_CHECKED : 0), CmdLock, L"&Lock frames");
    AppendMenuW(m, MF_STRING | (g.drawToCreate ? MF_CHECKED : 0), CmdDrawToCreate, L"&Draw frames by right-dragging on the desktop");
    AppendMenuW(m, MF_STRING | (g.hoverExpand ? MF_CHECKED : 0), CmdHoverExpand, L"&Expand collapsed frames on hover");
    AppendMenuW(m, MF_STRING | (g.snap ? MF_CHECKED : 0), CmdSnap, L"S&nap to edges and other frames");
    AppendMenuW(m, MF_STRING | (g.pushIcons ? MF_CHECKED : 0), CmdPushIcons, L"&Keep desktop icons out from under frames");
    AppendMenuW(m, MF_STRING | (g.quickHideIcons ? MF_CHECKED : 0), CmdQuickHideIcons, L"&Quick-hide also hides desktop icons");
    AppendMenuW(m, MF_STRING | (IsAutostartEnabled() ? MF_CHECKED : 0), CmdAutostart, L"Start with &Windows");
    HMENU icons = CreatePopupMenu();
    AppendMenuW(icons, MF_STRING, CmdSaveIcons, L"&Save current layout");
    AppendMenuW(icons, MF_STRING, CmdRestoreIcons, L"&Restore saved layout");
    AppendMenuW(icons, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(icons, MF_STRING, CmdSortDesktop, L"Sort into frames by their &rules");
    AppendMenuW(icons, MF_STRING, CmdRecoverIcons, L"Bring back &missing desktop icons");
    AppendMenuW(m, MF_POPUP, reinterpret_cast<UINT_PTR>(icons), L"Desktop &icons");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, CmdOpenConfig, L"Open settings f&older");
    AppendMenuW(m, MF_STRING, CmdAbout, L"&About DeskFrames");
    AppendMenuW(m, MF_STRING, CmdExit, L"E&xit");
    SetMenuDefaultItem(m, CmdSettings, FALSE);
    ForceForeground(m_ctrl);
    const UINT cmd = (UINT)TrackPopupMenuEx(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x, pt.y, m_ctrl, nullptr);
    PostMessageW(m_ctrl, WM_NULL, 0, 0);
    DestroyMenu(m);
    switch (cmd) {
    case CmdNewFrame: NewFrameInteractive(nullptr); break;
    case CmdNewDesktopFrame: NewDesktopFrame(); break;
    case CmdSettings: OpenSettings(m_frames.empty() ? 0 : m_frames.front()->Id()); break;
    case CmdToggleVisible: SetQuickHidden(!m_quickHidden); break;
    case CmdQuickHideIcons: SetQuickHideOptions(m_cfg.global.quickHide, !m_cfg.global.quickHideIcons); break;
    case CmdPeek: StartPeek(); break;
    case CmdLayouts: OpenSettings(m_frames.empty() ? 0 : m_frames.front()->Id(), SettingsWindow::PageLayouts); break;
    case CmdRecoverIcons: RecoverDesktopIcons(true); break;
    case CmdSortDesktop: {
        const bool anyRules = std::any_of(m_frames.begin(), m_frames.end(),
                                          [](const std::unique_ptr<Frame>& f) { return f->IsDesktopFrame() && !f->Settings().rules.empty(); });
        const int n = anyRules ? SortDesktopNow() : 0;
        ShowBalloon(Balloon::Info, L"Desktop icons sorted",
                    !anyRules ? std::wstring(L"No frame has sorting rules yet. Add them in Settings → Folder for a desktop item frame.")
                    : n == 0  ? std::wstring(L"No icon on the desktop matches a frame's sorting rules.")
                    : n == 1  ? std::wstring(L"1 icon went into its frame.")
                              : std::to_wstring(n) + L" icons went into their frames.");
        break;
    }
    case CmdLock: m_cfg.global.locked = !m_cfg.global.locked; SaveSoon(); break;
    case CmdDrawToCreate: SetDrawToCreate(!m_cfg.global.drawToCreate); break;
    case CmdHoverExpand: m_cfg.global.hoverExpand = !m_cfg.global.hoverExpand; SaveSoon(); break;
    case CmdSnap: m_cfg.global.snap = !m_cfg.global.snap; SaveSoon(); break;
    case CmdPushIcons: SetPushIcons(!m_cfg.global.pushIcons); break;
    case CmdAutostart: SetAutostart(!IsAutostartEnabled()); break;
    case CmdSaveIcons: SaveIconLayout(nullptr); break;
    case CmdRestoreIcons: RestoreIconLayout(nullptr); break;
    case CmdOpenConfig: {
        const std::wstring dir = Config::Directory();
        SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
        ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        break;
    }
    case CmdAbout:
    case CmdUpdate: OpenSettings(m_frames.empty() ? 0 : m_frames.front()->Id(), SettingsWindow::PageAbout); break;
    case CmdExit: PostQuitMessage(0); break;
    default:
        if (cmd >= CmdLayoutFirst && cmd - CmdLayoutFirst < saved.size()) {
            const std::wstring& name = saved[cmd - CmdLayoutFirst];
            const std::wstring ask = L"Restore the layout “" + name + L"”?\n\nYour frames are replaced by the ones saved in it, and the "
                                     L"desktop icons go back to their saved places. The current layout is kept as “" +
                                     layouts::kBeforeRestore + L"”.";
            ForceForeground(m_ctrl);
            if (MessageBoxW(nullptr, ask.c_str(), DF_PRODUCT_NAME, MB_OKCANCEL | MB_ICONQUESTION | MB_SETFOREGROUND) == IDOK) {
                std::wstring error;
                if (!RestoreSavedLayout(name, error)) MessageBoxW(nullptr, error.c_str(), DF_PRODUCT_NAME, MB_OK | MB_ICONWARNING);
            }
        }
        break;
    }
}

LRESULT CALLBACK App::CtrlProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    App& app = Get();
    if (app.m_ctrl == hwnd) return app.OnCtrlMessage(msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT App::OnCtrlMessage(UINT msg, WPARAM wp, LPARAM lp) {
    if (m_msgTaskbarCreated && msg == m_msgTaskbarCreated) {   // Explorer restarted
        AddTrayIcon();
        RefreshDesktopWindows();
        EnsureZOrder();
        RegisterDesktopNotify();
        SetTimer(m_ctrl, TmrSync, 3000, nullptr);   // give the new desktop time to lay out its icons
        return 0;
    }
    switch (msg) {
    case WM_DF_JOBDONE: {
        std::unique_ptr<JobResult> r(reinterpret_cast<JobResult*>(lp));
        if (r && !m_shuttingDown) r->Apply();
        return 0;
    }
    case WM_DF_TRAY:
        switch (LOWORD(lp)) {
        case WM_CONTEXTMENU:
        case NIN_SELECT:
        case NIN_KEYSELECT:
            ShowTrayMenu(POINT{GET_X_LPARAM(wp), GET_Y_LPARAM(wp)});
            break;
        case NIN_BALLOONUSERCLICK:
            if (m_balloon == Balloon::UpdateAvailable)
                OpenSettings(m_frames.empty() ? 0 : m_frames.front()->Id(), SettingsWindow::PageAbout);
            m_balloon = Balloon::None;
            break;
        case NIN_BALLOONTIMEOUT:
            m_balloon = Balloon::None;
            break;
        default:
            break;
        }
        return 0;
    case WM_DF_UPDATE:
        update::Updater::Get().OnMessage(wp, lp);
        return 0;
    case WM_DF_DESKDRAG:
        OnDeskDrag(wp, POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
        return 0;
    case WM_DF_REMOVEFRAME: {
        const int id = (int)wp;
        auto it = std::find_if(m_frames.begin(), m_frames.end(), [id](const std::unique_ptr<Frame>& f) { return f->Id() == id; });
        if (it != m_frames.end()) {
            DetachFromGroup(it->get());   // (normally done already)
            // A removed desktop item frame leaves its icons on the desktop, where the frame was.
            deskicons::Group g;
            if ((*it)->IsDesktopFrame()) {
                for (const auto& k : (*it)->Settings().items) g.keys.push_back(shell::FoldKey(k));
                g.target = (*it)->Settings().rect;
                g.inside = true;
            }
            (*it)->Destroy();
            m_frames.erase(it);
            UpdateManagedSnapshot();
            if (!g.keys.empty()) PostRelease({std::move(g)});
            SaveSoon();
            OnFramesChanged();
            RequestIconSync();
        }
        return 0;
    }
    case WM_DF_DESKTOPNOTIFY: {
        PIDLIST_ABSOLUTE* pidls = nullptr;
        LONG ev = 0;
        std::wstring from, to;
        HANDLE lock = SHChangeNotification_Lock(reinterpret_cast<HANDLE>(wp), static_cast<DWORD>(lp), &pidls, &ev);
        if (lock) {
            ev &= ~SHCNE_INTERRUPT;
            if (pidls && pidls[0]) from = shell::ParsingName(pidls[0]);
            if (pidls && (ev == SHCNE_RENAMEITEM || ev == SHCNE_RENAMEFOLDER) && pidls[1]) to = shell::ParsingName(pidls[1]);
            SHChangeNotification_Unlock(lock);
        }
        // Desktop item frames follow their items when they are renamed, and adopt new items they expect.
        if (ev == SHCNE_RENAMEITEM || ev == SHCNE_RENAMEFOLDER) {
            OnDesktopItemRenamed(from, to);
            if (!to.empty()) OnDesktopItemCreated(to);   // e.g. a temporary file renamed into place
        } else if (ev == SHCNE_CREATE || ev == SHCNE_MKDIR) {
            OnDesktopItemCreated(from);
        }
        RequestIconSync(1500);   // let Explorer place the new icon first
        SettleIcons();           // a new desktop item can make Explorer put held icons back for a moment
        return 0;
    }
    case WM_DF_ACTIVATEINSTANCE:   // DeskFrames.exe started again (or with /settings)
        if (m_quickHidden) SetQuickHidden(false);
        if (m_frames.empty() && !wp) NewFrameInteractive(nullptr);
        else OpenSettings(m_frames.empty() ? 0 : m_frames.front()->Id());
        return 0;
    case WM_TIMER:
        if (wp == TmrSave) { KillTimer(m_ctrl, TmrSave); SaveNow(); }
        else if (wp == TmrZCheck) {
            EnsureZOrder();
            // Safety net for icon moves nobody announced: re-check every 30 s while frames hold icons.
            if (++m_zTicks % 15 == 0 && !ManagedSnapshot()->empty()) RequestIconSync(0);
        }
        else if (wp == TmrZSoon) { KillTimer(m_ctrl, TmrZSoon); EnsureZOrder(); }
        else if (wp == TmrSync) { KillTimer(m_ctrl, TmrSync); SyncIconsNow(); }
        else if (wp == TmrSyncVerify) { KillTimer(m_ctrl, TmrSyncVerify); RequestIconSync(0); }
        else if (wp == TmrUpdate) {
            KillTimer(m_ctrl, TmrUpdate);
            update::Updater& up = update::Updater::Get();
            if (!m_updateCacheCleaned && !up.Busy()) {   // setups downloaded by earlier updates
                m_updateCacheCleaned = true;
                update::CleanupCache();
            }
            if (m_cfg.global.autoUpdate && UpdateCheckDue() && !up.Busy()) up.Check(false);
            SetTimer(m_ctrl, TmrUpdate, kUpdateTimerMs, nullptr);
        }
        else if (wp == TmrMonitors) { KillTimer(m_ctrl, TmrMonitors); OnMonitorsChanged(); }
        return 0;
    case WM_HOTKEY:
        if (wp == (WPARAM)(kHotkeyBase + HotkeyPeek)) {
            if (m_peeking) EndPeek();
            else StartPeek();
        } else if (wp == (WPARAM)(kHotkeyBase + HotkeyQuickHide) && !m_frames.empty()) {
            SetQuickHidden(!m_quickHidden);
        }
        return 0;
    case WM_DISPLAYCHANGE:
        if (m_peeking) EndPeek();
        RefreshDesktopWindows();
        SetTimer(m_ctrl, TmrZSoon, 500, nullptr);
        m_syncFirstAsked = 0;
        SetTimer(m_ctrl, TmrSync, 2000, nullptr);       // Explorer rearranges the desktop first
        SetTimer(m_ctrl, TmrMonitors, 2500, nullptr);   // monitors plugged in or out: frames to their places
        return 0;
    case WM_SETTINGCHANGE:
        if (wp == SPI_SETICONTITLELOGFONT || wp == SPI_SETNONCLIENTMETRICS) OnFontsChanged();
        return 0;
    case WM_QUERYENDSESSION:
        SaveNow();
        return TRUE;
    case WM_ENDSESSION:
        if (wp) {   // signing out: Explorer shows every icon again by itself - not a crash
            SaveNow();
            DeleteFileW(RunningMarker().c_str());
        }
        return 0;
    case WM_CLOSE:   // sent by the installer/uninstaller and "DeskFrames.exe /exit"
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(m_ctrl, msg, wp, lp);
}
