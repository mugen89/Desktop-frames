# DeskFrames – possible upgrades (after 1.5.0)

A long list of what could come next, to review and pick from. Rounds 9-13 built the ones marked *done*. Every item has an ID: put an `x` in the *Pick*
column, or reply with the IDs you want (for example "A2, B1, G1").

- **Effort:** **S** about an evening · **M** about one round · **L** several rounds
- **Value:** ★ nice to have · ★★ useful every day · ★★★ makes a big difference
- **Fences:** ✓ = Stardock Fences has it (catching up); empty = DeskFrames would go beyond it

What is already built is in `SESSION_LOG.md` (per round) and `improvements.md`. The detailed plan for code signing
and winget is in `possible-features.md` (the older list; everything still open there is repeated here).

## Where DeskFrames is (1.5.0)

- Folder frames (Fences' *Folder Portals*): browse inside, special folders open in Explorer, double-click an empty
  spot to open the folder.
- Desktop item frames: drag icons in and out, draw around icons, manual order, sorting rules; files kept in a folder
  of the frame's own **or** on the desktop, hidden there from inside Explorer by the add-in (no flashing).
- Tabs, roll-up with hover peek, quick-hide, Peek, saved layouts, frame places per monitor setup.
- Appearance options and zoom; keeping icons out from under frames; crash-safe hiding.
- Settings window, installer, uninstaller, updates from GitHub.

The biggest gaps to Fences 6: icon tint, colors from the wallpaper, desktop pages.

## Suggested next rounds

Three ways to spend the next round (each about one round of work); bigger bets after that.

1. **Trust and polish** (recommended): A1 test the uninstaller · A2 icons put back keep their place · A4 choose per
   frame where files are kept · C4 undo removing a frame · I1 settings backups · H1 choose a license (opens the way
   to H2 code signing and H3 winget).
2. **The Fences 6 look:** B1 icon tint · B2 colors from the wallpaper · B3 roll-up options · F1 style presets.
3. **Find things fast:** G1 search all frames · C1 type to filter · D3 quick preview · D2 breadcrumb title and Forward.

Later: B4 desktop pages, K1 workspaces, H2 + H3 code signing and winget (mostly waiting for a certificate).

## A. Finishing 1.5.0 (frames' own folders and the Explorer add-in)

| Pick | ID | Upgrade | What it brings | Effort | Value | Fences |
| --- | --- | --- | --- | --- | --- | --- |
| | A1 | Test the uninstaller's new step | Run it once on a spare Windows account or a virtual machine: files back on the desktop, folders removed, This PC shown again. It was built but never run. | S | ★★★ | |
| | A2 | Icons put back keep their place | The round 8 experiment showed that `SelectAndPositionItems` works from inside Explorer. Through the add-in, icons dragged out of a frame or put back at exit would be placed by Explorer itself, so they should keep their spot after F5 and restarts (to be confirmed). Today such positions are lost at the next refresh. | M | ★★★ | |
| | A3 | Icons out from under frames, through the add-in | The same in-process placement for icons pushed out from under frames: positions that stay, no tug of war with Explorer. | S (after A2) | ★★ | |
| | A4 | Where files are kept – per frame | The config already stores it per frame; the settings would offer it per frame (an *Inbox* in its own folder, *Shortcuts* on the desktop). | S | ★★ | |
| | A5 | A log of file moves | Every move into or out of a frame noted (what, from where, to where); *Undo last move* in the tray. | S–M | ★★ | |
| | A6 | Drop on the desktop at the right spot | Check that files dragged from an own-folder frame land where they are dropped (that move is Explorer's own); place them if not. | S | ★★ | |
| | A7 | Fences side by side | Test the add-in on the work PC with Stardock Fences running; a notice if they get in each other's way. | S | ★★ | |
| | A8 | Explorer restarts | Test that the add-in attaches again after Explorer restarts (the code is there, not tried), and harden it. | S | ★★ | |
| | A9 | Renames by any program | Watch own folders directly, so a rename by a program that does not tell Windows keeps the item's place (today it moves to the end). | S | ★ | |
| | A10 | All-users shortcuts | Try moving them with the administrator prompt; an option to always use a link instead. | S | ★ | |
| | A11 | Add-in status in the settings, live | Attached / not available / turned off as it changes, the reason, and a *Try again* button. | S | ★ | |
| | A12 | Choose where the frames' folders are | Another drive, or a place outside OneDrive (today: next to the Desktop folder). | S | ★ | |
| | A13 | Copy into a frame with Ctrl | `Ctrl`+drag from the desktop copies the file into the frame's folder instead of moving it. | S | ★ | |
| done (round 12) | A14 | Live Recycle Bin link | The Recycle Bin's link in a frame shows empty / full as it changes. | S | ★ | |
| | A15 | Add-in on ARM64 | An ARM64 build of the add-in (together with J5, the ARM64 build of DeskFrames) for Windows on ARM laptops; parking is used there today. | S–M | ★ | |

## B. Catching up with Stardock Fences

| Pick | ID | Upgrade | What it brings | Effort | Value | Fences |
| --- | --- | --- | --- | --- | --- | --- |
| done (round 11) | B1 | Icon tint | Recolor the icons of one frame, or of all frames, in a single color for a calm, uniform look (a Fences 6 headline feature). | M | ★★ | ✓ |
| | B2 | Colors from the wallpaper | An eyedropper in the color picker, and an *automatic* color that follows the wallpaper behind the frame. | S–M | ★★ | ✓ |
| | B3 | Roll-up options | A single click on a rolled-up title opens it (Fences 6.20; today: hover or the chevron), roll up again when the mouse leaves, roll up all frames at once, per frame. | S | ★★ | ✓ |
| | B4 | Desktop pages | Several pages of frames: pull at the desktop's edge or press a hotkey to slide to the next page; each page has its own frames and icons. | L | ★★ | ✓ |
| | B5 | Rules by age, size and date | "Older than 30 days → Archive", "bigger than 1 GB → Large files", "made today → Today". | S–M | ★★ | ✓ |
| | B6 | The Desktop folder moves | Notice when the Desktop folder is redirected while DeskFrames runs (OneDrive backup turned on) and follow it (Fences 6.20). | S | ★★ | ✓ |
| | B7 | Import from Stardock Fences | Read existing fences – names, places, contents, portals – so switching takes one click (useful on the work PC). Fences' data files need research first. | M–L | ★★ | |
| | B8 | Quick-hide leaves chosen frames out | Some frames stay visible when everything else hides. | S | ★ | ✓ |
| | B9 | Templates for companies | A default layout shipped with the setup and applied on the first start; settings that can be locked through the registry. | M | ★ | ✓ |

## C. Desktop item frames

| Pick | ID | Upgrade | What it brings | Effort | Value | Fences |
| --- | --- | --- | --- | --- | --- | --- |
| done (round 9) | C1 | Type to filter | Start typing while a frame has the focus: only the matching icons stay. | S | ★★ | |
| done (round 9) | C2 | Smart frames | Frames that show a live list: *Added this week*, *Large files*, *Screenshots*, *Recent downloads*. | M | ★★ | |
| done (round 9) | C3 | Clean-up suggestions | "12 files untouched for 60 days – move them to Archive?" (builds on B5). | M | ★★ | |
| done (round 9) | C4 | Undo removing a frame | *Frame removed – Undo* for a few seconds; for a frame with its own folder, the files come back too. | S–M | ★★ | |
| done (round 9) | C5 | Rule preview | While you type a rule, see how many desktop items it would take. | S | ★ | |
| done (round 9) | C6 | Rule order and exceptions | Put frames' rules in order by dragging; "except `*.tmp`". | S | ★ | |
| done (round 9) | C7 | Labels and notes | A colored dot or a short note on an icon, kept in the settings. | S | ★ | |
| done (round 9) | C8 | Move to a frame from the desktop's menu | Right-click a desktop icon → *Move to frame ▸ Work* (a small shell extension). | M | ★★ | |

## D. Folder frames

| Pick | ID | Upgrade | What it brings | Effort | Value | Fences |
| --- | --- | --- | --- | --- | --- | --- |
| done (round 9) | D1 | Several folders in one frame | E.g. Downloads + Desktop\Inbox merged, with a small badge showing where each item lives. | M | ★★ | |
| | D2 | Breadcrumb title and Forward | Click a parent folder in the title to jump there; `Alt+→` goes forward again. | S | ★★ | |
| | D3 | Quick preview | `Space` shows a large preview of the selected file (Windows preview handlers), like QuickLook. | M | ★★ | |
| done (round 9) | D4 | Filters | Show only `*.pdf`, hide `*.tmp`, hide items older than N days. | S | ★ | |
| | D5 | Pinned items | Chosen items stay at the top whatever the sort order. | S | ★ | |
| | D6 | Ready-made places | Frames for This PC, the Recycle Bin, OneDrive, Quick access and libraries in one click. | S | ★ | |
| | D7 | Group by | Headers by type or date inside a frame, like Explorer's *Group by*. | M | ★ | |
| | D8 | Choose the Details columns | Add or remove columns (size, date created, tags …) and resize them. | S | ★ | |
| | D9 | Cloud status | OneDrive / Dropbox sync overlays and *online only* markers on items. | S | ★ | |
| done (round 9) | D10 | Folder sizes | Sizes of subfolders in the Details view, worked out in the background. | S | ★ | |

## E. Tabs

| Pick | ID | Upgrade | What it brings | Effort | Value | Fences |
| --- | --- | --- | --- | --- | --- | --- |
| done (round 13) | E1 | Tab styles | Flat, segmented, rounded or menu-only tab bars (round 12: browser-like tabs in a strip under the title bar; round 13: rounded / square / flat, width, accent line, parts on or off). | S | ★ | ✓ |
| | E2 | Color per tab | Each tab has its own accent color. | S | ★ | |
| | E3 | Drop at a position | A frame dropped onto the tab strip lands where it is dropped, not as the last tab. | S | ★ | |
| done (round 12) | E4 | Overflow menu | A ⌄ menu lists every tab when they no longer fit in the strip. | S | ★ | |
| done (round 12) | E5 | Close button on tabs | A small × on the tab under the mouse. | S | ★ | |

## F. Look & feel

| Pick | ID | Upgrade | What it brings | Effort | Value | Fences |
| --- | --- | --- | --- | --- | --- | --- |
| | F1 | Style presets | Save a look (color, opacity, fonts, title bar) and give it to other frames in one click. | S | ★★ | |
| part (round 11) | F2 | Materials and animation | Windows 11 Mica / Acrylic, smooth roll-up and expand, fade in and out, a soft shadow. Round 11: fades, smooth roll-up, a glass shine and a hover glow; Mica / Acrylic and the shadow are still open. | M | ★★ | |
| | F3 | Follow the Windows theme | Light / dark automatically, optionally in the Windows accent color. | S | ★ | |
| done (round 10) | F4 | Frame icons | An emoji or a picture in the title bar instead of the folder icon. | S | ★ | |
| done (round 11) | F5 | Background image | A picture or a gradient as a frame's background. | S | ★ | |
| | F6 | Label plate | A soft plate behind icon labels, for very busy wallpapers. | S | ★ | |
| done (round 10) | F7 | Item count in the title | "Downloads · 12", optionally. | S | ★ | |
| done (round 11) | F8 | Fade while not used | Frames become more see-through while the mouse is away from them. | S | ★ | |

## G. Everyday use

| Pick | ID | Upgrade | What it brings | Effort | Value | Fences |
| --- | --- | --- | --- | --- | --- | --- |
| | G1 | Search all frames | One search box (on a hotkey) across the items of every frame; `Enter` opens the result. | M | ★★★ | |
| | G2 | Explorer integration | Right-click a folder → *Show on the desktop in a frame*; *Send to → DeskFrames*. | S–M | ★★ | |
| | G3 | Presentation mode | Hide all frames while presenting or sharing the screen – by hand, or by itself for full-screen programs. | S | ★★ | |
| | G4 | Keep one frame above windows | Pin a single frame above the open windows, like a sticky panel. | S | ★ | |
| | G5 | Lock one frame | Lock the place and size of a single frame instead of all of them. | S | ★ | |
| | G6 | Arrange frames | Align, tile or spread frames evenly; size a frame to fit its contents. | S | ★ | |
| | G7 | Keyboard between frames | A shortcut moves the keyboard focus from frame to frame. | S | ★ | |
| | G8 | More shortcuts | New frame, open the settings, *Sort now*, show one particular frame. | S | ★ | |
| | G9 | Command line | `DeskFrames.exe /new-frame "D:\Projects"`, `/hide`, `/show`, `/layout <name>` for scripts and shortcuts. | S | ★ | |

## H. Updates and distribution

| Pick | ID | Upgrade | What it brings | Effort | Value | Fences |
| --- | --- | --- | --- | --- | --- | --- |
| | H1 | Choose a license | MIT is the usual choice. The repository has none yet ("all rights reserved"), and the free or cheap open-source signing offers need one. | S | ★★ | |
| | H2 | Code signing | No *unknown publisher* warning in the long run; the updater can also require the signature (plan in `possible-features.md`). Mostly waiting for the certificate. | M | ★★★ | |
| | H3 | winget (and Scoop) | `winget install mugen89.DeskFrames`; the release script keeps it up to date. | S | ★★ | |
| | H4 | CI builds | GitHub Actions build every push, run the safe tests and attach the setup to releases. | M | ★★ | |
| | H5 | Portable edition | A zip with `DeskFrames.exe` that keeps its settings next to it. | S | ★ | |
| | H6 | Install updates on exit | Download in the background, install the next time DeskFrames closes. | S | ★ | |
| | H7 | Beta channel | Optional pre-releases for testers (the work PC could test them). | S | ★ | |
| | H8 | *What's new* after an update | The release notes shown once after updating, not only in *About*. | S | ★ | |

## I. Reliability and maintenance

| Pick | ID | Upgrade | What it brings | Effort | Value | Fences |
| --- | --- | --- | --- | --- | --- | --- |
| | I1 | Settings backups, export and import | The last few `config.ini` versions kept, a backup before each update, a layout to take to another PC. | S | ★★ | |
| | I2 | Stronger tests | Peek's test survives another program holding the foreground; restore round 3's drop-target checks; `build.bat test`; setup tests in a separate Windows account. | S | ★★ | |
| | I3 | Watchdog without the add-in | A tiny helper that shows parked icons again if DeskFrames is ended by force while the add-in is not in use (the add-in does this itself). | S | ★ | |
| | I4 | Diagnostics button | *Copy diagnostics* in *About*: version, Windows build, add-in status, the last log lines – for bug reports. | S | ★ | |
| | I5 | Split the frame code | `frame.cpp` is about 3,500 lines: layout, painting, input and shell parts in files of their own make changes safer. | M | ★ | |
| | I6 | Big folders | Apply changes item by item and lay out only the visible rows, for folders with thousands of items. | M | ★ | |
| | I7 | Static checks | The compiler's code analysis and the address sanitizer in the CI runs. | S | ★ | |
| | I8 | GPU rendering | Direct2D / DirectComposition for smoother scrolling and animation on 4K screens. | L | ★ | |

## J. Windows, monitors and accessibility

| Pick | ID | Upgrade | What it brings | Effort | Value | Fences |
| --- | --- | --- | --- | --- | --- | --- |
| | J1 | Windows 11 pass | A full test on Windows 11 24H2: desktop icons, the add-in, menus, materials, the setup. | S | ★★ | |
| | J2 | Mixed DPI polish | Test and tune on monitors with different scaling (so far only 96 DPI was tested). | S–M | ★★ | |
| | J3 | Monitor changes | Remember a frame's monitor and keep it there, scaled, when the layout changes or a monitor is unplugged. | M | ★★ | ✓ |
| | J4 | Translations | All text in string tables, Bulgarian first. | M | ★★ | |
| | J5 | ARM64 build | A native build for Windows on ARM; the updater picks the matching setup. | S–M | ★ | ✓ |
| | J6 | Virtual desktops | Different frames on different Windows virtual desktops. | M | ★ | |
| | J7 | Accessibility | Screen reader support (UI Automation), high contrast, keyboard navigation everywhere. | M | ★ | |
| | J8 | Touch and pen | Bigger touch targets, long-press menus, flick scrolling. | M | ★ | |

## K. Bigger directions

| Pick | ID | Upgrade | What it brings | Effort | Value | Fences |
| --- | --- | --- | --- | --- | --- | --- |
| | K1 | Workspaces | Named sets of frames and icon layouts per activity (work, gaming, a project), switched from the tray or a hotkey, optionally per virtual desktop. Builds on layouts. | L | ★★ | |
| | K2 | A self-organizing desktop | Rules, smart frames and clean-up suggestions together (B5, C2, C3), later with offline file classification. | L | ★★ | |
| | K3 | Layouts that follow you | Settings in a synced folder (OneDrive), frames mapped to each PC's monitors – one setup for the home and the work PC. | M | ★★ | |
| | K4 | Desktop widgets | Frames that show more than files: notes, a calendar and clock, system stats, web content (WebView2). | L | ★ | |
| | K5 | DeskFrames for teams | Templates, policy settings, an MSI package and deployment notes for IT departments. | M–L | ★ | |

## Known limits in 1.5.0 (for reference)

- Icons put back on the desktop lose their place at the next refresh (A2).
- A rename by a program that does not tell Windows moves the item to the end of its frame (A9).
- Not tried yet: the uninstaller's new step (A1), the add-in with Fences (A7) and after an Explorer restart (A8),
  Windows 11 (J1) and mixed DPI (J2).

## Sources

- [BetaNews – Fences 6.20: Rollup click-to-open, desktop folder changes](https://betanews.com/2025/12/11/stardock-releases-fences-6-20-with-new-rollup-options-and-desktop-fixes/)
- [WinCustomize – Releasing Fences 6.20](https://www.wincustomize.com/article/539869/)
- [Stardock – Fences version history](https://www.stardock.com/products/fences/history)
- [Neowin – Fences 6 with tabs, dynamic coloring and more](https://www.neowin.net/news/stardock-releases-fences-6-with-tab-support-dynamic-coloring-and-more/)
- [AlternativeTo – Fences 6: tabs and enterprise deployment tools](https://alternativeto.net/news/2025/5/fences-6-adds-tabbed-desktop-organization-and-enterprise-deployment-tools)
- [AlternativeTo – Fences alternatives for Windows](https://alternativeto.net/software/fences/?platform=windows) (Portals, PecoFence, Nimi Places …)
