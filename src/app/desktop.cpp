#include "desktop.h"
#include "app.h"
#include <process.h>

DesktopWindows FindDesktopWindows() {
    DesktopWindows d;
    HWND progman = FindWindowW(L"Progman", nullptr);
    HWND defView = progman ? FindWindowExW(progman, nullptr, L"SHELLDLL_DefView", nullptr) : nullptr;
    HWND host = defView ? progman : nullptr;
    if (!defView) {
        // After some wallpaper changes the icon view lives in a WorkerW window instead.
        HWND w = nullptr;
        while ((w = FindWindowExW(nullptr, w, L"WorkerW", nullptr)) != nullptr) {
            defView = FindWindowExW(w, nullptr, L"SHELLDLL_DefView", nullptr);
            if (defView) { host = w; break; }
        }
    }
    d.host = host ? host : progman;
    d.defView = defView;
    d.listView = defView ? FindWindowExW(defView, nullptr, L"SysListView32", nullptr) : nullptr;
    return d;
}

bool IsEmptyDesktopAt(POINT pt) {
    const DesktopWindows d = FindDesktopWindows();
    HWND h = WindowFromPoint(pt);
    if (!h || (h != d.listView && h != d.defView && h != d.host)) return false;
    if (d.listView) {
        DWORD_PTR hit = (DWORD_PTR)-1;
        if (SendMessageTimeoutW(d.listView, LVM_GETNEXTITEM, (WPARAM)-1, MAKELPARAM(LVNI_DROPHILITED, 0),
                                SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 100, &hit) &&
            (int)hit >= 0)
            return false;   // over a desktop icon (a folder, the Recycle Bin, ...): let Explorer handle it
    }
    return true;
}

void ShowDesktopIcons(HWND listView, bool show) {
    if (!listView || !IsWindow(listView)) return;
    if (show && ExplorerHidesDesktopIcons()) return;   // the user turned them off in Explorer: leave it so
    // Async: the list view belongs to Explorer, and a synchronous ShowWindow waits for a busy Explorer -
    // DeskFrames would stop responding meanwhile.
    if ((IsWindowVisible(listView) != FALSE) != show) ShowWindowAsync(listView, show ? SW_SHOWNA : SW_HIDE);
}

bool ExplorerHidesDesktopIcons() {
    DWORD v = 0, cb = sizeof(v);
    return RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced", L"HideIcons",
                        RRF_RT_REG_DWORD, nullptr, &v, &cb) == ERROR_SUCCESS && v != 0;
}

bool DoubleClickTracker::Click(POINT pt, DWORD time, UINT maxDelay, int maxDx, int maxDy) {
    if (armed && time - lastTime <= maxDelay && std::abs(pt.x - last.x) <= maxDx && std::abs(pt.y - last.y) <= maxDy) {
        armed = false;   // a third click starts over
        return true;
    }
    armed = true;
    lastTime = time;
    last = pt;
    return false;
}

