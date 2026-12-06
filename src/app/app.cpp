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
#include "fileops.h"
#include "explorer_addin.h"
#include "foldersize.h"
#include "folderwatch.h"
#include "move_menu.h"
#include "movemenu.h"
#include "note_card.h"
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

enum CtrlTimer : UINT_PTR { TmrSave = 1, TmrZCheck, TmrZSoon, TmrSync, TmrSyncVerify, TmrUpdate, TmrMonitors, TmrRuleMoves, TmrCleanup };

constexpr ULONGLONG kRuleMoveDelayMs = 2000;      // a new desktop file waits this long before a rule moves it
constexpr ULONGLONG kRuleMoveGiveUpMs = 60000;    // ... and is tried again while it is open, for up to this long
constexpr ULONGLONG kReturnedQuietMs = 60000;     // put back on the desktop: sorting rules leave it alone this long
constexpr ULONGLONG kUndoRemoveMs = 10 * 60000;   // a removed frame can come back for this long (tray menu)
constexpr UINT kFirstCleanupCheckMs = 3 * 60000;   // clean-up suggestions: first look a while after the start,
constexpr UINT kCleanupTimerMs = 6 * 60 * 60000;   // then every few hours;
constexpr int64_t kCleanupEverySec = 7 * 24 * 3600; // a suggestion at most once a week,
constexpr size_t kCleanupMinFiles = 5;             // and only for this many files or more
constexpr wchar_t kOldFilesTitle[] = L"Old files";
constexpr wchar_t kDesktopItemsName[] = L"Desktop items";
enum TrayCmd : UINT {
    CmdNewFrame = 1, CmdNewDesktopFrame, CmdSettings, CmdToggleVisible, CmdLock, CmdDrawToCreate, CmdHoverExpand, CmdSnap,
    CmdPushIcons, CmdAutostart, CmdSaveIcons, CmdRestoreIcons, CmdOpenConfig, CmdAbout, CmdExit, CmdUpdate,
    CmdPeek, CmdRecoverIcons, CmdSortDesktop, CmdLayouts, CmdQuickHideIcons, CmdUndoRemove, CmdCleanup,
    CmdSmartFirst = 900,    // + App::SmartFrame: a new smart frame
    CmdLayoutFirst = 1000   // + index: restore that saved layout
};

constexpr int kHotkeyBase = 0x4446;   // RegisterHotKey ids: base + App::HotkeyId

// Quick-hide may hide the desktop's icon view; if DeskFrames ever crashes, it must not stay hidden.
std::atomic<HWND> g_hiddenDesktopList{nullptr};

LONG WINAPI CrashFilter(EXCEPTION_POINTERS*) {
    if (HWND lv = g_hiddenDesktopList.load()) ShowWindowAsync(lv, SW_SHOWNA);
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
    PruneLabels();
    fileops::SetMovedHook([](const std::wstring& from, const std::wstring& to) { App::Get().MoveLabel(from, to); });
    deskicons::SetParkedListFile(Config::Directory() + L"\\parked-icons.txt");   // the icons DeskFrames hid
    UpdateMoveToMenu();                  // (the add-in DLL is also the "Move to frame" menu)
    explorer_addin::DeleteOldCopies();   // add-ins of earlier versions that Explorer no longer has loaded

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
    ReconcileLinks();   // (also the held icons)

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
        // Desktop item frames from before 1.5.0 keep their files on the desktop: say once that a folder of their own
        // is possible now.
        const bool storeTip = !m_cfg.global.storeTipShown &&
                              std::any_of(m_frames.begin(), m_frames.end(), [](const std::unique_ptr<Frame>& f) { return f->KeepsFilesOnDesktop(); });
        const wchar_t* tip = L"Desktop item frames can now keep their files in a real folder - no flashing icons. "
                             L"Settings → Desktop.";
        // LastVersion is saved since 1.3.0: missing means DeskFrames was updated from an older version.
        const update::Version last = update::ParseVersion(m_cfg.global.lastVersion);
        if (!last.valid || update::CompareVersions(update::CurrentVersion(), last) > 0)
            ShowBalloon(Balloon::Updated, L"DeskFrames was updated",
                        std::wstring(L"You are now using DeskFrames " DF_VERSION_STR L".") + (storeTip ? std::wstring(L" ") + tip : std::wstring()));
        else if (storeTip)
            ShowBalloon(Balloon::Info, L"DeskFrames", tip);
    }
    if (!m_cfg.global.storeTipShown) {   // shown now - or never needed (no frame keeps its files on the desktop)
        m_cfg.global.storeTipShown = true;
        SaveSoon();
    }
    if (m_cfg.global.lastVersion != DF_VERSION_STR) {
        m_cfg.global.lastVersion = DF_VERSION_STR;
        SaveSoon();
    }
    update::Updater::Get().Init(m_ctrl, [this](update::Change c) { OnUpdateChanged(c); });
    SetTimer(m_ctrl, TmrUpdate, kFirstUpdateCheckMs, nullptr);
    SetTimer(m_ctrl, TmrCleanup, kFirstCleanupCheckMs, nullptr);
    UpdateDesktopHook();
    RegisterHotkeys();
    m_fgHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, &App::WinEventProc, 0, 0,
                               WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    SetTimer(m_ctrl, TmrZCheck, 2000, nullptr);
    EnsureZOrder();
    RegisterDesktopNotify();
    WatchRecycleBin();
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
    foldersize::Stop();                  // (folder sizes being worked out)
    folderwatch::Stop();                 // (the frames' folders being watched)
    SettingsWindow::Close();
    if (m_ctrl)
        for (int i = 0; i < HotkeyCount; ++i) UnregisterHotKey(m_ctrl, kHotkeyBase + i);
    if (m_fgHook) { UnhookWinEvent(m_fgHook); m_fgHook = nullptr; }
    if (m_listHook) { UnhookWinEvent(m_listHook); m_listHook = nullptr; }
    if (m_desktopNotify) { SHChangeNotifyDeregister(m_desktopNotify); m_desktopNotify = 0; }
    if (m_binWait) { UnregisterWaitEx(m_binWait, INVALID_HANDLE_VALUE); m_binWait = nullptr; }
    if (m_binKey) { RegCloseKey(m_binKey); m_binKey = nullptr; }   // (ends its notification)
    if (m_binEvent) { CloseHandle(m_binEvent); m_binEvent = nullptr; }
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
    // Icons held by frames come back to the desktop while DeskFrames is not running: the add-in lets go of them
    // first (it would keep them parked), then they are put back, then it lets go of the desktop.
    if (explorer_addin::Attached()) explorer_addin::Update({});
    if (m_ready) ReleaseAllForExit();
    explorer_addin::Stop();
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

