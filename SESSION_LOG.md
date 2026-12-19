# DeskFrames – development log

## Session 1 – 2026-11-22 (rounds 1 and 2)

### Round 1 – first version
Request: a lighter, simpler alternative to Stardock Fences (folder portals).

Built:
- **Frames:** translucent desktop frames that each show one folder. You can browse into subfolders inside the frame; Back/Up return.
- **Views:** large/medium/small icons, list and details.
- **Looks:** color picker, opacity, blur, and collapse to the title bar with a hover peek.
- **Creating a frame:** drag with the right mouse button on an empty part of the desktop.
- **Shell integration:** the Explorer context menu, drag and drop in/out, and live refresh through change notifications.
- **Tray icon:** hide/show frames, new frame, settings, exit.
- **Installer and uninstaller:** a custom wizard (`src/setup`) that asks for the install folder, plus an uninstaller.
- **Technical:** pure Win32 C++20 with MSVC, static CRT and x64. Rendering uses layered windows and a custom premultiplied canvas.

### Round 2 – settings, fonts, zoom, icon pushing
Request: more appearance options (e.g. title font), a modern Fences-5-like settings window, keep frames from covering desktop icons (push them away like Stardock does), and Ctrl + mouse-wheel zoom.

Built:
- **New settings window** (`settings_window.cpp`, `ui.cpp`):
  - sidebar pages: Appearance, Title bar, Icons & text, Folder, Desktop & behavior, About;
  - card layout, toggles, segmented buttons, color swatches, gradient HSV/opacity sliders and flat dropdowns;
  - a "Frame / All frames" selector at the top; every change shows live.
- **New options:**
  - title bar: shown always, on hover or never; font, size, bold, alignment, colors;
  - labels: font, size, color, shadow, lines per name;
  - spacing (compact/normal/wide), corner radius, border.
