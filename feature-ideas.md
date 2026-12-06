# DeskFrames – feature brainstorm (after 1.10.0)

Fresh ideas for the next rounds, collected after round 13. Nothing here is planned yet: pick what you like – reply
with the IDs (for example "N7, N14, P1") or put an `x` in the *Pick* column.

- **Effort:** **S** about an evening · **M** about one round · **L** several rounds
- **Value:** ★ nice to have · ★★ useful every day · ★★★ makes a big difference

The older list, `possible-upgrades.md`, still has open ideas too; the best of them are at the end of this file, so
everything worth picking is in one place.

## Maybe the "missing feature"

In round 11 you felt something was missing but couldn't name it. These are the strongest candidates:

1. **Find anything, fast** – one box on a hotkey that searches every frame and runs commands (N1, with G1).
2. **Frames that stay reachable** – frames docked to a screen edge that slide out over your windows (N7).
3. **A tidy start in one click** – *Organize my desktop* sorts the desktop into ready-made frames (N14).
4. **More room** – desktop pages, each with its own frames (B4 in the older list).
5. **Look without opening** – `Space` shows a large preview of the selected file (D3 in the older list).

## Finding and opening things

| Pick | ID | Idea | What it does | Effort | Value |
| --- | --- | --- | --- | --- | --- |
| | N1 | Command palette | A hotkey opens one box: type to find an item in any frame, a frame, a saved layout or a command (*hide all*, *new frame*, *layout Work*); `Enter` does it. | M | ★★★ |
| | N2 | Saved-search frames | A frame that shows a Windows search, live: "PDFs changed this week", "photos from 2024", "everything named *invoice*". Windows' saved searches are shell folders, which frames can already show. | S–M | ★★ |
| | N3 | Recently opened | A smart frame with the files you opened lately, in any program (Windows' *Recent items*). | S | ★★ |
| | N4 | Label views | A smart frame with everything that has a given label color, across all frames – labels become tags. | S–M | ★★ |
| | N5 | Tab hover cards | Pointing at a tab shows a small preview of its items, like a browser's tab hover cards. | S–M | ★ |
| | N6 | Open a terminal here | Frame menu → *Open in Terminal* (Windows Terminal or PowerShell) for folder frames. | S | ★ |

## Frames on the desktop

| Pick | ID | Idea | What it does | Effort | Value |
| --- | --- | --- | --- | --- | --- |
| | N7 | Edge frames | Dock a frame to a screen edge: it waits there as a thin handle and slides out over your windows when the mouse touches that edge – usable even with maximized windows. | M | ★★★ |
| | N8 | Frames that come and go | Show a frame only at certain times (a *Work* frame on weekdays, 9–17) or in certain places (when the work monitor or network is there). | M | ★★ |
| | N9 | Mini mode | Roll a frame up into a small round button with its icon instead of a title bar; a click or pointing at it opens it. | S–M | ★★ |
| | N10 | Move frames together | Frames snapped side by side move as one block (with `Ctrl`, or always), so a whole arrangement moves at once. | S–M | ★ |
| | N11 | Undo frame moves | `Ctrl+Z` after moving or resizing a frame puts it back where it was. | S | ★ |
| | N12 | Privacy blur | A frame's contents stay blurred until you point at it – for screen sharing or an open office. Goes well with presentation mode (G3). | S | ★★ |
| | N13 | Protected frames | A frame that never takes drops or deletes (read-only), or asks before anything leaves it. | S | ★ |
| | N14 | Organize my desktop | A one-click start: the desktop's icons sorted into new frames by kind – documents, pictures, shortcuts, folders, installers – with sorting rules already set up, like Fences' first run. | S–M | ★★★ |
| | N15 | Shelf | A holding frame: drop files on it from anywhere and drag them out somewhere else later – nothing moves until then (like Dropover or Yoink on the Mac). | M | ★★ |

## Files in frames

| Pick | ID | Idea | What it does | Effort | Value |
| --- | --- | --- | --- | --- | --- |
| | N16 | Shortcut drops | Per frame: dropping something makes a shortcut instead of moving it – a launcher frame that never moves a file. | S | ★★ |
| | N17 | New items badge | A frame (or a tab) shows how many items arrived since you last looked – handy for *Downloads*. | S | ★★ |
| | N18 | Auto-archive | Items older than N days move into an *Archive* folder of the frame by themselves (with Undo). | S–M | ★★ |
| | N19 | Rename several at once | Numbering, find and replace, a date in front – for the selected items. | M | ★ |
| | N20 | Own icons for items | Give an item another icon inside the frame, without touching the file. | S | ★ |
| | N21 | Folder covers | Folders show the first picture inside them as their thumbnail. | S | ★ |
| | N22 | Duplicates | Marks files that exist twice (same size and content) in a frame, with *Keep one*. | M | ★ |
| | N23 | Open with, per frame | A frame's files open in a program you choose (all pictures in your favorite viewer, say). | S | ★ |

## Tabs

| Pick | ID | Idea | What it does | Effort | Value |
| --- | --- | --- | --- | --- | --- |
| | N24 | Pinned tabs | Tabs pinned to the front of the strip, icon only, like a browser's pinned tabs. | S | ★★ |
| | N25 | Vertical tabs | The tabs down the left side – for tall, narrow frames. | M | ★ |
| | N26 | Tabs at the bottom | The strip under the contents, like the sheets in Excel. | S–M | ★ |
| | N27 | Tab badges | A small count on a tab when new items arrived in it (with N17). | S | ★★ |

## Looks

| Pick | ID | Idea | What it does | Effort | Value |
| --- | --- | --- | --- | --- | --- |
| | N28 | Theme gallery | Ready-made looks – Glass, Slate, Paper, Neon, Mica-like – for one frame or all of them in one click, next to looks you save yourself (F1). | S | ★★ |
| | N29 | Dark settings | The settings window, the frame panel and the menus follow Windows' dark mode. | S–M | ★★ |
| | N30 | Wallpaper in layouts | A saved layout can carry its wallpaper: switching layouts switches both. | S | ★ |
| | N31 | Shadow and Mica | The still-open part of F2: a soft shadow under frames and Windows 11's Mica and Acrylic materials. | M | ★ |
| | N32 | Lively items | New items fade in, removed ones fade out, tabs slide aside while one is dragged. | S–M | ★ |

## Notes and widgets

| Pick | ID | Idea | What it does | Effort | Value |
| --- | --- | --- | --- | --- | --- |
| | N33 | Checklist notes | Lines that start with `[ ]` in a frame's note become boxes you can tick. | S | ★★ |
| | N34 | Note reminders | A note can carry a time; a notification shows it then. | S | ★ |
| | N35 | Note frames | A frame that is just a note – a big sticky note on the desktop, in the note card's colors. | S–M | ★★ |
| | N36 | Widget frames | A clock, a calendar, the weather or system stats as a frame (a first, small step towards K4). | M–L | ★ |

## Connections

| Pick | ID | Idea | What it does | Effort | Value |
| --- | --- | --- | --- | --- | --- |
| | N37 | Games frame | A smart frame that gathers your installed games (Steam, Epic, Xbox, the Start menu's games). | S–M | ★ |
| | N38 | Bookmarks frame | The bookmarks of Edge or Chrome as items in a frame. | M | ★ |
| | N39 | Git status | Folder frames that are git repositories show their branch and how many files changed. | S–M | ★ |
| | N40 | Share by dropping | Drop files on a frame's share button: Windows' *Share*, *Nearby sharing*, *Phone Link*. | S | ★ |

## Polish (small things, good for "polish" rounds)

| Pick | ID | Idea | What it does | Effort | Value |
| --- | --- | --- | --- | --- | --- |
| | P1 | Search in the settings | A box at the top of the settings: type *blur* and the matching options show, from every page. | S–M | ★★ |
| | P2 | First-run tour | A short welcome on the first start: right-drag to draw a frame, double-click to hide, drop a frame onto another for tabs. | S | ★★ |
| | P3 | Settings remember | The settings window opens at its last size and page. | S | ★ |
| | P4 | Keyboard in the settings | Arrow keys in the sidebar, `Ctrl+Tab` through the pages. | S | ★ |
| | P5 | Hints in the frame panel | The gear's panel gets the same ⓘ hints as the settings. | S | ★ |
| | P6 | Reset one section | *Reset to defaults* for one section (only the tab look, say), not the whole page. | S | ★ |
| | P7 | Tray menu by topic | The tray menu grouped like the settings pages. | S | ★ |
| | P8 | Tearing off a tab | A see-through picture of the frame follows the mouse while a tab is pulled out. | S | ★ |
| | P9 | Wording pass | Every message, button and menu read once more for short, clear wording. | S | ★ |
| | P10 | Mixed DPI | Test and tune on monitors with different scaling (J2 in the older list). | S–M | ★★ |

## Still open in `possible-upgrades.md` – worth another look

- **G1** Search all frames ★★★ (or as part of N1) · **D3** Quick preview with `Space` ★★ · **B4** Desktop pages ★★
- **B2** Colors from the wallpaper ★★ · **B3** Roll-up options (click to open, roll up all) ★★ · **F1** Style presets ★★
- **D2** Breadcrumb title and Forward ★★ · **G3** Presentation mode ★★ · **I1** Settings backups, export and import ★★
- **E2** A color per tab ★ · **E3** Drop a frame at a position in the tab strip ★ · **F3** Follow the Windows theme ★
- **K1** Workspaces ★★ · **A1** Test the uninstaller's new step once ★★★ · **H2 / H3** Code signing and winget ★★★ / ★★
