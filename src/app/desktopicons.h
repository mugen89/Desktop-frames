// Desktop icon positions: keep icons out from under frames, hide the icons that desktop item frames hold,
// and save/restore the icon layout. All functions make cross-process COM calls into Explorer - call them
// on a COM (STA) thread.
//
// Icons held by desktop item frames are "parked" outside the visible desktop (to the right of the desktop
// list view) with LVM_SETITEMPOSITION. Explorer does not learn that position: a desktop refresh (F5) or an
// Explorer restart puts such icons back where Explorer last placed them, so they can never get lost -
// DeskFrames simply parks them again.
#pragma once
#include "common.h"

namespace deskicons {

using KeySet = std::unordered_set<std::wstring>;                  // shell::FoldKey'd parsing names
using ManagedFn = std::function<std::shared_ptr<const KeySet>()>;   // icons held by frames (read under the icon lock)

// The icons DeskFrames parked are listed in this file (<settings folder>\parked-icons.txt). Only they ever
// come back by themselves - after a crash too. Icons that other programs keep off-screen the same way
// (Stardock Fences does that with the icons of its fences) are never moved.
void SetParkedListFile(const std::wstring& file);

// One pass over the desktop icons:
//  - visible icons that a frame holds (managed) are parked outside the desktop;
//  - icons DeskFrames parked that no frame holds any more come back to the first free spots;
//  - with `push`, other icons whose grid cell is under one of `frames` move to the nearest free cell.
// Destinations never lie under `frames` or `avoid` (other desktop-level windows, screen coordinates).
// Before the first move ever, the layout is saved to `snapshotFile` (if it does not exist yet).
// Returns the number of icons moved, or -1 on error.
int Sync(const std::vector<RECT>& frames, const std::vector<RECT>& avoid, bool push, const ManagedFn& managed,
         const std::wstring& snapshotFile);

// Cheap check (a few cross-process calls): is one of the icons that the last Sync found held by frames
// visible again (or gone)? Then a Sync is due. Used to watch the desktop for a moment after it changed:
// Explorer may re-apply its own icon positions more than once, without telling anyone.
bool HeldIconsDisturbed();

// Icons to put back on the desktop (folded keys). With `inside` they fill the free cells inside `target`
// first (the area of a removed frame), otherwise they take the free cells nearest to `target`.
struct Group {
    std::vector<std::wstring> keys;
    RECT target{};
    bool inside = false;
};
// Icons that a frame holds again by the time this runs are left alone. Returns icons moved, -1 on error.
int Release(const std::vector<Group>& groups, const std::vector<RECT>& frames, const std::vector<RECT>& avoid,
            const ManagedFn& managed);

// How many of these icons (folded parsing names) the desktop shows right now; -1 on error. (New desktop items -
// files moved onto the desktop - appear in the desktop's view a moment after the move.)
int CountPresent(const std::vector<std::wstring>& keys);

// Saves the position of every desktop icon (by name). Returns the number of icons saved, -1 on error.
int SaveLayout(const std::wstring& file);

// The desktop icons inside an area of the screen (the center of their grid cell is in it): full parsing
// names in reading order (row by row, left to right). Parked icons are never included.
std::vector<std::wstring> ItemsInRect(const RECT& screenRect);

// Moves icons back to the positions stored in `file`. Never parks an icon and never moves an icon that a
// frame holds (managed). Returns icons restored, -1 on error.
int RestoreLayout(const std::wstring& file, const ManagedFn& managed = nullptr);

} // namespace deskicons
