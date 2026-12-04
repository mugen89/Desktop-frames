// "Move to frame" in the desktop's right-click menu (movemenu.h): registering DeskFramesExplorer.dll as a context
// menu handler for files and folders, for the current user only. `root` is the registry key under HKCU that holds
// the classes - Software\Classes; tests pass a key of their own.
#pragma once
#include "common.h"

namespace move_menu {

constexpr wchar_t kClassesRoot[] = L"Software\\Classes";

bool Register(const std::wstring& dllPath, const std::wstring& root = kClassesRoot);
// Removes the registration - only DeskFrames' own: one whose DLL is in `ownFolder` ("" = whichever DLL it is).
void Unregister(const std::wstring& ownFolder, const std::wstring& root = kClassesRoot);
std::wstring RegisteredDll(const std::wstring& root = kClassesRoot);   // "" = not registered

}   // namespace move_menu