// ---------------------------------------------------------------------------------------------
// Low-level mouse hook. Runs on its own thread so system-wide mouse input never waits on the UI.
// ---------------------------------------------------------------------------------------------
namespace {

constexpr ULONG_PTR kInjectedTag = 0xDF5A11EDu;

std::atomic<HWND> g_notify{nullptr};
std::atomic<HWND> g_host{nullptr};
std::atomic<HWND> g_defView{nullptr};
std::atomic<HWND> g_listView{nullptr};
std::atomic<bool> g_enabled{true};
std::atomic<bool> g_doubleClick{false};
DoubleClickTracker g_clicks;      // hook thread only
std::atomic<bool> g_movePending{false};
std::atomic<LONG> g_lastX{0}, g_lastY{0};
HHOOK g_hook = nullptr;
HANDLE g_ready = nullptr;

enum class State { Idle, Pressed, Dragging, Canceled };
State g_state = State::Idle;      // hook thread only
POINT g_start{};

inline LPARAM PackPt(POINT pt) { return MAKELPARAM((WORD)(SHORT)pt.x, (WORD)(SHORT)pt.y); }

bool IsDesktopSurface(HWND h) {
    return h && (h == g_listView.load() || h == g_defView.load() || h == g_host.load());
}

bool OverDesktopIcon() {
    HWND lv = g_listView.load();
    if (!lv || !IsWindowVisible(lv)) return false;
    DWORD_PTR res = (DWORD_PTR)-1;
    // The desktop list view tracks the hovered ("hot") icon; this needs no cross-process memory.
    if (!SendMessageTimeoutW(lv, LVM_GETHOTITEM, 0, 0, SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 60, &res))
        return true;   // unknown: be conservative and leave the click alone
    return (int)res >= 0;
}

void Post(WPARAM phase, POINT pt) {
    if (HWND n = g_notify.load()) PostMessageW(n, WM_DF_DESKDRAG, phase, PackPt(pt));
}

LRESULT CALLBACK MouseProc(int code, WPARAM wp, LPARAM lp) {
    if (code != HC_ACTION) return CallNextHookEx(g_hook, code, wp, lp);
    const auto* ms = reinterpret_cast<const MSLLHOOKSTRUCT*>(lp);
    if (ms->dwExtraInfo == kInjectedTag) return CallNextHookEx(g_hook, code, wp, lp);

    switch (wp) {
    case WM_RBUTTONDOWN:
        g_clicks.Reset();
        if (g_state == State::Idle && g_enabled.load() && g_notify.load()) {
            HWND h = WindowFromPoint(ms->pt);
            if (LogEnabled()) {
                wchar_t cls[64] = {};
                GetClassNameW(h, cls, 64);
                DWORD_PTR hot = (DWORD_PTR)-2;
                SendMessageTimeoutW(g_listView.load(), LVM_GETHOTITEM, 0, 0, SMTO_ABORTIFHUNG, 60, &hot);
                Log(L"hook: RBUTTONDOWN at %ld,%ld hwnd=%p (%s) desktop=%d lv=%p dv=%p host=%p hot=%d flags=%lu",
                    ms->pt.x, ms->pt.y, (void*)h, cls, IsDesktopSurface(h) ? 1 : 0, (void*)g_listView.load(),
                    (void*)g_defView.load(), (void*)g_host.load(), (int)hot, ms->flags);
            }
            if (IsDesktopSurface(h) && !OverDesktopIcon()) {
                g_state = State::Pressed;
                g_start = ms->pt;
                return 1;   // swallow: the desktop must not start its own right-drag
            }
        }
        break;
    case WM_MOUSEMOVE:
        if (g_state == State::Pressed) {
            const int tx = GetSystemMetrics(SM_CXDRAG) * 2, ty = GetSystemMetrics(SM_CYDRAG) * 2;
            if (std::abs(ms->pt.x - g_start.x) > tx || std::abs(ms->pt.y - g_start.y) > ty) {
                g_state = State::Dragging;
                Post(DesktopGesture::Begin, g_start);
            }
        }
        if (g_state == State::Dragging) {
            g_lastX = ms->pt.x;
            g_lastY = ms->pt.y;
            if (!g_movePending.exchange(true)) Post(DesktopGesture::Move, ms->pt);
        }
        break;   // never swallow moves (that would freeze the cursor)
    case WM_RBUTTONUP:
        if (g_state == State::Pressed) { g_state = State::Idle; Post(DesktopGesture::Click, ms->pt); return 1; }
        if (g_state == State::Dragging) { g_state = State::Idle; Post(DesktopGesture::End, ms->pt); return 1; }
        if (g_state == State::Canceled) { g_state = State::Idle; return 1; }
        break;
    case WM_LBUTTONDOWN:
    case WM_MBUTTONDOWN:
        if (g_state == State::Pressed || g_state == State::Dragging) {
            g_state = State::Canceled;
            Post(DesktopGesture::Cancel, ms->pt);
            return 1;
        }
        // Quick-hide: a double-click on an empty spot of the desktop. The clicks are never swallowed.
        if (wp == WM_LBUTTONDOWN && g_state == State::Idle && g_doubleClick.load() && g_notify.load()) {
            if (IsDesktopSurface(WindowFromPoint(ms->pt)) && !OverDesktopIcon()) {
                if (g_clicks.Click(ms->pt, ms->time, GetDoubleClickTime(), GetSystemMetrics(SM_CXDOUBLECLK) / 2,
                                   GetSystemMetrics(SM_CYDOUBLECLK) / 2))
                    Post(DesktopGesture::DoubleClick, ms->pt);
            } else {
                g_clicks.Reset();
            }
        } else if (wp == WM_MBUTTONDOWN) {
            g_clicks.Reset();
        }
        break;
    case WM_LBUTTONUP:
    case WM_MBUTTONUP:
        if (g_state == State::Canceled) return 1;
        break;
    }
    return CallNextHookEx(g_hook, code, wp, lp);
}

} // namespace

