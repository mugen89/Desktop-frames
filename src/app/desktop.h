// Desktop integration: locating the shell desktop window, the right-drag "draw a frame"
// gesture (low-level mouse hook on a dedicated thread) and the rubber-band overlay.
#pragma once
#include "common.h"
#include "canvas.h"

struct DesktopWindows {
    HWND host = nullptr;       // top-level window that hosts SHELLDLL_DefView (Progman or WorkerW)
    HWND defView = nullptr;    // SHELLDLL_DefView
    HWND listView = nullptr;   // SysListView32 with the desktop icons
};
DesktopWindows FindDesktopWindows();
// Whether a screen point is over the desktop itself (not a window, frame or desktop icon) - during an
// OLE drag the icon under the pointer is the one the desktop highlights as the drop target.
bool IsEmptyDesktopAt(POINT pt);

// Quick-hide of the desktop icons: hides / shows the desktop's icon list view. Nothing is stored - Explorer
// shows it again when it restarts - so a crash can never leave the icons hidden for good.
void ShowDesktopIcons(HWND listView, bool show);
// Explorer's own "View > Show desktop icons" is off (then DeskFrames never shows the icons).
bool ExplorerHidesDesktopIcons();

// Two clicks make a double-click when the second comes within the double-click time and rectangle.
struct DoubleClickTracker {
    DWORD lastTime = 0;
    POINT last{};
    bool armed = false;
    bool Click(POINT pt, DWORD time, UINT maxDelay, int maxDx, int maxDy);   // true: this click completes a double-click
    void Reset() { armed = false; }
};

class DesktopGesture {
public:
    enum Phase : WPARAM { Begin = 1, Move, End, Cancel, Click, DoubleClick };

    bool Start(HWND notify);
    void Stop();
    bool Running() const { return m_thread != nullptr; }
    void SetEnabled(bool on);              // right-drag draws a frame
    void SetDoubleClickEnabled(bool on);   // a double-click on an empty spot of the desktop is reported
    void SetDesktop(const DesktopWindows& d);
    // Re-inject a right click (down+up) so the desktop shows its normal context menu.
    static void ReplayRightClick();

private:
    static unsigned __stdcall ThreadMain(void*);
    HANDLE m_thread = nullptr;
    DWORD m_threadId = 0;
};

// Latest pointer position of an ongoing gesture (coalesces high-rate mouse moves).
POINT DesktopGestureTakeLatestPoint();

class DragOverlay {
public:
    ~DragOverlay();
    void Show(const RECT& rc);
    void Hide();
    HWND Hwnd() const { return m_hwnd; }
private:
    HWND m_hwnd = nullptr;
    Canvas m_canvas;
};
