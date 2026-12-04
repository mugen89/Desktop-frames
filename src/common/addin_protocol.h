// What DeskFrames and its Explorer add-in (DeskFramesExplorer.dll, src\addin) share: the registered window messages
// and the layout of the shared memory block that carries the held icons. Both sides include this file; kAbi
// changes whenever the layout or the meaning of a message changes.
#pragma once
#include <windows.h>

namespace addin {

constexpr DWORD kMagic = 0x31414644;   // "DFA1"
constexpr DWORD kAbi = 1;

// Registered window messages, all sent or posted to the desktop list view (SysListView32).
//  Attach  (posted; the WH_GETMESSAGE hook sees it on the desktop thread) wParam = DeskFrames' process id: the add-in
//          opens the shared block Local\DeskFrames.Addin.<pid> and attaches.
//  Update  (sent) wParam = Header::seq: apply the held set in the block; returns that seq once applied, 0 if not.
//  Detach  (sent) the add-in lets go of the desktop (the DLL stays loaded, pinned and idle until Explorer ends).
//  Probe   (sent) diagnostics: wParam = ProbeCommand.
constexpr wchar_t kMsgAttach[] = L"DeskFrames.Addin.Attach";
constexpr wchar_t kMsgUpdate[] = L"DeskFrames.Addin.Update";
constexpr wchar_t kMsgDetach[] = L"DeskFrames.Addin.Detach";
constexpr wchar_t kMsgProbe[] = L"DeskFrames.Addin.Probe";
constexpr wchar_t kMappingPrefix[] = L"Local\\DeskFrames.Addin.";
constexpr DWORD kMappingSize = 1u << 20;

enum Status : LONG { StatusNone = 0, StatusAttached = 1, StatusFailed = 2, StatusDetached = 3 };
enum Flags : DWORD { FlagLog = 1 };   // write %TEMP%\DeskFramesExplorer.log
enum ProbeCommand : WPARAM {
    ProbeListItems = 1,      // log every item: index, name, position, state
    ProbePositionTest = 2,   // IFolderView::SelectAndPositionItems on the first "DFTEST-probe*" icon, logged
    ProbeHeldVisible = 3,    // returns how many held icons are not parked (0 = all hidden)
    ProbeHeldSelected = 4,   // returns how many held icons are selected or focused
    ProbeSelectAll = 5,      // what Ctrl+A does (LVM_SETITEMSTATE -1, selected); returns the selected count
    ProbeSelectNone = 6,     // nothing selected
    ProbeFocusIsHeld = 7,    // 1 = the focused icon is a held one
    ProbeItemPaints = 8,     // how many items the list view asked to paint (custom draw) since the last update
    ProbeHeldSkipped = 9,    // ... how many of them were held ones that were not painted
    ProbeReparked = 10,      // how many held icons were found on the desktop and parked again since the last update
};

struct Header {
    DWORD magic;                // kMagic
    DWORD abi;                  // kAbi
    DWORD controllerPid;        // DeskFrames (the add-in's watchdog detaches when it is gone)
    DWORD flags;                // Flags
    volatile LONG seq;          // DeskFrames: bumped for every new held set
    volatile LONG appliedSeq;   // add-in: the set it uses now
    volatile LONG status;       // add-in: Status
    volatile LONG error;        // add-in: why it failed (a step number), 0 = none
    DWORD count;                // held icons that follow
    DWORD bytes;                // size of the names block that follows the header (bytes)
    wchar_t note[200];          // add-in: what it is doing / why it failed (for DeskFrames' log)
    // followed by `count` NUL-terminated UTF-16 names: the held icons' parsing names, folded (upper case, invariant)
};

inline wchar_t* Names(Header* h) { return reinterpret_cast<wchar_t*>(h + 1); }
inline DWORD MaxNameBytes() { return kMappingSize - (DWORD)sizeof(Header); }

}   // namespace addin