const FontInfo& App::GetFont(const std::wstring& face, int heightPx, int weight, bool italic) {
    std::wstring realFace = face;
    if (realFace.empty()) realFace = IconTitleFont(96).lfFaceName;
    const std::wstring key = realFace + L"|" + std::to_wstring(heightPx) + L"|" + std::to_wstring(weight) + (italic ? L"|i" : L"");
    auto it = m_fontCache.find(key);
    if (it != m_fontCache.end()) return it->second;
    LOGFONTW lf{};
    lf.lfHeight = heightPx;
    lf.lfWeight = weight;
    lf.lfItalic = italic ? TRUE : FALSE;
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
        case Glyph::Panel: return 0xE713;      // Settings (gear)
        case Glyph::Add: return 0xE710;        // Add (a new tab)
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
    case Glyph::Panel: return 0x2699;
    case Glyph::Add: return L'+';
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
        m_addinFailedFor = nullptr;   // the add-in is tried again in the new Explorer
        UpdateAddin();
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
    if (!afterRelease && explorer_addin::Attached()) return;  // the add-in keeps held icons hidden from inside Explorer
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
    if (m_drawMenuOpen) return;   // (the menu of the frame drawn before is still open)
    switch (phase) {
    case DesktopGesture::Begin:
        m_dragStart = pt;
        m_overlay.Show(RECT{pt.x, pt.y, pt.x + 2, pt.y + 2});
        break;
    case DesktopGesture::Move:
        m_overlay.Show(norm(m_dragStart, DesktopGestureTakeLatestPoint()));
        break;
    case DesktopGesture::End: {
        const RECT drawn = norm(m_dragStart, pt);
        RECT r = drawn;
        const UINT dpi = MonitorDpi(pt);
        if (RcW(r) < Px(48, dpi) || RcH(r) < Px(32, dpi)) { m_overlay.Hide(); break; }   // tiny drag: probably accidental
        r.right = std::max((int)r.right, (int)r.left + Px(180, dpi));
        r.bottom = std::max((int)r.bottom, (int)r.top + Px(120, dpi));
        if (m_cfg.global.drawMenu) {   // a menu at the mouse asks what it shows (the drawn rectangle stays until then)
            AskDrawnFrame(r, drawn, pt);
            break;
        }
        m_overlay.Hide();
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
    s.links.clear();
    s.title.clear();
    s.rect = rc;
    if (kind == FrameKind::DesktopItems) {
        s.sort = SortKey::Manual;   // icons stay where they are put
        PrepareDesktopFrame(s);
    }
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

App::FolderChoice App::AskAboutFolders(const std::vector<Frame*>& frames, HWND owner) {
    size_t items = 0, withItems = 0;
    std::wstring folder;
    for (const Frame* f : frames) {
        if (!f->HasOwnFolder()) continue;
        const size_t n = f->ItemNames().size();
        if (!n) continue;
        items += n;
        ++withItems;
        folder = f->Settings().folder;
    }
    if (!items) return FolderChoice::Nothing;
    const std::wstring putBack = (items == 1 ? std::wstring(L"Put its item back on the desktop") : L"Put its " + std::to_wstring(items) +
                                  L" items back on the desktop") + L"\nThe files move to your Desktop folder; their icons go where the frame was";
    const std::wstring keep = L"Keep them in the folder\n" + (withItems == 1 ? folder : fileops::Root()) + L" - nothing is moved";
    TASKDIALOG_BUTTON buttons[] = {{101, putBack.c_str()}, {102, keep.c_str()}};
    TASKDIALOGCONFIG tdc{};
    tdc.cbSize = sizeof(tdc);
    tdc.hwndParent = owner;
    tdc.hInstance = m_inst;
    tdc.dwFlags = TDF_USE_COMMAND_LINKS | TDF_ALLOW_DIALOG_CANCELLATION | (owner ? TDF_POSITION_RELATIVE_TO_WINDOW : 0);
    tdc.dwCommonButtons = TDCBF_CANCEL_BUTTON;
    tdc.pszWindowTitle = DF_PRODUCT_NAME;
    tdc.pszMainInstruction = frames.size() == 1 ? L"Remove this frame?" : L"Remove these frames?";
    tdc.pszContent = L"What should happen to what is in its folder? No files are deleted.";
    tdc.cButtons = ARRAYSIZE(buttons);
    tdc.pButtons = buttons;
    tdc.nDefaultButton = 101;
    int pressed = IDCANCEL;
    if (FAILED(TaskDialogIndirect(&tdc, &pressed, nullptr, nullptr))) pressed = IDCANCEL;
    return pressed == 101 ? FolderChoice::PutBack : pressed == 102 ? FolderChoice::Keep : FolderChoice::Cancel;
}

void App::RemoveFrame(Frame* f, bool confirm, HWND owner) {
    if (!f) return;
    if (!owner) owner = f->Hwnd();
    bool putBack = false;   // without asking, a frame's own folder keeps what is in it
    if (confirm) {
        const FolderChoice c = AskAboutFolders({f}, owner);
        if (c == FolderChoice::Cancel) return;
        putBack = c == FolderChoice::PutBack;
        if (c == FolderChoice::Nothing) {
            const std::wstring ask = f->IsTabbed() ? L"Remove the tab “" + f->DisplayTitle() + L"” from this frame?"
                                                   : std::wstring(L"Remove this frame from the desktop?");
            std::wstring msg = ask + L"\n\nThe folder and its files are not affected.";
            if (f->HasOwnFolder()) {
                msg = ask;   // (its folder is empty: it goes too)
            } else if (f->IsDesktopFrame()) {
                const size_t n = f->Settings().items.size();
                msg = n == 0 ? ask
                    : n == 1 ? ask + L"\n\nThe icon in it goes back to the desktop. No files are deleted."
                             : ask + L"\n\nThe " + std::to_wstring(n) + L" icons in it go back to the desktop. No files are deleted.";
            }
            if (MessageBoxW(owner, msg.c_str(), DF_PRODUCT_NAME, MB_OKCANCEL | MB_ICONQUESTION) != IDOK) return;
        }
        if (!f->NeedsFolder()) RecordRemoval({f});   // (asked: the user removes it - it can come back)
    }
    DetachFromGroup(f);   // a tab: the frame shows its next tab
    f->SetVisible(false);
    // Destroyed later from the controller so we never delete a frame inside its own window procedure.
    PostMessageW(m_ctrl, WM_DF_REMOVEFRAME, (WPARAM)f->Id(), putBack ? 1 : 0);
}

void App::RemoveGroup(Frame* f, bool confirm) {
    if (!f) return;
    if (!f->IsTabbed()) { RemoveFrame(f, confirm); return; }
    const std::vector<Frame*> members = GroupMembers(f->Group());
    bool putBack = false;
    if (confirm) {
        const FolderChoice c = AskAboutFolders(members, f->Hwnd());
        if (c == FolderChoice::Cancel) return;
        putBack = c == FolderChoice::PutBack;
        if (c == FolderChoice::Nothing) {
            size_t icons = 0;
            for (const Frame* m : members) icons += m->KeepsFilesOnDesktop() ? m->Settings().items.size() : 0;
            std::wstring msg = L"Remove this frame and all its " + std::to_wstring(members.size()) +
                               L" tabs from the desktop?\n\nFolders and files are not affected.";
            if (icons == 1) msg += L" The desktop icon in it goes back to the desktop.";
            else if (icons > 1) msg += L" The " + std::to_wstring(icons) + L" desktop icons in it go back to the desktop.";
            if (MessageBoxW(f->Hwnd(), msg.c_str(), DF_PRODUCT_NAME, MB_OKCANCEL | MB_ICONQUESTION) != IDOK) return;
        }
        RecordRemoval(members);
    }
    for (Frame* m : members) {
        m->SetTabState(0, 0, false);
        m->SetVisible(false);
        PostMessageW(m_ctrl, WM_DF_REMOVEFRAME, (WPARAM)m->Id(), putBack ? 1 : 0);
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
    if (pressed != 101 && pressed != 102) return;
    // Tabs with folders of their own: what happens to their items is a question of its own.
    const std::vector<Frame*> going = pressed == 101 ? std::vector<Frame*>{f} : GroupMembers(f->Group());
    const FolderChoice c = AskAboutFolders(going, f->Hwnd());
    if (c == FolderChoice::Cancel) return;
    for (Frame* m : going) {
        if (pressed == 102) m->SetTabState(0, 0, false);
        else DetachFromGroup(m);
        m->SetVisible(false);
        PostMessageW(m_ctrl, WM_DF_REMOVEFRAME, (WPARAM)m->Id(), c == FolderChoice::PutBack ? 1 : 0);
    }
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

const wchar_t* App::SmartFrameName(int which) {
    switch (which) {
    case SmartAddedThisWeek: return L"Added this week";
    case SmartRecentDownloads: return L"Recent downloads";
    case SmartLargeFiles: return L"Large files";
    case SmartScreenshots: return L"Screenshots";
    default: return L"";
    }
}

const wchar_t* App::SmartFrameText(int which) {
    switch (which) {
    case SmartAddedThisWeek: return L"Files that came to Downloads or the desktop in the last 7 days, newest first";
    case SmartRecentDownloads: return L"Downloads of the last 14 days, newest first";
    case SmartLargeFiles: return L"Files of 100 MB or more in Downloads, Documents, Videos and on the desktop, largest first";
    case SmartScreenshots: return L"Your screenshots (Windows + Print Screen), newest first, as pictures";
    default: return L"";
    }
}

bool App::SmartFolders(int which, std::vector<std::wstring>& folders) {
    folders.clear();
    if (which < 0 || which >= SmartCount) return false;
    std::vector<KNOWNFOLDERID> ids;
    switch (which) {
    case SmartAddedThisWeek: ids = {FOLDERID_Downloads, FOLDERID_Desktop}; break;
    case SmartRecentDownloads: ids = {FOLDERID_Downloads}; break;
    case SmartLargeFiles: ids = {FOLDERID_Downloads, FOLDERID_Documents, FOLDERID_Videos, FOLDERID_Desktop}; break;
    default: ids = {FOLDERID_Screenshots}; break;
    }
    for (const auto& id : ids) {
        PWSTR p = nullptr;   // (Screenshots is made if it is not there yet)
        if (SUCCEEDED(SHGetKnownFolderPath(id, which == SmartScreenshots ? KF_FLAG_CREATE : 0, nullptr, &p)) && p) {
            if (GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES) folders.push_back(p);
        }
        CoTaskMemFree(p);
    }
    return !folders.empty();
}

void App::SmartSettings(int which, const std::vector<std::wstring>& folders, FrameSettings& s) {
    s.kind = FrameKind::Folder;
    s.folder = folders.front();
    s.title = SmartFrameName(which);
    s.moreFolders.assign(folders.begin() + 1, folders.end());
    s.sort = which == SmartLargeFiles ? SortKey::Size : SortKey::Date;
    s.sortDesc = true;
    s.foldersFirst = false;
    s.filesOnly = which != SmartRecentDownloads;
    s.hideOlderDays = which == SmartAddedThisWeek ? 7 : which == SmartRecentDownloads ? 14 : 0;
    s.minSizeMB = which == SmartLargeFiles ? 100 : 0;
    if (which == SmartLargeFiles) s.view = ViewMode::Details;
    if (which == SmartScreenshots) { s.view = ViewMode::Large; s.thumbnails = true; }
    s.iconSize = 0;
}

Frame* App::NewSmartFrame(int which, const RECT* where) {
    std::vector<std::wstring> folders;
    if (!SmartFolders(which, folders)) return nullptr;
    Frame* f = CreateFrame(where ? *where : DefaultFrameRect(), folders.front());
    if (!f) return nullptr;
    const int id = f->Id();
    UpdateFrames(id, [&](FrameSettings& s) { SmartSettings(which, folders, s); });
    Log(L"frame %d: smart frame \"%s\" (%zu folder(s))", id, SmartFrameName(which), folders.size());
    SaveSoon();
    OnFramesChanged();
    return FindFrame(id);
}

bool App::MakeSmartFrame(Frame* f, int which) {
    std::vector<std::wstring> folders;
    if (!f || !f->NeedsFolder() || !SmartFolders(which, folders)) return false;
    const int id = f->Id();
    UpdateFrames(id, [&](FrameSettings& s) { SmartSettings(which, folders, s); });
    Log(L"frame %d: made the smart frame \"%s\" (%zu folder(s))", id, SmartFrameName(which), folders.size());
    SaveSoon();
    OnFramesChanged();
    RequestIconSync();   // (a new folder frame keeps the desktop icons out from under it)
    return true;
}

void App::AddFolderTo(Frame* f, const std::wstring& path) {
    if (!f || path.empty() || f->IsDesktopFrame()) return;
    const FrameSettings& s = f->Settings();
    const std::vector<std::wstring> all = f->AllFolders();
    for (size_t i = 0; i < all.size(); ++i)
        if (fileops::SamePath(all[i], path)) {   // already in its list: turned on, if it was off
            SetFolderShown(f, (int)i, true);
            return;
        }
    (void)s;
    UpdateFrames(f->Id(), [&](FrameSettings& x) { x.moreFolders.push_back(path); });
    Log(L"frame %d: also shows %s", f->Id(), path.c_str());
    SaveSoon();
    OnFramesChanged();   // (Settings → Folder lists it)
}

void App::RemoveFolderFrom(Frame* f, int index) {
    if (!f || f->IsDesktopFrame()) return;
    const FrameSettings& s = f->Settings();
    if (s.moreFolders.empty() || index < 0 || index > (int)s.moreFolders.size()) return;
    const std::wstring gone = index == 0 ? s.folder : s.moreFolders[(size_t)index - 1];
    UpdateFrames(f->Id(), [index, gone](FrameSettings& x) {
        if (index == 0) {
            x.folder = x.moreFolders.front();
            x.moreFolders.erase(x.moreFolders.begin());
        } else {
            x.moreFolders.erase(x.moreFolders.begin() + (index - 1));
        }
        x.offFolders.erase(std::remove_if(x.offFolders.begin(), x.offFolders.end(),
                                          [&](const std::wstring& o) { return fileops::SamePath(o, gone); }),
                           x.offFolders.end());
    });
    Log(L"frame %d: no longer shows %s", f->Id(), gone.c_str());
    SaveSoon();
    OnFramesChanged();
}

bool App::SetFolderShown(Frame* f, int index, bool on) {
    if (!f || f->IsDesktopFrame()) return false;
    const std::vector<std::wstring> all = f->AllFolders(), shown = f->ShownFolders();
    if (index < 0 || index >= (int)all.size()) return false;
    const std::wstring path = all[(size_t)index];
    const bool isOn = std::any_of(shown.begin(), shown.end(), [&](const std::wstring& s) { return fileops::SamePath(s, path); });
    if (isOn == on) return true;
    if (!on && shown.size() <= 1) return false;   // (one folder stays on)
    UpdateFrames(f->Id(), [&](FrameSettings& s) {
        auto& off = s.offFolders;
        off.erase(std::remove_if(off.begin(), off.end(), [&](const std::wstring& o) { return fileops::SamePath(o, path); }), off.end());
        if (!on) off.push_back(path);
    });
    Log(L"frame %d: %s %s", f->Id(), on ? L"shows" : L"no longer shows (kept in its list)", path.c_str());
    SaveSoon();
    OnFramesChanged();
    return true;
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
    if (!moving || moving->NeedsFolder() || m_cfg.global.locked || !m_cfg.global.mergeOnDrop) return nullptr;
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
        deskicons::Group g;
        if (f->KeepsFilesOnDesktop())
            for (const auto& k : f->Settings().items) g.keys.push_back(shell::FoldKey(k));
        else if (f->HasOwnFolder())   // originals of DeskFrames links that were hidden like held icons
            for (const auto& l : f->Settings().links) g.keys.push_back(shell::FoldKey(l.original));
        if (g.keys.empty()) continue;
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
        if (f->KeepsFilesOnDesktop())
            for (const auto& k : f->Settings().items) set->insert(shell::FoldKey(k));
        else   // the originals that DeskFrames links stand for stay hidden (system icons: also by Windows' own setting)
            for (const auto& l : f->Settings().links) set->insert(shell::FoldKey(l.original));
    }
    set->insert(m_keepHidden.begin(), m_keepHidden.end());
    {
        std::lock_guard<std::mutex> lock(m_managedLock);
        m_managed = std::move(set);
    }
    UpdateAddin();   // the add-in hides exactly these (before any release moves an icon back)
}

void App::OnDesktopItemsChanged() {
    UpdateManagedSnapshot();
    RequestIconSync(150);
    SettingsWindow::OnFramesChanged();
}

void App::PrepareDesktopFrame(FrameSettings& s) {
    s.kind = FrameKind::DesktopItems;
    s.store = m_cfg.global.desktopStore;
    if (s.store == DesktopStore::Folder && s.folder.empty())
        s.folder = fileops::CreateFrameFolder(s.title.empty() ? std::wstring(kDesktopItemsName) : s.title);
}

void App::AssignDesktopItems(Frame* to, const std::vector<std::wstring>& names, int at) {
    if (!to || !to->KeepsFilesOnDesktop() || names.empty()) return;
    const std::wstring before = at >= 0 ? to->ItemKeyAt(at) : std::wstring();   // dropped in front of this icon
    std::vector<Frame*> touched{to};
    for (const auto& name : names) {
        const std::wstring folded = shell::FoldKey(name);
        for (auto& f : m_frames) {   // an item lives in one frame only: take it from any other
            if (f.get() == to || !f->KeepsFilesOnDesktop() || !f->RemoveItem(folded)) continue;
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
    if (!from || !from->KeepsFilesOnDesktop()) return;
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
        if (!f->KeepsFilesOnDesktop() || !f->HoldsItem(folded)) continue;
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
        if (!f->KeepsFilesOnDesktop()) continue;
        if (f->HoldsItem(folded)) return;   // already held (expected by name)
        if (f->AdoptWindowOpen(now) && (!best || f->AdoptWindowStart() > best->AdoptWindowStart())) best = f.get();
    }
    if (best) {   // dropped onto / created in a frame a moment ago
        best->AddItem(name);
        best->ExtendAdoptWindow();
        Log(L"frame %d: adopted new desktop item \"%s\"", best->Id(), name.c_str());
    } else {      // a new desktop item: the frames' sorting rules decide
        for (auto it = m_returned.begin(); it != m_returned.end();) it = it->second < now ? m_returned.erase(it) : std::next(it);
        if (m_returned.count(folded)) return;   // just put back out of a frame: not new
        const DWORD attrs = GetFileAttributesW(name.c_str());
        if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM))) return;   // e.g. ~$ temp files
        best = RuleTarget(name, attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY));
        if (!best) return;
        if (best->HasOwnFolder()) {   // moved into its folder in a moment (when nothing has it open any more)
            QueueRuleMove(best, name);
            return;
        }
        best->AddItem(name);
        Log(L"frame %d: sorting rule took new desktop item \"%s\"", best->Id(), name.c_str());
    }
    best->OnItemsChanged();
    UpdateManagedSnapshot();
    RequestIconSync(150);
    SaveSoon();
    SettingsWindow::OnFramesChanged();
}

// =============================================================================================
// Desktop item frames with a folder of their own
// =============================================================================================
void App::QueueFileJob(std::function<void()> job) {
    if (!job || m_shuttingDown) return;
    m_fileJobs.push_back(std::move(job));
    if (m_ctrl) PostMessageW(m_ctrl, WM_DF_FILEJOBS, 0, 0);
}

void App::RunFileJobs() {
    if (m_fileJobRunning) return;   // (inside a running move's message loop: it carries on with the rest)
    m_fileJobRunning = true;
    while (!m_fileJobs.empty() && !m_shuttingDown) {
        std::function<void()> job = std::move(m_fileJobs.front());
        m_fileJobs.pop_front();
        job();
    }
    m_fileJobRunning = false;
}

void App::TakeIntoFolder(Frame* to, const std::vector<std::wstring>& names, int at, bool silent) {
    if (!to || !to->HasOwnFolder() || names.empty()) return;
    const int id = to->Id();
    const std::wstring before = at >= 0 ? to->ItemKeyAt(at) : std::wstring();   // in front of the item shown there now
    QueueFileJob([this, id, names, before, silent]() { TakeIntoFolderNow(id, names, before, silent); });
}

std::vector<App::TakeFailure> App::TakeIntoFolderNow(int frameId, const std::vector<std::wstring>& names, const std::wstring& before,
                                                     bool silent, bool linkAllUsers) {
    std::vector<TakeFailure> failed;
    Frame* to = FindFrame(frameId);
    const std::wstring folder = to && to->HasOwnFolder() ? to->Settings().folder : std::wstring();
    if (folder.empty() || (!fileops::FolderExists(folder) && SHCreateDirectoryExW(nullptr, folder.c_str(), nullptr) != ERROR_SUCCESS)) {
        for (const auto& n : names) failed.push_back(TakeFailure{n, E_INVALIDARG});
        return failed;
    }
    const std::wstring pub = KnownFolderPath(FOLDERID_PublicDesktop);
    auto onPublicDesktop = [&](const std::wstring& n) { return !pub.empty() && fileops::SamePath(fileops::ParentOf(n), pub); };
    std::vector<std::wstring> moves, links;
    for (const auto& n : names) {
        if (n.size() > 2 && n[0] == L':' && n[1] == L':') links.push_back(n);                    // This PC, the Recycle Bin ... cannot move
        else if ((silent || linkAllUsers) && onPublicDesktop(n)) links.push_back(n);            // all-users: needs administrator rights
        else moves.push_back(n);
    }
    // They leave the desktop: frames that kept them there let go.
    for (auto& f : m_frames) {
        if (!f->KeepsFilesOnDesktop()) continue;
        bool any = false;
        for (const auto& n : names) any |= f->RemoveItem(shell::FoldKey(n));
        if (any) f->OnItemsChanged();
    }
    // Their names go into the order now, so they show up where they were dropped as soon as they arrive.
    std::unordered_set<std::wstring> placed;
    for (const auto& n : moves) {
        const std::wstring file = fileops::FileNameOf(n);
        if (GetFileAttributesW((folder + L"\\" + file).c_str()) != INVALID_FILE_ATTRIBUTES) continue;   // a name clash: the move decides
        to->RemoveItem(shell::FoldKey(file));
        to->AddItem(file, before);
        placed.insert(shell::FoldKey(file));
    }
    std::vector<fileops::MoveResult> results;
    if (!moves.empty()) {
        Log(L"frame %d: moving %zu item(s) into %s%s", frameId, moves.size(), folder.c_str(), silent ? L" (silently)" : L"");
        fileops::Move(moves, folder, silent ? nullptr : to->Hwnd(), silent ? fileops::MoveSilent : fileops::MoveInteractive, results);
        to = FindFrame(frameId);   // (the copy engine ran a message loop of its own)
    }
    for (const auto& r : results) {
        const std::wstring file = fileops::FileNameOf(r.source);
        const std::wstring folded = shell::FoldKey(file);
        if (!r.dest.empty()) {
            if (!to) continue;
            const std::wstring got = fileops::FileNameOf(r.dest);
            if (shell::FoldKey(got) == folded && placed.count(folded)) continue;   // where it was expected
            // Renamed on the way ("name (2)") or replacing an item of the same name: it goes where it was dropped.
            if (!(placed.count(folded) && to->RenameItem(folded, got))) {
                to->RemoveItem(shell::FoldKey(got));
                to->AddItem(got, before);
            }
            continue;
        }
        if (to && placed.count(folded) && GetFileAttributesW((folder + L"\\" + file).c_str()) == INVALID_FILE_ATTRIBUTES)
            to->RemoveItem(folded);
        // An all-users shortcut that needs administrator rights the user does not have (or did not give): a link.
        if (onPublicDesktop(r.source) && !fileops::IsInUse(r.hr) && GetFileAttributesW(r.source.c_str()) != INVALID_FILE_ATTRIBUTES)
            links.push_back(r.source);
        else
            failed.push_back(TakeFailure{r.source, r.hr});
    }
    // DeskFrames links for what cannot move; the originals stay where they are, hidden.
    bool systemIcons = false;
    for (const auto& n : links) {
        if (!to) { failed.push_back(TakeFailure{n, E_ABORT}); continue; }
        const auto& existing = to->Settings().links;
        if (std::any_of(existing.begin(), existing.end(), [&](const LinkEntry& l) { return shell::FoldKey(l.original) == shell::FoldKey(n); }))
            continue;   // it has one already
        PidlPtr pidl = shell::ParseName(n);
        std::wstring label = pidl ? shell::NameOf(pidl.get(), SIGDN_NORMALDISPLAY) : std::wstring();
        if (label.empty()) label = fileops::FileNameOf(n);
        const std::wstring file = pidl ? fileops::CreateLink(pidl.get(), folder, label) : std::wstring();
        if (file.empty()) { failed.push_back(TakeFailure{n, E_FAIL}); continue; }
        to->AddLink(file, n);
        to->RemoveItem(shell::FoldKey(file));
        to->AddItem(file, before);
        const std::wstring clsid = fileops::ClsidOf(n);
        if (!clsid.empty() && fileops::HideSystemIcon(clsid)) systemIcons = true;
        Log(L"frame %d: \"%s\" stays where it is - DeskFrames link \"%s\"", frameId, n.c_str(), file.c_str());
    }
    if (systemIcons) fileops::NotifyDesktopIconsChanged();
    if (to) to->OnItemsChanged();
    UpdateManagedSnapshot();   // link originals are hidden like held icons
    RequestIconSync(0);
    SaveSoon();
    SettingsWindow::OnFramesChanged();
    for (const auto& fl : failed) Log(L"frame %d: \"%s\" was not taken in (0x%08lx)", frameId, fl.name.c_str(), (unsigned long)fl.hr);
    return failed;
}

void App::PutBackOnDesktop(Frame* from, const std::vector<std::wstring>& names, const POINT* at) {
    if (!from || !from->IsDesktopFrame() || names.empty()) return;
    if (from->KeepsFilesOnDesktop()) {
        ReleaseDesktopItems(from, names, at);
        return;
    }
    const int id = from->Id();
    const RECT target = at ? RECT{at->x, at->y, at->x + 1, at->y + 1} : from->ReservedRect();
    QueueFileJob([this, id, names, target]() {
        if (Frame* f = FindFrame(id)) ReturnFromFolder(f, names, target, false);
    });
}

int App::ReturnFromFolder(Frame* from, const std::vector<std::wstring>& names, const RECT& target, bool inside,
                          std::vector<std::pair<std::wstring, std::wstring>>* moved) {
    if (!from || !from->HasOwnFolder() || names.empty()) return 0;
    const int id = from->Id();
    const std::wstring folder = from->Settings().folder;
    const std::wstring desk = KnownFolderPath(FOLDERID_Desktop);
    std::vector<std::wstring> files, place;
    bool linksGone = false;
    for (const auto& n : names) {
        if (!from->IsLinkFile(n)) {
            files.push_back(folder + L"\\" + n);
            continue;
        }
        // A DeskFrames link: the link goes, the item it stands for is shown again.
        const auto& links = from->Settings().links;
        const auto it = std::find_if(links.begin(), links.end(), [&](const LinkEntry& l) { return _wcsicmp(l.file.c_str(), n.c_str()) == 0; });
        const std::wstring original = it != links.end() ? it->original : std::wstring();
        from->RemoveLink(n);
        from->RemoveItem(shell::FoldKey(n));
        fileops::DeleteFileNow(folder + L"\\" + n);
        linksGone = true;
        if (!original.empty()) place.push_back(shell::FoldKey(original));
    }
    if (linksGone) ReconcileLinks();
    int left = 0;
    if (!files.empty()) {
        if (desk.empty()) return (int)files.size();
        // Not "new" on the desktop: sorting rules leave them alone.
        const ULONGLONG quiet = GetTickCount64() + kReturnedQuietMs;
        for (const auto& p : files) m_returned[shell::FoldKey(desk + L"\\" + fileops::FileNameOf(p))] = quiet;
        std::vector<fileops::MoveResult> results;
        Log(L"frame %d: moving %zu item(s) back to the desktop", id, files.size());
        fileops::Move(files, desk, from->Hwnd(), fileops::MoveInteractive, results);
        from = FindFrame(id);   // (the copy engine ran a message loop of its own)
        for (const auto& r : results) {
            if (r.dest.empty()) { ++left; continue; }
            if (moved) moved->emplace_back(r.source, r.dest);
            m_returned[shell::FoldKey(r.dest)] = quiet;
            place.push_back(shell::FoldKey(r.dest));
            if (from) from->RemoveItem(shell::FoldKey(fileops::FileNameOf(r.source)));
        }
    }
    if (from) from->OnItemsChanged();
    SaveSoon();
    SettingsWindow::OnFramesChanged();
    PlaceWhenShown(std::move(place), target, inside);
    return left;
}

void App::PlaceWhenShown(std::vector<std::wstring> keys, const RECT& target, bool inside) {
    if (keys.empty()) return;
    std::vector<RECT> frames = VisibleFrameRects();
    std::vector<RECT> others = OtherDesktopWindows();
    RunOnWorker([keys = std::move(keys), target, inside, frames, others]() {
        // Files moved onto the desktop show up in its view a moment after the move: wait for them (at most 3 s).
        const ULONGLONG until = GetTickCount64() + 3000;
        int shown = 0;
        while (!App::Get().m_stopping && (shown = deskicons::CountPresent(keys)) >= 0 && shown < (int)keys.size() && GetTickCount64() < until)
            Sleep(100);
        deskicons::Group g;
        g.keys = keys;
        g.target = target;
        g.inside = inside;
        const int n = deskicons::Release({g}, frames, others, HeldIcons());
        Log(L"icons: %d of %zu new desktop icon(s) placed (%d shown)", n, keys.size(), shown);
    }, true);
    SettleIcons(true);
}

void App::AdoptLink(Frame* to, const std::wstring& file, const std::wstring& original) {
    if (!to || !to->HasOwnFolder() || file.empty() || original.empty()) return;
    to->AddLink(file, original);
    // The frame it came from forgets it (its file is gone from there).
    for (auto& f : m_frames) {
        if (f.get() == to || !f->HasOwnFolder()) continue;
        const std::vector<LinkEntry> links = f->Settings().links;
        for (const auto& l : links)
            if (shell::FoldKey(l.original) == shell::FoldKey(original) &&
                GetFileAttributesW((f->Settings().folder + L"\\" + l.file).c_str()) == INVALID_FILE_ATTRIBUTES)
                f->RemoveLink(l.file);
    }
    const std::wstring clsid = fileops::ClsidOf(original);
    if (!clsid.empty() && !fileops::SystemIconHiddenByWindows(clsid) && fileops::HideSystemIcon(clsid)) fileops::NotifyDesktopIconsChanged();
    Log(L"frame %d: DeskFrames link \"%s\" (for \"%s\") came into its folder", to->Id(), file.c_str(), original.c_str());
    UpdateManagedSnapshot();
    RequestIconSync(0);
    SaveSoon();
}

void App::NoteReturnedToDesktop(const std::vector<std::wstring>& fileNames) {
    const std::wstring desk = KnownFolderPath(FOLDERID_Desktop);
    if (desk.empty()) return;
    const ULONGLONG quiet = GetTickCount64() + kReturnedQuietMs;
    for (const auto& n : fileNames) m_returned[shell::FoldKey(desk + L"\\" + n)] = quiet;
}

void App::ReconcileLinks() {
    // What links stand for: entries whose files are still there. (Entries whose files are gone are dropped by
    // their frames a moment later - a link moved to another frame is taken over there first.)
    std::unordered_set<std::wstring> standing;
    for (const auto& f : m_frames) {
        if (!f->HasOwnFolder()) continue;
        for (const auto& l : f->Settings().links)
            if (GetFileAttributesW((f->Settings().folder + L"\\" + l.file).c_str()) != INVALID_FILE_ATTRIBUTES)
                standing.insert(shell::FoldKey(l.original));
    }
    bool shown = false;
    for (const auto& clsid : fileops::HiddenSystemIcons())
        if (!standing.count(shell::FoldKey(L"::" + clsid))) shown |= fileops::ShowSystemIcon(clsid);
    if (shown) fileops::NotifyDesktopIconsChanged();
    UpdateManagedSnapshot();
    if (m_ready) RequestIconSync(150);
}

void App::QueueRuleMove(Frame* to, const std::wstring& name, ULONGLONG delayMs) {
    if (!to || name.empty()) return;
    const std::wstring folded = shell::FoldKey(name);
    for (const auto& m : m_ruleMoves)
        if (shell::FoldKey(m.name) == folded) return;
    const ULONGLONG now = GetTickCount64();
    m_ruleMoves.push_back(RuleMove{to->Id(), name, now, now + delayMs});
    Log(L"frame %d: sorting rule - \"%s\" moves into its folder", to->Id(), name.c_str());
    if (m_ctrl) SetTimer(m_ctrl, TmrRuleMoves, 500, nullptr);
}

void App::RunRuleMoves() {
    if (m_shuttingDown) return;
    if (m_fileJobRunning) return;   // a move is running (this is its message loop): next time
    const ULONGLONG now = GetTickCount64();
    std::vector<RuleMove> due, later;
    for (auto& m : m_ruleMoves) (m.next <= now ? due : later).push_back(std::move(m));
    m_ruleMoves = std::move(later);
    if (!due.empty()) {
        m_fileJobRunning = true;
        std::vector<int> ids;
        for (const auto& m : due)
            if (std::find(ids.begin(), ids.end(), m.frameId) == ids.end()) ids.push_back(m.frameId);
        for (int id : ids) {
            std::vector<std::wstring> names;
            for (const auto& m : due) {
                if (m.frameId != id) continue;
                const auto r = m_returned.find(shell::FoldKey(m.name));
                if (r != m_returned.end() && r->second > GetTickCount64()) continue;   // put back out of a frame meanwhile
                if (GetFileAttributesW(m.name.c_str()) == INVALID_FILE_ATTRIBUTES) continue;   // gone meanwhile
                names.push_back(m.name);
            }
            if (names.empty()) continue;
            for (const auto& fl : TakeIntoFolderNow(id, names, std::wstring(), true)) {
                const auto m = std::find_if(due.begin(), due.end(), [&](const RuleMove& x) { return x.frameId == id && x.name == fl.name; });
                if (m == due.end()) continue;
                if (fileops::IsInUse(fl.hr) && GetTickCount64() - m->first < kRuleMoveGiveUpMs) {   // still being written: later
                    RuleMove again = *m;
                    again.next = GetTickCount64() + kRuleMoveDelayMs;
                    m_ruleMoves.push_back(std::move(again));
                } else {
                    Log(L"frame %d: sorting rule gave up on \"%s\" (0x%08lx) - it stays on the desktop", id, fl.name.c_str(), (unsigned long)fl.hr);
                }
            }
        }
        m_fileJobRunning = false;
        if (!m_fileJobs.empty() && m_ctrl) PostMessageW(m_ctrl, WM_DF_FILEJOBS, 0, 0);
    }
    if (m_ruleMoves.empty() && m_ctrl) KillTimer(m_ctrl, TmrRuleMoves);
}

void App::RemoveFrameNow(int id, bool putBack) {
    Frame* f = FindFrame(id);
    if (!f) return;
    DetachFromGroup(f);   // (normally done already)
    // A removed desktop item frame leaves its icons on the desktop, where the frame was.
    deskicons::Group g;
    std::wstring folder;
    int left = 0;
    if (f->KeepsFilesOnDesktop()) {
        for (const auto& k : f->Settings().items) g.keys.push_back(shell::FoldKey(k));
        g.target = f->Settings().rect;
        g.inside = true;
    } else if (f->HasOwnFolder()) {
        folder = f->Settings().folder;
        if (putBack) {
            const std::vector<std::wstring> names = f->ItemNames();
            RemovedFrame* rec = nullptr;   // (Undo moves them back)
            if (m_undo)
                for (auto& r : m_undo->frames)
                    if (r.s.id == id) rec = &r;
            if (!names.empty()) left = ReturnFromFolder(f, names, f->Settings().rect, true, rec ? &rec->moved : nullptr);   // laid out where the frame was
        }
    }
    const auto it = std::find_if(m_frames.begin(), m_frames.end(), [id](const std::unique_ptr<Frame>& x) { return x->Id() == id; });
    if (it == m_frames.end()) return;
    const std::wstring library = (*it)->HasSeveralFolders() ? (*it)->LibraryFile() : std::wstring();
    (*it)->Destroy();
    m_frames.erase(it);
    if (!library.empty()) DeleteFileW(library.c_str());   // (Undo makes it again)
    if (!folder.empty()) {
        ReconcileLinks();   // the links of a frame that is gone stand for nothing any more
        if (!fileops::RemoveEmptyFrameFolder(folder) && putBack && left > 0)
            ShowBalloon(Balloon::Info, L"Some items stayed in the frame's folder",
                        (left == 1 ? std::wstring(L"1 item is") : std::to_wstring(left) + L" items are") + L" still in " + folder +
                            L" (in use, or skipped).");
    } else {
        UpdateManagedSnapshot();
    }
    if (!g.keys.empty()) PostRelease({std::move(g)});
    SaveSoon();
    OnFramesChanged();
    RequestIconSync();
}

std::wstring App::IconHidingStatus() const {
    if (!m_cfg.global.explorerAddin)
        return L"(The Explorer add-in is turned off: they are moved out of sight, and can show for a moment when the desktop refreshes.)";
    if (explorer_addin::Attached()) return L"The Explorer add-in hides them before Explorer draws them.";
    if (m_addinFailedFor)
        return L"(Explorer add-in not available - " + explorer_addin::Note() +
               L": they are moved out of sight, and can show for a moment when the desktop refreshes.)";
    return L"The Explorer add-in hides them before Explorer draws them (it starts with the first such frame).";
}

bool App::AddinAttached() const { return explorer_addin::Attached(); }

void App::UpdateAddin() {
    if (!m_ready || m_shuttingDown || m_inUpdateAddin) return;
    m_inUpdateAddin = true;
    const auto held = ManagedSnapshot();
    const bool wanted = m_cfg.global.explorerAddin && m_desk.listView && IsWindow(m_desk.listView) &&
                        (!held->empty() || std::any_of(m_frames.begin(), m_frames.end(), [](const std::unique_ptr<Frame>& f) { return f->KeepsFilesOnDesktop(); }));
    if (explorer_addin::Attached() && (!wanted || explorer_addin::ListView() != m_desk.listView)) {
        explorer_addin::Update({});   // (icons it hid are left parked: syncs bring back what no frame holds)
        explorer_addin::Stop();
    }
    if (wanted && !explorer_addin::Attached() && m_addinFailedFor != m_desk.listView) {
        const std::wstring dll = explorer_addin::ExtractDll();
        if (dll.empty() || !explorer_addin::Start(m_desk.listView, dll, m_cfg.global.explorerAddinLog)) {
            m_addinFailedFor = m_desk.listView;   // parking on this desktop (tried again when Explorer restarts)
            Log(L"addin: not available (%s) - parking icons", explorer_addin::Note().c_str());
            SettingsWindow::OnFramesChanged();
        } else {
            m_addinFailedFor = nullptr;
            SettingsWindow::OnFramesChanged();
        }
    }
    if (wanted && explorer_addin::Attached()) {
        std::vector<std::wstring> names(held->begin(), held->end());
        std::sort(names.begin(), names.end());   // (stable parking slots)
        if (!explorer_addin::Update(names)) {
            m_addinFailedFor = m_desk.listView;
            explorer_addin::Stop();
            SettingsWindow::OnFramesChanged();
        }
    }
    m_inUpdateAddin = false;
}

bool App::SetDesktopStore(DesktopStore to, HWND owner) {
    if (m_cfg.global.desktopStore == to) return true;
    std::vector<int> convert;
    for (const auto& f : m_frames)
        if (f->IsDesktopFrame() && f->Settings().store != to) convert.push_back(f->Id());
    if (!convert.empty()) {
        const std::wstring which = convert.size() == 1 ? std::wstring(L"your desktop item frame")
                                                       : L"your " + std::to_wstring(convert.size()) + L" desktop item frames";
        const std::wstring ask =
            to == DesktopStore::Folder
                ? L"Move the files of " + which + L" into folders of their own in " + fileops::Root() +
                      L"?\n\nThe files are then really in the frames' folders, so nothing has to be hidden on the desktop. This PC, "
                      L"the Recycle Bin and other system icons get a shortcut in their frame instead.\n\nPrograms that remember "
                      L"where these files were (recent files lists) will look for them on the desktop."
                : L"Move the files of " + which + L" back onto the desktop?\n\nDeskFrames keeps them hidden there while the frames "
                      L"hold them.";
        if (MessageBoxW(owner, ask.c_str(), DF_PRODUCT_NAME, MB_OKCANCEL | MB_ICONQUESTION) != IDOK) return false;
    }
    m_cfg.global.desktopStore = to;
    m_cfg.global.storeTipShown = true;   // (the user knows about it now)
    SaveSoon();
    Log(L"desktop item frames keep their files %s (%zu to convert)", to == DesktopStore::Folder ? L"in their own folders" : L"on the desktop",
        convert.size());
    for (int id : convert) QueueFileJob([this, id, to]() { ConvertFrame(id, to); });
    return true;
}

void App::ConvertFrame(int id, DesktopStore to) {
    Frame* f = FindFrame(id);
    if (!f || !f->IsDesktopFrame() || f->Settings().store == to) return;
    FrameSettings s = f->Settings();
    const std::wstring name = s.title.empty() ? std::wstring(kDesktopItemsName) : s.title;
    if (to == DesktopStore::Folder) {
        // Desktop → own folder: everything it holds moves into a new folder, in the order shown.
        const std::vector<std::wstring> names = s.items;
        std::wstring folder = s.folder;   // (one left over from an earlier conversion is used again)
        if (folder.empty() || !fileops::FolderExists(folder)) folder = fileops::CreateFrameFolder(name);
        if (folder.empty()) {
            ShowBalloon(Balloon::Info, L"A frame could not get a folder", L"“" + name + L"” keeps its files on the desktop.");
            return;
        }
        for (const auto& n : names) m_keepHidden.insert(shell::FoldKey(n));   // hidden until they are in the folder
        s.store = DesktopStore::Folder;
        s.folder = folder;
        s.items.clear();
        s.links.clear();
        f->ApplySettings(s);
        UpdateManagedSnapshot();
        const auto failed = TakeIntoFolderNow(id, names, std::wstring(), false, true);
        m_keepHidden.clear();
        UpdateManagedSnapshot();
        if (!failed.empty()) {   // (open in a program): back on the desktop, next to the frame
            deskicons::Group g;
            for (const auto& fl : failed) g.keys.push_back(shell::FoldKey(fl.name));
            if (Frame* now = FindFrame(id)) g.target = now->ReservedRect();
            PostRelease({std::move(g)});
            ShowBalloon(Balloon::Info, L"Some items stayed on the desktop",
                        (failed.size() == 1 ? std::wstring(L"1 item") : std::to_wstring(failed.size()) + L" items") + L" of “" + name +
                            L"” could not be moved into its folder (open in a program?) and are on the desktop again.");
        }
        return;
    }
    // Own folder → desktop: everything in its folder moves onto the desktop, and the frame holds it there - from
    // before the files arrive, so their icons are hidden as soon as they show up. Links: the frame holds the items
    // they stand for, and the links go.
    const std::wstring folder = s.folder;
    std::vector<std::wstring> names = f->ItemNames();
    std::unordered_map<std::wstring, size_t> pos;
    for (size_t i = 0; i < s.items.size(); ++i) pos.emplace(shell::FoldKey(s.items[i]), i);
    std::stable_sort(names.begin(), names.end(), [&](const std::wstring& a, const std::wstring& b) {
        const auto pa = pos.find(shell::FoldKey(a)), pb = pos.find(shell::FoldKey(b));
        return (pa != pos.end() ? pa->second : SIZE_MAX) < (pb != pos.end() ? pb->second : SIZE_MAX);
    });
    const std::wstring desk = KnownFolderPath(FOLDERID_Desktop);
    if (desk.empty()) return;
    std::vector<std::wstring> held, files;
    for (const auto& n : names) {
        const auto link = std::find_if(s.links.begin(), s.links.end(), [&](const LinkEntry& l) { return _wcsicmp(l.file.c_str(), n.c_str()) == 0; });
        if (link != s.links.end()) {
            held.push_back(link->original);
            fileops::DeleteFileNow(folder + L"\\" + n);
            continue;
        }
        files.push_back(folder + L"\\" + n);
        held.push_back(desk + L"\\" + n);
    }
    s.store = DesktopStore::Desktop;
    s.items = held;
    s.links.clear();
    f->ApplySettings(s);
    const ULONGLONG quiet = GetTickCount64() + kReturnedQuietMs;
    for (const auto& h : held) m_returned[shell::FoldKey(h)] = quiet;   // not "new" on the desktop
    ReconcileLinks();   // its system icons are shown by Windows again - and held (hidden) by the frame
    int left = 0;
    if (!files.empty()) {
        std::vector<fileops::MoveResult> results;
        fileops::Move(files, desk, f->Hwnd(), fileops::MoveInteractive, results);
        f = FindFrame(id);
        for (const auto& r : results) {
            const std::wstring expected = desk + L"\\" + fileops::FileNameOf(r.source);
            if (r.dest.empty()) {
                ++left;
                if (f) f->RemoveItem(shell::FoldKey(expected));
            } else if (f && !fileops::SamePath(r.dest, expected)) {   // renamed on the way
                m_returned[shell::FoldKey(r.dest)] = quiet;
                f->RenameItem(shell::FoldKey(expected), r.dest);
            }
        }
    }
    if (f) {
        FrameSettings now = f->Settings();
        if (left == 0 && fileops::RemoveEmptyFrameFolder(folder)) now.folder.clear();   // (else kept: what stayed is in there)
        f->ApplySettings(now);
        f->OnItemsChanged();
    }
    UpdateManagedSnapshot();
    RequestIconSync(0);
    SaveSoon();
    SettingsWindow::OnFramesChanged();
    if (left)
        ShowBalloon(Balloon::Info, L"Some items stayed in the frame's folder",
                    (left == 1 ? std::wstring(L"1 item is") : std::to_wstring(left) + L" items are") + L" still in " + folder +
                        L" (in use, or skipped).");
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

// Windows keeps the Recycle Bin's icon in the user's registry: DefaultIcon's default value is its "empty" or "full"
// icon, switched when the bin empties or fills. (No shell notification says so: recycling a file sends an "extended
// event", deleting from the bin a delete in its folder.) A registry notification on that key wakes the controller.
void App::WatchRecycleBin() {
    if (!m_ctrl) return;
    if (!m_binEvent) {
        m_binEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!m_binEvent) return;
        m_binIcon = shell::RecycleBinIconValue();
    }
    if (!m_binKey) {   // the key - or, until Windows makes it (the first time something is deleted), the one above it
        HKEY k = nullptr;
        m_binKeyExact = RegOpenKeyExW(HKEY_CURRENT_USER, shell::kRecycleBinIconKey, 0, KEY_NOTIFY | KEY_QUERY_VALUE, &k) == ERROR_SUCCESS;
        if (!m_binKeyExact &&
            RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\CLSID", 0, KEY_NOTIFY, &k) != ERROR_SUCCESS)
            return;
        m_binKey = k;
    }
    if (RegNotifyChangeKeyValue(m_binKey, m_binKeyExact ? FALSE : TRUE, REG_NOTIFY_CHANGE_LAST_SET | REG_NOTIFY_CHANGE_NAME, m_binEvent, TRUE) !=
        ERROR_SUCCESS)
        return;
    if (!m_binWait)
        RegisterWaitForSingleObject(&m_binWait, m_binEvent, [](PVOID ctrl, BOOLEAN) { PostMessageW((HWND)ctrl, WM_DF_BINCHANGED, 0, 0); }, m_ctrl,
                                    INFINITE, WT_EXECUTEDEFAULT);
}

void App::OnRecycleBinChanged() {
    if (m_shuttingDown) return;
    if (m_binKey && !m_binKeyExact) {   // something changed above it: maybe its key is there now
        HKEY k = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, shell::kRecycleBinIconKey, 0, KEY_NOTIFY | KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
            RegCloseKey(m_binKey);
            m_binKey = k;
            m_binKeyExact = true;
        }
    }
    WatchRecycleBin();   // (one notification per change: armed again before the value is read)
    const std::wstring now = shell::RecycleBinIconValue();
    if (now == m_binIcon) return;
    m_binIcon = now;
    Log(L"recycle bin: its icon is now %s", now.c_str());
    for (const auto& f : m_frames) f->RefreshBinIcons();
}

UINT App::TrackMenu(HMENU menu, UINT flags, POINT at, HWND owner) {
    if (m_menuAnswer) return m_menuAnswer(menu);
    return (UINT)TrackPopupMenuEx(menu, flags | TPM_RETURNCMD, at.x, at.y, owner, nullptr);
}

void App::AskDrawnFrame(const RECT& rect, const RECT& drawn, POINT at) {
    m_drawMenuOpen = true;   // (the drawn rectangle stays while the icons in it are looked up and the menu is open)
    RunOnWorker([rect, drawn, at]() {
        std::vector<std::wstring> names = deskicons::ItemsInRect(drawn);
        RunOnUi([rect, at, names]() { App::Get().CreateDrawnFrame(rect, at, names); });
    }, true);
}

// The kinds of frame, as on a new frame's buttons: the icons it was drawn around (or an empty frame for desktop icons),
// a folder, the usual folders, a smart frame.
void App::CreateDrawnFrame(const RECT& rect, POINT at, const std::vector<std::wstring>& enclosed) {
    enum : UINT { MKeep = 1, MDesktopIcons, MBrowse, MDesktop, MDocuments, MDownloads, MPictures, MSmartFirst = 100 };
    HMENU m = CreatePopupMenu();
    HMENU smart = CreatePopupMenu();
    const size_t n = enclosed.size();
    const std::wstring keep = n == 1 ? std::wstring(L"Keep this icon here") : L"Keep these " + std::to_wstring(n) + L" icons here";
    AppendMenuW(m, MF_STRING, n ? MKeep : MDesktopIcons, n ? keep.c_str() : L"Desktop icons");
    AppendMenuW(m, MF_STRING, MBrowse, L"Choose folder…");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, MDesktop, L"Desktop folder");
    AppendMenuW(m, MF_STRING, MDocuments, L"Documents");
    AppendMenuW(m, MF_STRING, MDownloads, L"Downloads");
    AppendMenuW(m, MF_STRING, MPictures, L"Pictures");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    for (int i = 0; i < SmartCount; ++i) AppendMenuW(smart, MF_STRING, MSmartFirst + i, SmartFrameName(i));
    AppendMenuW(m, MF_POPUP, reinterpret_cast<UINT_PTR>(smart), L"Smart frame");
    SetMenuDefaultItem(m, n ? MKeep : MDesktopIcons, FALSE);
    ForceForeground(m_ctrl);
    const UINT cmd = TrackMenu(m, TPM_RIGHTBUTTON | TPM_NONOTIFY, at, m_ctrl);
    PostMessageW(m_ctrl, WM_NULL, 0, 0);
    DestroyMenu(m);   // (and the submenu)
    m_overlay.Hide();
    m_drawMenuOpen = false;
    Log(L"drawn frame: menu choice %u (%zu icon(s) in it)", cmd, n);
    auto folder = [&](const KNOWNFOLDERID& id) { CreateFrame(rect, KnownFolderPath(id)); };
    switch (cmd) {
    case MKeep:
        if (Frame* f = CreateFrame(rect, std::wstring())) f->MakeDesktopFrame(enclosed);
        break;
    case MDesktopIcons:
        if (Frame* f = CreateFrame(rect, std::wstring(), FrameKind::DesktopItems)) {
            ForceForeground(f->Hwnd());
            f->BeginTitleRename();
        }
        break;
    case MBrowse: {
        std::wstring path;
        if (PickFolder(nullptr, KnownFolderPath(FOLDERID_Desktop), L"Choose a folder for the new frame", path)) CreateFrame(rect, path);
        break;
    }
    case MDesktop: folder(FOLDERID_Desktop); break;
    case MDocuments: folder(FOLDERID_Documents); break;
    case MDownloads: folder(FOLDERID_Downloads); break;
    case MPictures: folder(FOLDERID_Pictures); break;
    default:
        if (cmd >= MSmartFirst && cmd < MSmartFirst + (UINT)SmartCount) NewSmartFrame((int)(cmd - MSmartFirst), &rect);
        break;
    }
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
    if (m_desktopNotify || !n) {
        m_desktopNotifyRefused = 0;
    } else {   // (tried again by TmrZCheck - soon, then less often: folderwatch::RetryWait)
        const DWORD wait = folderwatch::RetryWait(++m_desktopNotifyRefused);
        m_desktopNotifyNext = GetTickCount64() + wait;
        Log(L"desktop: Windows refused its change notifications - tried again in %lu s", wait / 1000);
    }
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
    for (auto& f : m_frames) f->RefreshEffects();   // (fade while not used: they are in use now)
    Log(L"peek: on");
}

