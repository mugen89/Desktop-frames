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

class DesktopGesture {
public:
    enum Phase : WPARAM { Begin = 1, Move, End, Cancel, Click };

    bool Start(HWND notify);
    void Stop();
    void SetEnabled(bool on);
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
