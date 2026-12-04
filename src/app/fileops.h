// File operations for desktop item frames that keep their files in a folder of their own (DesktopStore::Folder):
// where those folders are, moving files with the shell's copy engine (progress, name clashes, administrator rights
// and undo - exactly as in Explorer), DeskFrames links, and Windows' own "hide this desktop icon" setting for the
// desktop's system icons (This PC, the Recycle Bin ...).
#pragma once
#include "common.h"

namespace fileops {

// ---- frame folders ---------------------------------------------------------------------------------------
// The folder that holds the frames' folders: <parent of the Desktop folder>\DeskFrames (C:\Users\me\DeskFrames) -
// on the Desktop's volume, so moving files between the desktop and a frame is an instant rename, also for big
// folders. A Desktop at the root of a drive, or a root that cannot be created: %USERPROFILE%\DeskFrames. An instance
// started with "/config <file>" keeps them next to that file (<its folder>\DeskFrames), so test and portable
// instances never touch the real ones. Created on demand; "" if no folder can be created.
std::wstring Root();
// The default (not created): what Root() is for this user without "/config".
std::wstring DefaultRoot();
// Where Root() is (not created) - for texts.
std::wstring RootPath();
// A folder name for a frame title: characters Windows forbids become "_", no reserved device names (CON, NUL ...),
// no trailing dots or spaces, at most 80 characters; "Desktop items" when nothing is left.
std::wstring SafeFolderName(const std::wstring& title);
// `name` - or, if `parent` already has something of that name, "name 2", "name 3" ... (files: "name (2).ext").
// `keep`: a full path that counts as free (the folder that is being renamed).
std::wstring UniqueChildName(const std::wstring& parent, const std::wstring& name, bool isFile = false,
                             const std::wstring& keep = std::wstring());
// A new, empty frame folder for a title in Root(); its full path ("" on failure).
std::wstring CreateFrameFolder(const std::wstring& title);
// The frame's folder renamed after its title; returns the new path - or `folder` itself when it cannot be renamed
// (a file in it is open) or already has that name.
std::wstring RenameFrameFolder(const std::wstring& folder, const std::wstring& title);
bool FolderExists(const std::wstring& path);
bool IsEmptyFolder(const std::wstring& folder);
// Removes an empty frame folder (never one with anything in it); also the root when that is empty then.
bool RemoveEmptyFrameFolder(const std::wstring& folder);
// The names of what a folder contains (files and folders, also hidden ones).
std::vector<std::wstring> FolderContents(const std::wstring& folder);
std::wstring FileNameOf(const std::wstring& path);   // the part after the last backslash
std::wstring ParentOf(const std::wstring& path);     // the part before it ("" for none)
bool SamePath(const std::wstring& a, const std::wstring& b);

// ---- moving ----------------------------------------------------------------------------------------------
struct MoveResult {
    std::wstring source;   // full parsing name that was asked to move
    std::wstring dest;     // its new full path; "" when it did not move
    HRESULT hr = E_FAIL;   // why not (e.g. a sharing violation: the file is open)
};
enum MoveFlags : DWORD {
    MoveInteractive = 0,   // the copy engine's progress, name-clash and permission dialogs; Explorer can undo it
    MoveSilent = 1,        // no UI at all (sorting rules); a name clash gives "name (2)", nothing is replaced
};
// Moves files and folders (full parsing names) into `destFolder` with IFileOperation on the calling (STA, UI)
// thread - it runs the copy engine's own dialogs, owned by `owner`. One result per source, in order.
// Returns S_OK when everything moved.
HRESULT Move(const std::vector<std::wstring>& sources, const std::wstring& destFolder, HWND owner, DWORD flags,
             std::vector<MoveResult>& results);
// Called for every item that moved (source, new path) - e.g. labels and notes follow their files.
void SetMovedHook(std::function<void(const std::wstring& from, const std::wstring& to)> hook);
// A move that may work later: the file is open in another program (a download still being written ...).
bool IsInUse(HRESULT hr);

// ---- DeskFrames links --------------------------------------------------------------------------------------
// A shortcut to `target` in `folder`, named `name`.lnk (made unique), marked as DeskFrames' own in its
// description; returns its file name ("" on failure).
std::wstring CreateLink(LPCITEMIDLIST target, const std::wstring& folder, const std::wstring& name);
bool IsDeskFramesLink(const std::wstring& path);
// A DeskFrames link: true, and the parsing name of the item it stands for in `original`.
bool ReadDeskFramesLink(const std::wstring& path, std::wstring& original);
bool DeleteFileNow(const std::wstring& path);   // not to the Recycle Bin (DeskFrames' own links)

// ---- system icons on the desktop ---------------------------------------------------------------------------
// Windows' own per-user switch behind "Desktop icon settings" (HideDesktopIcons\NewStartPanel and
// \ClassicStartMenu): a desktop system icon - This PC, the Recycle Bin, the user's folder, Network ... - is hidden
// for good, and never flashes back. DeskFrames lists what it hid in <settings folder>\hidden-system-icons.txt
// *before* it changes the registry, so recovery and the uninstaller only undo DeskFrames' own changes. An icon the
// user hid himself is left alone (hide returns true, nothing is noted; showing it again does nothing).
std::wstring ClsidOf(const std::wstring& parsingName);   // "::{X}" -> "{X}"; "" for anything else
bool HideSystemIcon(const std::wstring& clsid);
bool ShowSystemIcon(const std::wstring& clsid);         // only if DeskFrames hid it
std::vector<std::wstring> HiddenSystemIcons();          // what DeskFrames hid
bool SystemIconHiddenByWindows(const std::wstring& clsid);   // the registry says hidden (by anyone)
// Tells Explorer that the setting changed.
void NotifyDesktopIconsChanged();

} // namespace fileops