void App::EndPeek() {
    if (!m_peeking) return;
    m_peeking = false;
    m_peekForNotes = false;
    notecard::HideAll(true);   // (the notes the shortcut showed)
    m_allowZ = true;
    for (auto& f : m_frames)
        if (f->Hwnd()) SetWindowPos(f->Hwnd(), HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    m_allowZ = false;
    if (m_peekOverlay) ShowWindow(m_peekOverlay, SW_HIDE);
    if (m_peekShowedFrames && m_quickHidden) SetFramesVisible(false);
    m_peekShowedFrames = false;
    EnsureZOrder();   // back down to the desktop
    for (auto& f : m_frames) f->RefreshEffects();
    Log(L"peek: off");
}

bool App::ToggleNotes() {
    if (notecard::AnySticky()) {   // shown: pressed again - they go (and the Peek that brought them)
        notecard::HideAll(true);
        if (m_peeking && m_peekForNotes) EndPeek();
        return true;
    }
    const bool any = std::any_of(m_frames.begin(), m_frames.end(), [](const auto& f) {
        return f->IsActiveTab() && !f->Settings().note.empty() && !f->NeedsFolder();
    });
    if (!any) {
        ShowBalloon(Balloon::Info, L"No frame has a note yet", L"Point at the note button at the left of a frame's title bar, or right-click the "
                                                               L"frame: Add a note to this frame.");
        return false;
    }
    if (!m_peeking) {   // over the windows, so the notes can be read wherever you are
        StartPeek();
        m_peekForNotes = m_peeking;
    }
    for (auto& f : m_frames)
        if (f->IsShown() && !f->Settings().note.empty()) notecard::Show(f.get(), false, true);
    Log(L"notes: shown");
    return true;
}

void App::SetHotkey(int which, const std::wstring& text) {
    if (which == HotkeyPeek) m_cfg.global.peekKey = text;
    else if (which == HotkeyQuickHide) m_cfg.global.quickHideKey = text;
    else if (which == HotkeyNotes) m_cfg.global.notesKey = text;
    else return;
    RegisterHotkeys();
    SaveSoon();
}

void App::RegisterHotkeys() {
    if (!m_ctrl) return;
    const std::wstring keys[HotkeyCount] = {m_cfg.global.peekKey, m_cfg.global.quickHideKey, m_cfg.global.notesKey};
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
std::vector<Frame*> App::RuleFrames() const {
    std::vector<Frame*> v;
    for (const auto& f : m_frames)
        if (f->IsDesktopFrame() && !f->Settings().rules.empty()) v.push_back(f.get());
    // Frames put in order come first (1, 2, ...); the others follow in the order they were made.
    std::stable_sort(v.begin(), v.end(), [](Frame* a, Frame* b) {
        const int oa = a->Settings().ruleOrder > 0 ? a->Settings().ruleOrder : INT_MAX;
        const int ob = b->Settings().ruleOrder > 0 ? b->Settings().ruleOrder : INT_MAX;
        return oa < ob;
    });
    return v;
}

void App::MoveRuleOrder(int frameId, int delta) {
    std::vector<Frame*> v = RuleFrames();
    const auto at = std::find_if(v.begin(), v.end(), [frameId](Frame* f) { return f->Id() == frameId; });
    if (at == v.end()) return;
    const int i = (int)(at - v.begin()), j = i + delta;
    if (j < 0 || j >= (int)v.size()) return;
    std::swap(v[i], v[j]);
    for (int k = 0; k < (int)v.size(); ++k) {   // numbered again: 1, 2, 3 ...
        const int order = k + 1;
        if (v[k]->Settings().ruleOrder != order) UpdateFrames(v[k]->Id(), [order](FrameSettings& s) { s.ruleOrder = order; });
    }
    Log(L"rules: frame %d checked %s", frameId, delta < 0 ? L"earlier" : L"later");
    SaveSoon();
}

static std::wstring FileNameOf(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

Frame* App::RuleTarget(const std::wstring& name, bool isFolder) const {
    const std::wstring file = FileNameOf(name);
    for (Frame* f : RuleFrames())
        if (rules::Matches(f->Settings().rules, file, isFolder)) return f;
    return nullptr;
}

App::RulePreview App::PreviewRules(int frameId, const std::wstring& text) const {
    RulePreview p;
    if (rules::Split(text).empty()) return p;
    std::vector<Frame*> order = RuleFrames();
    if (std::none_of(order.begin(), order.end(), [frameId](Frame* f) { return f->Id() == frameId; })) {
        Frame* self = FindFrame(frameId);   // (no saved rules yet: it would be checked after the others)
        if (!self) return p;
        order.push_back(self);
    }
    std::unordered_set<std::wstring> held;
    for (const auto& f : m_frames)
        if (f->KeepsFilesOnDesktop())
            for (const auto& k : f->Settings().items) held.insert(shell::FoldKey(k));
    for (const auto& item : rules::DesktopFiles()) {
        if (held.count(shell::FoldKey(item.path))) continue;   // already in a frame
        const std::wstring file = FileNameOf(item.path);
        if (!rules::Matches(text, file, item.folder)) continue;
        Frame* first = nullptr;
        for (Frame* f : order) {
            const std::wstring& r = f->Id() == frameId ? text : f->Settings().rules;
            if (rules::Matches(r, file, item.folder)) { first = f; break; }
        }
        if (!first || first->Id() == frameId) p.mine.push_back(file);
        else p.earlier.emplace_back(file, first->DisplayTitle());
    }
    return p;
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
    for (auto& [frame, names] : plan) {
        if (frame->HasOwnFolder())   // moved into its folder right away (and again while a file is still open)
            for (const auto& name : names) QueueRuleMove(frame, name, 0);
        else
            AssignDesktopItems(frame, names);
    }
    Log(L"rules: sorted %d desktop item(s) into %zu frame(s)", n, plan.size());
    return n;
}

// =============================================================================================
// "Move to frame" in the desktop's right-click menu
// =============================================================================================
void App::SetMoveToMenu(bool on) {
    m_cfg.global.moveToMenu = on;
    SaveSoon();
    UpdateMoveToMenu();
}

void App::UpdateMoveToMenu() {
    // A run with its own settings file (/config: tests, a portable copy) leaves Explorer's menu alone.
    if (Config::HasFilePathOverride()) return;
    const std::wstring own = Config::Directory() + L"\\addin";
    if (!m_cfg.global.moveToMenu) {
        move_menu::Unregister(own);
        return;
    }
    const std::wstring dll = explorer_addin::ExtractDll();
    if (dll.empty()) return;
    if (!fileops::SamePath(move_menu::RegisteredDll(), dll)) move_menu::Register(dll);
}

bool App::MoveToFrame(int frameId, const std::vector<std::wstring>& paths) {
    Frame* f = FindFrame(frameId);
    if (!f || paths.empty() || f->NeedsFolder()) return false;
    const std::wstring desk = KnownFolderPath(FOLDERID_Desktop), pub = KnownFolderPath(FOLDERID_PublicDesktop);
    std::vector<std::wstring> items;   // (only what is on the desktop - as the menu offers it)
    for (const auto& p : paths) {
        const std::wstring parent = fileops::ParentOf(p);
        if ((fileops::SamePath(parent, desk) || fileops::SamePath(parent, pub) || fileops::SamePath(parent, m_moveTestDesktop)) &&
            GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES)
            items.push_back(p);
    }
    if (items.empty()) return false;
    if (f->IsTabbed() && !f->IsActiveTab()) SwitchTab(f);   // (the frame shows them arriving)
    Log(L"move menu: %zu item(s) into frame %d", items.size(), frameId);
    if (f->IsDesktopFrame()) {
        if (f->HasOwnFolder()) {
            const int id = frameId;
            QueueFileJob([this, id, items]() { TakeIntoFolderNow(id, items, std::wstring(), false); });
        } else {
            AssignDesktopItems(f, items);
        }
        return true;
    }
    // A folder frame: the items move into its folder (the first one, when it shows several).
    const std::wstring folder = f->Settings().folder;
    const HWND owner = f->Hwnd();
    QueueFileJob([items, folder, owner]() {
        std::vector<fileops::MoveResult> results;
        fileops::Move(items, folder, owner, fileops::MoveInteractive, results);
    });
    return true;
}

// =============================================================================================
// Clean-up suggestions
// =============================================================================================
static ULONGLONG FileTimeValue(const FILETIME& ft) { return ((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime; }

std::vector<std::wstring> App::OldDesktopFiles(int days) const {
    std::vector<std::wstring> out;
    if (days <= 0) return out;
    std::unordered_set<std::wstring> held;   // (icons in frames are tidy already)
    for (const auto& f : m_frames)
        if (f->KeepsFilesOnDesktop())
            for (const auto& k : f->Settings().items) held.insert(shell::FoldKey(k));
    const std::wstring publicDesk = KnownFolderPath(FOLDERID_PublicDesktop);
    FILETIME nowFt;
    GetSystemTimeAsFileTime(&nowFt);
    const ULONGLONG now = FileTimeValue(nowFt), age = (ULONGLONG)days * 864000000000ULL;
    for (const auto& item : rules::DesktopFiles()) {
        if (item.folder) continue;   // files only: folders and shortcuts are meant to be on the desktop
        const std::wstring name = FileNameOf(item.path);
        if (rules::Matches(L"*.lnk; *.url; *.appref-ms; *.pif; desktop.ini; ~$*", name, false)) continue;
        if (!publicDesk.empty() && fileops::SamePath(fileops::ParentOf(item.path), publicDesk)) continue;   // (shared by all users)
        if (held.count(shell::FoldKey(item.path))) continue;
        WIN32_FILE_ATTRIBUTE_DATA a{};
        if (!GetFileAttributesExW(item.path.c_str(), GetFileExInfoStandard, &a)) continue;
        // Not opened (where Windows keeps that), changed or put there for that long.
        const ULONGLONG newest = std::max({FileTimeValue(a.ftCreationTime), FileTimeValue(a.ftLastWriteTime), FileTimeValue(a.ftLastAccessTime)});
        if (newest && newest + age < now) out.push_back(item.path);
    }
    std::sort(out.begin(), out.end(), [](const std::wstring& x, const std::wstring& y) { return _wcsicmp(x.c_str(), y.c_str()) < 0; });
    return out;
}

void App::SuggestCleanup() {
    const GlobalSettings& g = m_cfg.global;
    if (!g.cleanup || m_shuttingDown || m_frames.empty()) return;
    const int64_t now = (int64_t)_time64(nullptr);
    if (g.cleanupNotified > 0 && now >= g.cleanupNotified && now - g.cleanupNotified < kCleanupEverySec) return;
    const std::vector<std::wstring> old = OldDesktopFiles(g.cleanupDays);
    if (old.size() < kCleanupMinFiles) return;
    m_cfg.global.cleanupNotified = now;
    SaveSoon();
    const Frame* to = CleanupTarget(false);
    ShowBalloon(Balloon::Cleanup, L"Clean up the desktop?",
                std::to_wstring(old.size()) + L" files there have not been opened or changed for " + std::to_wstring(g.cleanupDays) +
                    L" days. Click here to move them into “" + (to ? to->DisplayTitle() : std::wstring(kOldFilesTitle)) + L"”.");
}

void App::AskCleanup(HWND owner) {
    if (m_balloon == Balloon::Cleanup) m_balloon = Balloon::None;
    const int days = m_cfg.global.cleanupDays;
    const std::vector<std::wstring> old = OldDesktopFiles(days);
    if (old.empty()) {
        MessageBoxW(owner, (L"No files on the desktop have gone unopened and unchanged for " + std::to_wstring(days) + L" days.").c_str(),
                    DF_PRODUCT_NAME, MB_OK | MB_ICONINFORMATION);
        return;
    }
    const Frame* to = CleanupTarget(false);
    const std::wstring where = to ? L"“" + to->DisplayTitle() + L"”" : L"a new frame, “" + std::wstring(kOldFilesTitle) + L"”";
    std::wstring list;
    const size_t show = std::min<size_t>(old.size(), 8);
    for (size_t i = 0; i < show; ++i) list += L"\n•  " + FileNameOf(old[i]);
    if (old.size() > show) list += L"\n… and " + std::to_wstring(old.size() - show) + L" more";
    const std::wstring main = (old.size() == 1 ? std::wstring(L"Move 1 file") : L"Move " + std::to_wstring(old.size()) + L" files") + L" into " + where + L"?";
    const std::wstring content = L"Not opened or changed for " + std::to_wstring(days) + L" days:" + list +
                                 L"\n\nYou can drag any of them back out of the frame.";
    const std::wstring move = old.size() == 1 ? std::wstring(L"Move it") : std::wstring(L"Move them");
    TASKDIALOG_BUTTON buttons[] = {{101, move.c_str()}};
    TASKDIALOGCONFIG tdc{};
    tdc.cbSize = sizeof(tdc);
    tdc.hwndParent = owner;
    tdc.hInstance = m_inst;
    tdc.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | (owner ? TDF_POSITION_RELATIVE_TO_WINDOW : 0);
    tdc.dwCommonButtons = TDCBF_CANCEL_BUTTON;
    tdc.pszWindowTitle = L"Clean up the desktop";
    tdc.pszMainInstruction = main.c_str();
    tdc.pszContent = content.c_str();
    tdc.pszFooter = L"Settings → Desktop → Clean-up suggestions";
    tdc.cButtons = ARRAYSIZE(buttons);
    tdc.pButtons = buttons;
    tdc.nDefaultButton = 101;
    if (!owner) ForceForeground(m_ctrl);
    int pressed = IDCANCEL;
    if (FAILED(TaskDialogIndirect(&tdc, &pressed, nullptr, nullptr)) || pressed != 101) return;
    CleanUpNow(old);
}

int App::CleanUpNow(const std::vector<std::wstring>& paths) {
    if (paths.empty()) return 0;
    Frame* to = CleanupTarget(true);
    if (!to) return 0;
    if (to->HasOwnFolder()) {   // moved into its folder (again later while a file is still open)
        for (const auto& p : paths) QueueRuleMove(to, p, 0);
    } else {
        AssignDesktopItems(to, paths);
    }
    Log(L"clean-up: %zu old file(s) into frame %d", paths.size(), to->Id());
    return (int)paths.size();
}

Frame* App::CleanupTarget(bool create) {
    if (Frame* f = m_cfg.global.cleanupFrame > 0 ? FindFrame(m_cfg.global.cleanupFrame) : nullptr)
        if (f->IsDesktopFrame() && !f->NeedsFolder()) return f;
    for (const auto& f : m_frames)   // (one made earlier, the setting since lost)
        if (f->IsDesktopFrame() && f->Settings().title == kOldFilesTitle) return f.get();
    if (!create) return nullptr;
    Frame* f = CreateFrame(DefaultFrameRect(), std::wstring(), FrameKind::DesktopItems);
    if (!f) return nullptr;
    const int id = f->Id();
    UpdateFrames(id, [](FrameSettings& s) { s.title = kOldFilesTitle; });
    if ((f = FindFrame(id)) != nullptr) f->RenameOwnFolder();   // (its folder is named after it)
    m_cfg.global.cleanupFrame = id;
    SaveSoon();
    OnFramesChanged();
    return f;
}

// =============================================================================================
// Undo removing a frame
// =============================================================================================
void App::RecordRemoval(const std::vector<Frame*>& frames) {
    if (!m_cfg.global.undoRemove || frames.empty()) return;
    auto rec = std::make_unique<UndoRecord>();
    rec->at = GetTickCount64();
    for (Frame* f : frames) {
        RemovedFrame r;
        r.s = f->Settings();
        if (f->IsTabbed()) {   // the frame it goes back into, if the rest of its group stays
            for (Frame* m : GroupMembers(f->Group()))
                if (std::find(frames.begin(), frames.end(), m) == frames.end()) { r.hostId = m->Id(); break; }
            if (const Frame* a = ActiveTab(f->Group())) {   // (the shown tab knows the group's place)
                r.s.rect = a->Settings().rect;
                r.s.collapsed = a->Settings().collapsed;
            }
        }
        rec->frames.push_back(std::move(r));
    }
    const Frame* first = frames.front();
    rec->what = frames.size() > 1 ? L"frame with " + std::to_wstring(frames.size()) + L" tabs"
                : first->IsTabbed() ? L"tab “" + first->DisplayTitle() + L"”"
                                    : L"frame “" + first->DisplayTitle() + L"”";
    m_undo = std::move(rec);
    ShowBalloon(Balloon::UndoRemove, L"Removed the " + m_undo->what, L"Click here to undo. (Also in the tray menu for 10 minutes.)");
}

bool App::CanUndoRemove() const { return m_undo && GetTickCount64() - m_undo->at < kUndoRemoveMs; }

std::wstring App::UndoRemoveText() const { return CanUndoRemove() ? m_undo->what : std::wstring(); }

static void RenameInList(std::vector<std::wstring>& names, const std::wstring& from, const std::wstring& to) {
    for (auto& n : names)
        if (_wcsicmp(n.c_str(), from.c_str()) == 0) n = to;
}

bool App::UndoRemove() {
    if (!CanUndoRemove()) return false;
    std::unique_ptr<UndoRecord> rec = std::move(m_undo);
    if (m_balloon == Balloon::UndoRemove) m_balloon = Balloon::None;
    if (m_peeking) EndPeek();
    if (m_quickHidden) SetQuickHidden(false);
    std::unordered_set<std::wstring> held;   // icons other frames hold now stay there
    for (const auto& f : m_frames)
        if (f->KeepsFilesOnDesktop())
            for (const auto& k : f->Settings().items) held.insert(shell::FoldKey(k));
    std::vector<std::pair<Frame*, const RemovedFrame*>> made;
    for (const auto& r : rec->frames) {
        FrameSettings s = r.s;
        if (FindFrame(s.id)) s.id = m_cfg.global.nextId++;
        if (IsFolderStore(s) && !s.folder.empty()) {
            // Its own folder: made again if it went, the files that went to the desktop come back into it.
            SHCreateDirectoryExW(nullptr, s.folder.c_str(), nullptr);
            std::vector<std::wstring> back;
            for (const auto& [from, to] : r.moved)
                if (GetFileAttributesW(to.c_str()) != INVALID_FILE_ATTRIBUTES) back.push_back(to);
            if (!back.empty()) {
                std::vector<fileops::MoveResult> results;
                Log(L"undo: moving %zu item(s) back into %s", back.size(), s.folder.c_str());
                fileops::Move(back, s.folder, m_ctrl, fileops::MoveSilent, results);
                for (const auto& res : results) {   // (a name taken meanwhile: the order list follows)
                    if (res.dest.empty()) continue;
                    const auto m = std::find_if(r.moved.begin(), r.moved.end(), [&](const auto& p) { return fileops::SamePath(p.second, res.source); });
                    if (m != r.moved.end()) RenameInList(s.items, fileops::FileNameOf(m->first), fileops::FileNameOf(res.dest));
                }
            }
            // Its DeskFrames links (This PC, the Recycle Bin ...) went when the files were put back: made again.
            std::vector<LinkEntry> links;
            for (const auto& l : s.links) {
                if (GetFileAttributesW((s.folder + L"\\" + l.file).c_str()) != INVALID_FILE_ATTRIBUTES) {
                    links.push_back(l);   // (still there: the folder was kept)
                    continue;
                }
                PIDLIST_ABSOLUTE pidl = nullptr;
                if (FAILED(SHParseDisplayName(l.original.c_str(), nullptr, &pidl, 0, nullptr)) || !pidl) continue;
                std::wstring name = l.file;
                if (name.size() > 4 && _wcsicmp(name.c_str() + name.size() - 4, L".lnk") == 0) name.resize(name.size() - 4);
                const std::wstring file = fileops::CreateLink(pidl, s.folder, name);
                CoTaskMemFree(pidl);
                if (file.empty()) continue;
                RenameInList(s.items, l.file, file);
                links.push_back(LinkEntry{file, l.original});
            }
            s.links = std::move(links);
        } else if (IsDesktopStore(s)) {
            s.items.erase(std::remove_if(s.items.begin(), s.items.end(), [&](const std::wstring& k) { return held.count(shell::FoldKey(k)) > 0; }),
                          s.items.end());
            for (const auto& k : s.items) held.insert(shell::FoldKey(k));
        }
        s.group = 0;   // (tabs go back into their frames below)
        s.tab = 0;
        s.activeTab = false;
        auto f = std::make_unique<Frame>(s);
        if (!f->Create()) continue;
        made.emplace_back(f.get(), &r);
        m_frames.push_back(std::move(f));
    }
    // Tabs: back into the frame they were part of, at their place in the tab strip; a whole frame with tabs is
    // put together again around its first tab.
    std::unordered_map<int, int> rebuilt;   // old group -> the frame its tabs join
    Frame* shownTab = nullptr;
    for (auto& [f, r] : made) {
        if (r->s.group == 0) continue;
        Frame* host = r->hostId ? FindFrame(r->hostId) : nullptr;
        if (!host) {
            const auto g = rebuilt.find(r->s.group);
            if (g == rebuilt.end()) {
                rebuilt[r->s.group] = f->Id();
                if (r->s.activeTab) shownTab = f;
                continue;
            }
            host = FindFrame(g->second);
        }
        if (!host) continue;
        MergeInto(f, host);
        MoveTab(f, r->s.tab);
        if (r->s.activeTab || r->hostId) shownTab = f;
    }
    if (shownTab && shownTab->IsTabbed()) SwitchTab(shownTab);
    m_desktopFramesUsed = true;
    ReconcileLinks();   // (also the icons the frames hold again)
    UpdateManagedSnapshot();
    EnsureZOrder();
    SaveSoon();
    OnFramesChanged();
    RequestIconSync();
    Log(L"undo: %zu frame(s) back (%s)", made.size(), rec->what.c_str());
    return !made.empty();
}

// =============================================================================================
// Labels and notes on icons
// =============================================================================================
const ItemLabel* App::LabelOf(const std::wstring& path) const {
    if (!m_cfg.global.labels || path.empty() || m_labelIndex.empty()) return nullptr;
    const auto it = m_labelIndex.find(shell::FoldKey(path));
    return it == m_labelIndex.end() ? nullptr : &m_cfg.labels[it->second];
}

void App::SetLabelColor(const std::vector<std::wstring>& paths, int color) {
    color = Clamp(color, 0, kLabelColorCount);
    for (const auto& p : paths) {
        if (p.empty()) continue;
        const std::wstring k = shell::FoldKey(p);
        const auto at = m_labelIndex.find(k);
        if (at != m_labelIndex.end()) {
            m_cfg.labels[at->second].color = color;
        } else if (color > 0) {
            m_cfg.labels.push_back(ItemLabel{p, color, std::wstring()});
            m_labelIndex[k] = m_cfg.labels.size() - 1;
        }
    }
    OnLabelsChanged();
}

void App::SetLabelNote(const std::wstring& path, const std::wstring& note) {
    if (path.empty()) return;
    std::wstring n = note;   // one line, not too long
    for (auto& ch : n)
        if (ch == L'\r' || ch == L'\n' || ch == L'\t') ch = L' ';
    while (!n.empty() && iswspace(n.back())) n.pop_back();
    while (!n.empty() && iswspace(n.front())) n.erase(0, 1);
    if (n.size() > 300) n.resize(300);
    const std::wstring k = shell::FoldKey(path);
    const auto at = m_labelIndex.find(k);
    if (at != m_labelIndex.end()) {
        m_cfg.labels[at->second].note = n;
    } else if (!n.empty()) {
        m_cfg.labels.push_back(ItemLabel{path, 0, n});
        m_labelIndex[k] = m_cfg.labels.size() - 1;
    }
    OnLabelsChanged();
}

void App::MoveLabel(const std::wstring& from, const std::wstring& to) {
    if (m_labelIndex.empty() || from.empty() || to.empty()) return;
    const auto at = m_labelIndex.find(shell::FoldKey(from));
    if (at == m_labelIndex.end()) return;
    m_cfg.labels[at->second].path = to;
    Log(L"labels: \"%s\" moved to \"%s\"", from.c_str(), to.c_str());
    OnLabelsChanged();
}

void App::SetLabelsShown(bool on) {
    if (m_cfg.global.labels == on) return;
    m_cfg.global.labels = on;
    OnLabelsChanged();
}

void App::OnLabelsChanged() {
    auto& v = m_cfg.labels;
    v.erase(std::remove_if(v.begin(), v.end(), [](const ItemLabel& l) { return l.path.empty() || (l.color == 0 && l.note.empty()); }), v.end());
    m_labelIndex.clear();
    for (size_t i = 0; i < v.size(); ++i) m_labelIndex.emplace(shell::FoldKey(v[i].path), i);   // (the first one of a path counts)
    ++m_labelsGen;
    for (auto& f : m_frames) f->Redraw();
    SaveSoon();
}

void App::PruneLabels() {
    // Labels of items that are gone - their folder is there, they are not. (A drive that is not connected
    // keeps its labels.)
    auto& v = m_cfg.labels;
    const size_t before = v.size();
    v.erase(std::remove_if(v.begin(), v.end(), [](const ItemLabel& l) {
                if (l.path.size() < 3 || l.path[1] != L':' || l.path[2] != L'\\') return false;   // (local paths only)
                if (GetFileAttributesW(l.path.c_str()) != INVALID_FILE_ATTRIBUTES) return false;
                const std::wstring parent = fileops::ParentOf(l.path);
                const DWORD pa = parent.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(parent.c_str());
                return pa != INVALID_FILE_ATTRIBUTES && (pa & FILE_ATTRIBUTE_DIRECTORY);
            }),
            v.end());
    if (v.size() != before) Log(L"labels: %zu of items that are gone removed", before - v.size());
    m_labelIndex.clear();
    for (size_t i = 0; i < v.size(); ++i) m_labelIndex.emplace(shell::FoldKey(v[i].path), i);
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
    ReconcileLinks();             // (also the held icons)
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
    ReconcileLinks();   // system icons hidden for DeskFrames links that are gone come back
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
    if (CanUndoRemove()) {
        AppendMenuW(m, MF_STRING, CmdUndoRemove, (L"&Undo: remove " + UndoRemoveText()).c_str());
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    }
    AppendMenuW(m, MF_STRING, CmdNewFrame, L"&New frame…");
    AppendMenuW(m, MF_STRING, CmdNewDesktopFrame, L"New des&ktop items frame");
    HMENU smart = CreatePopupMenu();
    for (int i = 0; i < SmartCount; ++i) AppendMenuW(smart, MF_STRING, CmdSmartFirst + i, SmartFrameName(i));
    AppendMenuW(m, MF_POPUP, reinterpret_cast<UINT_PTR>(smart), L"New s&mart frame");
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
    AppendMenuW(icons, MF_STRING, CmdCleanup, L"&Clean up old files…");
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
    if (cmd >= (UINT)CmdSmartFirst && cmd < (UINT)CmdSmartFirst + (UINT)SmartCount) {
        NewSmartFrame((int)(cmd - (UINT)CmdSmartFirst));
        return;
    }
    switch (cmd) {
    case CmdNewFrame: NewFrameInteractive(nullptr); break;
    case CmdUndoRemove: UndoRemove(); break;
    case CmdCleanup: AskCleanup(nullptr); break;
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
        for (auto& f : m_frames) f->OnExplorerRestarted();   // (their change notifications went with the old Explorer)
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
            else if (m_balloon == Balloon::UndoRemove)
                UndoRemove();
            else if (m_balloon == Balloon::Cleanup)
                AskCleanup(nullptr);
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
        // (In line with the file moves: a frame whose items go back to the desktop moves them first.)
        const int id = (int)wp;
        const bool putBack = lp != 0;
        QueueFileJob([this, id, putBack]() { RemoveFrameNow(id, putBack); });
        return 0;
    }
    case WM_DF_FILEJOBS:
        RunFileJobs();
        return 0;
    case WM_COPYDATA: {   // "Move to frame" picked in Explorer's menu: "<frame id>\n<path>\n<path>..."
        const auto* cds = reinterpret_cast<const COPYDATASTRUCT*>(lp);
        if (!cds || cds->dwData != movemenu::kCopyDataMove || !cds->lpData || cds->cbData < 4 || cds->cbData > (8u << 20)) break;
        std::wstring text(static_cast<const wchar_t*>(cds->lpData), cds->cbData / sizeof(wchar_t));
        while (!text.empty() && text.back() == L'\0') text.pop_back();
        std::vector<std::wstring> parts;
        for (size_t pos = 0; pos <= text.size();) {
            size_t eol = text.find(L'\n', pos);
            if (eol == std::wstring::npos) eol = text.size();
            if (eol > pos) parts.push_back(text.substr(pos, eol - pos));
            pos = eol + 1;
        }
        if (parts.size() < 2 || !FindFrame(_wtoi(parts[0].c_str()))) return FALSE;
        const int id = _wtoi(parts[0].c_str());
        parts.erase(parts.begin());
        m_moveRequests.emplace_back(id, std::move(parts));   // (done in a moment: Explorer is waiting for the answer)
        PostMessageW(m_ctrl, WM_DF_MOVETOFRAME, 0, 0);
        return TRUE;
    }
    case WM_DF_BINCHANGED:
        OnRecycleBinChanged();
        return 0;
    case WM_DF_MOVETOFRAME: {
        auto requests = std::move(m_moveRequests);
        m_moveRequests.clear();
        for (auto& [id, paths] : requests) MoveToFrame(id, paths);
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
            // (Windows did not take the registration: again, when its wait is over)
            if (!m_desktopNotify && GetTickCount64() >= m_desktopNotifyNext) RegisterDesktopNotify();
            // Safety net for icon moves nobody announced: re-check every 30 s while frames hold icons (not needed while
            // the Explorer add-in hides them).
            if (++m_zTicks % 15 == 0 && !ManagedSnapshot()->empty() && !explorer_addin::Attached()) RequestIconSync(0);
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
        else if (wp == TmrRuleMoves) RunRuleMoves();
        else if (wp == TmrCleanup) {
            KillTimer(m_ctrl, TmrCleanup);
            SuggestCleanup();
            SetTimer(m_ctrl, TmrCleanup, kCleanupTimerMs, nullptr);
        }
        return 0;
    case WM_HOTKEY:
        if (wp == (WPARAM)(kHotkeyBase + HotkeyPeek)) {
            if (m_peeking) EndPeek();
            else StartPeek();
        } else if (wp == (WPARAM)(kHotkeyBase + HotkeyQuickHide) && !m_frames.empty()) {
            SetQuickHidden(!m_quickHidden);
        } else if (wp == (WPARAM)(kHotkeyBase + HotkeyNotes)) {
            ToggleNotes();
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
