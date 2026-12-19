# DeskFrames – ideas for expanding the program

> The current, complete list of upgrades is [possible-upgrades.md](possible-upgrades.md). This file is kept for
> its *Done in round …* history.

Effort is a rough guess: **S** = an evening, **M** = a round, **L** = several rounds.

## Done in round 15 (fixes from testing 1.10.1)

- **One font per name**: a name with letters the label font does not have (Cyrillic, Greek … in *Arial Rounded MT
  Bold*) is drawn – all of it – in a similar font that has them, as heavy and as large as the label font looks, on
  its baseline; before, just those letters came in a thin, smaller font. Titles, tabs and notes too, and the box
  where a name is typed.
- **New folder / New file**: the new item is selected, scrolled into view and its name can be typed at once, as in
  Explorer (a new shortcut: selected, its wizard names it); **Ctrl+Shift+N** makes a new folder. A renamed item
  stays selected and in view wherever its new name puts it.

## Done in round 14 (fixes from testing 1.10.0)

- **Frames always follow their folders**: files deleted or moved out of a frame's folder leave the frame even when
  Windows' change notifications fail (refused, or silent) – the folders are checked every two seconds as well, and
  the frame registers for notifications again by itself. Renamed by another program, an item keeps its place.
- **Click to rename**, as in Explorer: click the selected item's name again (not a double-click) and its name can
  be typed (*Settings → Behavior*, on by default).

## Done in round 13

- **Tab looks** (*Settings → Tabs*): rounded, square (hard edges) or flat tabs; one width or each as wide as its
  name; an accent line on the tab you see; icons, **+**, **×** and lines between tabs on or off.
- **Merging options**: making tabs by dropping a frame onto another, the wheel over the tabs and opening a tab by
  holding a drag over it can each be turned off; the picked frame's tabs can be moved, separated and added there.
- **The settings by topic**: *Desktop & behavior* became **Behavior**, **Desktop** and **Quick-hide & Peek**; a new
  **Tabs** page; the sidebar grouped into the frame pages and the pages for all of DeskFrames; **hints** – an ⓘ
  after options that need more words, explained when pointed at.

## Done in round 12

- **Tabs like a browser's**: a strip of tabs under the title bar (the tab you see joined to the contents), the title
  bar showing the tab you see; a plain drag moves a tab along the strip or out of the frame; **+** (new tab), **×**
  on the tab under the mouse, **⌄** with all tabs when they don't fit.
- The **Recycle Bin's** link (or icon) in a frame follows the bin going empty or full.
- A new frame's **…** button: it becomes a smart frame. An option: drawing a frame on the desktop asks with a
  **menu** at the mouse instead of the frame's buttons.

## Done in round 11

- **Frame notes** with a button of their own at the left of the title bar: pointed at, the note shows in a card
  like a sticky note; clicked, it is written there (saved as you type, seven colors, a pin, Delete); a shortcut
  shows every frame's note over the windows.
- **Effects** (a settings page): fade in and out, smooth roll-up, fade while not used, hover glow, glass shine,
  gradient or picture backgrounds, icon tint.
