// Common includes and small helpers shared by all DeskFrames app sources.
#pragma once

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <shlguid.h>
#include <shellscalingapi.h>
#include <dwmapi.h>
#include <exdisp.h>
#include <commctrl.h>
#include <commoncontrols.h>
#include <commdlg.h>
#include <propkey.h>
#include <propvarutil.h>
#include <oleidl.h>
#include <wrl/client.h>

#include <cstdint>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>
#include <memory>
#include <algorithm>
#include <atomic>
#include <mutex>
#include <deque>
#include <unordered_map>
#include <unordered_set>
#include <functional>

#include "product.h"

using Microsoft::WRL::ComPtr;

// Private window messages
enum : UINT {
    WM_DF_JOBDONE = WM_APP + 1,   // controller: lParam = JobResult* (ownership transferred)
    WM_DF_TRAY,                   // controller: notification icon callback
    WM_DF_SHELLNOTIFY,            // frame: SHChangeNotifyRegister callback
    WM_DF_DESKDRAG,               // controller: desktop right-drag gesture (wParam = phase, lParam = point)
    WM_DF_ACTIVATEINSTANCE,       // controller: a second instance was started
    WM_DF_REMOVEFRAME,            // controller: wParam = frame id (deferred removal)
    WM_DF_RENAMEDONE,             // frame: inline rename finished (wParam = commit)
    WM_DF_DESKTOPNOTIFY,          // controller: files appeared on the desktop (icons may need pushing)
    WM_DF_UPDATE,                 // controller: update check / download result (see updater.h)
    WM_DF_FILEJOBS,               // controller: run the queued file moves of own-folder frames (App::QueueFileJob)
    WM_DF_MOVETOFRAME,            // controller: "Move to frame" picked in Explorer's menu (App::m_moveRequests)
    WM_DF_BINCHANGED,             // controller: the Recycle Bin's icon may have changed (registry watch)
};

// PIDL ownership helper
struct CoTaskMemDeleter {
    template <class T> void operator()(T* p) const noexcept { CoTaskMemFree((void*)p); }
};
// LPITEMIDLIST is an __unaligned pointer on x64; keep that qualifier in the smart pointer.
using PidlPtr = std::unique_ptr<std::remove_pointer_t<LPITEMIDLIST>, CoTaskMemDeleter>;
inline PidlPtr ClonePidl(LPCITEMIDLIST p) { return PidlPtr(p ? ILClone(p) : nullptr); }

// DPI scaling of a 96-DPI design value
inline int Px(int v, UINT dpi) { return MulDiv(v, (int)dpi, 96); }

template <class T> inline T Clamp(T v, T lo, T hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline int RcW(const RECT& r) { return r.right - r.left; }
inline int RcH(const RECT& r) { return r.bottom - r.top; }

// util.cpp
// Instances started with "/config <file>" are isolated (own single-instance lock and controller
// window class), so test copies never collide with the installed one.
void SetInstanceSuffix(const std::wstring& suffix);
std::wstring ControllerClassName();
std::wstring MutexName();
void EnableLog(bool on);                      // "/log": append diagnostics to %TEMP%\DeskFrames.log
bool LogEnabled();
void Log(const wchar_t* fmt, ...);
std::wstring FormatKBSize(uint64_t bytes);
std::wstring FormatByteSize(uint64_t bytes);
std::wstring FormatDateTime(const FILETIME& utc);
std::wstring KnownFolderPath(REFKNOWNFOLDERID id);
std::wstring ModulePath();
RECT WorkAreaFromRect(const RECT& rc);
RECT WorkAreaFromPoint(POINT pt);
bool PickFolder(HWND owner, const std::wstring& initial, const wchar_t* title, std::wstring& out);
bool ForceForeground(HWND hwnd);
bool IsAutostartEnabled();
bool SetAutostart(bool enable);
