// The Explorer add-in from DeskFrames' side (the add-in itself: src\addin\addin.cpp). It puts DeskFramesExplorer.dll
// into the thread of the desktop's icon view (a WH_GETMESSAGE hook), gives it the names of the icons that frames
// hold, and takes it out again. While it is attached, held icons are hidden from inside Explorer, before they are
// drawn - no flash when the desktop refreshes. Without it (not available, turned off with [General]
// ExplorerAddin=0, failed), DeskFrames hides held icons by parking them, as before.
// All functions: UI thread.
#pragma once
#include "common.h"

namespace explorer_addin {

// The DLL that goes into Explorer: DeskFrames.exe carries it (resource IDR_ADDIN_DLL) and writes it to
// %LOCALAPPDATA%\DeskFrames\addin\DeskFramesExplorer-<version>-<first 8 hex digits of its SHA-256>.dll - a name of
// its own per build, because a copy Explorer has loaded stays locked until Explorer ends. "" if it cannot be written.
std::wstring ExtractDll();
void DeleteOldCopies();   // copies of other builds that no Explorer has loaded any more

// Attaches to the desktop list view `listView`; waits up to ~2 s for the add-in's answer. False: not attached (the
// reason is in Note()). `log`: the add-in writes %TEMP%\DeskFramesExplorer.log.
bool Start(HWND listView, const std::wstring& dllPath, bool log);
void Stop();                                            // lets go of the desktop (DeskFrames exits, or parking takes over)
// The icons to hide (folded parsing names). Returns once the add-in uses them; false if it does not answer.
bool Update(const std::vector<std::wstring>& held);
bool Attached();                                        // attached and not failed since
HWND ListView();                                        // the list view it is attached to
std::wstring Note();                                    // the add-in's last note (e.g. why it failed)
LRESULT Probe(WPARAM command);                          // diagnostics (addin::ProbeCommand), for tests

}   // namespace explorer_addin