- The title options moved to *Settings → Title bar* (with the title's text); the gear's panel became small: the
  frame's folders, layout and sort, buttons to its settings.

## Done in round 10

- **The frame panel** (a gear in the title bar): title options (item count, emoji / no icon, style, letter spacing,
  title bar height), the frame's folders (on / off, Remove, Add), **group by folder**, and a **note per frame**.

## Done in round 9

- **Typing in a frame** jumps to an item (or filters the items), **filters** per frame, **folder sizes**.
- **Several folders in one frame** and **smart frames** (*Added this week*, *Recent downloads*, *Large files*,
  *Screenshots*).
- **Sorting rules**: exceptions (`!draft*`), the order of frames' rules, a live preview.
- **Labels and notes** on icons, **Undo** after removing a frame, **clean-up suggestions**, **Move to frame** in
  the desktop's right-click menu.

## Done in round 8

- **Desktop item frames without flashing icons**: files in a folder of the frame's own, or on the desktop hidden by
  an **Explorer add-in** (parking as the fallback), with a switch that converts frames both ways.
- **Double-click an empty spot inside a frame** opens its folder in Explorer.

## Done in round 6

- **Quick-hide**, **Peek**, **sorting rules**, **saved layouts** and frame places per monitor setup, and crash
  safety for hidden icons (only the icons DeskFrames hid ever come back). See `possible-features.md`.

## Done in round 5

- **Updates from GitHub releases** – check in *Settings → About* (and daily), *Update now* downloads, verifies
  and installs the new setup; `tools\release.ps1` publishes a release.
- **Uninstaller** – `Uninstall.exe` in the install folder with *Also delete my frames layout and settings*
  (existed since round 1; now also clears downloaded updates).

## Done in round 4

- **Draw a frame around icons to take them in** – the new frame offers *Keep these N icons here*.
- **Custom order** – *Sort by → Manual* for desktop item frames: drop at a position, drag to arrange.
- **Tabs in one frame** – drop a frame onto another one (Fences 6 style), Shift+drag to reorder or pull out.

## Suggested next round

These would make the biggest difference for someone switching from Stardock Fences.

1. **Sorting rules** (M) – new desktop items go into a frame automatically, by type, name pattern or age.
   For example: `*.pdf` → "Documents", `*.exe;*.msi` → "Installers", screenshots → "Screenshots".
   Rules are listed per frame on the *Folder* settings page.
2. **Quick-hide** (S) – double-click an empty spot of the desktop to hide or show all frames and the icons
   they hold. Add a tray toggle and an optional hotkey.
3. **Layouts per monitor setup** (M) – save the arrangement (frames, their items, icon positions) and switch
   automatically when a monitor is plugged in or unplugged.
4. **Import from Stardock Fences** (M–L) – read fence names, positions and contents to make switching
   painless. Fences keeps its data in its own files and registry keys, so this needs some research.
5. **Tab styles** (S) – Fences 6 offers *Flat*, *Segmented*, *Rounded* and *Menu only* tab bars; DeskFrames
   has one (rounded). A per-tab color and dropping a frame at a chosen position in the tab strip would
   round it off.

## Desktop item frames

- **Peek over windows** (M) – a hotkey brings all frames above the open windows until you click elsewhere,
  so you can use them without minimizing anything.
- **Type to filter** (S) – start typing while a frame has focus to show only matching items.
- **Smart frames** (M) – rule-based views such as "Added this week", "Large files" or "Screenshots",
  built on the same filtered-desktop view the desktop item frames use.
- ~~**Turn a desktop item frame into a real folder**~~ – done in round 8 (frames' own folders, see above).
- **Labels and notes** (S) – a colored dot or short note per item, stored in the config.

## Folder frames

- ~~**Several folders in one frame**~~ – done in round 9.
- ~~**Filters**~~ – done in round 9.
- **Breadcrumb title and Forward** (S) – click a parent folder in the title to jump there; Alt+→ goes forward.
- **Quick preview** (M) – Space shows a large preview (shell preview handlers), like QuickLook.
- **Pinned items** (S) – keep chosen items at the top regardless of the sort order.

## Look & feel

- **Style presets** (S) – save a look (color, opacity, fonts, title bar) and apply it to other frames.
- **Follow the Windows theme** (S) – switch light/dark automatically and optionally use the accent color.
- **Acrylic / Mica, shadows and animation** (M) – smoother roll-up/expand, fade in/out, soft drop shadow.
- **Frame icons** (S) – pick an emoji or image for the title bar instead of the folder icon.
- **Per-frame label background** (S) – a subtle plate behind labels for very busy wallpapers.

## Desktop & system integration

- **Global hotkeys** (S) – show/hide frames, new frame, open settings.
- **Windows virtual desktops** (M) – different frames on different virtual desktops.
- **Monitor changes** (M) – remember which monitor a frame belongs to and keep it there when the layout
  changes; per-monitor DPI polish.
- **Touch and pen** (M) – bigger hit targets, long-press for the menu, flick to scroll.
- **Accessibility** (M) – UI Automation for frames (screen readers), a high-contrast theme, and keyboard
  navigation between frames (Ctrl+Tab).
- **Translations** (M) – move the UI text into string tables; Bulgarian first.

## Reliability & maintenance

- **Grow the test driver** (S) – round 4's driver is in `tests\` (`tests\build_tests.bat`, 68 checks for tabs,
  manual order and drawing around icons). Round 3's 35 drop-target checks lived in a session scratchpad and
  are gone; adding them back (and a `build.bat test` shortcut) would cover desktop item frames fully.
- **"Bring back all desktop icons" in the tray** (S) – un-parks everything and refreshes the desktop: an
  obvious panic button, even though F5 already does the same.
- **Crash marker** (S) – remember that icons are parked; after an unexpected exit, the next start first puts
  them back, then hides them again normally.
- **Back up and export the configuration** (S) – keep the last few `config.ini` versions and support
  exporting/importing a layout, with an automatic backup before upgrades.
- **Incremental refresh** (M) – apply change notifications item by item instead of re-listing the folder,
  and only lay out visible rows for folders with thousands of items.
- **GPU composition** (L) – Direct2D/DirectComposition rendering for smoother scrolling and animation on
  4K screens (the software canvas is fine today, but this would allow effects).
- **Persistent icon positions without Stardock Fences** (S to test) – on a PC without Fences, check whether
  `IFolderView::SelectAndPositionItems` works. If it does, icons put back on the desktop could keep their
  spot across F5 and restarts. Parking should stay live-only: that is what makes it impossible to lose icons.
- **Signed installer** (M) – a code-signing certificate, so SmartScreen does not warn about a downloaded
  `DeskFramesSetup.exe`. The updater could then also require the signature (today it checks GitHub's SHA-256
  digest and the version resource).
- **Update channel for testers** (S) – optionally offer pre-releases (`/releases` instead of `/releases/latest`).
