# DeskFrames

A lightweight, native C++ alternative to Stardock Fences: translucent frames on the Windows desktop
that show — and let you browse — the contents of a folder (*folder frames*, like folder portals), or
hold icons you pull in from the desktop (*desktop item frames*, like regular fences).

**Download:** the latest `DeskFramesSetup.exe` is on the [Releases page](https://github.com/mugen89/Desktop-frames/releases).
Windows 10 or 11, 64-bit; no administrator rights needed.

- **Folder frames** – each frame shows a folder with real shell icons, thumbnails and shortcut arrows.
  Double-click an empty spot inside a frame to open its folder in Explorer.
- **Desktop item frames** – drag icons from the desktop into a frame and they live there; drag them back
  out (or right-click → *Put back on the desktop*) to return them. Where their files are kept is one switch
  (*Settings → Desktop → Keep their files*, see [below](#where-desktop-item-frames-keep-their-files)):
  - **In the frame's own folder** (the default for new installs) – a dropped icon's file really moves into the
    frame's folder (`C:\Users\<you>\DeskFrames\<frame name>`), so nothing has to be hidden on the desktop and
    nothing ever flashes. This PC, the Recycle Bin and other system icons stay where they are: the frame gets a
    shortcut to them, and their desktop icon is hidden with Windows' own setting while the shortcut is there.
  - **On the desktop** – the files stay in your Desktop folder; the frame shows them and their icons are hidden
    from the desktop. A small **Explorer add-in** hides them from inside Explorer, before Explorer draws them, so
    they don't flash when the desktop refreshes either.

  Files dropped from other folders, and files you create there with *New* or *Paste*, stay in the frame.
  Renames are followed.
- **Draw a frame around icons** – like Stardock Fences: right-drag a rectangle around desktop icons, and the
  new frame offers *Keep these N icons here* – one click and they are in it.
- **Arrange icons by hand** – desktop item frames keep their icons in the order you put them (*Sort by →
  Manual*, the default for new ones): icons dropped into a frame land where you drop them (a blue marker
  shows where), and dragging icons inside the frame rearranges them.
- **Tabs** – drag a frame by its title bar onto another frame and drop it (*Drop to add as a tab*): they become
  tabs of one frame, shown like a browser's – a strip of tabs under the title bar, and the title bar shows the
  tab you see. Folder frames and desktop item frames can be mixed. Click a tab (or turn the mouse wheel over the
  tabs, or `Ctrl+Tab`) to switch; drag a tab along the strip to move it, or out of the frame to make it a frame of
  its own again; **+** adds a tab. *Settings → Tabs*: rounded, square (hard edges) or flat tabs, one width or each
  as wide as its name, an accent line, icons / **+** / **×** / lines on or off – and the merging options.
- **Sorting rules** – like Fences' rules: give a desktop item frame patterns such as `*.pdf; Invoice*` (or pick
  a group: documents, images, installers, shortcuts, folders …) and new desktop items that match go into it by
  themselves. Exceptions start with `!` (`*.pdf; !draft*`), you choose which frame's rules come first, and while
  you type, the settings show which desktop icons the rules would take. *Sort now* files the icons already on
  the desktop.
- **Type to find** – click into a frame and type: it jumps to the item whose name starts with what you type, as in
  Explorer. Or, as an option, only the items whose names contain it stay (`Esc` shows them all again).
- **Filters** – per frame: show only `*.pdf`, hide `*.tmp`, hide what was not changed for a week, a month …, hide
  small files or folders (*Settings → Folder → Filters*).
- **Several folders in one frame** – e.g. Downloads and `Desktop\Inbox` side by side; a small colored badge shows
  which folder each item is in. Turn a folder off and on again, or group the items by folder under headings.
- **The frame panel** – the gear in a frame's title bar opens a small panel right there: the frame's folders (on /
  off, grouped), its layout and sort, and buttons to its settings. Its title (text, item count, an emoji or no icon,
  bold / italic / UPPERCASE, letter spacing, a slim or tall title bar, alignment, colors) is on *Settings → Title bar*.
- **Notes on frames** – a note button at the left of the title bar: point at it and the note shows in a card like a
  sticky note; click it to write (saved as you type), in one of seven colors, optionally pinned under the title bar.
  A shortcut (`Ctrl+Alt+N`) shows the notes of all frames at once, over your windows.
- **Effects** – frames fade in and out and roll up smoothly; they can fade while not used, glow under the mouse,
  have a glass shine, a gradient or a picture as background, and their icons tinted in one color
  (*Settings → Effects*).
- **Smart frames** – ready-made views: *Added this week*, *Recent downloads*, *Large files*, *Screenshots*.
- **Labels and notes** – right-click an icon → *Label* (a colored dot) or *Add a note* (shown in its tooltip).
- **Move to frame** – right-click icons on the desktop → *Move to frame ▸ <frame>*, in Explorer's own menu.
- **Clean-up suggestions** – files lying unused on the desktop for 60 days (or what you choose) are offered for a
  move into an *Old files* frame – at most once a week.
- **Undo** – removed a frame by mistake? Click the notification (or tray → *Undo*, for 10 minutes): it comes back
  with its icons, and the files that went back to the desktop return to its folder.
- **Folder sizes** – in the Details view, worked out in the background (*Icons & text → Content*).
- **Quick-hide** – double-click an empty spot of the desktop to hide all frames; double-click again to bring them
  back. *What quick-hide hides* chooses between *Frames only* (default) and *Frames and desktop icons* (also in
  the tray menu). Also from the tray icon or a shortcut.
- **Peek** – a shortcut (`Ctrl+Alt+Space` by default) brings all frames above your open windows, on a dimmed
  screen; click anywhere else, press `Esc` or the shortcut again to go back.
- **Layouts** – save the arrangement (frames, what they hold, desktop icon positions) under a name and restore it
  later, from *Settings → Layouts* or the tray menu. Frames also remember where they were for each monitor
  setup: plug a monitor in or out and they go back to their places for those monitors.
- **Crash-safe** – if DeskFrames is ever ended unexpectedly, the next start shows the icons it had hidden again
  (and tells you). *Bring back missing desktop icons* in the tray does the same on request.
- **× to remove a frame** – the close button at the right of the title bar (it asks first; a desktop item
  frame gives its icons back to the desktop, where the frame was – one with its own folder asks whether to put
  its files back on the desktop or keep them in the folder).
- **Navigate inside the frame** – double-click a folder (or a shortcut to a folder) to open it in place;
  go back with the **↑** title-bar button, `Backspace`, `Alt+←` or the mouse back button. Special folders –
  the Recycle Bin, This PC, Control Panel, Network, libraries – and `.zip` files open in their own window, as
  from the desktop.
- **Draw new frames** – right-click and drag on an empty part of the desktop, release, and pick a folder
  — or *Desktop icons* for a desktop item frame, or **…** for a smart frame. As an option, a menu right where you
  let go asks instead. A plain right-click still opens the normal desktop menu.
- **Views** – icons from 16 to 256 px, Small icons, List, Details (sortable columns) and Tiles.
  Sort by name, date, type or size; folders first.
- **Zoom** – hold `Ctrl` and turn the mouse wheel over a frame (or `Ctrl` `+` / `-`, `Ctrl+0` to reset):
  icons grow and shrink step by step, and below the smallest icon size the frame switches to
  Small icons → List → Details.
- **Looks** – color presets or any color (hue / saturation / brightness sliders), opacity, background blur,
  corner radius, border; title bar always / on mouse-over / never, with its own font, size, weight,
  alignment and colors; label font, size, color, shadow and lines per name; compact / normal / wide spacing.
- **Keeps desktop icons visible** – like Stardock Fences, desktop icons that end up under a frame are
  moved to the nearest free spot (never under another frame or another desktop widget).
  The layout from before DeskFrames first moved anything is kept, and *Settings → Desktop →
  Desktop icon layout* can save and restore positions at any time.
- **Collapse** – double-click the title bar (or use the chevron) to roll a frame up; collapsed frames
  peek open while you hover over them.
- **Works like Explorer** – the full Explorer context menu, drag & drop in and out, rename (`F2`, or click the
  selected item's name again after a moment), a new folder or file selected with its name ready to type
  (*New*, `Ctrl+Shift+N`), delete, cut/copy/paste, properties, info tips; frames refresh
  automatically when files change – also when Windows' change notifications fail (each frame's folders on local
  drives are checked every two seconds as well).
- **Desktop-friendly** – frames stay on the desktop layer (behind your windows) and stay visible on
  *Show desktop* (Win+D); move by the title bar and resize from any edge, with snapping.
- **Updates** – *Settings → About → Check for updates* (and, unless you turn it off, once a day by itself)
  looks for a newer release on GitHub. *Update now* downloads it, checks it and installs it; DeskFrames
  restarts with your frames and settings.
- **Small** – one ~1.4 MB executable (the Explorer add-in included), pure Win32 + a tiny software renderer; no runtimes needed.

## Install / uninstall

Run `DeskFramesSetup.exe` (from the [Releases page](https://github.com/mugen89/Desktop-frames/releases), or
`build\DeskFramesSetup.exe` after building). The wizard asks where to install (default
`%LOCALAPPDATA%\Programs\DeskFrames`, no admin rights needed) and whether to create shortcuts and start
DeskFrames with Windows. Installing a newer build over an existing one upgrades it in place (the running
app is closed automatically and your frames are kept).

To uninstall, run **`Uninstall.exe` in the install folder**, or use **Settings → Apps & features →
DeskFrames → Uninstall** (it runs the same program). Its first page has a check box **Also delete my frames
layout and settings**: leave it off to keep them for a later reinstall, tick it to remove
`%LOCALAPPDATA%\DeskFrames` as well. The folders and files your frames show are never touched; icons held by
desktop item frames are put back on the desktop when DeskFrames closes. Desktop item frames that keep their
files in folders of their own: **Put the files from desktop item frames back on the desktop** (on by default)
moves them back onto the desktop and removes the emptied folders (only folders in `…\DeskFrames`; a name that
is taken on the desktop gets " - Copy"); untick it to leave them where they are. System icons that DeskFrames hid
for its shortcuts (This PC, the Recycle Bin …) are always shown again. Downloaded updates
(`%TEMP%\DeskFrames-update`) are always removed.

Setup switches (handy while iterating):

| Command | Effect |
| --- | --- |
| `DeskFramesSetup.exe /S` | silent install (or upgrade) with default options |
| `/dir="D:\Tools\DeskFrames"` | install location |
| `/nodesktop` `/nostartmenu` `/noautostart` | skip a shortcut / autostart |
| `/launch` | start DeskFrames after a silent install or an update |
| `DeskFramesSetup.exe /update /launch` | update the installed copy in its folder with its current options, showing only the progress (what *Update now* runs) |
| `Uninstall.exe /S` | silent uninstall (keeps settings; files of desktop item frames go back onto the desktop) |
| `Uninstall.exe /S /purge` | silent uninstall and delete settings |
| `/keepfiles` | uninstall: leave the files of desktop item frames in their folders |

## Updates

DeskFrames updates itself from this repository's
[GitHub releases](https://github.com/mugen89/Desktop-frames/releases):

- **Checking** – *Settings → About → Check for updates*, and automatically once a day while DeskFrames runs
  (*Check for updates automatically*, on by default). A check asks the GitHub API for the latest release and
  compares its tag (`v1.3.0`) with the running version. Nothing else is sent – no IDs, no settings; the request
  only carries `User-Agent: DeskFrames/<version>`. A new version found by the daily check shows a notification
  once, and the tray menu gets *Update to version …*.
- **Installing** – *Update now* downloads the release's `DeskFramesSetup.exe` to `%TEMP%\DeskFrames-update`
  and checks it: the size and the SHA-256 checksum GitHub publishes for the file, and that its version
  information says *DeskFrames Setup* and a newer version. Then it starts the setup with `/update /launch` and
  closes DeskFrames; the setup installs over the existing copy (same folder, shortcuts and autostart), shows
  its progress and starts the new version. If the update fails, the old version starts again. A protected
  install folder (such as Program Files) asks for administrator rights.
- *Release page* opens the release on GitHub; the release notes are shown in the settings window.

### Publishing a release

1. Raise the version in `src\common\product.h` (`DF_VER_*`, `DF_VERSION_RC`, `DF_VERSION_STR_A`) and run
   `build.bat`.
2. Commit and push.
3. Create a GitHub release whose tag is `v` + the version (e.g. `v1.3.0`) and attach
   `build\DeskFramesSetup.exe` under exactly that name. Either run
   `powershell -ExecutionPolicy Bypass -File tools\release.ps1` (builds, checks that the setup's version
   matches `product.h` and that your commits are pushed, then runs `gh release create` with generated notes;
   `-NotesFile notes.md` for your own notes, `-Draft` to review it on GitHub first), or by hand:
   `gh release create v1.3.0 build\DeskFramesSetup.exe --title "DeskFrames 1.3.0" --generate-notes`.

Installed copies see the new release on their next check. Drafts and pre-releases are ignored.

## Using it

| Action | How |
| --- | --- |
| New frame | right-drag on empty desktop (the new frame asks what to show – or a menu does: *Settings → Desktop → Choose what a drawn frame shows from a menu*), or tray icon → *New frame…* |
| New desktop item frame | right-drag on empty desktop → *Desktop icons*, or tray icon / frame menu → *New desktop items frame* |
| Put icons into a desktop item frame | drag them from the desktop onto the frame (several at once work too) – or draw a new frame around them. Own folder: the files move into the frame's folder (system icons get a shortcut) |
| Take icons out again | drag them onto an empty spot of the desktop, or right-click → *Put back on the desktop* (frame menu: *Put all icons back on the desktop* / *Put everything back on the desktop*). Own folder: the files move back to the desktop |
| Arrange icons in a desktop item frame | drag them inside the frame (*Sort by → Manual*) |
| Where desktop item frames keep their files | *Settings → Desktop → Keep their files*: *In the frame's own folder* or *On the desktop* (converts every desktop item frame; it asks first) |
| Open a frame's folder in Explorer | double-click an empty spot inside the frame (or frame menu → *Open in Explorer*); turn it off in *Settings → Behavior → Frames* |
| Make tabs | drag a frame by its title bar onto another frame and drop it (*Settings → Tabs* can turn that off) |
| Tab look | *Settings → Tabs*: shape (rounded, square, flat), width, accent line, icons / **+** / **×** / lines between tabs |
| Switch tabs | click a tab in the strip under the title bar, mouse wheel over the tabs or the title bar, `Ctrl+Tab` / `Ctrl+Shift+Tab`; with more tabs than fit, **⌄** at the end of the strip lists them all |
| Reorder / pull out a tab | drag the tab along the strip / out of the frame; or right-click the tab → *Move tab left / right*, *Move tab to its own frame* |
| Move a frame with tabs | drag its title bar (or the free part of the tab strip) |
| New tab | **+** after the tabs, or frame menu → *New tab* (it asks for a folder or desktop icons, like a new frame) |
| Remove a tab | point at the tab and click its **×**, or right-click the tab → *Remove tab* (both ask first); the title bar's **×** asks whether to remove the tab or the whole frame |
| Sort new desktop items into a frame | *Settings → Folder* (desktop item frame) → *Sorting rules*; *Sort now* for the icons already there (also tray → *Desktop icons*) |
| Find an item by typing | click into the frame and type the start of its name; *Settings → Behavior → Typing in a frame* makes typing filter instead (`Backspace`, `Esc`) |
| Show only some items | *Settings → Folder → Filters* (show only, hide, not changed for, smaller than, folders) |
| Several folders in one frame | frame menu → *Show another folder here too…*, the frame panel (gear) → *Add a folder…*, or *Settings → Folder*; turn one off and on: the panel's switches or frame menu → *Folders in this frame*; take it out: *Remove* |
| One frame's quick settings | the gear in its title bar: its folders, layout and sort (*Title and look…* / *All settings…* open the settings window) |
| Write a note on a frame | point at a frame and click the note button at the left of its title bar (or frame menu → *Add a note to this frame…*); type – it is saved as you go; `Esc`, `Ctrl+Enter` or a click elsewhere closes the card |
| Read a frame's note | point at its note button (a small sticky note in the title bar); turn that off in *Settings → Behavior → Frame notes* to open it with a click |
| Read all notes | `Ctrl+Alt+N` (change it in *Settings → Behavior*): every frame's note, over your windows; again, `Esc` or a click elsewhere hides them |
| Group items by folder | the gear → *Group by folder*, or frame menu → *Folders in this frame* → *Group by folder* |
| Fades, glow, glass, backgrounds, icon tint | *Settings → Effects* |
| Smart frame | a new frame's **…** button, tray icon or frame menu → *New smart frame*, or *Settings → Folder → New frame* |
| Label or note on an icon | right-click it → *Label* / *Add a note…* (turn off in *Settings → Behavior*) |
| Move desktop icons into a frame from Explorer's menu | right-click them on the desktop → *Move to frame* |
| Undo removing a frame | click the notification, or tray icon → *Undo: remove …* (for 10 minutes) |
| Clean up the desktop | tray icon → *Desktop icons* → *Clean up old files…*, or *Settings → Desktop → Clean-up suggestions* |
| Hide / show all frames | double-click an empty spot of the desktop (quick-hide), tray → *Hide all frames*, or a shortcut |
| Frames above all windows | *Peek*: `Ctrl+Alt+Space` (change it in *Settings → Quick-hide & Peek*), or tray → *Peek*; `Esc` ends it |
| Save / restore an arrangement | *Settings → Layouts*, or tray → *Layouts* |
| Desktop icons missing | tray → *Desktop icons* → *Bring back missing desktop icons* (or `F5` on the desktop) |
| Rename a frame | `F2` with nothing selected, or frame menu → *Rename frame…* |
| Remove a frame | the **×** at the right of the title bar, or frame menu → *Remove frame* |
| Open item / folder | double-click (folders open inside the frame) |
| Back | ↑ button, `Backspace`, `Alt+←`, mouse back button |
| Frame options | right-click the frame background or title bar, or the **…** button |
| Zoom | `Ctrl` + mouse wheel over a frame, `Ctrl` `+` / `-`, `Ctrl+0` resets |
| Collapse / expand | double-click the title bar, or the chevron button |
| Move / resize | drag the title bar / any edge or corner (tray → *Lock frames* to prevent) |
| Settings | right-click a frame → *Frame settings…*, or tray icon → *Settings…* |
| Select | click, `Ctrl`/`Shift`+click, drag a rectangle, `Ctrl+A`, arrow keys |
| File operations | `Enter`, `F2`, `Delete` (`Shift+Delete` permanently), `Ctrl+C/X/V`, `Alt+Enter`, `F5` |
| Rename an item | `F2`, or click the selected item's name, wait, click it again (as in Explorer; *Settings → Behavior*) |
| New folder / file | `Ctrl+Shift+N`, or right-click the frame background → *New*: the new item is selected, in view, its name ready to type |

The settings window has a page per topic, in two groups. **Frames** – **Appearance**, **Title bar**, **Tabs**,
**Icons & text**, **Effects** and **Folder** – apply to the frame picked at the top (or to *All frames* at once);
every change shows live (the motion options on the Effects page and the merging options on the Tabs page are for
all frames). For a desktop item frame the **Folder** page shows how many icons it holds (or its folder) and can put
them all back, its filters, and more folders for a folder frame. **DeskFrames** – the options for everything:
**Behavior** (lock, snapping, hover-to-expand, double-click to open a frame's folder, typing in a frame, labels and
notes, Undo, frame notes – pointing shows them, their shortcut – and starting with Windows), **Desktop** (the
right-drag gesture and whether a menu asks what a drawn frame shows, keeping icons out from under frames, *Move to
frame* in Explorer's menu, icon layout backup, where desktop item frames keep their files and whether the Explorer
add-in is working, clean-up suggestions), **Quick-hide & Peek** (with their shortcuts), **Layouts** (saves and
restores arrangements, per-monitor-setup places) and **About** (the version, the project page, the settings file and
**Updates**). Options that need more words have an **ⓘ** after their name: point at it for an explanation.
The notification-area (tray) icon has the most used global options and *Exit*.

> If Stardock Fences is still running, both programs react to right-drags and to double-clicks on the desktop
> (drawing, quick-hide). Turn off one of them (DeskFrames: *Settings → Desktop* and *Quick-hide & Peek*). Don't pull icons
> that sit inside a Stardock fence into a desktop item frame: Fences keeps moving its icons back.

### Sorting rules

A desktop item frame's rules are file name patterns separated by `;` – `*` and `?` are wildcards, case does not
matter – plus `[folders]` for any folder. *Add a group* fills in common sets (documents, images, videos, music,
archives, installers, shortcuts, screenshots, folders). When a new item appears on the desktop (saved,
downloaded, created by an installer), the first frame whose rules match takes it. Items you drag out of a frame
stay on the desktop: rules only act on new items – and on *Sort now*, which files every icon on the desktop
that matches.

- **Exceptions** – a pattern that starts with `!` leaves those items out: `*.pdf; !draft*` takes every PDF except
  the drafts. (In a frame's *Filters*, exceptions alone mean "everything except": *Show only* `!*.tmp`.)
- **Order** – when the rules of several frames match, the frame checked first takes the item. *Rule order →
  Earlier / Later* on the *Folder* page changes the order; frames you never ordered come after, oldest first.
- **Preview** – under the patterns, *On the desktop now* lists the icons they would take right now (and which ones
  another frame's rules get first).

### Several folders, smart frames, filters

A folder frame can show more folders: *Show another folder here too…* in the frame menu, or *Settings → Folder*.
*Stop showing a folder here* in the frame menu (or *Remove* in *Settings → Folder*) takes one out again – nothing
in the folder changes; taking out the first folder makes the next one the frame's folder.
Their items appear side by side, sorted together; a small badge in a color of its own, with the folder's first
letter, shows which folder an item is in (its tooltip says it too). New items and drops go into the first folder.
DeskFrames shows them through a Windows library file it keeps in `libraries\` next to `config.ini`.

Each folder can be turned off and on again (the gear's *Folders*, or frame menu → *Folders in this frame*): it stays
in the frame's list; the last folder that is on stays on. *Remove* takes it out of the list. *Group by folder* puts
each folder's items under a heading with its name and count (headings in the folder's badge color).

*New smart frame* (tray, frame menu, *Settings → Folder → New frame*) makes such a frame ready to use – and a new
frame (drawn on the desktop, or a new tab) becomes one with its **…** button. They are ordinary frames, so you can
change everything afterwards:

| Smart frame | Folders | Shows |
| --- | --- | --- |
| Added this week | Downloads, Desktop | files from the last 7 days, newest first |
| Recent downloads | Downloads | the last 14 days, newest first |
| Large files | Downloads, Documents, Videos, Desktop | files of 100 MB or more, largest first (Details view) |
| Screenshots | Pictures\Screenshots | newest first, as pictures |

*Filters* (*Settings → Folder*) work in every frame, at its top level (a folder you open inside the frame shows
everything): *Show only* (files whose names match; folders stay), *Hide* (files and folders that match;
`[folders]` = every folder), *Hide items not changed for* (1 day … 1 year: not created or changed in that time),
*Hide files smaller than*, *Hide folders*. The frame's tooltip says which filters are on.

### The frame panel and the title

The gear in a frame's title bar (next to **…**) opens a small panel under the button: the frame's **folders**
(folder frames: each folder with a switch and *Remove*, *Group by folder*, *Add a folder…*), its **layout** and
**sort order**, and buttons to the settings window for this frame – *Title and look…* (the *Title bar* page) and
*All settings…*. It closes when you click elsewhere, press `Esc` or click the gear again.

The title is set on *Settings → Title bar*: its text; the icon – the folder's, none, or an emoji or symbol (type
or paste it – `Win + .` opens Windows' emoji panel – drawn in color); the item count (`Downloads · 12`); when the
title bar shows; font, size, bold, italic, UPPERCASE, letter spacing and alignment; colors; a slim, normal or tall
title bar. Tabs of one frame share the title style; each tab keeps its own text and icon.

### Frame notes

A frame can have a note – a few lines of text. A frame with a note shows a small sticky note at the left of its
title bar; on any frame, a note button with a plus appears there while the mouse is over the frame.

- **Reading**: point at the button and the note opens in a card under it, like a sticky note; it goes when the mouse
  leaves the button and the card. (*Settings → Behavior → Frame notes* can turn this off: then a click
  opens it.)
- **Writing**: click the button (or the card, or frame menu → *Add a note to this frame… / Edit the frame's
  note…*). The card takes the keyboard; `Enter` starts a new line and what you type is saved as you go. `Esc`,
  `Ctrl+Enter` or a click elsewhere closes it. Its footer has seven colors (the Windows Sticky Notes colors), a
  **pin** – the note then also shows under the title bar, all the time – and **Delete** (`Ctrl+Z` brings the text
  back while the card is open). An empty note is no note.
- **All notes**: the notes shortcut (`Ctrl+Alt+N` by default, *Settings → Behavior → Frame notes*)
  shows the notes of all frames at once, over your windows (like Peek); press it again, press `Esc` or click
  elsewhere to hide them.
- The note is also on *Settings → Folder → Note*, with its color and the pin.

### Effects

*Settings → Effects* (the motion options are for all frames; the others per frame, or *All frames*):

- **Fade in and out** – frames fade in when they appear (at the start, after quick-hide) and fade out when they
  hide; switching tabs fades the old tab out over the new one. **Smooth roll-up** – rolling a frame up or opening it
  (also the hover peek of a rolled-up frame) slides. **Speed**: fast, normal or slow. Both are on by default.
- **Fade while not used** – a moment after the mouse leaves a frame (and nothing else uses it – a menu, its note,
  its panel, Peek) it fades to *How much stays visible* (10–90 %); pointing at it brings it back.
- **Hover glow** – the frame's edge lights up while the mouse is over it, in the Windows accent color or your own.
- **Background** – *Color* (the Appearance page's color and opacity), *Gradient* (from the frame color to a
  darker shade, or a second color of your own) or *Picture* (any picture Windows can read, cut to fill the frame;
  the opacity applies to it too). **Glass shine** adds a soft shine at the top, a light edge and a fine grain.
- **Icon tint** – every icon in the frame in shades of one color, with a strength.

Windows' blur behind a frame (*Appearance → Blur background*) cannot fade: it is on only while the frame is fully
shown, and comes back when a fade ends.

### Labels, notes, Undo, clean-up

- **Labels and notes** are kept in the settings by the item's path, so they show in every frame that shows the
  item. They follow items that DeskFrames moves or renames; the label of a file that is gone is dropped at the next
  start. *Labels and notes on icons* turns them off (they are kept).
- **Undo** brings back the last removed frame (or tab, or frame with its tabs) for 10 minutes: its place, look,
  settings and icons – a tab goes back into its frame – and the files that were put back on the desktop from its
  own folder go back into the folder. *Offer Undo after removing a frame* turns it off.
- **Clean-up suggestions** look at the files on your desktop (not shortcuts or folders, not icons in frames) a few
  minutes after the start and then every few hours. When 5 or more have not been opened or changed for the time you
  chose, a notification offers to move them into a frame – *Old files* (made when needed) or the one you pick. It
  asks again at most once a week; tray → *Desktop icons* → *Clean up old files…* asks right away.

### Move to frame (Explorer's menu)

With *“Move to frame” in the desktop's right-click menu* on (the default), DeskFrames registers a small menu
add-on – the same `DeskFramesExplorer.dll` – for your user account only (`HKCU\Software\Classes`). Right-click
icons on the desktop and pick a frame under *Move to frame*: a desktop item frame takes them in (into its folder,
or hidden on the desktop), a folder frame gets the files moved into its folder. The menu appears only for items on
the desktop and only while DeskFrames runs. Turning the option off (or uninstalling) removes the registration; a
DeskFrames started with `/config` leaves it alone.

### Quick-hide and Peek

Quick-hide is a switch: all frames disappear (their icons stay hidden), and with *What quick-hide hides → Frames
and desktop icons* the rest of the desktop icons too – for a clean desktop or a screen share. It is not remembered:
DeskFrames always starts with everything shown. Peek is the opposite: the frames come above every window for a
moment, so you can open something without minimizing anything; opening an item ends it. Shortcuts that another
program already uses are reported in the settings.

### Tabs

Every tab is a frame of its own – its folder (or desktop icons), title, view, sorting and zoom stay its own –
but the tabs of one frame share its place, size, roll-up state and look (*Appearance*, *Title bar* and *Effects*
settings: changing them for one tab changes them for all). Only the tab you see has a window; the others
keep their contents loaded, so switching is instant.

- The tabs look like a browser's: a strip under the title bar with a tab per frame (its icon and name), in the title
  bar's color, and the tab you see joined to the frame's contents. The title bar shows the title of the tab you see
  (with its item count and note button). The strip shows and hides with the title bar; a rolled-up frame shows only
  its title bar (the mouse wheel over it still switches tabs).
- A frame dropped onto another one becomes the tab you see, in the other frame's place and with its look. A
  tabbed frame dropped onto another frame brings all its tabs along.
- While you drag a frame over another one, the frame you drag turns see-through, the other one gets a blue
  outline, and a tip says *Drop to add as a tab*. Drop it anywhere else and it is just moved.
- Click a tab to show it. Drag a tab along the strip to move it between the others; drag it away from the strip (or
  out of the frame at a side) and it becomes a frame of its own that follows the mouse – drop it onto another frame
  to make it a tab there. The frame itself moves with its title bar or the free part of the strip.
- **+** after the tabs adds a tab (it asks what to show). The tab under the mouse shows an **×** that removes it
  (it asks first). When the tabs don't fit even at their narrowest, the strip shows the ones around the tab you
  see, and **⌄** at its end lists all of them.
- Drag icons or files onto a tab to put them into that tab; hold them over a tab for a moment and that tab
  opens.
- Removing the tab you see shows the one you saw before it. A frame left with one tab is a plain frame again.
- Desktop icons in tabs you don't see stay hidden from the desktop, like the ones in the tab you see.
- **Settings → Tabs** – *Making tabs* (for all frames): dropping a frame onto another one makes tabs (off: frames
  are only moved), the mouse wheel switches tabs, holding a dragged item over a tab opens it. *Look* (per frame,
  shared by its tabs): **Shape** – *Rounded* (like a browser), *Square* (hard edges) or *Flat* (a line under the tab
  you see); **Width** – *Same for all* or *Fits the name*; an **accent line** on the tab you see (the Windows accent
  color or your own); *Show on the tabs*: icons, **+**, the **×**, lines between tabs. *This frame's tabs*: the
  picked frame's tabs with *Move left* / *Move right* / *Separate*, and *New tab*.

### Where desktop item frames keep their files

*Settings → Desktop → Keep their files* is one switch for all desktop item frames. Changing it asks
first and then converts every desktop item frame: its files move into a folder of its own, or back onto the
desktop – in the order the frame shows them. New installs keep them in the frame's own folder; after an update
from 1.4, frames keep their files on the desktop until you switch (a note says so once).

**In the frame's own folder**

- Every such frame has a folder in `DeskFrames` next to your Desktop folder (`C:\Users\<you>\DeskFrames\<frame
  name>` – on the Desktop's drive, so moves are instant renames). Renaming the frame renames the folder (unless a
  file in it is open). The frame shows that folder, in the order you arrange it.
- An icon dropped into the frame (or drawn around, or sorted in by a rule) is moved there with Explorer's own copy
  engine: progress, name clashes and *Undo* in Explorer work as usual. Rules move new files silently, and wait
  while a file is still being written. Dragging files out onto the desktop is a normal Explorer move.
- **System icons** (This PC, the Recycle Bin, your user folder, Network …) cannot be moved: the frame gets a
  *DeskFrames link* to them instead (a shortcut without the arrow), and the desktop icon is hidden with Windows'
  own *Desktop icon settings* – for good, without any flashing. The Recycle Bin's link shows whether the bin is
  empty or full, as the desktop icon does (in every frame that shows the bin or a shortcut to it). Putting the link back on the desktop (or deleting
  it) shows the icon again. DeskFrames notes what it hid in `hidden-system-icons.txt` first, with the setting's
  old value, so it only ever undoes its own changes. All-users shortcuts that need administrator rights to move
  get a link too.
- Removing such a frame asks whether to put its items back on the desktop (they are laid out where the frame was)
  or to keep them in the folder. Nothing is ever deleted.
- Programs that remember where a file was (recent files lists) look for it on the desktop after it moved.

**On the desktop**

Windows has no supported way for another program to hide one desktop icon. Out of Explorer, DeskFrames can only
*park* the icons that a frame holds just outside the visible desktop (to the right of the last monitor) – and every
refresh of the desktop (F5, Explorer restarting) puts them back for a moment before DeskFrames parks them again.
So DeskFrames puts a small add-in into Explorer (see below) that hides them before Explorer draws them. Explorer
does not store the parked positions, which is what keeps this safe:

- **Nothing can get lost.** If DeskFrames is closed, its frames' icons are put back on the desktop where the
  frames were. If it ever stops unexpectedly, the add-in notices and shows every icon again, the next start shows
  the icons it had hidden (it keeps a list of them), and **F5** on the desktop (or signing out and in) brings every
  icon back anyway.
- **Only its own icons.** DeskFrames only ever moves back the icons it hid itself. Other programs that keep icons
  off-screen the same way – or a second DeskFrames with another settings file – are left alone.
- **No file is ever moved, renamed or changed** to hide it. Files dropped onto such a frame from *other* folders
  are moved or copied to the desktop exactly as if they had been dropped on the desktop.

### The Explorer add-in

`DeskFramesExplorer.dll` travels inside `DeskFrames.exe` and is written to `%LOCALAPPDATA%\DeskFrames\addin`
(a name per build: a copy Explorer has loaded stays locked until Explorer restarts). DeskFrames loads it into the
thread of Explorer's desktop (a Windows message hook) only while a frame keeps its files on the desktop. Inside,
it never paints the icons that frames hold, keeps them parked the moment Explorer puts one back, and keeps them from
being selected or focused (`Ctrl+A`, arrow keys, typing a name – so `Delete` never reaches a hidden file). If
DeskFrames goes away, it lets go of the desktop within two seconds and refreshes it, so every icon comes back.

If it cannot start (another Explorer version, security software), DeskFrames parks icons as before and *Settings
→ Desktop* says so. `[General] ExplorerAddin=0` in `config.ini` turns it off completely;
`ExplorerAddinLog=1` makes it write `%TEMP%\DeskFramesExplorer.log` (what Explorer does with the desktop icons).
On ARM64 Windows it cannot load into Explorer: parking is used there.

## Building

Requirements: Windows 10/11 and Visual Studio 2019 or 2022 with **Desktop development with C++**
(MSVC + Windows 10/11 SDK). No other tools are needed.

```
build.bat            Release build
build.bat debug      Debug build
```

Output:

- `build\bin\DeskFramesExplorer.dll` – the Explorer add-in (built first; `DeskFrames.exe` carries it)
- `build\bin\DeskFrames.exe` – the application
- `build\DeskFramesSetup.exe` – the installer (it embeds `DeskFrames.exe` and doubles as the uninstaller)

The version number lives in `src\common\product.h` (`DF_VERSION_*`); bump it for each release so
*Apps & features* shows the right version.

Tests: `tests\build_tests.bat` (after `build.bat`) builds scripted test drivers (the app sources with a driver
instead of `main.cpp`) in `build\test`; each needs an empty work folder:

- `tabs_test.exe <empty folder>` checks tabs in an isolated configuration without touching the desktop;
  `tabs_test.exe <empty folder> all` also checks manual order and drawing around icons with temporary files on
  the real desktop (back up the icon layout first with `DeskFrames.exe /icons-save <file>`).
- `update_test.exe <empty folder>` checks the updater against a small test server on 127.0.0.1: version and
  JSON parsing, redirects, error answers, checksum / size / version-resource checks, cancelling (run
  `build.bat` first; it serves the built setup). `online` also asks the real GitHub API; `ui` saves pictures of
  *Settings → About* in each update state. No setup is ever started.
- `features_test.exe <empty folder>` checks quick-hide, Peek, shortcuts, sorting rules, saved layouts, frame
  places per monitor setup, the crash marker, double-click to open a frame's folder, frames with folders of
  their own (with test files), frames following files deleted / moved / renamed by other programs (also with their
  change notifications lost), click to rename, names with letters the label font lacks and new items named (*New*,
  `Ctrl+Shift+N`), in an isolated configuration (Peek dims the screen for a moment); `changes` runs only the
  folder-change and click-to-rename tests, `names` only the last two; `desktop` also
  hides the real desktop icons for a moment, sorts test files on the real desktop, takes test files (and This PC,
  put back afterwards) into a frame's folder and back, and converts a frame both ways; `windows` opens real
  Explorer windows; `addin` puts the Explorer add-in into the real Explorer (a test icon held through F5 and
  `Ctrl+A`, and a second DeskFrames ended by force).
- `addin_probe.exe <empty folder> [log|hold|baseline]` – the Explorer add-in on its own: `log` records what
  Explorer does with the desktop icons, `hold` checks that a held test icon is never painted, selected or focused,
  `baseline` measures how long an icon parked from outside shows on F5.

## Command line (DeskFrames.exe)

| Switch | Effect |
| --- | --- |
| *(none)* | start; if already running, show the frames |
| `/exit` | ask a running instance to save and exit |
| `/settings` | open the settings window (starting DeskFrames again while it runs does the same) |
| `/config <file>` | use another settings file (testing, portable use); such an instance runs separately from the normal one, and `/exit` or `/settings` with the same `/config` address it. It keeps its frames' folders in `DeskFrames` and its copy of the Explorer add-in in `addin` next to that file |
| `/icons-save <file>` | save the desktop icon positions to a file, then exit |
| `/icons-restore <file>` | move the desktop icons back to the positions in a file, then exit |
| `/log` | write diagnostics to `%TEMP%\DeskFrames.log` |

## Files

- Settings: `%LOCALAPPDATA%\DeskFrames\config.ini` (UTF-8, human-readable; written atomically). A desktop
  item frame has `Kind=desktop` and `Store=folder` (its own folder: `Folder=<the folder>`, `Item=<name in the
  folder>` lines in its manual order, and `Link=<link file>|<what it stands for>` per DeskFrames link) or
  `Store=desktop` (one `Item=<full path or ::{CLSID}>` line per icon it holds, in their manual order;
  `SortBy=manual`; a config without `Store=` is from before 1.5 and means `desktop`). The tabs of a frame share a
  `Group=<id>`, with `Tab=<position>` and `ActiveTab=1` on the tab that is shown.
  A desktop item frame's sorting rules are `Rules=*.pdf; Invoice*`.
  `[General]` also keeps the update state: `CheckForUpdates`, `LastUpdateCheck` (seconds since 1970),
  `UpdateNotified` (newest version announced) and `LastVersion` (shows *DeskFrames was updated* once); and
  `QuickHide`, `QuickHideScope` (`frames` or `all`), `QuickHideHotkey`, `PeekHotkey` (e.g. `Ctrl+Alt+Space`, empty = none),
  `MonitorLayouts`, `MonitorSetup`, `OpenOnDoubleClick`, `DesktopStore` (`folder` or `desktop`: where desktop item
  frames keep their files), `StoreTipShown`, `TypeInFrames` (`jump` or `filter`), `LabelsAndNotes`, `UndoRemove`,
  `CleanupSuggestions`, `CleanupDays`, `CleanupFrame`, `CleanupNotified`, `MoveToMenu`, `AnimateFade`, `AnimateRoll`,
  `AnimationSpeed` (`fast`, `normal`, `slow`), `NoteOnHover`, `NotesHotkey` (e.g. `Ctrl+Alt+N`, empty = none), `DrawToCreate`,
  `DrawMenu` (a drawn frame asks with a menu), `MergeTabs`, `WheelSwitchesTabs`, `DragOpensTab`, and – only when set –
  `ExplorerAddin=0` and `ExplorerAddinLog=1`. A frame's more folders are `AlsoFolder=` lines, its filters
  `ShowOnly=`, `Hide=`, `HideOlderThan=<days>`, `MinSize=<MB>`, `FilesOnly=1`, its rule order `RuleOrder=<n>`,
  folder sizes `FolderSizes=1`, folders turned off `FolderOff=` lines, `GroupByFolder=1`. Title options: `TitleIcon=`
  (`-` = none, or the emoji), `TitleCount=1`, `TitleItalic=1`, `TitleUpper=1`, `TitleSpacing=1|2`, `TitleBar=0|2`
  (slim / tall); the frame's note `Note=` (one line: `\n` for a line break, `\\` for a backslash), `NoteColor=1..6`,
  `NotePinned=1`. Effects: `FadeWhenIdle=1`, `IdleOpacity=<10-90>`, `Glow=1`, `GlowColor=#RRGGBB` (none = the Windows
  accent color), `Glass=1`, `Background=gradient|picture`, `GradientColor=#RRGGBB` (none = a darker shade),
  `Picture=<file>`, `IconTint=1`, `TintColor=#RRGGBB`, `TintStrength=<10-100>`. Tabs: `TabShape=square|flat`,
  `TabWidth=fit`, `TabAccent=1`, `TabAccentColor=#RRGGBB` (none = the Windows accent color), `TabIcons=0`, `TabAdd=0`,
  `TabClose=0`, `TabLines=0`.
  `[Labels]` has one `Item=<color 0-7>|<path>|<note>` line per labeled item.
- Same folder: `layouts\` (saved layouts: `<name>.layout.ini` + `<name>.icons.txt`, and
  `monitors-<id>.ini` with the frame places per monitor setup), `parked-icons.txt` (the desktop icons DeskFrames
  has hidden), `hidden-system-icons.txt` (system icons hidden for DeskFrames links, with the setting's old values),
  `addin\` (the Explorer add-in), `libraries\` (the library files of frames with several folders) and
  `running.marker` (exists while DeskFrames runs; left behind = it did not end normally).
- Frames' own folders: `DeskFrames\<frame name>` next to your Desktop folder (`%USERPROFILE%\DeskFrames` if the
  Desktop is the root of a drive).
- Desktop icon layouts (same folder): `desktop-icons.txt` (*Save* in settings) and
  `desktop-icons-before-deskframes.txt` (written once, before DeskFrames moves an icon for the first time)
- Downloaded updates: `%TEMP%\DeskFrames-update` (cleared at the next start and by the uninstaller).
- Registry (current user only): `Software\DeskFrames`, the *Apps & features* entry, and the
  `Run` value when *Start with Windows* is on; Windows' own `HideDesktopIcons` values for system icons that
  DeskFrames links stand for (put back as they were when the links are gone, and by the uninstaller); the *Move to
  frame* menu add-on (`Software\Classes\CLSID\{6B1E7C2A-3F4D-4E8B-9A51-2D7C0F3E8B41}`,
  `Software\Classes\AllFilesystemObjects\shellex\ContextMenuHandlers\DeskFrames`, removed by the uninstaller).
- Diagnostics (`/log`, `ExplorerAddinLog=1`): `%TEMP%\DeskFrames.log`, `%TEMP%\DeskFramesExplorer.log`.

## Source layout

```
build.bat                 build script (finds MSVC via vswhere)
res\app.ico               icon (generated by tools\make_icon.ps1)
src\common\product.h      product name, version, registry keys - shared by app and setup
src\common\addin_protocol.h  messages and shared memory between DeskFrames and its Explorer add-in
src\common\movemenu.h    the "Move to frame" menu add-on: its CLSID and message (app, add-in and setup)
src\addin\addin.cpp       the Explorer add-in (DeskFramesExplorer.dll): hides held desktop icons from inside Explorer
src\addin\menu.cpp        ... and the "Move to frame" menu in Explorer (IShellExtInit + IContextMenu)
src\app\                  the application
  main.cpp                entry point, single instance, command line
  app.*                   controller: tray icon, frames, tab groups, fonts, z-order, desktop gesture,
                          icon pushing
  frame.*                 a frame window: layout, rendering, input, navigation, shell menus, rename;
                          desktop item frames (the desktop namespace filtered to the frame's items,
                          manual order); the tab strip of a tabbed frame
  canvas.*                software compositor (premultiplied ARGB, anti-aliased shapes, text masks)
  shell.*                 IShellFolder enumeration, icons/thumbnails, link resolution, drag data parsing
  worker.*, jobs.*        background COM threads for enumeration, icons, info tips
  dragdrop.*              OLE drop target (delegates to the shell; desktop item frames take desktop icons
                          in themselves, at the drop position; drops on tab headers) and drop source
  desktop.*               desktop window discovery, low-level mouse hook, rubber-band overlay
  config.*                settings model and INI persistence
  desktopicons.*          desktop icon positions: park icons held by frames, push icons out from under
                          frames, put icons back, save / restore the layout
  explorer_addin.*        puts the Explorer add-in into the desktop's thread, gives it the held icons
  fileops.*               frames' own folders (names, the DeskFrames folder), moves with the shell's copy
                          engine, DeskFrames links, Windows' "hide this desktop icon" setting
  settings_window.*       the settings window (sidebar pages, cards, live preview)
  ui.*                    its custom controls: toggles, gradient sliders, segmented buttons,
                          swatches, choice cards, buttons, flat combo boxes
  updater.*               update check and download (WinHTTP, GitHub releases API, SHA-256 and
                          version checks, starts the setup with /update)
  rules.*                 sorting rules of desktop item frames (patterns, exceptions, groups, desktop files)
  foldersize.*            folder sizes for the Details view (a background thread of its own)
  folderwatch.*           the frames' folders checked every two seconds (their last-write times, a thread of its
                          own) - for when Windows' change notifications fail
  emoji.*                 emoji and symbols for titles, drawn in color with DirectWrite
  note_card.*             a frame's note in a card like a sticky note (read on hover, written after a click)
  picture.*               pictures as frame backgrounds (read with WIC, cut to fill)
  move_menu.*             registers the "Move to frame" menu add-on for the current user
  layouts.*               saved layouts and frame places per monitor setup
  hotkeys.*               global shortcuts (Peek, quick-hide, notes): parsing and the choices in settings
src\setup\                installer / uninstaller / updater wizard (single exe)
tests\                    scripted test drivers (tabs, manual order, drawing around icons; updater;
                          quick-hide, Peek, rules, layouts, crash marker, own folders, conversion;
                          the Explorer add-in) and their build script
tools\release.ps1         publishes a GitHub release with the setup attached
```
