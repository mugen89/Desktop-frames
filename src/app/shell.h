// Thin helpers over the Windows Shell namespace (IShellFolder / PIDLs / images).
#pragma once
#include "common.h"
#include "canvas.h"

struct ItemInfo {
    PidlPtr child;            // item id relative to its folder
    std::wstring name;        // display name (honors "hide extensions")
    std::wstring key;         // in-folder parsing name - stable identity across refreshes
    std::wstring full;        // full parsing name (only when requested: desktop item frames)
    std::wstring type;        // type text ("Text Document")
    SFGAOF attrs = 0;
    uint64_t size = 0;
    bool hasSize = false;
    FILETIME mtime{};
    FILETIME ctime{};         // created (files saved or downloaded keep an older change time sometimes)
};

namespace shell {

PidlPtr ParseName(const std::wstring& name);
// A Windows library file (.library-ms) that shows several folders as one: their items side by side, new items and
// drops go into the first folder. False when Windows takes none of the folders (or the file cannot be written).
bool WriteLibrary(const std::wstring& file, const std::vector<std::wstring>& folders);
std::wstring NameOf(LPCITEMIDLIST abs, SIGDN sigdn);
std::wstring NameOf(IShellFolder* folder, LPCITEMIDLIST child, SHGDNF flags);
HRESULT BindFolder(LPCITEMIDLIST abs, ComPtr<IShellFolder>& out);
HRESULT Enumerate(LPCITEMIDLIST folder, bool showHidden, bool fullNames, std::vector<ItemInfo>& out);

// ---- desktop items (frames that hold icons pulled in from the desktop)
// The root of the shell namespace (the desktop the user sees: own + public desktop + This PC, ...).
PidlPtr DesktopRoot();
// Identity of a desktop item: its full parsing name ("C:\Users\me\Desktop\a.txt", "::{CLSID}").
inline std::wstring ParsingName(LPCITEMIDLIST abs) { return NameOf(abs, SIGDN_DESKTOPABSOLUTEPARSING); }
// The Recycle Bin (its icon shows whether it is empty) - or, ShowsRecycleBin, also a shortcut to it.
bool IsRecycleBin(LPCITEMIDLIST abs);
bool ShowsRecycleBin(LPCITEMIDLIST abs);
// What the bin's icon is right now (Windows switches it between "empty" and "full" in the user's registry).
std::wstring RecycleBinIconValue();
extern const wchar_t kRecycleBinIconKey[];   // (under HKEY_CURRENT_USER)
// Case-insensitive comparison form of a parsing name.
std::wstring FoldKey(const std::wstring& s);
// Whether a parsing name is an item shown on the desktop (directly in the user's or the public
// Desktop folder, or a desktop-level virtual item such as This PC or the Recycle Bin).
bool IsDesktopItem(const std::wstring& parsingName);
// Parsing names of the items in a shell data object (CFSTR_SHELLIDLIST); empty if there is none.
std::vector<std::wstring> ItemNamesFromData(IDataObject* data);
// File system paths in a data object (CF_HDROP).
std::vector<std::wstring> FilePathsFromData(IDataObject* data);
bool LoadItemImage(LPCITEMIDLIST abs, int size, bool thumbnails, bool linkOverlay, Image& out);
// A shortcut's target, with its SFGAO_FOLDER / SFGAO_STREAM / SFGAO_FILESYSTEM attributes in `attrs`; nullptr if
// the shortcut does not point at a shell item.
PidlPtr LinkTarget(IShellFolder* parent, LPCITEMIDLIST child, HWND hwnd, SFGAOF& attrs);
std::wstring InfoTip(LPCITEMIDLIST abs);
inline bool IsBrowsableFolder(SFGAOF a) { return (a & SFGAO_FOLDER) && !(a & SFGAO_STREAM); }
// Opened inside a frame: real folders on disk. (Needs SFGAO_FILESYSTEM.)
inline bool OpensInFrame(SFGAOF a) { return IsBrowsableFolder(a) && (a & SFGAO_FILESYSTEM); }
// Virtual folders - the Recycle Bin, This PC, Control Panel, Network, libraries - open in an Explorer window of
// their own, just like from the desktop.
inline bool IsVirtualFolder(SFGAOF a) { return IsBrowsableFolder(a) && !(a & SFGAO_FILESYSTEM); }
// Opens `folder` in an Explorer window of its own - with `select` (items of that folder) selected, if any - from
// a short-lived thread, so the caller never waits: the Recycle Bin looks at every drive, and a sleeping external
// disk can take many seconds to answer.
bool OpenFolderWindow(LPCITEMIDLIST folder, const std::vector<LPCITEMIDLIST>& select = {});
// Scripted tests: OpenFolderWindow reports the folder (its parsing name) here instead of opening a window.
void SetOpenFolderHookForTests(std::function<void(const std::wstring& folder, size_t selected)> hook);

} // namespace shell
