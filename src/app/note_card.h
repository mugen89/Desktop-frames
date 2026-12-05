// A frame's note, shown like a sticky note in a card under the note button at the left of its title bar: while the
// button is pointed at (Settings → Desktop & behavior → Frame notes), or - after a click - to write in. What is typed
// is saved as you type; Esc, Ctrl+Enter or a click elsewhere closes the card. Its footer has the note's color, a pin
// (the note also shows under the title bar) and Delete. The notes shortcut shows the cards of all frames (App).
#pragma once
#include "common.h"

class Frame;

namespace notecard {

// Shows the frame's note. `edit`: ready for typing (the card takes the keyboard); otherwise it shows while the mouse
// is on the note button or on the card. `sticky`: it stays until HideAll (the notes shortcut).
void Show(Frame* f, bool edit, bool sticky = false);
void Hide(int frameId, bool animate = true);    // (what was typed is saved first)
void HideAll(bool stickyOnly);
bool Shown(int frameId);                        // (also while it fades in)
bool Editing(int frameId);
bool AnySticky();
void Follow(int frameId);                       // its frame moved, rolled or changed its title bar: the card goes along
void Refresh(int frameId);                      // the note was changed elsewhere (settings): shown as it is now
// (tests)
HWND Window(int frameId);
HWND Edit(int frameId);
enum Part : int { PartColorFirst = 0, PartPin = 10, PartDelete = 11 };   // the footer (colors: 0 .. kNoteColorCount-1)
void Click(int frameId, int part);

}   // namespace notecard