- **Zoom:** Ctrl + wheel over a frame changes icon size from 16 to 256 px. Below the smallest size it steps to Small icons, then List, then Details. Ctrl+0 resets.
- **Desktop icon pushing** (`desktopicons.cpp`):
  - icons under a frame move to the nearest free grid cell;
  - cells under other frames and other desktop-level windows (such as Stardock's fences) are avoided;
  - it runs on start, frame create/move/resize/collapse, display change and desktop changes;
  - the first time, it saves a snapshot to `%LOCALAPPDATA%\DeskFrames\desktop-icons-before-deskframes.txt`;
  - Save/Restore of the layout is under Settings → Desktop & behavior;
  - it turns off Windows' "Auto arrange icons".
- **New command-line options:** `/settings`, `/icons-save <file>`, `/icons-restore <file>`.
- The README has been updated.

Technical notes:
- On Windows 10 19045, `IFolderView::SelectAndPositionItems` returns S_OK but does nothing. About 200 ms later it moves the icon back. Icons are now moved with `LVM_SETITEMPOSITION` on the desktop SysListView32. Items are matched to list-view indexes by comparing PIDL bytes. The shell call is only a fallback.
- Minimized windows (at -32000) are skipped as obstacles.

Verified:
- **Icon pushing:** on the real desktop, 3 icons were pushed out from under a test frame. The original layout was then restored with 0 differences across all 36 icons.
- **Settings window:** pages, combos and live apply all work, driven by window messages and checked with offscreen captures.

Not verified:
- physical mouse use of the settings window and dropdowns;
- a physical Ctrl + wheel (only synthesized messages were tested);
- desktops with "Auto arrange icons" on;
- running alongside Stardock Fences for a long time;
- whether pushed icon positions survive an Explorer restart (DeskFrames pushes again on start anyway).

Build: run `build.bat`. It produces `build\bin\DeskFrames.exe` (~0.7 MB) and `build\DeskFramesSetup.exe` (~1 MB). To upgrade the installed copy, run the setup. It closes the running app and keeps your settings.

### User testing notes (round 3 input)
_Add notes here while testing: what to change, bugs, ideas._

-

## Session 2 – 2026-11-22 (round 3)

### Round 3 – desktop item frames, × button, improvements list
Request: a frame for desktop items – pull icons from the desktop into it and have the frame act like a
folder for them; an "X" at the right of the title bar to remove a frame; an `improvements.md` with ideas.

Built:
- **Desktop item frames** (`Kind=desktop` in the config, one `Item=` line per held icon):
  - the frame shows the desktop namespace (own + public desktop + This PC, Recycle Bin, ...) filtered to its
    items, so everything a folder frame does works: open, Explorer menus, rename, delete, thumbnails, drag
    out, browsing into a folder item (Back returns to the items);
  - drag icons from the desktop onto it: the frame records them (no file operation; the drop reports
    DROPEFFECT_NONE to Explorer) and their desktop icons are hidden;
  - files dropped from other folders are moved/copied to the desktop by the shell (like dropping on the
    desktop) and kept in the frame – by expected name, plus anything created on the desktop within a few
    seconds; the same "adopt window" keeps items made with *New* / *Paste* in the frame;
  - drag icons between desktop item frames; drag them onto an empty spot of the desktop (or right-click →
    *Put back on the desktop*, or *Put all icons back on the desktop*) to return them;
  - renames are followed (in the frame and in Explorer); items gone from the desktop for 45 s are forgotten
    (the grace time covers "safe save" = delete + rename and slow copies);
  - removing the frame, or exiting DeskFrames, puts its icons back on the desktop where the frame was.
- **New frames** offer *Desktop icons* as the first choice; tray, frame menu and settings have
  *New desktop items frame*; a new desktop item frame starts with its name in an edit box.
- **×** at the right of the title bar (next to … and the collapse chevron), red on hover; asks before
  removing (a frame that has no folder yet is just closed).
- **Rename frame** inline (frame menu, or `F2` with nothing selected).
- Settings → *Folder* page adapts to desktop item frames (icon count, *Put all back on the desktop*,
  explanation, *New desktop items frame*); About tips updated. Version 1.1.0.

Technical notes (measured on this PC, Windows 10 19045 with Stardock Fences inside Explorer):
- `LVM_SETITEMPOSITION` moves are *not* known to Explorer: a desktop refresh (`IShellView::Refresh`,
  F5) puts every icon back at Explorer's own remembered position, even after `SaveViewState`.
  `IFolderView::SelectAndPositionItems` returns S_OK and does nothing here. Explorer's own drop target
  ignores (DROPEFFECT_NONE, no file operation) desktop items dropped onto the desktop by another process.
- Hiding = *parking*: held icons are moved right of the desktop list view (x >= client width, 16-bit
  coordinates). Because Explorer never stores that, nothing can get lost (F5 / Explorer restart / sign-out
  brings icons back); DeskFrames parks them again.
- Refresh detection: the desktop list view raises EVENT_OBJECT_CREATE/DESTROY/REORDER when it is rebuilt
  (our own LVM moves raise nothing) – an out-of-context WinEvent hook triggers a sync. On this PC every new
  desktop file causes a full rebuild ~1 s later, followed by up to three delayed, event-less "restore"
  passes over ~1.5 s (probably Stardock Fences). A *settle watcher* (worker, 3.5 s, every 150 ms, checks only
  the held icons' item ids) re-parks them: icons now show for ~60–150 ms instead of up to 1.6 s. Icons that
  were just put back on the desktop are kept at their new spot for 3 s the same way.
- Sync runs on workers and reads the set of held icons *when it runs* (shared snapshot under a mutex),
  so a release is never undone by a sync that was queued before it.
- Layout save/restore now reads names in-process (same output as round 2, verified); restore never parks an
  icon and leaves held icons alone.

Verified (isolated `/config` instances; test files on the real desktop removed and the original icon
layout restored with 0 differences across 35 icons):
- parking on start, re-parking after a desktop refresh (visible ~150 ms), after a new desktop file
  (~60 ms with the settle watcher), giving icons back on exit (inside the frame's former area);
- a scripted test build (real app sources + a test driver instead of `main.cpp`, in the session scratchpad)
  calling the frames' real drop target with real shell data objects – 35/35 checks: desktop-root and
  Explorer-window drags, external file moved to the desktop and kept, move between frames, no duplicates,
  rename on disk followed, put back at a drop point, frame removal returns icons inside its area, × removes a
  new frame, *Desktop icons* conversion with name edit, inline frame rename, adoption of a newly created file;
- settings Folder page (desktop variant) and *Put all back on the desktop* driven by window messages;
- pushing icons out from under a folder frame through the new sync code.

Not verified:
- a physical mouse drag from the desktop into a frame and back out (no visible desktop area on this PC –
  windows cover everything; the drop-target code was exercised directly instead), including the
  "empty desktop" detection at drop time (`LVNI_DROPHILITED`) and Ctrl/Alt drags;
- *New* / *Paste* from a frame's menu (the adoption path itself was tested);
- Explorer restarts, display changes, other DPI settings, Windows 11;
- behavior on a PC **without** Stardock Fences (expected to be calmer: fewer rebuilds/restore passes).

### User testing notes (round 4 input)
_Add notes here while testing: what to change, bugs, ideas._

-

## Session 3 – 2026-12-01 (round 4)

### Round 4 – Fences-style icon collecting and tabs (version 1.2.0)
Request: two features "straight as Stardock Fences": (1) collect icons from the desktop in a frame, with
drag & drop, several frames; (2) nest frames (folder frames) so that they become tabs within one frame.
After this the project pivots.

(1) existed since round 3 as desktop item frames (that build was never installed). This round closed the
gaps with Fences and added (2).

Built:
- **Draw a frame around icons** (Fences' classic gesture): the right-drag rectangle looks up the desktop
  icons inside it (`deskicons::ItemsInRect`, on a worker); the new frame's first choice becomes
  *Keep these N icons here* (accent button). It makes a desktop item frame holding them (reading order).
  A frame that has nothing chosen yet no longer pushes icons out from under it.
- **Manual order** (`SortBy=manual`, default for new desktop item frames): the order of `Item=` lines is the
  order shown. Drops land at the drop position (blue insert marker; edges of a cell = "between icons");
  dragging own icons inside the frame rearranges them. As on the desktop, an icon that refuses a drop (on
  this PC even `.txt` files are shell drop targets) counts as background.
- **Tabs** (Fences 6 behavior: "drag one fence on top of another", *Drop to add tab*, Shift+drag to move or
  detach a tab, right-click → move left/right):
  - every tab is a `Frame` with its own window; only the group's active tab is shown, the others are hidden
    windows with their contents loaded (instant switching; jobs, settings, desktop items keep working by id);
  - place, size, collapse state and look (Appearance + Title bar fields, `CopyLook`) are shared; view,
    sorting, folder/items and title stay per tab;
  - dragging a frame (title bar or a tab, no Shift) over another: see-through, blue outline on the target,
    tooltip *Drop to add as a tab*; dropping merges all its tabs, the dropped frame becomes the shown tab;
  - tab strip in the title bar (centered/left/right with the title alignment; tabs shrink, icons go when
    crowded); click / wheel over the title bar / Ctrl+(Shift+)Tab / Ctrl+PgUp/PgDn switch tabs;
  - Shift+drag along the strip reorders live; pulled ~28 px away the tab becomes its own frame that keeps
    following the mouse (and can be dropped onto another frame as a tab);
  - menu: *New tab* (asks for a folder or desktop icons), *Move tab left/right*, *Move tab to its own frame*,
    *Rename tab…*, *Remove tab*, *Remove the whole frame (all tabs)*; the × asks (task dialog) tab vs. all;
  - drag & drop on a tab header drops into that tab (desktop icons into a desktop item tab, files into a
    folder tab) and shows it; holding a drag over a tab header for 0.7 s opens that tab;
  - removing the shown tab shows the one shown before it (like a browser); one tab left = plain frame;
  - config: `Group=`, `Tab=`, `ActiveTab=` per frame, normalized on load (≥2 tabs, one active, shared rect);
  - settings window: frame list shows "Name – tab 2 of 3"; Folder page says *Remove tab* for tabs;
    look changes on one tab apply to all its tabs.
- About page tips and README updated; version 1.2.0.

Technical notes:
- Tab switch: the new tab is positioned directly below the shown one (`SetWindowPos(new, old)`), shown,
  then the old one is hidden – no flicker, z-order kept. A tab shown in another monitor's place takes that
  monitor's DPI first (`AdoptMonitorDpi`), so WM_DPICHANGED never scales the shared rect twice.
- Frame mouse handling now takes the press point from the message (not `GetCursorPos`), which also makes it
  scriptable with synthesized messages.

Verified (scripted test driver, now kept in `tests\` – `tests\build_tests.bat`: real app sources + driver
instead of `main.cpp`; mouse input synthesized with SendMessage to frame windows, drops through the frames'
real `IDropTarget` with real shell data objects; isolated config): **68/68 checks**, e.g. loading a saved group,
click/wheel/keyboard switching, merging by dragging (single frame and a whole tabbed frame), Shift+drag
reorder, tear-off and drop elsewhere / back onto the strip, menu commands, shared look/place/collapse,
New tab + cancel, remove tab, fallback to a plain frame, save/load of groups, manual order (take in,
drop at a position, rearrange by dragging), drop onto a hidden tab's header, spring-loaded tab (0.8 s),
icons of hidden tabs stay parked, `ItemsInRect`, the draw gesture → *Keep this icon here* → icon parked.
Desktop icon layout compared before/after every run: 0 differences across 40 icons; test files removed.

Not verified:
- physical mouse use (drags of real frames, the hover-only parts of the tab strip, the × task dialog);
- dragging icons in from the real desktop by hand (the drop path was exercised directly, as in round 3);
- monitors with different DPIs (both monitors here are at 96 DPI).

### User testing notes (round 5 input)
_Add notes here while testing: what to change, bugs, ideas._

-

## Session 4 – 2026-12-01 (round 5)

### Round 5 – updates from GitHub, uninstaller (version 1.3.0)
Request: the project now has a GitHub repository (https://github.com/mugen89/Desktop-frames). Before pushing
it: an update function in the settings, an uninstaller in the installation folder, and when uninstalling a
check box to clear the settings as well.

The uninstaller has existed since round 1: the setup copies itself to `<install folder>\Uninstall.exe`
(*Apps & features* runs that file too), and its first page has *Also delete my frames layout and settings*
(off by default; `/purge` on the command line). This round it also always removes downloaded updates, and
with the check box also the `/log` file.

Built:
- **Updater** (`updater.*`):
  - asks the GitHub releases API (`/releases/latest`) over WinHTTP (system proxy, TLS 1.2+, timeouts);
  - reads the answer with a small, strict JSON parser and compares the tag with this version;
  - downloads the release's `DeskFramesSetup*.exe` to `%TEMP%\DeskFrames-update`, following redirects;
  - checks it: size, the SHA-256 `digest` that GitHub publishes for each asset, and the version resource
    (OriginalFilename `DeskFramesSetup.exe`, ProductName `DeskFrames`, newer than this version);
  - starts it with `/update /launch`, then DeskFrames saves and exits;
  - runs on a worker thread; cancelling closes the WinHTTP request; results are posted as `WM_DF_UPDATE`.
- **Settings → About**:
  - project page;
  - *Updates* card with a status line (up to date / available with its date / downloading % / failed with
    the reason) and the buttons *Check for updates*, *Release page* + *Update now*, or *Cancel*;
  - the release notes (Markdown shown as plain text);
  - *Check for updates automatically*, on by default: 45 s after start, then hourly whether 20 h have passed.
- **Tray**: one notification per new version (click → About) and a menu item *Update to version …*. After an
  update, *DeskFrames was updated* shows once (`LastVersion` in the config).
- **Setup `/update`**:
  - shows only the progress page and installs over the registered copy with its current choices;
  - closes itself 1.5 s after success and starts DeskFrames;
  - after a failure or refused admin rights it starts the old version again;
  - without a registered installation it falls back to the normal wizard.
  - The *Apps & features* entry now has the project links (`URLInfoAbout`, `HelpLink`, `URLUpdateInfo`).
- `tools\release.ps1`: builds, checks the version and that the commit is pushed, then runs
  `gh release create v<version>` with the setup. Also `.gitignore` additions, README sections *Updates* and
  *Publishing a release*. Version 1.3.0.

Verified:
- `tests\update_test.exe` (new), `local` 48/48:
  - versions, a realistic GitHub release JSON, and 14 malformed answers (including 200000 nested brackets);
  - release notes to plain text;
  - against a test server on 127.0.0.1: 404 → no release, 403 rate limit, 500, non-JSON; same, older and
    newer versions; a release without a setup;
  - download through a redirect with the checksum, size and version checks;
  - refused downloads: wrong checksum, wrong sizes, cut-off transfer, the app instead of the setup, a setup
    that is not newer, no digest;
  - cancel (partial file removed, connection closed ~0.3 s later), a new download after cancelling, no server.
- `online`: this repository → "no release published yet" (404); cli/cli → v2.106.0 read over HTTPS.
- `ui`: pictures of Settings → About while an update is offered, downloading, cancelled and failed.
- Isolated instance: About → *Check for updates* against the real repository → "DeskFrames is up to date ·
  No release has been published yet · Last checked …".
- tabs_test 48/48 (no regressions); build clean at /W4.

Published (on the user's request):
- The sources are on GitHub (branch `main`): commit `5a07b37`, then `fb93a46`, which fixes
  `tools\release.ps1` stopping on tool notes printed to stderr.
- Release **v1.3.0** was made with `tools\release.ps1`. `DeskFramesSetup.exe` is attached (1,281,024 bytes,
  sha256 `d073d3f1…`, the same as the local build), and `/releases/latest` returns it.
- `update_test online` now downloads the latest release through the updater, pretending to be 1.0.0. It
  checks the release-URL prefix, GitHub's redirect, the checksum, the size and the version resource, without
  starting the setup. It passes.

Not verified:
- install → `/update /launch` → uninstall on this PC. Running the setup writes the real HKCU registration
  and `%LOCALAPPDATA%\DeskFrames`, and the automatic permission check stopped it; it needs the user's OK. The
  setup changes are small: a new mode that reuses the install path, extra registry values, cache cleanup.
- An installed copy updating itself: 1.3.0 is the first version with the updater, so the first real case is
  1.3.0 → the next release.

### User testing notes (round 6 input)
_Add notes here while testing: what to change, bugs, ideas._

-

## Session 4 – 2026-12-01 (round 6)

### Round 6 – quick-hide, sorting rules, crash safety, layouts, Peek (version 1.4.0)
Request: items 1–5 of the top picks in `possible-features.md` (written this session from a Fences 6 comparison),
and more detail on item 6 (code signing + winget).

Built:
- **Quick-hide**:
  - the mouse hook reports a double-click on an empty spot of the desktop; `DoubleClickTracker` uses the
    system's double-click time and rectangle, and the clicks are never swallowed;
  - all frames hide; with *also hide the other desktop icons* the desktop list view is hidden as well;
  - the hidden list view is not stored anywhere: Explorer shows it again when it restarts, an unhandled-exception
    filter shows it again on a crash, and the next start does too;
  - tray toggle and an optional shortcut; a first-time notification explains how to get everything back.
- **Peek**:
  - a shortcut (`PeekHotkey`, default `Ctrl+Alt+Space`; Win+Space is avoided because it switches the keyboard
    layout) or the tray menu;
  - a dark topmost veil over the virtual screen, with all frames topmost above it;
  - Esc, a click on the veil, the shortcut again, or another program coming to the front ends it;
  - quick-hidden frames are shown during Peek and hidden again after;
  - shortcuts that another program already holds are reported in the settings.
- **Sorting rules** (`rules.*`, `Rules=` per desktop item frame):
  - wildcard patterns plus `[folders]`, and groups (documents, images, videos, music, archives, installers,
    shortcuts, screenshots, folders);
  - new desktop items are filed by the first matching frame (hidden and system files are skipped);
  - *Sort now* files the loose icons; *Settings → Folder* has a *Sorting rules* section.
- **Layouts** (`layouts.*`, new *Settings → Layouts* page and a tray submenu):
  - named layouts in `<settings>\layouts`: `<name>.layout.ini` (config format) + `<name>.icons.txt`;
  - a restore replaces the frames, moves the icons back and keeps the previous state as "Before the last
    restore";
  - frame places per monitor setup (`monitors-<hash>.ini`, keyed by the monitors' rects and DPI) are saved
    only while the setup is unchanged, applied 2.5 s after a display change, and applied at start when the
    monitors differ from last time; frames off every monitor are moved onto one.
- **Crash safety**:
  - `running.marker` exists while DeskFrames runs; if it is left behind, the next start shows hidden icons
    again and says so;
  - signing out deletes it (Explorer resets the icons anyway);
  - *Bring back missing desktop icons* is in the tray and the settings.
- **Ownership of hidden icons** (found by the tests, see below): `parked-icons.txt` lists the icons DeskFrames
  parked. Only those ever come back by themselves; icons that other programs (or another DeskFrames instance)
  keep off-screen are never touched.
- Config: `Config::LoadFrom/SaveTo` (any file); new `[General]` keys (`QuickHide`, `QuickHideIcons`,
  `QuickHideTipShown`, `QuickHideHotkey`, `PeekHotkey`, `MonitorLayouts`, `MonitorSetup`) and `Rules=`.
- `possible-features.md`: 1–5 marked done; a detailed plan for code signing (Certum Open Source ~€69/yr,
  SignPath Foundation free, Azure Artifact Signing not available to individuals outside the US/Canada; EV gives no
  SmartScreen advantage since 2024) and winget (manifest values, wingetcreate, review).

Found while testing:
- The user installed DeskFrames 1.3.0 from the release (`D:\Programs\Desktop Frames\DeskFrames`), running since
  06:13 with one desktop item frame holding 40 icons (parked).
- The 1.3.0 logic treated *every* parked icon that its own frames do not hold as its own leftover and brought it
  back. So the isolated test instances (desktop frames in their config) brought the user's 40 parked icons back
  to the desktop, and the user's DeskFrames parked them again – the parking slots got reshuffled (28 of 41
  differences in the icon layout; the user's frame still lists the same icons, its config was not touched).
- A desktop-phase test used broad rules (`[folders]`, `*.png`) with *Sort now* and took 11 of the user's
  icons into the test frame for a few seconds.
- Fixed: ownership list (above); tests now use rules that only match test files, broad rules only for an instant
  without message processing, and *Sort now* must move exactly the one test file.
- Peek in the test (a background process) could not always bring frames above the veil (Windows only lets the
  foreground program do that, and activating the veil raised it above the frames): `ForceForeground`, a check,
  `PlaceVeil()` puts the veil right under the lowest frame, the veil never changes its own z-order, and Peek ends
  rather than leaving the veil over frames.

Verified:
- `features_test` (new) 64/64 in the default phase (5 runs in a row), 69/69 with `desktop` (quick-hide with the real
  icons, a rule taking a new test file, *Sort now* moving exactly 1); `tabs_test all` 68/68; `update_test all`
  58/58.
- With the fix, the desktop icon layout before/after the full run: 0 differences for the 40 parked icons; the one
  visible icon (the `DeskFrames.lnk` shortcut of the user's install) moved one cell – the user was using the
  desktop at the time, so it was not "restored".
- Pictures of the new settings sections (Behavior: Quick-hide and Peek; Layouts; Folder: Sorting rules).

Published on the user's request: committed, pushed and released as **v1.4.0** with `tools\release.ps1` (the
user's installed 1.3.0 offers it as an update).

Not verified:
- a real double-click on the desktop (the hook's click detection is unit-tested; the app handling through the
  same message the hook posts);
- a real monitor being plugged in or out (simulated by changing the stored setup);
- Peek from a real key press (the shortcut's message was sent to the app).

### User testing notes (round 7 input)
_Add notes here while testing: what to change, bugs, ideas._

- Opening the Recycle Bin from a frame opened it inside the frame - special folders should open as a normal
  folder window.
- Quick-hide should hide only the frames - or better, a choice between everything and frames only.

## Session 4 – 2026-12-01 (round 7)

### Round 7 – special folders open in Explorer, quick-hide choice (version 1.4.1)
Both points from the user's testing of 1.4.0:

- **Special folders:** a frame now only browses inside itself into real folders on disk (`shell::OpensInFrame` =
  a folder that is not a stream and has `SFGAO_FILESYSTEM`). The Recycle Bin, This PC, Control Panel, Network,
  libraries and `.zip` files - and shortcuts to them - get the normal *Open*, which opens their own Explorer
  window, as from the desktop. This covers double-click, Enter and the context menu's *Open*.
- **Quick-hide:**
  - Settings → Desktop & behavior has *What quick-hide hides* (*Frames only* / *Frames and desktop icons*);
    the tray menu has *Quick-hide also hides desktop icons*, and its hide item names what will be hidden.
  - The default is now frames only. It is stored as `QuickHideScope=frames|all`; 1.4.0's `QuickHideIcons` (on by
    default) is not read, so every install gets the new default.

Verified: `features_test` 74/74 (twice); new checks:
- the Recycle Bin and This PC are not opened inside a frame, a folder on disk is;
- a shortcut to the Recycle Bin and a `.zip` stay closed in the frame (they get their own window);
- a shortcut to a folder still opens inside the frame;
- a 1.4.0 config becomes "frames only" and is saved as `QuickHideScope=frames`.

`tabs_test` 48/48, `update_test` 48/48.

Published on the user's request ("when finish push the update"): committed, pushed and released as **v1.4.1**.

### User testing notes (round 8 input)
_Add notes here while testing: what to change, bugs, ideas._

- Desktop item frames feel like an illusion: the files stay on the desktop and their icons are hidden; when a
  file is moved, all the hidden icons show up again for a moment – clunky. Make it smooth like Stardock Fences.
  Decision: build **both** ways with a switch – (A) real folders: the file is moved into the frame's own folder
  (`C:\Users\<user>\DeskFrames\<frame name>`, next to the Desktop folder), and (B) an Explorer add-in that keeps
  the files on the desktop and hides their icons from inside Explorer (like Fences).
- Folder frames: double-clicking an empty spot inside the frame should open that folder in Explorer.

## Session 5 – 2026-12-03 (work PC, planning only)

Cloned the repository on the work PC. Nothing was built: the account has no admin rights, so the Visual Studio C++
workload and the Windows SDK cannot be installed there. Findings and the detailed design for round 8 are in
**[plan-round8.md](plan-round8.md)**, which is the starting point for the next session at home. In short:

- the flash comes from parking icons out-of-process: every Explorer rebuild puts them back for 60 ms – 1.6 s;
- Stardock Fences 5.8 on the work PC runs inside `explorer.exe` (Detours) and keeps its fence icons as real
  desktop icons inside the fence – that is why it is smooth;
- the work PC shows hidden files (`Hidden=1`), so the hidden attribute cannot be used to hide desktop items;
- the desktop list view there is a virtual (owner-data) list view: Explorer keeps the items, and the list view
  knows them only by index. So the Explorer add-in has to work by index (plan section 6.5).

## Session 6 – 2026-12-04 (home, round 8)

### Round 8 – flash-free desktop item frames (two ways + a switch), double-click opens a frame's folder (version 1.5.0)

Worked from [plan-round8.md](plan-round8.md). The working copy also held unlogged, uncommitted work from
2026-12-01 (after 1.4.1, a "1.4.2" start); it is part of this round:
- folders that open in a window of their own (the Recycle Bin, This PC …) are opened from a short-lived thread
  (`shell::OpenFolderWindow`): a sleeping external disk never stalls the frame;
- the desktop's icon view is shown/hidden with `ShowWindowAsync` (quick-hide; a busy Explorer never blocks DeskFrames);
- `features_test` phases `windows` (real Explorer windows) and `explorer` (what DeskFrames' calls cost Explorer), Peek
  retries.

**1. Double-click an empty spot inside a frame** opens the folder it shows (also a subfolder it browsed into) in
Explorer, nothing selected. Not with Ctrl/Shift held, not in a frame that keeps its files on the desktop (it would
open the whole Desktop folder). `[General] OpenOnDoubleClick=1`, *Settings → Desktop & behavior → Frames*.

**2. Desktop item frames keep their files in a folder of their own** (`Store=folder`, new `fileops.*`):
- the folder: `<parent of the Desktop folder>\DeskFrames\<frame name>` (`%USERPROFILE%\DeskFrames` for a Desktop at a
  drive root; `/config` instances: `<config folder>\DeskFrames`); names made safe and unique; renaming the frame
  renames the folder (not while a file in it is open);
- taking in (drop, draw around → *Keep*, rules, *Sort now*): moved with `IFileOperation` after the drop returned (a
  queue of file jobs on the UI thread; interactive = Explorer's dialogs and undo; rules = silent, a clash gives
  "name - Copy", a file still being written is tried every 2 s for a minute); the names go into the manual order
  first, so items land where they were dropped;
- **DeskFrames links**: This PC, the Recycle Bin and other `::{CLSID}` items get a shortcut (description "DeskFrames
  link: …", no arrow drawn) and are hidden with Windows' own `HideDesktopIcons` (NewStartPanel + ClassicStartMenu),
  noted first in `hidden-system-icons.txt` with the old values, which are put back exactly; all-users shortcuts get
  links when they cannot be moved (rules: always). A link moved to another frame is taken over there; a deleted or
  moved-away link shows its original again after 3 s (`App::ReconcileLinks`);
- taking out: Explorer moves real files dragged onto the desktop (not caught); with links in the selection, and
  *Put back* / *Put everything back*, DeskFrames moves them itself and places the icons when Explorer shows them;
  rules leave items that just came out of a frame alone for a minute;
- removing such a frame asks (*Put its N items back* / *Keep them in the folder* / Cancel); empty folders go;
  a folder that is gone: the frame says so, *Make the folder again* or *Remove* (no "choose another folder");
- the folder is also checked every 3 s (its change time): Windows' notifications for files other programs save
  there did not always arrive in the tests.

**3. Desktop store: the Explorer add-in** (`src\addin\addin.cpp` → `DeskFramesExplorer.dll`, carried in
`DeskFrames.exe` as `IDR_ADDIN_DLL`; `explorer_addin.*`; `addin_protocol.h`). Injected with a `WH_GETMESSAGE` hook
into the desktop's thread while a frame keeps its files on the desktop; pins itself; subclasses the list view and
DefView; never paints held icons (custom draw), re-parks them the moment Explorer shows one, deselects them
(Ctrl+A, keys) and skips them for type-to-select; a watchdog lets go and refreshes the desktop when DeskFrames is
gone. While attached, the settle watcher and the 30 s safety sync are off; at exit the add-in lets go of the held
icons first, then they are put back, then it detaches. `ExplorerAddin=0` (kill switch), `ExplorerAddinLog=1`
(`%TEMP%\DeskFramesExplorer.log`). The DLL is written to `<settings>\addin\DeskFramesExplorer-<version>-<hash>.dll`.

The experiment (plan 6.8; `tests\addin_probe.cpp`, modes `log`, `hold`, `baseline`) – answers:
1. The home PC's desktop list view is owner-data too (style `0x56003A40`, under `Progman`, Explorer's main thread;
   Windows 10 22H2 19045.6466). **DefView adds and places items without window messages**: no `LVM_SETITEMCOUNT`,
   `LVM_INSERTITEM` or `LVM_SETITEMPOSITION(32)` reached the subclass during F5, a new file, a file moved into a
   folder or a folder deleted (it uses the list view's internal interface).
2. So a subclass cannot see position changes – the plan's fallback applies: **custom draw hides, the add-in
   re-parks**. Measured: after F5 the held test icon got one paint request (skipped) and was parked again in the same
   message cycle – sampling its position from outside every 10 ms never found it on the visible desktop (0 of 156 and
   0 of 153 samples). **Baseline** without the add-in (parked from outside, nobody re-parking): F5 – through
   `IShellView::Refresh` or the F5 key – put it back on the visible desktop at once (154 of 156 samples); a new file,
   a move into a desktop folder and deleting the folder did not move it (0).
3. `CDRF_SKIPDEFAULT` hides the held item (counted); whether other labels/shadows/selection look right was not seen
   (Chrome covers the desktop here) – please look at it.
4. No `LVN_ITEMCHANGING` for single items; `LVN_ITEMCHANGED` per item (keys, typing) and with index -1 for Ctrl+A
   (`LVM_SETITEMSTATE -1` also arrives as a message); typing a name → `LVN_ODFINDITEM`. All are handled: held icons
   were never selected or focused.
5. Fighting back (Fences): not tested – Stardock Fences was not running at home today.
6. Bonus: `IFolderView::SelectAndPositionItems` **works from inside Explorer** (it moved the test icon; from outside it
   does nothing). Not used yet – it could place icons put back on the desktop for good.
- `WM_GETISHELLBROWSER` to `Progman` returns nothing on Windows 10: the add-in finds the desktop's view through
  `IShellWindows` in Explorer and checks that its window is the list view's DefView.

**4. The switch, conversion, upgrade, uninstaller.** *Settings → Desktop & behavior → Desktop item frames → Keep
their files* (`DesktopStore=folder|desktop`) asks, then converts every desktop item frame (in order; desktop → folder
keeps the icons hidden until moved; folder → desktop holds the files before they arrive; links ↔ held originals).
A config without `DesktopStore` keeps `desktop` when it has desktop item frames (`Store=` missing = desktop), else
`folder`; a one-time note (`StoreTipShown`). Uninstaller: *Put the files from desktop item frames back on the desktop*
(on; `/keepfiles`), only for folders directly in a `DeskFrames` folder; system icons hidden for links are always
restored. *Bring back missing desktop icons* also reconciles links.

Verified (`features_test`, `tabs_test`, `update_test`, `addin_probe`):
- `features_test` safe 112 (+4 Peek, see below), `desktop` 129 (+4 Peek), `addin` 119 (+4 Peek; an earlier `addin`
  run had Peek passing: 123/123); `tabs_test all` 72/72; `update_test all` 58/58; `addin_probe` log 9/9, hold 13/13.
- New checks: folder names, config round trip and upgrade defaults, double-click (hook instead of real windows),
  taking in at a position, arranging, silent name clash, a file in use retried, renames keeping their place, folder
  rename (and kept while a file is open), links adopted / released, removing with keep / empty / missing + Retry;
  with the real desktop: two DFTEST files in and out (put back 14 px from the frame), rules incl. a file being written,
  *Sort now*, **This PC** in a frame (link, `HideDesktopIcons=1`, back to `0`, icon back in its place), remove with
  put back, conversion both ways (order kept); add-in: attach, F5, Ctrl+A, put back, **a second DeskFrames ended by
  force – its icon came back after ~1.07 s**, turning it off.
- `SHCNE_ASSOCCHANGED` is enough after changing `HideDesktopIcons` (hidden in ~200 ms, back in ~250 ms, same place).
- Desktop icon layout before/after every desktop run: 0 differences; no test files left; This PC's setting as before.

Not verified / notes:
- **The uninstaller's new part was built but not run** (running the setup needs your OK).
- Stardock Fences together with the add-in (Fences not running at home today); an Explorer restart with the add-in
  attached (re-attaching is in `RefreshDesktopWindows`) – both not tried, both disruptive.
- Real mouse drags (Chrome covers the desktop): an own-folder file dragged onto the desktop is Explorer's own move;
  whether Explorer puts it at the drop point was not seen.
- All-users shortcuts: the move with an administrator prompt (and the link when it is refused) was not tried (it
  needs a UAC prompt); rules and conversion give them links without asking.
- Peek's 4 checks failed in the last runs because another program ("Cards Tidy Up") kept the foreground – Windows
  does not let a background test take it. Peek was not changed.
- A rename made by a program that does not tell the shell is not reported by Windows (plain `MoveFileW`): the item
  then moves to the end of the frame's order. Explorer's renames are followed.
- During the experiments, copies of the add-in were loaded into Explorer from the scratchpad; they stay loaded,
  idle, until Explorer restarts (sign-out or restart).

Published on the user's request ("commit", "push it and merge into main", "publish the release"): committed as
`7e40a89` on `round8-plan`, fast-forwarded into `main`, pushed and released as **v1.5.0** with `tools\release.ps1`
and hand-written notes (tag on `7e40a89`; `DeskFramesSetup.exe` 1,741,824 bytes, SHA-256 `97f1374d…`, the same as
the local build). `update_test online` 25/25 against the published release: found, downloaded and verified as
*Update now* does.

### User testing notes (round 9 input)
_Add notes here while testing: what to change, bugs, ideas._

- Clicking an icon in a frame and then pressing a letter key does not go to the icon that starts with it – make
  that work like it does elsewhere.
- Picked from `possible-upgrades.md`: C1 type to filter, C2 smart frames, C3 clean-up suggestions, C4 undo removing
  a frame, C5 rule preview, C6 rule order and exceptions, C7 labels and notes, C8 *Move to frame* in the desktop's
  right-click menu, D1 several folders in one frame, D4 filters, D10 folder sizes.
- Where possible, add toggles for them in the settings.

## Session 7 – 2026-12-04 (home, round 9)

### Round 9 – typing in frames, filters, several folders, smart frames, labels, undo, clean-up, Move to frame (version 1.6.0)

Worked from the round 9 notes above. Every pick has a switch in the settings where one makes sense.

**Typing in a frame** (the bug, and C1). Letters typed in a frame now jump to the item whose name starts with them,
as in Explorer: letters typed within a second make one name, the same letter again goes to the next item with it, a
lone space does nothing, any alphabet (`CompareStringOrdinal`, ignoring case). *Settings → Desktop & behavior →
Typing in a frame: Jumps to the item / Filters the items* (`TypeInFrames=jump|filter`): filter keeps only the items
whose names contain the text, with a blue "Filter: … · Esc clears" pill; `Backspace` takes a letter off, `Esc`,
clicking elsewhere or opening a folder clears it; refreshes keep filtering.

**D4 Filters** (*Settings → Folder → Filters*, every kind of frame, top level only): *Show only* (files; folders
stay), *Hide* (files and folders, `[folders]` = all), *Hide items not changed for* 1 day … 1 year (the newer of
created and changed), *Hide files smaller than* 1 MB … 1 GB, *Hide folders*. Keys `ShowOnly`, `Hide`,
`HideOlderThan`, `MinSize`, `FilesOnly`; the tooltip lists them, an empty frame says "Nothing here matches this
frame's filters". Filters are content, not look: *copy look* and *Reset* leave them.

**D10 Folder sizes** (*Icons & text → Content → Folder sizes in the Details view*, `FolderSizes=1`): one background
thread at background priority measures the folders shown, one after the other (8 s / 1,000,000 entries at most, then
"≥ size"; junctions not followed); answers find their folder by name, so a refresh in between does not measure
twice; sizes are kept for a minute across refreshes; sorting by size re-sorts once they are in.

**C5 / C6 Rules.** `!pattern` is an exception in rules and filters (`*.pdf; !draft*`; in *Show only*, exceptions
alone mean "everything except"). Rule order: `RuleOrder=<n>` per frame, *Folder → Sorting rules → Rule order:
Earlier / Later* ("2nd of 3 frames with rules"); frames never ordered come after, oldest first (as before).
*On the desktop now* under the patterns counts the loose desktop icons the typed rules would take (a quarter second
after typing stops) and names the frame whose rules come first for the others.

**C7 Labels and notes.** Right-click icons → *Label ▸* Red … Gray / No label (several at once), *Add a note… / Edit
note…* (an edit over the name; empty removes it). Kept in `[Labels]` as `Item=<color>|<path>|<note>`; a colored dot at
the icon's top right, a small yellow note at its bottom left, the note in the tooltip. They follow DeskFrames' own
moves (a hook in `fileops::Move`) and renames; a deleted file's label goes at the next start (a missing drive or
folder keeps them). *Labels and notes on icons* (`LabelsAndNotes`).

**C4 Undo removing a frame.** After *Remove frame / tab / the whole frame* (asked), a notification "Removed the frame
“X”" – click it – or tray → *Undo: remove …* for 10 minutes brings it back: same id, place, look, settings; a tab goes
back into its frame at its place; a frame with tabs comes back whole with the same tab shown; desktop icons it held
are hidden again; files put back on the desktop from its own folder go back into the folder (and its links are made
again). *Offer Undo after removing a frame* (`UndoRemove`).

**C3 Clean-up suggestions** (*Settings → Desktop & behavior → Clean-up suggestions*, `CleanupSuggestions`,
`CleanupDays` 30/60/90/180/365, `CleanupFrame`): 3 minutes after the start and then every 6 hours DeskFrames looks
for files on the user's desktop (not shortcuts, folders, Office lock files, the public desktop or icons in frames)
not opened, changed or put there for that long. With 5 or more, at most once a week (`CleanupNotified`), a
notification offers to move them; clicking it (or tray → *Desktop icons → Clean up old files…*, or *Clean up…* in
the settings) lists them and moves them into the chosen frame – an *Old files* desktop item frame made when needed.

**D1 Several folders in one frame.** A folder frame's `AlsoFolder=` lines: DeskFrames writes a Windows library
(`<settings>\libraries\Frame<id>.library-ms`, `IShellLibrary`) of its folders and shows that – the shell merges them,
so menus, drag & drop, renames and thumbnails work as in any folder; new items and drops go into the first folder.
Items get their real paths (full names), a badge with the folder's first letter in a color per folder, "In <folder>"
in their tooltip; the title is "Downloads + Desktop" / "Downloads + 2 more"; every folder is watched for changes.
Frame menu → *Show another folder here too…*, *Settings → Folder → Add a folder… / Remove*. A removed frame's
library file goes (Undo writes it again).

**C2 Smart frames** (tray, frame menu → *New smart frame ▸*, *Settings → Folder → New frame → A smart frame*):
*Added this week* (Downloads + Desktop, 7 days, files, newest first), *Recent downloads* (14 days), *Large files*
(Downloads, Documents, Videos, Desktop; 100 MB or more, Details, largest first), *Screenshots* (Pictures\Screenshots,
made if missing; large thumbnails, newest first). They are ordinary folder frames with filters – everything can be
changed afterwards.

**C8 Move to frame in the desktop's right-click menu** (`src\addin\menu.cpp` in `DeskFramesExplorer.dll`,
`src\common\movemenu.h`, `move_menu.*`): a classic `IShellExtInit` + `IContextMenu` handler, CLSID
`{6B1E7C2A-3F4D-4E8B-9A51-2D7C0F3E8B41}`, registered for the current user under `HKCU\Software\Classes`
(`AllFilesystemObjects\shellex\ContextMenuHandlers\DeskFrames`, plus the *Approved* list) with the extracted add-in
DLL, re-registered when the DLL changes. It adds *Move to frame ▸ <frames>* only when every selected item is on the
user's or the public desktop and DeskFrames runs (its controller window); the frames come from `config.ini`. A pick
goes to DeskFrames as `WM_COPYDATA` ("<id>\n<path>…", 5 s timeout); DeskFrames answers at once and moves later:
desktop item frames take them in (own folder: Explorer's copy engine), folder frames get them moved into their
folder. *“Move to frame” in the desktop's right-click menu* (`MoveToMenu`, on) – off removes the registration
(only DeskFrames' own: its DLL in `<settings>\addin`); a `/config` run never touches it; the uninstaller removes it.

Also: desktop icon operations failed on an **empty desktop** (everything in frames: `IFolderView::Items` fails when
there is nothing) – saving the icon layout wrote nothing, syncs reported -1; now an empty desktop is just empty.

Verified:
- `features_test safe` 173/173 (new: typing, filters + exceptions, folder sizes, labels and notes incl. pictures,
  Undo for a frame / a tab / a frame with 3 tabs, clean-up with a stand-in desktop, several folders incl. a file
  appearing in the second folder by itself, smart frames, rule order and preview, the *Move to frame* handler loaded
  in the test and used directly – no menu for items elsewhere, "Move to fra&me" with the frames for desktop items, the
  pick moved both files – and its registration in a test key only); `features_test desktop` 189/189 (also: Undo
  after removing an own-folder frame with *put back* – its 4 files went back into its folder); `tabs_test tabs`
  48/48; `update_test local` 48/48.
- Desktop icon layout before/after the desktop run: identical; no test files left; This PC's setting as before;
  nothing registered in the real `HKCU\Software\Classes`.

Not verified / notes:
- *Move to frame* has not been seen in Explorer's real menu: registering it would have changed this PC's Explorer.
  It registers itself the first time 1.6.0 runs normally.
- A library of folders on other drives or network locations: Windows may refuse some locations in libraries (the
  frame then shows only its first folder and logs why).
- Clean-up suggestions use the "opened" time only where Windows keeps it (on many PCs it is off for big drives:
  then created / changed decide).
- The test configs set `CleanupSuggestions=0` (no suggestion may offer to move real desktop files into a test frame).

### User testing notes (round 10 input)

- *Show another folder here too* works ("cool"), but how is a folder taken out again? (Answered: *Settings → Folder →
  Remove*; then added to the frame menu, and folders can be turned off and on.)
- A new button at the top of a frame with settings for that frame: a list of its combined folders to uncheck what
  should be detached; more ways to customize the title; optional grouping per folder when several folders are
  combined; optional notes per frame.
- Asked: title options wanted - *item count*, *own icon or none* (emoji), *text style* (italic, UPPERCASE, letter
  spacing, title bar height) and *quick options in the panel* (text, size, bold, alignment, colors); the note shows
  *under the title bar*.

## Session 7, continued – 2026-12-04 (home, round 10)

### Round 10 – the frame panel (gear): title options, folders on / off, group by folder, frame notes (version 1.7.0)

**Removing a folder** (between the rounds): *Settings → Folder* had *Remove* next to each more folder; its row now
starts with the folder's name ("Also shown here: Downloads", the path below). The frame menu's *Stop showing a folder
here* became **Folders in this frame ▸** - a check mark per folder turns it off and on (`FolderOff=` lines: it stays
in the list; the last one stays on) - plus *Group by folder*.

**The frame panel.** A gear in the title bar (left of **…**, shown with the other buttons on mouse-over) opens the
settings window in a compact popup mode (`SettingsWindow::ShowPanel`; same sections, rows, controls and handlers, no
sidebar; `DeskFrames.SettingsPopup`, a shadow, 400 px wide, its right edge at the gear, moved up when it does not fit
below). It closes on `Esc`, when something else is activated (not for its own color / folder dialogs) or on a second
click on the gear; *All settings…* swaps it for the settings window on the *Title bar* page; it goes with its frame.
Sections: **Title** (text, item count, icon *Folder / None / Emoji* - the Emoji box only for an emoji -, size,
*Style* buttons Bold / Italic / UPPER that show blue when on, letter spacing, title bar *Slim / Normal / Tall*,
alignment, background and text colors), **Folders** (folder frames: each folder with an on / off switch and *Remove*,
*Group by folder*, *Add a folder…*), **Note** (a several-line box + *Show it under the title bar*), *All settings…*.
The new title options are also on *Settings → Title bar* (Italic, UPPERCASE, letter spacing; a *Title bar and icon*
section), the note and *Group by folder* on *Settings → Folder*.

**Title options** (`TitleCount`, `TitleIcon`, `TitleItalic`, `TitleUpper`, `TitleSpacing`, `TitleBar`; the style ones
are part of the look the tabs of a frame share, the icon is each tab's own): the item count after the name
("Downloads  ·  12", also during a refresh); UPPERCASE with the user's locale; italic fonts in the font cache; letter
spacing with `SetTextCharacterExtra` (the text renderer now measures it - `DT_CALCRECT` leaves it out - and leaves room
for a slanted last letter); the title bar 22 / 28 / 36 px at 96 DPI. **Emoji** are drawn with Direct2D + DirectWrite
(`emoji.*`, Segoe UI Emoji, color fonts on; other symbols in the title's text color) into an image, cached per text,
size and color - GDI would draw them in one color. Tabs show each tab's title line and icon.

**Frame notes** (`Note=`, one config line: `\n` and `\\` escaped; `ShowNote=0`): a strip under the title bar (a small
yellow note mark, up to 4 lines, the full note in its tooltip) that pushes the items down; a click edits it in place
(a several-line edit over it: `Enter` new line, `Ctrl+Enter` or focus elsewhere saves, `Esc` cancels; text written =
shown); also frame menu → *Add a note to this frame… / Edit the frame's note…*, the panel and *Settings → Folder*.

**Group by folder** (`GroupByFolder=1`; frames that show several folders): items sorted by folder first (in the
frame's order), then as before; a heading per folder - its badge color, name and count, a line - and every group starts
a new row. Hit testing, the visible range and up / down / page keys work by position over grouped items (rows no
longer follow the item numbers); a group's first row scrolls into view with its heading.

Verified: `features_test safe` 193/193 (new: item count + UPPERCASE text, no icon / a color emoji, slim < normal <
tall, the note strip and the items below it, editing in place incl. `Esc`, all new keys round-tripped incl. a note with
a line break and a backslash, *Show it* off; the gear opens and a second click closes the panel; grouping: 2 groups in
order, headings between, a click and the down arrow across them; the panel: its controls, its place, item count, a
folder off and on and the last one refused, the note typed there, *All settings…*; the frame menu's folders on / off;
pictures `title_note.png`, `grouped.png`, `frame_panel.png`); `tabs_test tabs` 48/48; `update_test local` 48/48. In
some runs the 4 Peek checks failed again while another program held the foreground; they passed in the others.

Not verified / notes:
- The panel's real mouse use (clicking around it, the color and folder dialogs keeping it open) was not driven -
  only its messages. The desktop phase was not run (nothing desktop-related changed).
- A note longer than 4 lines is cut in the strip (the tooltip and the edit show all of it).

Published on the user's request ("commit and publish"): committed as `d958972` on `round10`, fast-forwarded into
`main`, pushed and released as **v1.7.0** with `tools\release.ps1` and hand-written notes (`DeskFramesSetup.exe`
2,036,224 bytes, SHA-256 `2c73c03d…`, the same as the local build). Round 9 was released the same way as **v1.6.0**
(`f2b1c3f`, 1,957,376 bytes, SHA-256 `d3f1e465…`). `update_test online` 25/25 against each release.

### User testing notes (round 11 input)

- Move the title customization into the main settings (out of the gear's panel).
- The note should be smoother to write and to read: a button of its own in the title bar, shown on hover or with a
  shortcut.
- An Effects page. Asked - motion: *fade in and out*, *smooth roll-up*, *fade while not used*, *hover glow* (all
  four); looks: *glass shine*, *gradient or picture* background, *icon tint* (not the soft shadow); the gear keeps a
  *small panel* (folders on / off, group by folder, layout and sort, buttons to the settings).
- "Overall the app seems smooth and responsive. It's missing some kind of feature but I can't put my finger on it" -
  maybe more testing brings it up.

## Session 8 – 2026-12-05 (home, round 11)

### Round 11 – frame notes with a button and a card, an Effects page, the title options in the settings (version 1.8.0)

**The title options** left the gear's panel: *Settings → Title bar* now starts with a *Title* section (the title's
text - moved there from *Settings → Folder* -, the icon *Folder / None / Emoji*, the Emoji box, the item count), then
*Show the title bar*, *Font*, *Colors* and *Size* (the title bar's height). The panel is small now (400 × 520 px
instead of 1046 px tall): *Folders* (as before), *View* (layout and sort) and *Settings* with *Title and look…* (the
Title bar page for this frame) and *All settings…* (Appearance).

**Frame notes** (`note_card.*`): a note button at the left of the title bar (after Back) - a small sticky note in
the note's color when the frame has a note (shown whenever the title bar is), an empty one with a plus while the
mouse is over a frame without one. Pointed at for 250 ms (`NoteOnHover`, on by default) the note opens in a card
under the button: a popup like Windows' Sticky Notes (their colors, a darker band at the top, a drop shadow; it fades
with the other fades) that stays while the mouse is on the button or the card (300 ms grace) - "Click to edit". A
click on the button (or the card, the pinned strip, frame menu → *Add a note… / Edit the frame's note…*) opens it for
writing: a several-line edit that takes the keyboard ("Write a note…", `Ctrl+A`), saved 400 ms after typing pauses
and when it closes (`Frame::SetNoteText`; trailing spaces and lines dropped; empty = no note), growing with the
text; `Esc`, `Ctrl+Enter` or a click elsewhere closes it, and so does a second click on the button (the frame notes
whether the card was open when the button went down). Footer: 7 colors (`NoteColor=`), a pin (`NotePinned=1`: the
strip under the title bar, its mark now in the note's color; 1.7.0's `ShowNote` is not read - notes have their
button now) and Delete (`Ctrl+Z` brings the text back while the card is open). The card goes when its frame moves,
hides (quick-hide, a tab switched away) or is removed - what was typed is saved first. The in-place editor of
round 10 is gone.

**The notes shortcut** (`NotesHotkey`, default `Ctrl+Alt+N`, *Settings → Desktop & behavior → Frame notes*; also in
the shortcut choices): Peek plus a card for every shown frame with a note (they stay; a click writes, losing the
keyboard goes back to reading); pressed again, `Esc` or a click on the veil hides them (and ends the Peek it
started). No frame has a note: a tray message says how to write one.

**Effects** (a new settings page between *Icons & text* and *Folder*; per frame or *All frames* like the other look
pages, shared by the tabs of a frame):
- Motion (all frames: `AnimateFade`, `AnimateRoll` - both on by default - and `AnimationSpeed`): a frame fades in
  when it is made or shown and fades out before it hides (quick-hide; a tab switched away fades out over the new
  one, which waits under it at full strength); clicks go through a frame while it fades out. Rolling up and opening
  (also the hover peek) animates the window's height: the frame is laid out open and drawn as tall as the roll is
  (no scroll bar on the way); anything else that places the frame ends a roll at once. Fades only change the
  window's alpha (the last picture is pushed again); Windows' blur behind cannot fade, so it is on only while a
  frame is fully there.
- *Fade while not used* (`FadeWhenIdle`, `IdleOpacity` 10-90 %): 0.9 s after nothing uses the frame (mouse, focus,
  a menu, a rename, a drag, its card or panel, Peek, a roll) it fades to that opacity; the mouse brings it back
  (polled while in use; the body keeps enough alpha to still notice the mouse).
- *Hover glow* (`Glow`, `GlowColor`; default the Windows accent color): the edge and a 7 px band inside it light up,
  fading in and out.
- *Background*: color, gradient (`Background=gradient`, `GradientColor` - default a darker shade of the frame color)
  or picture (`Picture=`; read with WIC at up to 1920 px, cut to cover the body - fitted to the whole body, so a
  roll only shows less of it; a picture that cannot be read: the color; the settings refuse one Windows cannot
  read). *Glass shine* (`Glass`): a white shine over the top 45 %, a light inner edge and a fixed grain
  (`Canvas::Grain`, the alpha stays).
- *Icon tint* (`IconTint`, `TintColor`, `TintStrength`): a duotone - black → a deep shade of the color, white → a
  light one - mixed in by the strength (`TintImage`), made once per icon.

The test configs turn fades and rolls off (`AnimateFade=0`, `AnimateRoll=0`) and set their own `NotesHotkey=`
(`Ctrl+Alt+Shift+F9` in features_test, none elsewhere); the effects test turns them on.

Verified: `features_test safe` 220/220 (new: the note button with and without a note; the card when the button is
pointed at - for reading - and gone again with the mouse elsewhere; writing after a click, saved as typed; color and
pin (the strip and the items below it); `Esc`; the frame menu; Delete; the config keys; the notes shortcut with Peek;
the panel's controls and size, a folder off and on, the layout from the panel, *Title and look…* opening the Title
bar page; effects: a new frame fading in, quick-hide fading out and in with the blur only at full strength, a roll
caught halfway (89 px between 300 and 28) and back, fade while not used down to 30 % and back, the glow's color at the
edge, glass (shine and grain), gradient, picture (and a missing one), icon tint, every key round-tripped, a tab fading
out over the next; pictures `note_card.png`, `note_card_writing.png`, `title_note.png`, `frame_panel.png`,
`settings_title.png`, `settings_effects*.png`, `effects_*.png`); `tabs_test tabs` 48/48; `update_test local` 48/48.

Not verified / notes:
- Nothing was driven with the real mouse: the hover card, its fade and shadow, the fades and rolls on screen and the
  blur coming back after a fade are covered by messages, state and the frames' pictures only.
- A first test run failed 32 checks because the work folder was given with forward slashes (`C:/...`): the shell's
  file functions refuse such paths (0x80070057). Give the drivers a Windows path (`cygpath -w`).
- The desktop phase was not run (nothing desktop-related changed).

Published on the user's request ("commit and publish"): committed as `ec98739` on `round11`, fast-forwarded into
`main`, pushed and released as **v1.8.0** with `tools\release.ps1` and hand-written notes (`DeskFramesSetup.exe`
2,091,008 bytes, SHA-256 `ce7a9595…`, the same as the local build). `update_test online` 25/25 against the release.

### User testing notes (round 12 input)

- Merging two frames puts the tabs on the title: they should merge "like browser tabs" - beneath the title, and the
  title shows only the active one.
- Bug: the Recycle Bin is in a frame; deleting something or emptying the bin does not update its icon.
- The new frame's buttons (screenshot of the *New frame* screen): add a "…" button for the smart frames.
- "I like the current frame creation": the next option goes behind a toggle - with it on, letting go of the
  right-drag shows a context menu with the kind of frame to create.

## Session 9 – 2026-12-05 (home, round 12)

### Round 12 – tabs like a browser's, the Recycle Bin's icon, "…" for smart frames, a menu for drawn frames (version 1.9.0)

**Tabs** (`Frame::LayoutTabStrip`, `RenderTabStripBack`, `RenderTabs`): a strip under the title bar
(`Metrics::tabsH`, slim / normal / tall like the title bar; `BandH()` = title bar + strip is where the contents,
the pinned note and the Details header start). The title bar shows the shown tab's title like any frame's (count,
note button, alignment). Tabs have one width - what the longest name needs (icon, name, room for the x), 96-180 px -
and shrink together down to 48 px; then the strip shows the tabs around the shown one and **⌄** at its right end
(`ShowTabList`: all tabs, the shown one checked). **+** after the tabs is `App::NewTab`. The strip is painted in the
title bar's color *over* the body with `Canvas::ReplaceFill` (pixels replaced, not blended - both may be
see-through), except the shown tab: rounded at the top (7 px) with feet curving into the body (6 px), so it keeps
the body's background (color, gradient, picture) and joins the contents. Inactive tabs: dimmer title text, a hover
shape, thin lines between plain tabs; the tab under the mouse shows an **×** (≥ 64 px wide) that removes it
(`RemoveFrame(tab, true, owner)` - the question belongs to the shown window). Names in the title font, not bold
(`m_fontTab`), UPPERCASE when the title is (`TabLabel` - no item count). Input like a browser's: a click shows a tab,
a plain drag moves it along the strip (`DragTab`) or - 28 px away from the strip or out at a side - tears it off
(`TearOffTab`, as Shift+drag did); the title bar and the free part of the strip move the frame (`HitKind::Title`,
double-click rolls up; a double-click on a tab does nothing). Rolled up: the title bar only (the wheel still
switches). `TabIdAt` (drops on a tab) looks in the strip. The strip shows and hides with the title bar.

**The Recycle Bin's icon** (`App::WatchRecycleBin`): a probe (its own test file into the bin and out for good, the
bin's 2 items untouched) showed no shell notification says the bin's icon changed - recycling sends only a global
`SHCNE_EXTENDED_EVENT`, deleting from the bin a `SHCNE_DELETE` (+ `FREESPACE`) - and that the bin's icon (also through
a `.lnk`) is read from `HKCU\...\Explorer\CLSID\{645FF040-...}\DefaultIcon` (default value = its `full` / `empty`
value): switched to the empty value for a moment (restored at once), a fresh read gave the empty icon. So the app
watches that key (`RegNotifyChangeKeyValue` + `RegisterWaitForSingleObject` → `WM_DF_BINCHANGED`; the key above it
until it exists), re-arms, and when the value changed every frame's `RefreshBinIcons` loads again the icons of items
that show the bin (`Item::binIcon`, found by the icon job: `shell::ShowsRecycleBin` - the bin, or a shortcut to it;
only for shortcuts and non-file items) and the title icon of a frame showing the bin. The old picture stays until
the new one is there.

**"…" on a new frame** (`ActMore`, before *Cancel*): a menu of the smart frames; the frame becomes the one picked in
place (`App::MakeSmartFrame` - also a new tab; `SmartFolders` / `SmartSettings` shared with `NewSmartFrame`).

**A menu for drawn frames** (option `DrawMenu`, off by default; *Settings → Desktop & behavior → Desktop → Choose
what a drawn frame shows from a menu*, enabled with the right-drag option): letting go keeps the drawn rectangle
while the icons in it are looked up, then a menu at the mouse: *Keep these N icons here* (or *Desktop icons*),
*Choose folder…*, Desktop folder, Documents, Downloads, Pictures, *Smart frame ▸*; the frame is made at the drawn
place as picked (nothing when the menu is closed). DeskFrames' own popup menus go through `App::TrackMenu`, which
scripted tests answer (`m_menuAnswer`).

Verified: `tabs_test tabs` 56/56 (new: the strip under the title bar, the title shows only the shown tab, the
contents under the strip, "+" after the tabs, the free strip acts as the title bar, drops find the tab in the strip,
a plain drag reorders and tears off, a tabbed frame moves by its title bar, "+" makes a new tab, the x on the
hovered tab, a 220 px frame shows 3 of 5 tabs with ⌄; pictures `01_group_loaded`, `05_four_tabs`,
`06_drag_reorder`, `10_tab_close`, `11_more_tabs`, `08_collapsed_tabs`); `features_test safe` 235/235 (new: the
bin and shortcuts to it recognized, files and file shortcuts not; the watch armed; a frame marks the bin's icon; a
reported change reloads that icon only; "…" before Cancel listing the smart frames, the new frame becomes *Recent
downloads*; the drawn frame's menu (answered with *Desktop icons* only - never *Keep*: no real desktop icon goes into
a test frame) makes the frame at the drawn place, nothing when closed, the buttons without the option, `DrawMenu`
saved); `update_test local` 48/48.

Not verified / notes:
- The bin really going empty / full was not seen: the user's bin was not emptied. Covered: Windows' value is what
  the icon shows, the watch is armed, a reported change reloads the right icons.
- No real mouse: the strip's hover, drags and the menus' look on screen are covered by messages and pictures. The
  desktop and icons phases were not run (desktop code unchanged; the drawn-frame menu test reads icon positions only,
  and the drawn rectangle shows on the screen for a moment).

Published on the user's request ("commit and publish"): committed as `78b1254` on `round12`, fast-forwarded into
`main`, pushed and released as **v1.9.0** with `tools\release.ps1` and hand-written notes (`DeskFramesSetup.exe`
2,110,464 bytes, SHA-256 `048a5df2…`, the same as the local build). `update_test online` 25/25 against the release.

### User testing notes (round 13 input)

- "This is good": more customization - "I like hard edges on my tabs".
- Theme the settings by tabs (pages) and polish them; hints on some options.
- A merge tab in the settings with everything about merging frames.
- Asked: besides the shape (rounded / square / flat), the Tabs page gets *Width*, *Accent line* and *Parts on/off*
  (not "switch by pointing"); the settings are *split by topic* (Behavior, Desktop, Quick-hide & Peek; a grouped
  sidebar).

## Session 10 – 2026-12-05 (home, round 13)

### Round 13 – tab looks, a Tabs page with the merging options, the settings by topic with hints (version 1.10.0)

**Tab looks** (per frame, shared by its tabs - `CopyLook`; `TabShape=square|flat`, `TabWidth=fit`, `TabAccent=1`,
`TabAccentColor=` (none = the Windows accent color), `TabIcons=0`, `TabAdd=0`, `TabClose=0`, `TabLines=0`):
- *Shape*: rounded (as in 1.9: rounded top, feet into the body), **square** (the same cut-out, no rounding - hard
  edges; hover shapes square too) or **flat** (no cut-out: the whole strip in the title bar's color, the tab you see
  marked by a line under it, in the accent or the title text's color).
- *Width*: the same for all (what the longest name needs, 96-180 px) or each as wide as its name (56-180 px; when
  they don't fit, the narrow ones keep their width and the rest share the room). Overflow (⌄) as before.
- *Accent line* on the tab you see, along its top edge (the tab's rounded shape drawn into a 2 px clip, so it follows
  the corners); flat tabs: the line under it.
- *Parts*: icons (also left out of the width), "+", the x (`TabCloseFits` false), lines between tabs.

**The merging options** (all frames; `MergeTabs`, `WheelSwitchesTabs`, `DragOpensTab`): `App::MergeTargetAt` finds
nothing with merging off (a frame dropped onto another is only moved); the wheel over the tabs / title bar can be
left to scrolling; holding a drag over a tab (`FrameDropTarget::SpringLoad`) can be turned off - a drop on a tab
still goes into it.

**The settings window**: pages `Appearance, Title bar, Tabs, Icons & text, Effects, Folder` (the frame pages: a frame
or *All frames* at the top) and `Behavior, Desktop, Quick-hide & Peek, Layouts, About` (*Desktop & behavior* split:
Behavior = frames, frame notes, startup; Desktop = drawing frames, desktop icons, desktop item frames, clean-up;
Quick-hide & Peek). The sidebar has a small heading above each group ("Frames", "DeskFrames"; min. window height
620). **Tabs page**: *Making tabs · all frames* (the three options), *Look* (shape, width, accent line + its color),
*Show on the tabs* (icons, +, x, lines), *This frame's tabs* - per tab *Move left / Move right / Separate*
(`App::MoveTab`, `App::DetachTab`) and *New tab* (`App::NewTab`); "Choose a frame" for *All frames*, "no tabs yet" +
*New tab* for a frame without tabs; rebuilt when its tabs change (`TabsKey`). **Hints**: `Row::hint` - an (i)
(Segoe MDL2 0xE946, small, dim) right after the option's name, which gives up the room for it; a tooltip
(`TTF_SUBCLASS` tools on the page, rectangles following the scrolling, text by `TTN_GETDISPINFO`, 380 px wide,
30 s) explains it. 51 hints on every page (what an option really does, where the related settings are). The
About page's tips were out of date (Shift+drag tabs, files staying on the desktop) - rewritten. Texts that named
*Desktop & behavior* (a tray tip, the clean-up dialog's footer) name the new pages.

Verified: `tabs_test tabs` 69/69 (new: the rounded tab's corner in the strip's color and its inside the body's; the
square tab's corner the body's; the accent line's color; flat tabs - no cut-out, the line under; same widths vs
names' widths; icons / + / x off; the tabs share it; merging off - dropped frames only move; the wheel off; the keys
saved and read back; the Tabs page: 9 hints, *Move right* reorders, *Separate* detaches; pictures
`12_tab_rounded` … `16_tab_fit`); `features_test safe` 241/241 (new: pictures of the Behavior, Desktop, Quick-hide &
Peek and Tabs pages, hints on the page, the page order); `update_test local` 48/48.

Not verified / notes:
- The hints' tooltips appearing under the real mouse were not seen (their tools are there, with the right count).
- 1.10.0 compares as newer than 1.9.0 (numbers per part); the updater was not run online yet (it is after publishing).

Published on the user's request ("commit and publish"): committed as `c20f3ac` on `round13`, fast-forwarded into
`main`, pushed and released as **v1.10.0** with `tools\release.ps1` and hand-written notes (`DeskFramesSetup.exe`
2,163,200 bytes, SHA-256 `a655cc08…`, the same as the local build). `update_test online` 25/25 against the release.

### Wrap-up and next time

The user tests 1.10.0 and brings notes for the next round: "overall it's what I am looking for - probably just needs
some more polish". They could not think of other necessary features, so a brainstorm was written:
`feature-ideas.md` (N1-N40 new ideas, P1-P10 polish, and the best items still open in `possible-upgrades.md`; the
"maybe the missing feature" shortlist: N1 command palette / G1 search, N7 edge frames, N14 organize my desktop, B4
desktop pages, D3 quick preview). Not committed yet: this note, the v1.10.0 release line above and `feature-ideas.md`.

## Session 11 – 2026-12-06 (home, round 14)

### User testing notes (round 14 input)

1. "if i move something in a folder or delete it the frame does not update and still shows that file"
2. "in explorer when i click on a file and wait a bit and click again i enter the change name. that behaviour is
   missing in the frames" - and: "once done commit and publish".

### Round 14 – frames always follow their folders, click to rename (version 1.10.1)

**What was wrong (1)**: a frame learned about changes only from Windows' change notifications
(`SHChangeNotifyRegister`), which Explorer brokers - and on this PC Explorer refuses registrations (error 8, "not
enough memory") in bursts of seconds up to more than a minute, seen with probes while no DeskFrames of ours ran;
once a registration was made but never reported anything. A frame whose registration was refused or silent never
noticed a file deleted or moved out (frames with an own folder had a 3 s stamp check on the UI thread, plain folder
frames nothing). Also: each refresh made a new registration (a call into Explorer every time), and a new Explorer
(TaskbarCreated) left the frames without one. Failed calls still use up registration ids.

**The fix**:
- `folderwatch.*` (new): a thread of its own reads the last-write time of each frame's folders every 2 s (on NTFS it
  changes when something in the folder is created, deleted, renamed or moved in / out); local drives only (fixed,
  removable, RAM disk), no handle kept open. A change → `Frame::OnFolderTouched` → the frame is listed again
  (200 ms). The folders: the frame's folder, a library frame's folders, Desktop + Public Desktop for desktop item
  frames. The own folders' UI-thread stamp check (`TmrFolderWatch`) is gone.
- Registrations: made when the frame shows a new folder, not on every refresh. Refused → tried again after
  `folderwatch::RetryWait` (3, 3, 6, 12, 24, 48 s, then every minute), the same for the desktop's registration in
  `App` (before: every 2 s). A change the folder watch found that no notification reported (none in the 3 s before
  it or the 2.5 s after) → registered again (`TmrNotifyCheck`; when that one stays quiet too, the next time only
  after 6, 12 … 48 s of quiet, so a folder that keeps changing causes no churn). TaskbarCreated →
  `Frame::OnExplorerRestarted` (registered again, listed again).
- Frames with an own folder: an item renamed with no word from Windows (or listed before the word came) - a new name
  for an item gone in the same moment, of the same kind, size and time, paired one way only - keeps its place
  (`SyncFolderItems`).

**Click to rename (2)**, as in Explorer (`ClickToRename=1`, *Settings → Behavior → Frames*, with a hint): a click on
the name of the only selected (and focused) item, which can be renamed, in a frame already in use (the first click
into a frame and the click that ends a rename don't count), released on that name → after the double-click time,
its name can be typed (`BeginRename`, which keeps an own-folder item's place). The name: `Frame::LabelRect` - where
`RenderItem` puts the label, narrowed to the inked part of its mask, a few pixels more around. Cancelled by a
double-click (it opens), a right-click, a key, a drag, the frame losing activation, navigating; also not with
`Ctrl` / `Shift`.

Verified: `features_test changes` (new phase: only these tests) 57/57 and `features_test safe` 266/266 (new, also
in the safe sequence: a folder frame and an own-folder frame - a file deleted / moved into a subfolder by another
program, deleted / moved in / moved out through the shell (`IFileOperation`), then with the registration lost: a
delete, a move out and a new file still show (0.5-2.1 s), a folder renamed by another program keeps its place,
the frame registers again by itself and notifications come again (up to 3 rounds when Windows drops the next one
too), a new Explorer → registered again; click to rename: the first click only selects, the second on the name
renames after the double-click time, not on the icon / a double-click (it opened the folder) / with 2 selected /
after a key / with the option off, a typed name renames the file - also with a file saved into the folder while
the name is typed); `tabs_test tabs` 69/69; `update_test local` 48/48 (it caught `DF_VER_PATCH` still 0 - the numbers
in `product.h` go up with the strings). The last `features_test safe` run on the final build: 265 passed + 1 skipped
- Windows refused every registration for minutes, a window of the test's own too (`WindowsNotifiesNow`: the
Windows-dependent check is skipped only when Windows fails the test's own window as well; it fails when Windows works
for that window but not for the frame).

Found on the way: a refresh while an item's name was typed gave every item a new id - the rename was then silently
lost (`EndRename` finds its item by id). Refreshes now wait until the rename is over (`TmrRefresh` keeps coming);
the new test fails without that.

Not verified / notes:
- No real mouse: the clicks are sent as messages to the frame (with its activation as the real click makes it).
- Explorer was not restarted for real (`OnExplorerRestarted` called directly).
- The desktop's own registration (sorting rules for new desktop files, desktop items renamed in Explorer) still
  relies on Windows' notifications; it is only retried with the same waits. Desktop item frames themselves are
  covered (Desktop + Public Desktop are in their folder watch).
- Explorer's refusals: restarting Explorer (or signing out) may well clear them - not tried here.
- Committed with this round: the v1.10.0 release line and the wrap-up note above, and `feature-ideas.md`.

Published on the user's request ("once done commit and publish"): committed as `c296857` on `round14`,
fast-forwarded into `main`, pushed and released as **v1.10.1** with `tools\release.ps1` and hand-written notes
(`DeskFramesSetup.exe` 2,183,168 bytes, SHA-256 `f9031444…`, the same as the local build). `update_test online` 25/25
against the release. Not committed yet: this line.

## Session 12 – 2026-12-19 (home, round 15)

### User testing notes (round 15 input)

1. A screenshot of a frame (*Seed*, `G:\Seed`) in the label font *Arial Rounded MT Bold* 10 pt: "we need to fix
   inconsistent fonts" – Cyrillic names (and the Cyrillic half of "Подобрения-KBM.xlsx") came thin and smaller next
   to the bold Latin names.
2. "upon creating new file/folder it should be automatically selected for rename and focused. currently when i create
   new folder it goes in the fold and i need to find it" – and: "after you are done commit and publish a release".

### Round 15 – one font per name, new items named at once (version 1.10.2)

**What was wrong (1)**: *Arial Rounded MT Bold* has no Cyrillic letters (and calls itself weight 400, "regular",
though it looks bold). GDI drew the letters it lacks in a font of Windows' choosing (font fallback) – regular and
smaller – so a name could change fonts in the middle of a word.

**The fix**: `TextRenderer::FontFor` (`canvas.*`): a text with letters its font lacks (`GetGlyphIndicesW`; spaces,
symbols, emoji and private-use icons don't count) is drawn – all of it, so a name never mixes two fonts – in a
similar font that has them: the family without its last words ("Arial Rounded MT Bold" → "Arial"), a common font
of its kind (Arial; Times New Roman for serif fonts, Consolas / Courier New for monospaced ones), the desktop's icon
font (Segoe UI – Windows links it to the fonts of further scripts; also the last resort), Microsoft Sans Serif. Each
stand-in is made as heavy as the font looks (the width of the stroke of `l`, measured from the outline at 256 px:
the regular, bold or GDI-bolded weight that comes closest – Arial Bold for Arial Rounded MT Bold), as large (its `x`
as tall) and on the font's baseline; a label keeps its number of lines. It covers every text the frames draw (names,
titles, tabs, notes, group headings, the type-filter strip) and `TextWidth`. The box in which a name is typed now has
the font the name is shown in (it had the system icon font) – the stand-in as soon as such letters are typed
(`Frame::UpdateRenameFont`, on `EN_CHANGE`).

**New items (2)**: Windows' *New* menu tells its *site* which item it made – `INewMenuClient::SelectAndEditItem`
(asked for through `IServiceProvider`, `SID_SNewMenuClient`): "select it" and, for a folder or a file, "and edit its
name" (a new shortcut: select only – its wizard names it). Explorer's folder windows and the file dialogs are such
sites; a frame's background menu had none, so the new item just appeared somewhere in the sorted order. Found with a
probe: both calls come synchronously inside `InvokeCommand`, the item already on disk. Now `NewMenuSite`
(`frame.cpp`) is the site of the background menu (`Frame::BackgroundMenu`, for the frame menu and
`InvokeOnBackground`); `Frame::OnNewItem` notes the item, right after the command it is listed (`AfterNewItem`: a
refresh unless it is listed already; a desktop item frame that keeps its files on the desktop takes it in), and once
listed it is selected, focused, scrolled into view and – unless "select only" – its name is open for typing
(`ShowNewItem`, also from `OnEnumResult`; a type filter that hides it goes; given up after 10 s). **Ctrl+Shift+N**
makes a new folder (the menu's `NewFolder` verb), as in Explorer. A renamed item stays the focused item and is
scrolled into view wherever its new name sorts it (it could leave the view).

Verified: `features_test names` (new phase: only these tests) 46/46 – a frame in Arial Rounded MT Bold: Latin names
keep it; a name with Cyrillic, all of it, in Arial weight 700 (Greek too); a Latin `x` and a Cyrillic `х` equally
tall on the same baseline; the stand-in's strokes have 1.05 of the ink of the font's own, the Cyrillic word 2.67
times the ink Windows' fallback gave it; a long Cyrillic name in two lines; the rename box in the label font, in
Arial once Cyrillic is typed (the frame saved as a picture and looked at); new items in a scrolled frame of 40 files
(`foldersFirst` off, so the new folder sorts last, out of view): Ctrl+Shift+N's command → "New folder" made, the
only selected item, focused, scrolled into view, its name open with the keyboard focus; named "a Software 3" → first
in the order, still selected and focused, scrolled back up to it; *New → Text Document* through the frame's real
background menu (its *New* submenu opened) → its name open with "New Text Document" selected (not `.txt`), `Esc`
keeps it, selected; told "select it" only (as for a shortcut) → selected and in view, not renamed; a desktop item
frame with a folder of its own: *New → Folder* at the end of its order, its name open, the new name keeps its place.
On the final build also `features_test safe` 280/280 (the new tests are in it too), `features_test changes`
57/57, `tabs_test tabs` 69/69, `update_test local` 48/48 (it says "current version is 1.10.2").

Not verified / notes:
- The keys of Ctrl+Shift+N: the test runs the command the key runs – held keys can't be faked there (the frames share
  their input state with Explorer's desktop window: `SetKeyboardState` was undone; a separate probe showed it works
  in a plain process).
- *New* in a desktop item frame that keeps its files on the desktop: not run (it makes a folder on the real desktop);
  the path: the adopt window, `AssignDesktopItems`, the listing then selects it.
- *New → Shortcut*: its wizard was not run in the tests (the probe saw "select" only for it).
- Fonts: tried with the user's Arial Rounded MT Bold; other fonts that lack letters take the same way. Letters that
  none of the stand-ins has are left to Windows, as before.
- A name with such letters shows its Latin part in the stand-in too (Arial Bold, not Arial Rounded): one font per
  name.
- Committed with this round: the v1.10.1 release line above.
