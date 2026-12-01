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
};

namespace shell {

PidlPtr ParseName(const std::wstring& name);
std::wstring NameOf(LPCITEMIDLIST abs, SIGDN sigdn);
std::wstring NameOf(IShellFolder* folder, LPCITEMIDLIST child, SHGDNF flags);
HRESULT BindFolder(LPCITEMIDLIST abs, ComPtr<IShellFolder>& out);
HRESULT Enumerate(LPCITEMIDLIST folder, bool showHidden, bool fullNames, std::vector<ItemInfo>& out);

// ---- desktop items (frames that hold icons pulled in from the desktop)
// The root of the shell namespace (the desktop the user sees: own + public desktop + This PC, ...).
PidlPtr DesktopRoot();
// Identity of a desktop item: its full parsing name ("C:\Users\me\Desktop\a.txt", "::{CLSID}").
inline std::wstring ParsingName(LPCITEMIDLIST abs) { return NameOf(abs, SIGDN_DESKTOPABSOLUTEPARSING); }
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
PidlPtr ResolveLinkToFolder(IShellFolder* parent, LPCITEMIDLIST child, HWND hwnd);
std::wstring InfoTip(LPCITEMIDLIST abs);
inline bool IsBrowsableFolder(SFGAOF a) { return (a & SFGAO_FOLDER) && !(a & SFGAO_STREAM); }
// Opened inside a frame: real folders on disk. Virtual folders - the Recycle Bin, This PC, Control Panel,
// Network, libraries - open in their own Explorer window, just like from the desktop. (Needs SFGAO_FILESYSTEM.)
inline bool OpensInFrame(SFGAOF a) { return IsBrowsableFolder(a) && (a & SFGAO_FILESYSTEM); }

} // namespace shell
