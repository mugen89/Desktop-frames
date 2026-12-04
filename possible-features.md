# DeskFrames – possible features

> The current list to pick from is [possible-upgrades.md](possible-upgrades.md) (after 1.5.0, with IDs). This file
> keeps the detailed [code signing and winget plan](#code-signing-and-winget--in-detail) and the older sources.

A menu of upgrades we can build, grouped by area. Each one says what it brings and roughly what it costs.

- **Effort:** **S** about an evening · **M** about one round · **L** several rounds
- **Fences:** ✓ = Stardock Fences has it (catching up). Empty = DeskFrames would go beyond it.

What has been built so far is in `SESSION_LOG.md`.

## Where DeskFrames is today (1.5.0)

DeskFrames already covers the core of Fences:

- folder frames (Fences' *Folder Portals*); double-click an empty spot to open the folder in Explorer;
- desktop item frames: draw around icons to keep them, arrange them by hand, **sorting rules**; their files in a
  **folder of their own** or on the desktop, hidden there **from inside Explorer** (no flashing icons);
- tabs, and roll-up with a hover peek;
- **quick-hide** and **Peek**;
- **saved layouts**, and frame places per monitor setup;
- appearance options and zoom;
- keeping icons out from under frames; **crash-safe** icon hiding;
- a settings window, an installer, an uninstaller, and updates from GitHub.

The biggest gaps to Fences now are desktop pages, icon tinting and colors taken from the wallpaper.

## Done in 1.5.0 (round 8)

1. **Flash-free desktop item frames, two ways and a switch** (*Settings → Desktop & behavior → Keep their files*):
   - *In the frame's own folder* – dropped icons move into `<parent of Desktop>\DeskFrames\<frame name>`; system
     icons (This PC, the Recycle Bin …) get a DeskFrames link and are hidden with Windows' own setting; removing a
     frame asks whether to put its files back. (This is also section 2's *Frame ↔ folder*, in a different form.)
   - *On the desktop* – an **Explorer add-in** hides held icons from inside Explorer: never painted, parked again
     at once, never selected or focused; parking is the fallback; `ExplorerAddin=0` turns it off.
   - Converting frames both ways, the upgrade default (1.4 configs keep the desktop), the uninstaller puts files back.
2. **Double-click an empty spot inside a frame** opens its folder in Explorer (option, on by default).

## Done in 1.4.0 (round 6)

1. **Quick-hide** – double-click an empty spot of the desktop (or the tray, or a shortcut) hides all frames and,
   as an option, the other desktop icons.
2. **Sorting rules** – name patterns and groups per desktop item frame; new desktop items are filed by
   themselves, *Sort now* files the ones already there. (Rules by age are still open: see section 2.)
3. **Crash safety** – a running marker, a list of the icons DeskFrames hid (only those ever come back – other
   programs' hidden icons are left alone), recovery at the next start, and *Bring back missing desktop icons*.
4. **Layouts** – named layouts (frames, contents, icon positions) in *Settings → Layouts* and the tray; frame
   places remembered per monitor setup.
5. **Peek** – a shortcut (default `Ctrl+Alt+Space`) brings all frames above the windows on a dimmed screen.

## Top picks for the next rounds

1. **Code signing + winget** (M) – no SmartScreen warning for the setup, and `winget install DeskFrames`.
   Planned in detail below: [Code signing and winget](#code-signing-and-winget--in-detail).
2. **Icon tint and wallpaper colors** (M, ✓) – the most visible part of Fences 6 that DeskFrames lacks.
3. **Desktop pages** (L, ✓) – several pages of frames on one desktop.
4. **Import from Stardock Fences** (M–L) – makes switching painless for Fences users.
5. **Type to filter / search all frames** (S–M) – find an item in any frame by typing.

## 1. Catching up with Stardock Fences

| Feature | What it brings | Effort | Fences |
| --- | --- | --- | --- |
| ~~Quick-hide~~ – **done in 1.4.0** | Double-click an empty spot of the desktop to hide or show all frames and the icons they hold; option to hide the other desktop icons too; tray and shortcut. Still open: leaving single frames out. | S | ✓ |
| ~~Sorting rules~~ – **done in 1.4.0** | Name patterns and groups per frame; new desktop items are filed as they appear; *Sort now* tidies existing ones. Still open: rules by age ("older than 30 days → Archive"). | M | ✓ |
| ~~Layout snapshots~~ – **done in 1.4.0** | Named layouts (frames, their items, desktop icon positions) and frame places per monitor setup. | M | ✓ |
| ~~Peek~~ – **done in 1.4.0** | A configurable shortcut lifts every frame above the open windows on a dimmed screen until you click elsewhere or press it again. (Fences uses Win+Space; DeskFrames does not, because Windows uses it to switch the keyboard layout.) | M | ✓ |
| Desktop pages | Several pages of frames: pull the desktop's edge or press a hotkey to slide to the next page. Each page has its own frames and icons. | L | ✓ |
| Icon tint | Recolor the icons of one frame, or all frames, in a single color for a calm, uniform look. | M | ✓ |
| Color from the wallpaper | An eyedropper in the color picker, and an *automatic* color that follows the wallpaper behind the frame. | S–M | ✓ |
| More roll-up options | Roll up again when the mouse leaves, roll up all frames at once, choose this per frame. | S | ✓ |
| Templates for companies | A default layout shipped with the setup and applied on first start; settings that can be locked through the registry. | M | ✓ |
| ARM64 build | A native build for Windows on ARM laptops: a second setup on each release, and the updater picks the matching one. | S–M | ✓ |
| Import from Stardock Fences | Read existing fences (names, positions, contents, portals) so switching takes one click. Fences' data files need research first. | M–L | |

## 2. Desktop item frames

| Feature | What it brings | Effort | Fences |
| --- | --- | --- | --- |
| Type to filter | Start typing while a frame has focus to show only the matching icons. | S | |
| Smart frames | Frames that show a live list: *Added this week*, *Large files*, *Screenshots*, *Recent downloads*. | M | |
| ~~Frame ↔ folder~~ – **done in 1.5.0** as *Keep their files → In the frame's own folder* (folders in `…\DeskFrames`, not on the desktop). | S–M | |
| Labels and notes | A colored dot or a short note on an icon, kept in the settings. | S | |
| Undo | *Frame removed – Undo* for a few seconds, and undo for icons moved between frames. | S–M | |
| Positions that survive restarts | On PCs without Stardock Fences, test whether Explorer keeps icon positions set by another program. If it does, icons put back on the desktop keep their spot after a restart. | S | |

## 3. Folder frames

| Feature | What it brings | Effort | Fences |
| --- | --- | --- | --- |
| Several folders in one frame | E.g. Downloads + Desktop\Inbox merged, with a small badge showing where each item lives. | M | |
| Filters | Show only `*.pdf`, hide `*.tmp`, hide items older than N days. | S | |
| Breadcrumb title and Forward | Click a parent folder in the title to jump there; `Alt+→` goes forward again. | S | |
| Quick preview | `Space` shows a large preview of the selected file (Windows preview handlers), like QuickLook. | M | |
| Pinned items | Keep chosen items at the top whatever the sort order. | S | |
| Special places | Ready-made frames for This PC, Recycle Bin, OneDrive, Quick access and libraries. | S | |

## 4. Tabs

| Feature | What it brings | Effort | Fences |
| --- | --- | --- | --- |
| Tab styles | Flat, segmented, rounded or menu-only tab bars (DeskFrames has one style). | S | ✓ |
| Color per tab | Each tab can have its own accent color. | S | |
| Drop at a position | A frame dropped onto the tab strip lands where it is dropped instead of becoming the last tab. | S | |
| Overflow menu | A ⌄ menu that lists every tab when they no longer fit in the title bar. | S | |

## 5. Look & feel

| Feature | What it brings | Effort | Fences |
| --- | --- | --- | --- |
| Style presets | Save a look (color, opacity, fonts, title bar) and apply it to other frames in one click. | S | |
| Follow the Windows theme | Switch light/dark automatically and optionally use the Windows accent color. | S | |
| Materials and animation | Windows 11 Mica/Acrylic, smooth roll-up and expand, fade in/out, a soft shadow. | M | |
| Frame icons | An emoji or picture in the title bar instead of the folder icon. | S | |
| Background image | A picture or gradient as a frame's background. | S | |
| Label plate | A subtle plate behind icon labels for very busy wallpapers. | S | |

## 6. Everyday use

| Feature | What it brings | Effort | Fences |
| --- | --- | --- | --- |
| Global hotkeys | Show/hide frames, quick-hide, Peek, new frame, open settings. | S | ✓ |
| Search all frames | One search box (on a hotkey) across the items of every frame; `Enter` opens the result. | M | |
| Command line | `DeskFrames.exe /new-frame "D:\Projects"`, `/hide`, `/show`, `/snapshot <name>` for scripts and shortcuts. | S | |
| Explorer integration | Right-click a folder → *Show on the desktop in a frame*; *Send to → DeskFrames*. | S–M | |
| Lock one frame | Lock the position and size of a single frame instead of all of them. | S | |
| Arrange frames | Align, tile or spread frames evenly; size a frame to fit its contents. | S | |
| Presentation mode | Hide all frames while presenting or sharing the screen, by hand or automatically for full-screen apps. | S | |

## 7. Desktop, monitors and Windows

| Feature | What it brings | Effort | Fences |
| --- | --- | --- | --- |
| Monitor changes | Remember which monitor a frame belongs to, and keep it there (scaled) when the layout changes or a monitor is unplugged. | M | ✓ |
| Mixed DPI polish | Test and tune on monitors with different scaling (so far only 96 DPI has been tested). | S–M | |
| Windows 11 pass | A full test on Windows 11 24H2: desktop icons, menus, materials, the setup. | S | |
| Virtual desktops | Different frames on different Windows virtual desktops. | M | |
| Touch and pen | Bigger hit targets, long-press menus, flick scrolling. | M | |
| Accessibility | Screen reader support (UI Automation), a high-contrast theme, keyboard navigation between frames. | M | |
| Translations | All text in string tables, Bulgarian first. | M | |

## 8. Updates and distribution

| Feature | What it brings | Effort | Fences |
| --- | --- | --- | --- |
| Code signing | A code-signing certificate: no SmartScreen warning, and the updater can also require the signature. | M | |
| winget / Scoop | Manifests so that `winget install DeskFrames` works, kept up to date by the release script. | S | |
| Portable edition | A zip with `DeskFrames.exe` that keeps its settings next to the exe. | S | |
| Install updates on exit | Option: download updates in the background and install them the next time DeskFrames closes. | S | |
| Beta channel | Optional pre-releases for testers. | S | |
| CI builds | GitHub Actions builds every push, runs the test drivers and attaches the setup to new releases. | M | |

## 9. Reliability, performance and maintenance

| Feature | What it brings | Effort | Fences |
| --- | --- | --- | --- |
| ~~Crash marker~~ – **done in 1.4.0** | A running marker and a list of the icons DeskFrames hid; the next start shows them again. | S | |
| ~~Bring back missing icons~~ – **done in 1.4.0** | Tray and settings command that shows the icons DeskFrames hid but no frame holds. | S | |
| Watchdog | A tiny helper that brings hidden icons back even when DeskFrames is ended by force and not started again (today: F5, or the next start). | S | |
| Settings backups | Keep the last few `config.ini` versions, back up before each update, export and import a layout. | S | |
| Big folders | Apply change notifications item by item and lay out only visible rows for folders with thousands of items. | M | |
| GPU rendering | Direct2D / DirectComposition for smoother scrolling and animation on 4K screens. | L | |
| More tests | Restore round 3's drop-target checks; a `build.bat test` shortcut; test the setup's install, update and uninstall in a separate Windows account. | S | |

## Code signing and winget – in detail

### Why

The setup is not signed. A browser marks a downloaded `DeskFramesSetup.exe` as coming from the internet, and
Windows SmartScreen then shows *Windows protected your PC – unknown publisher* until the file has a
reputation. Without a signature, every new release starts from zero, because reputation belongs to the exact
file. With a signature, reputation also builds up for the certificate, so later releases inherit it.

Two facts shape the choice:

- **An EV certificate no longer skips the warning.** Since 2024, Microsoft treats EV and ordinary (OV) code
  signing certificates alike for SmartScreen. Both build reputation over downloads, so the expensive EV
  certificate buys nothing for this.
- **Even a signed setup warns at first.** A new certificate has no reputation yet. The warnings fade as people
  download and run it without problems.

### Options for a one-person open-source project

| Option | Cost | Publisher shown | Fits DeskFrames? |
| --- | --- | --- | --- |
| **Certum Open Source Code Signing** (in the cloud, SimplySign) | ~€69 a year | "Open Source Developer, *your name*" | **Best fit.** For individual open-source developers in the EU. You sign on your own PC with `signtool`; the key is in Certum's cloud, unlocked with their phone app. Certificates now last at most 459 days, so renew yearly. |
| **SignPath Foundation** | free | "SignPath Foundation" | Good, if you accept their name as the publisher. Needs an OSI license, a public repository, builds made by CI (e.g. GitHub Actions) and MFA everywhere. Each release says "Free code signing provided by SignPath.io". |
| **Azure Artifact Signing** (formerly Trusted Signing) | ~$10 a month | your name | **Not available here:** individuals can only sign up in the USA and Canada. |
| A commercial OV certificate (Sectigo, SSL.com, …) | $200–500 a year | your name | Works, but costly. Since 2023 the key must sit on a hardware token or in a cloud HSM. |

**Either way, choose a license first.** Today the repository has no `LICENSE`, which legally means "all rights
reserved". Both open-source offers need an OSI license; MIT is the usual choice for a small tool.

### What changes in DeskFrames

1. `tools\release.ps1 -Sign` signs `DeskFrames.exe` before the setup embeds it, then signs
   `DeskFramesSetup.exe` (`Uninstall.exe` is a copy of it, so it is signed too). The command is
   `signtool sign /fd SHA256 /tr <timestamp server> /td SHA256 /n "<certificate subject>" <file>`.
   The timestamp keeps signatures valid after the certificate expires.
2. **The updater can require the signature.** Before starting a downloaded setup it would check it with
   `WinVerifyTrust` and compare the signer's name, in addition to the SHA-256 check it does today. Turn this on
   only from the first signed release onward, so updates from older, unsigned versions still work.
3. **Clear false alarms.** If Defender ever flags a release, it can be submitted to Microsoft for analysis.

### winget (Windows Package Manager)

With winget, people install DeskFrames with `winget install mugen89.DeskFrames` and update it with
`winget upgrade`. Packages live as small YAML manifests in Microsoft's community repository
(`microsoft/winget-pkgs` on GitHub).

**The setup already fits:**

| Manifest field | Value |
| --- | --- |
| Installer type | `exe` |
| Silent switches | `/S` (also as `SilentWithProgress`) |
| Install location switch | `/dir="<INSTALLPATH>"` |
| Scope | `user` (installs per user, no admin) |
| Upgrade behavior | install (it upgrades in place) |
| Apps & features entry | product code `DeskFrames`, `DisplayName` DeskFrames, `DisplayVersion` 1.4.0, `Publisher` DeskFrames |
| Installer URL | the GitHub release download URL, with its SHA-256 |

**Steps:**

1. Create the first manifest with Microsoft's `wingetcreate new <installer URL>`, then submit it as a pull
   request (`wingetcreate submit`).
2. Microsoft's pipeline installs it in a virtual machine, checks that the silent install and the Apps &
   features entry work, and scans the file. A moderator then merges it, usually within a few days.
3. For each later release, `wingetcreate update mugen89.DeskFrames --version <v> --urls <url> --submit`. It can
   run from `tools\release.ps1` or from a GitHub Action.

An unsigned installer is accepted. Signing makes the review and the first installs smoother.

**Scoop**, another package manager, would need a portable zip in addition to the setup: later, if anyone asks.

### Proposed order

1. Choose a license (MIT) and add `LICENSE` – this is your decision.
2. Get the Certum Open Source certificate, or apply to SignPath.
3. Add `-Sign` to the release script and publish the next release signed.
4. Submit DeskFrames to winget with that release.
5. Make the updater require the signature, from the next release on.

Steps 3–5 together are about one round of work; the rest is waiting for the certificate and the review.

## 10. Bigger directions

These are the larger bets if DeskFrames changes course. Each builds on what already exists:

- **Workspaces** (L) – named sets of frames and icon layouts per activity (work, gaming, a project). Switch from
  the tray or a hotkey, optionally tied to virtual desktops. It builds on snapshots.
- **A self-organizing desktop** (L) – rules, smart frames and clean-up suggestions ("12 files untouched for 60
  days – move them to Archive?"), later with offline file classification.
- **Desktop widgets** (L) – frames that show more than files: notes, a calendar and clock, system stats, web
  content (WebView2).
- **Layouts that follow you** (M) – keep the settings in a synced folder (OneDrive) and map frames to each PC's
  monitors.
- **DeskFrames for teams** (M–L) – templates, policy settings, an MSI package and deployment notes for IT
  departments.

## Sources for Fences' features

- [Neowin – Stardock releases Fences 6 with tab support, dynamic coloring and more](https://www.neowin.net/news/stardock-releases-fences-6-with-tab-support-dynamic-coloring-and-more/)
- [AlternativeTo – Fences 6 adds tabbed desktop organization and enterprise deployment tools](https://alternativeto.net/news/2025/5/fences-6-adds-tabbed-desktop-organization-and-enterprise-deployment-tools)
- [Thurrott – Stardock Releases Fences 6](https://www.thurrott.com/windows/windows-11/321507/stardock-releases-fences-6)
- [BetaNews – Fences 6.20 with new Rollup options and desktop fixes](https://betanews.com/article/stardock-releases-fences-6-20-with-new-rollup-options-and-desktop-fixes/)
- [Stardock – Fences product page](https://www.stardock.com/products/Fences)
- [Steam – Fences store page](https://store.steampowered.com/app/1815630)
- [Stardock – Getting started with tabs in Fences 6](https://www.stardock.com/blog/535507)

## Sources for code signing and winget

- [Microsoft Learn – SmartScreen reputation for Windows app developers](https://learn.microsoft.com/windows/apps/package-and-deploy/smartscreen-reputation)
- [ToDesktop – EV certificates no longer grant immediate SmartScreen reputation](https://www.todesktop.com/blog/posts/windows-apps-psa-ev-certs-do-not-grant-immediate-reputation-anymore)
- [DevClass – Azure Artifact Signing (2026)](https://www.devclass.com/security/2026/01/14/code-signing-windows-apps-may-be-easier-and-more-secure-with-new-azure-artifact-service/4079554)
- [Microsoft Q&A – individual identity validation only in the USA and Canada](https://learn.microsoft.com/en-us/answers/questions/5810735/cant-create-a-new-trusted-signing-individual-ident)
- [SignPath Foundation](https://signpath.org/) and its [terms](https://signpath.org/terms)
- [Certum – Open Source Code Signing in the cloud](https://shop.certum.eu/open-source-code-signing-on-simplysign.html)
- [Microsoft Learn – winget manifest](https://learn.microsoft.com/windows/package-manager/package/manifest)
- [Windows Package Manager Manifest Creator (wingetcreate)](https://github.com/microsoft/winget-create)
