// "Move to frame" in the desktop's right-click menu: a classic context menu handler (IShellExtInit + IContextMenu) in
// DeskFramesExplorer.dll (src\addin\menu.cpp). DeskFrames registers it for the current user only (HKCU\Software\
// Classes, Settings → Desktop & behavior); Explorer loads it when it shows a menu for files or folders. It adds its
// submenu only for items on the desktop, and only while DeskFrames runs; a pick is sent to DeskFrames (WM_COPYDATA to
// its controller window), which moves the items into that frame. DeskFrames, the add-in and the setup include this.
#pragma once
#include <windows.h>

namespace movemenu {

// {6B1E7C2A-3F4D-4E8B-9A51-2D7C0F3E8B41}
constexpr GUID kClsid = {0x6b1e7c2a, 0x3f4d, 0x4e8b, {0x9a, 0x51, 0x2d, 0x7c, 0x0f, 0x3e, 0x8b, 0x41}};
constexpr wchar_t kClsidText[] = L"{6B1E7C2A-3F4D-4E8B-9A51-2D7C0F3E8B41}";
constexpr wchar_t kHandlerName[] = L"DeskFrames";   // ...\AllFilesystemObjects\shellex\ContextMenuHandlers\DeskFrames
constexpr wchar_t kDescription[] = L"DeskFrames: Move to frame";

// WM_COPYDATA to DeskFrames' controller window: dwData = kCopyDataMove, lpData = UTF-16 "<frame id>\n<path>\n<path>..."
constexpr ULONG_PTR kCopyDataMove = 0x564D4644;   // "DFMV"

// Test overrides (environment variables of the process that loads the handler): DeskFrames' controller window class,
// its settings file, and a folder that counts as the desktop.
constexpr wchar_t kEnvControllerClass[] = L"DESKFRAMES_CONTROLLER_CLASS";
constexpr wchar_t kEnvConfig[] = L"DESKFRAMES_CONFIG";
constexpr wchar_t kEnvDesktop[] = L"DESKFRAMES_TEST_DESKTOP";

constexpr int kMaxFrames = 60;   // frames listed in the submenu

}   // namespace movemenu