bool DesktopGesture::Start(HWND notify) {
    g_notify = notify;
    if (m_thread) return true;
    g_ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    unsigned tid = 0;
    m_thread = (HANDLE)_beginthreadex(nullptr, 0, &DesktopGesture::ThreadMain, nullptr, 0, &tid);
    if (!m_thread) { CloseHandle(g_ready); g_ready = nullptr; return false; }
    m_threadId = tid;
    SetThreadPriority(m_thread, THREAD_PRIORITY_HIGHEST);
    WaitForSingleObject(g_ready, 2000);
    CloseHandle(g_ready);
    g_ready = nullptr;
    return g_hook != nullptr;
}

void DesktopGesture::Stop() {
    g_notify = nullptr;
    if (!m_thread) return;
    PostThreadMessageW(m_threadId, WM_QUIT, 0, 0);
    WaitForSingleObject(m_thread, 2000);
    CloseHandle(m_thread);
    m_thread = nullptr;
    m_threadId = 0;
}

void DesktopGesture::SetEnabled(bool on) { g_enabled = on; }

void DesktopGesture::SetDoubleClickEnabled(bool on) { g_doubleClick = on; }

void DesktopGesture::SetDesktop(const DesktopWindows& d) {
    g_host = d.host;
    g_defView = d.defView;
    g_listView = d.listView;
}

POINT DesktopGestureTakeLatestPoint() {
    g_movePending = false;
    return POINT{g_lastX.load(), g_lastY.load()};
}

void DesktopGesture::ReplayRightClick() {
    INPUT in[2] = {};
    in[0].type = INPUT_MOUSE;
    in[0].mi.dwFlags = MOUSEEVENTF_RIGHTDOWN;
    in[0].mi.dwExtraInfo = kInjectedTag;
    in[1].type = INPUT_MOUSE;
    in[1].mi.dwFlags = MOUSEEVENTF_RIGHTUP;
    in[1].mi.dwExtraInfo = kInjectedTag;
    SendInput(2, in, sizeof(INPUT));
}

unsigned __stdcall DesktopGesture::ThreadMain(void*) {
    MSG msg;
    PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);   // create the message queue
    g_hook = SetWindowsHookExW(WH_MOUSE_LL, MouseProc, GetModuleHandleW(nullptr), 0);
    Log(L"hook: installed=%d err=%lu", g_hook ? 1 : 0, g_hook ? 0 : GetLastError());
    if (g_ready) SetEvent(g_ready);
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (g_hook) UnhookWindowsHookEx(g_hook);
    g_hook = nullptr;
    return 0;
}

// ---------------------------------------------------------------------------------------------
// Rubber-band overlay
// ---------------------------------------------------------------------------------------------
DragOverlay::~DragOverlay() {
    if (m_hwnd) DestroyWindow(m_hwnd);
}

void DragOverlay::Show(const RECT& rc) {
    HINSTANCE inst = GetModuleHandleW(nullptr);
    if (!m_hwnd) {
        WNDCLASSEXW wc{sizeof(wc)};
        if (!GetClassInfoExW(inst, L"DeskFrames.Overlay", &wc)) {
            wc = WNDCLASSEXW{sizeof(wc)};
            wc.lpfnWndProc = DefWindowProcW;
            wc.hInstance = inst;
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = L"DeskFrames.Overlay";
            RegisterClassExW(&wc);
        }
        m_hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                 L"DeskFrames.Overlay", L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
        if (!m_hwnd) return;
    }
    const int w = std::max(2, RcW(rc)), h = std::max(2, RcH(rc));
    if (!m_canvas.Resize(w, h)) return;
    m_canvas.Clear();
    UINT dpiX = 96, dpiY = 96;
    POINT c{rc.left, rc.top};
    if (FAILED(GetDpiForMonitor(MonitorFromPoint(c, MONITOR_DEFAULTTONEAREST), MDT_EFFECTIVE_DPI, &dpiX, &dpiY))) dpiX = 96;
    const float r = (float)Px(7, dpiX);
    m_canvas.FillRoundRect(0, 0, w, h, r, Premul(RGB(70, 150, 255), 70));
    m_canvas.StrokeRoundRect(0, 0, w, h, r, Premul(RGB(150, 205, 255), 230));
    POINT dst{rc.left, rc.top};
    SIZE sz{w, h};
    POINT src{0, 0};
    BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(m_hwnd, nullptr, &dst, &sz, m_canvas.DC(), &src, 0, &bf, ULW_ALPHA);
    if (!IsWindowVisible(m_hwnd)) {
        App::Get().PlaceAboveDesktop(m_hwnd);
        ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
    }
}

void DragOverlay::Hide() {
    if (m_hwnd) ShowWindow(m_hwnd, SW_HIDE);
}
