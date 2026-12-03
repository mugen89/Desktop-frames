# Round 8 plan – flash-free desktop item frames (two modes + a switch), double-click opens a folder frame

Planned on 2026-12-03 on the **work PC**, where nothing can be built (no admin rights, so the Visual Studio C++
workload and the Windows SDK cannot be installed). Implement and test **at home**. Target version **1.5.0**.

---

## 1. The requests (from the user's testing of 1.4.1)

1. **Desktop item frames feel like an illusion and are clunky.** The files stay on the desktop and their icons
   are hidden off-screen ("parked"). When a file is moved, every hidden icon shows up again for a moment. Make
   it smooth, like Stardock Fences.
   - The user chose to build **both** approaches with **a switch** between them:
     - **A – real folders:** dropping an icon into the frame really moves the file into the frame's own folder.
     - **B – Explorer add-in:** the files stay on the desktop. A DLL inside `explorer.exe` hides held icons before
       Explorer draws them, as Fences does.
   - Folder location for A: **next to the Desktop folder**, `C:\Users\<user>\DeskFrames\<frame name>`.
2. **Folder frames:** double-clicking an empty spot inside the frame opens that folder in Explorer.

## 2. What we found on the work PC

- **Why icons flash (cause):**
  - Hidden icons are parked with `LVM_SETITEMPOSITION` from outside Explorer, and Explorer never learns those
    positions.
  - Every desktop rebuild (F5, a new or moved file, Explorer restarting) puts them back at Explorer's remembered
    positions.
  - DeskFrames notices through a WinEvent hook, a 250 ms debounce and a 3.5 s settle watcher, and parks them
    again 60 ms to 1.6 s later (see the round 3 notes). That gap is the flash.
  - Out-of-process this cannot reach zero.
- **Stardock Fences 5.8.4.7 is active on this PC:**
  - It runs *inside* `explorer.exe`: `DesktopDock64.dll`, `Detour64.dll` (Microsoft Detours) and
    `FencesMenu64.dll` are loaded there.
  - Its regular fences use the **real desktop list-view icons**, positioned inside the fence. For example
    *WorkingStateFresh* (item cell at 2450,981) sits in the "TEMP" fence (2466,956, 546×392).
  - Its folder portals are `ExplorerBrowserOwner` windows (IExplorerBrowser) in Explorer's process.
  - Fences keeps nothing off-screen: every fence icon is a visible list-view icon inside its fence.
  - Each desktop change also triggers Fences' own restore passes. Those are probably what makes DeskFrames'
    parked icons reappear here more often.
- **The desktop right now:**
  - The list view has 53 items; 23 are parked by DeskFrames (x = 4730/4806; the list-view client width is 4520).
  - It is a **virtual (owner-data) list view**:
    - style `0x56203A40` = `LVS_ICON | LVS_SHAREIMAGELISTS | LVS_EDITLABELS | LVS_ALIGNLEFT | LVS_OWNERDATA |
      LVS_NOSCROLL` (no auto-arrange)
    - it sits directly under `Progman`, on Explorer's main thread
    - Explorer keeps the items; the list view knows them only by index. This shapes the add-in (6.5).
  - `Frame1` (`Kind=desktop`) holds those 23 items, including the Recycle Bin
    `::{645FF040-5081-101B-9F08-00AA002F954E}`.
  - The other frames are folder frames: Downloads, Desktop, Documents, three tabs on `D:\…` folders, and
    `D:\Place Holder`.
- **Explorer settings:**
  - `Hidden=1` (hidden files are shown) and `ShowSuperHidden=0`. So setting the *hidden* attribute would not hide
    desktop items here; that idea is dropped.
  - `HideDesktopIcons\NewStartPanel` already hides two cloud-provider CLSIDs. This is the per-user switch behind
    Windows' *Desktop icon settings* dialog.
- **Desktop and admin rights:**
  - The Desktop folder is `C:\Users\rstefanov\Desktop`, not redirected. The public desktop has 4 items.
  - The account is not an administrator: the local Administrators group has only `Administrator` and `support`.
  - So all-users (public desktop) shortcuts **cannot be moved or changed** at work. See 5.5.

## 3. Design overview

- **A per-frame store, set by one global switch.** A desktop item frame keeps its files either:
  - **`Store=folder` (A):** in its own folder `<DeskFrames root>\<name>`. The frame is a folder view, with all the
    desktop-frame extras (manual order, *Put back on the desktop*, rules, draw-around, default title
    *Desktop items*).
  - **`Store=desktop` (B):** on the desktop, as today (`Item=` holds full parsing names). Held icons are hidden
    by the **Explorer add-in**. If the add-in cannot run, DeskFrames falls back to today's parking (which can
    flash).
- **The switch.** *Settings → Desktop & behavior → Desktop item frames → "Keep their files: In the frame's own
  folder | On the desktop"*. Changing it converts every desktop item frame (see section 7).
- **Default store:**
  - New installs: `folder`.
  - Upgrades from ≤1.4.1 that already have desktop item frames: `desktop`, so no files move without asking. A
    one-time tray tip mentions the new option.
- **One icon hider for both modes.** "Hide this desktop icon" is a single service: add-in first, parking as the
  fallback. Desktop-mode frames use it for all their items. Folder-mode frames use it only for linked all-users
  shortcuts (5.5).
- **Fallback.** Today's parking code (`deskicons::Sync`, the settle watcher, `parked-icons.txt`) stays and is used
  whenever the add-in is not attached.

Work in this order (details in section 12): feature 2 → folder mode → add-in experiment → add-in → switch,
conversion, upgrade, uninstaller and docs.

---

## 4. Feature 2 – double-click an empty spot opens the folder (do this first, small)

- `Frame::OnLButtonDblClk` (`frame.cpp` ~2239): add
  `else if (h.kind == HitKind::Empty && m_state == State::Normal && m_cur && OpensFolderOnDoubleClick()) OpenFolderWindow();`
  - `OpenFolderWindow()` opens **`m_cur`**, the folder currently shown (also after browsing into a subfolder),
    with `ShellExecuteExW` + `SEE_MASK_IDLIST` and no selection. That is the second half of `OpenInExplorer()`;
    factor it out.
  - It applies to folder frames and to **folder-mode** desktop item frames, which are folders too.
  - It does **nothing** in desktop-mode frames: there it would open the whole Desktop folder.
  - Only a plain double-click opens: ignore it when `Ctrl`/`Shift` is down.
- The first click of the double-click already clears the selection (`HitKind::Empty` →
  `SelectAll(false)`, `PendingMarquee`). `OnLButtonDblClk` resets `m_mode`. The class already has `CS_DBLCLKS`,
  since the title double-click works.
- Option `[General] OpenOnDoubleClick=1` (default on): *Settings → Desktop & behavior → Frames → "Double-click
  an empty spot inside a frame to open its folder in Explorer"*.
- Tests (`features_test`, safe phase):
  - Send `WM_LBUTTONDBLCLK` to an empty spot of a folder frame on a temp folder. An Explorer window for that path
    appears (find it through `IShellWindows`), then close it.
  - With `Ctrl` held: nothing opens. With the option off: nothing opens.
- README *Using it* table: "Open a frame's folder in Explorer | double-click an empty spot inside the frame (or
  frame menu → *Open in Explorer*)".

---

## 5. Folder mode (A)

### 5.1 Where the folders live
- **Root:** `<parent of FOLDERID_Desktop>\DeskFrames`, which for this user is `C:\Users\rstefanov\DeskFrames`.
  - With a OneDrive-redirected Desktop this becomes `OneDrive\DeskFrames`: same volume, still synced.
  - If the Desktop is a drive root, or the root cannot be created, fall back to `%USERPROFILE%\DeskFrames`.
  - Keeping it on the Desktop's volume makes moves instant renames, even for big folders.
- **One subfolder per frame**, named after the title (default *Desktop items*):
  - Sanitize the name: replace `<>:"/\|?*` and control characters, trim trailing dots and spaces, avoid
    `CON`/`PRN`/`AUX`/`NUL`/`COM1-9`/`LPT1-9`, and cap at 80 characters.
  - Make it unique: *Work*, *Work 2*, …
- Create it when the frame is created (or converted). Never delete it unless it is empty.

### 5.2 Config
- Per desktop item frame:
  - `Store=folder|desktop`
  - `Folder=<the frame's folder>` (folder mode)
  - `Item=` lines:
    - folder mode: **in-folder names**, used only for the manual order (membership is whatever the folder
      contains)
    - desktop mode: full parsing names (unchanged)
  - `Link=<in-folder link file name>|<original full parsing name>`: one line per DeskFrames link (5.5)
- `[General]`:
  - `DesktopStore=folder|desktop`
  - `OpenOnDoubleClick=1`
  - `ExplorerAddin=1` (kill switch) and `ExplorerAddinLog=0` (diagnostics), see 6.7
  - `StoreTipShown=1`
- `FrameSettings`: add `DesktopStore store` and `std::vector<LinkEntry> links`. `GlobalSettings`: add the fields
  above. Load and save them in `config.cpp`. Old configs without `Store=` mean `desktop` (8.1).
- `<settings folder>\hidden-system-icons.txt`: the CLSIDs that DeskFrames hid through `HideDesktopIcons`. Written
  *before* the registry changes, so recovery and the uninstaller only undo what DeskFrames did.

### 5.3 Frame view – what changes
- In folder mode the frame's `m_root`/`m_cur` is the frame folder (`InitFolder` ~516). Add two helpers:
  - `KeepsFilesOnDesktop()` = `IsDesktopFrame() && m_s.store == DesktopStore::Desktop`
  - `IsFolderStore()` = the opposite, for desktop item frames
- Call sites (line numbers from 1.4.1):

| Where | Today (desktop items) | Folder mode |
| --- | --- | --- |
| `TipText` 263 | "N icons from the desktop" | "N items" + folder path |
| `BeginLoad` 576 `PostEnumJob(..., IsItemsView())` | full names, needed for filtering | `KeepsFilesOnDesktop() && IsItemsView()` |
| `RegisterNotify` 644 | also watches the user and public desktop | the folder only |
| `OnEnumResult` 679 | filter to held items, `PruneMissingItems` | no filter; drop `Item=` order names that are gone (no grace period needed) |
| `SortItems` 751, `ItemKeyAt` 863, `ArrangeItems` 904 | order key `FoldKey(full)` | order key `FoldKey(key)` (in-folder name) |
| `ExpectDroppedFiles` 960, `OpenAdoptWindow` 2796/2919 | desktop mode | not needed: drops, *New* and *Paste* go straight into the folder |
| `BackgroundFolder` 1019 | the Desktop folder | `m_folder` |
| item menu 2654 *Put back on the desktop*; frame menu 2768 *Put all … back* | release | move back (5.6) |
| `EndRename` 3109 | `OnDesktopItemRenamed` | rename the name in the `Item=` order list (and `Link=` if it is a link) |
| `BeginItemDrag` 3153 `catchDesktop` | always | only when the selection contains DeskFrames links (5.6) |
| `OpenInExplorer` 3179 | Desktop with the items selected | the frame folder |

### 5.4 Taking items in
- **Desktop icons dropped onto a folder-mode frame** (`FrameDropTarget`, the `m_deskItems` path, `dragdrop.cpp`
  ~130 and ~233). Instead of `AssignDesktopItems`, call
  `App::TakeIntoFolder(frame, names, at)`:
  1. Put the expected in-folder names into the `Item=` order at the drop slot, so manual order is right when the
     listing arrives. Correct them from the move results: a name clash resolved as *Keep both* gives
     "name (2)", and `PostMoveItem` reports the new item.
  2. Group the items:
     - files and folders of the user's Desktop → `fileops::Move` into the frame folder
     - files on the **public desktop** → the same move with elevation allowed. The copy engine asks for
       administrator rights; at work that fails, so fall back to a **link** (5.5).
     - **virtual items** (`::{CLSID}`) → a link plus Windows' own hide setting (5.5)
  3. Report `DROPEFFECT_NONE` to the source, as today. DeskFrames moves the files itself, so Explorer (the drag
     source) must not delete anything.
     - Do the move **after `Drop` returns**: post a message to the frame with the names collected in
       `DragEnter`.
     - Reason: Explorer's desktop waits inside the drag until `Drop` returns, and the copy engine may show a
       dialog (name clash, file in use, administrator permission).
- **Own items dragged inside a folder-mode frame** (manual order). These are not desktop items, so `m_deskItems`
  is empty. Add a "rearrange own items" path: the drag source is this frame (`IsDropOnSelf`), the order is
  manual and `InsertSlotAt` gives a slot → `ArrangeItems` with the in-folder names. Today that only works through
  `m_deskItems`.
- **Files from other folders** (Explorer windows, other frames): forward to the folder's drop target, exactly as
  folder frames do (`GetDropTarget(-1)`). Add the expected names at the drop slot as in step 1.
- **Draw around icons → *Keep these N icons here*:** `MakeDesktopFrame(take)` creates the folder, then calls
  `TakeIntoFolder`.
- **Sorting rules / *Sort now*:**
  - `OnDesktopItemCreated` (`app.cpp` ~1210) and `SortDesktopNow` (~1582): a matching folder-mode frame gets a
    **queued silent move**.
  - First try 2 s after the item appears. Then retry every 2 s for up to 60 s while the file is in use (sharing
    violation, e.g. a download still being written).
  - Then give up and leave the file on the desktop (log it).
  - Public-desktop items (installer shortcuts) and virtual items get links instead (5.5), with no UI.

### 5.5 Items that cannot be moved – DeskFrames links
- **Virtual items** (Recycle Bin, This PC, user folder, Control Panel, Network, third-party CLSIDs):
  - Create a shortcut in the frame folder: `IShellLinkW::SetIDList(pidl)`, named after the item's display name.
    Give the link a description marker such as `DeskFrames link`.
  - Hide the original with Windows' own per-user setting: DWORD `{CLSID}=1` under
    `HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\HideDesktopIcons\NewStartPanel`. *Desktop icon
    settings* also writes `…\ClassicStartMenu`; write both.
  - It is persistent and never flashes. Record the CLSID in `hidden-system-icons.txt` before writing.
  - Tell Explorer. **Check at home** whether `SHChangeNotify(SHCNE_ASSOCCHANGED, …)` is enough or a desktop
    refresh is needed. With the add-in attached, a refresh does not flash.
  - Draw the link without the shortcut arrow (pass `linkOverlay=false` for DeskFrames links). The Recycle Bin
    should look like the Recycle Bin.
- **All-users (public desktop) shortcuts when the move needs admin rights that the user does not have:**
  - Create a link in the frame folder that points to the original.
  - Hide the original with the **icon hider**: add-in, or parking as the fallback.
  - `UpdateManagedSnapshot` (`app.cpp` ~1138) adds these originals to the held set.
- **Bookkeeping:** `Link=` lines in the frame's config.
  - *Bring back missing desktop icons* (`RecoverDesktopIcons` ~1702): also unhide every CLSID in
    `hidden-system-icons.txt` that no `Link=` line uses any more, and stop holding originals of links that no
    longer exist.
  - A link moved by the shell to another DeskFrames frame folder stays valid: look links up by original name
    across all frames. Moved anywhere else, the next recovery pass unhides the original.

### 5.6 Taking items out
- **Drag out onto an empty spot of the desktop:**
  - Real files: let **Explorer's own desktop drop target** do the move, as folder frames already do today. Do
    not catch the drag.
    - These files are not desktop items, so the round 3 finding does not apply. That finding: Explorer ignores
      *desktop items* dropped onto the desktop by another process.
    - Explorer should place the icons at the drop point and keep them there across F5. **Check both at home.**
      If it does not, place them with `deskicons::Release` afterwards (last bullet of this section).
  - Only when the selection contains DeskFrames links, catch it (`FrameDropSource` `m_catch`, as today):
    1. Move the real files with `fileops::Move` to the Desktop.
    2. For links, unhide the original and delete the link file.
    3. Place the icons near the drop point (`deskicons::Release`, after the new icons exist; see the note below).
- **Right-click → *Put back on the desktop* / *Put everything back on the desktop*:** the same steps without a
  drop point. The icons go next to the frame (`Release` with the frame rect, `inside=false`).
- **Remove a folder-mode frame:** a task dialog with
  - *Put its N items back on the desktop* (default): move everything back, unhide the links' originals, delete
    the links, remove the folder if it is empty, and lay the icons out inside the frame's former area
    (`Release`, `inside=true`). Items that cannot be moved (in use) stay; say where:
    "2 items are still in C:\Users\…\DeskFrames\Work".
  - *Keep them in the folder*: the folder stays. Its path is shown so the user can find it.
  - Cancel.
- **Placing icons after a move:** the new desktop items appear asynchronously. Wait for their
  `SHCNE_CREATE`/`RENAMEITEM` desktop notifications (`WM_DF_DESKTOPNOTIFY`, or poll up to 3 s) before calling
  `deskicons::Release`. Its LVM positions are cosmetic, not persistent, which is fine.

### 5.7 Rename, tabs, layouts, quick-hide, exit
- **Renaming a frame** (`EndRename` title branch ~3085): rename the folder to the new title (sanitized and
  unique).
  - Use `MoveFileExW` on the directory. If it fails (a file inside is open), keep the old folder name. The title
    and the folder name are independent.
  - Update `Folder=` and `Link=`.
- **Tabs:** nothing special. Every tab is a frame with its own store and folder.
- **Saved layouts:** a folder-mode frame in a layout points at its folder. If the folder is gone (frame removed,
  folder emptied), the frame shows *Missing*. Document this; no special handling.
- **Quick-hide / Peek:** unchanged.
- **Exit:** folder mode does nothing (the files stay in their folders). `ReleaseAllForExit` (~1111) still releases
  the held originals of public-desktop links. `HideDesktopIcons` entries stay set while DeskFrames is not
  running, by design: the link is in the frame.
- **Crash:** folder mode needs nothing. Link originals that were parked come back by themselves (F5, sign-out),
  as today.

### 5.8 New module `src\app\fileops.h/.cpp`
- `Move(items, destFolder, owner, flags, results&)`: wraps `IFileOperation` on the **UI thread** (STA, with an
  owner window; it pumps its own progress and conflict UI).
  - Per-item results come from an `IFileOperationProgressSink::PostMoveItem` (`hrMove`, newly created item).
  - Interactive takes use flags `FOF_NOCONFIRMMKDIR | FOFX_ADDUNDORECORD`, so Ctrl+Z in Explorer undoes them,
    and allow the elevation prompt.
  - Background rule moves use `FOF_NO_UI | FOF_RENAMEONCOLLISION`.
    - `FOF_NO_UI` alone answers *Yes to all*, which would **replace** a file of the same name in the frame
      folder.
    - With `FOF_RENAMEONCOLLISION` a clash gives "name (2)" instead. Confirm this at home with a test file.
  - **Check at home** that the copy engine's "You'll need to provide administrator permission" →
    *Continue* path works when it is started from DeskFrames.
- `DeskFramesRoot()`, `SafeFolderName()`, `UniqueChildName()`.
- `CreateLinkTo(pidl, folder, name)`.
- `HideSystemIcon(clsid, hide)` with the tracking file. This could also live in `desktopicons.*`.

---

## 6. Desktop mode (B) – the Explorer add-in

### 6.1 Idea
Fences shows that being inside Explorer is what makes it smooth. A small DLL, injected only into **Explorer's
desktop UI thread**:
- **hides held icons in the same message that adds them**, before anything is painted
- keeps them **parked**, so they cannot be clicked or rubber-band-selected
- keeps them from being **selected or focused** by Ctrl+A, arrow keys or type-to-select.
  - Today all three can reach parked icons, so *Delete* would delete invisible files.
  - That is an existing hazard, and parking alone cannot prevent it.

Explorer's own remembered positions are never touched, so if the DLL or DeskFrames goes away, F5 brings
everything back, as today.

### 6.2 Files and build
- `src\addin\addin.cpp`, `addin.def` (exports `DfGetMsgProc`), `addin.rc`.
  - Embed an *isolation-aware* manifest (resource id 2, Common-Controls v6), so `SetWindowSubclass` binds to
    comctl32 v6 inside Explorer.
- `src\common\addin_protocol.h`: shared-memory layout, registered message names and `kAddinAbi`. Both sides
  include it.
- `build.bat`:
  - New step 0 builds `build\bin\DeskFramesExplorer.dll` (x64, `/MT`, `/W4`, no C++ exceptions across the hook
    paths, `/guard:cf`).
  - `src\app\app.rc` embeds it as `IDR_ADDIN_DLL RCDATA`, so `rc` needs `/I build\bin`.
  - `tests\build_tests.bat` gets the same include. The setup and the updater are **unchanged**: the DLL travels
    inside `DeskFrames.exe`.
- The app extracts it to
  `%LOCALAPPDATA%\DeskFrames\addin\DeskFramesExplorer-<version>-<first 8 hex of SHA-256>.dll`.
  - The name is versioned: a copy still loaded in Explorer is locked and never blocks an update.
  - At start, try to delete older copies (deleting fails while one is loaded; ignore that).

### 6.3 Injection and lifetime
1. **Attach:**
   - DeskFrames finds the desktop list view (`FindDesktopWindows`) and the thread that owns it.
   - It runs `LoadLibraryW(dll)` and `SetWindowsHookExW(WH_GETMESSAGE, DfGetMsgProc, dll, desktopThreadId)`.
     Keep `DllMain` trivial, because the DLL is also loaded in DeskFrames itself.
   - It posts the registered message `DeskFrames.Addin.Attach` to the list view. The hook proc sees it on the
     desktop thread.
2. **In Explorer, on Attach:**
   - **Pin the module** with `GetModuleHandleExW(FROM_ADDRESS | PIN)`. Unhooking, or DeskFrames dying, can then
     never unload code that subclass procedures point into.
   - Open the shared mapping (6.4).
   - `SetWindowSubclass` the list view (`ListProc`) and `SHELLDLL_DefView` (`DefViewProc`).
   - Create a message-only window with a 2 s watchdog timer.
   - Classify all items and park the held ones.
   - Write `status=attached` (or `failed` + a reason) into the mapping.
3. **Update** (the held set changed):
   - DeskFrames writes the new set and calls `SendMessageTimeoutW(listView, DeskFrames.Addin.Update, seq, …)`,
     which returns once the DLL has applied it.
   - Only then does DeskFrames move released icons (`deskicons::Release`). The DLL no longer protects their
     positions by that point.
4. **Detach** (DeskFrames exits): release icons first, as today. Then `Detach` removes the subclasses, closes the
   mapping and kills the timer. Then `UnhookWindowsHookEx`. The DLL stays pinned and inert in Explorer until
   Explorer restarts (a few KB).
5. **Watchdog:** if DeskFrames is gone (crashed or killed), self-detach and call `IShellView::Refresh()`
   in-process. Explorer re-adds every icon at its remembered position, so they all come back.
   - Check a process handle, not `IsWindow`: window handles get reused.
   - Take the handle at Attach, with `OpenProcess(SYNCHRONIZE)` on DeskFrames' pid.
6. **Explorer restarted:** a new list view. `RefreshDesktopWindows` already notices it; attach again.
7. **Getting `IFolderView` in-process:**
   - Prefer `WM_GETISHELLBROWSER` (`WM_USER+7`) sent to the desktop host window (Progman/WorkerW) on its own
     thread. It returns the browser without an AddRef; then `QueryActiveShellView` → `IFolderView`.
   - It is undocumented but widely used. `IShellWindows` from inside Explorer may hand back a cross-thread proxy;
     avoid it on the desktop thread.
   - Validate everything. On any failure: `status=failed`, detach, and DeskFrames uses parking.

### 6.4 Shared state (`Local\DeskFrames.Addin.<DeskFrames pid>`)
- **Header** (`addin_protocol.h`):
  - `magic`, `abi`, `seq`, `controller HWND`, `status` (written by the DLL), `error`
  - `parkX`, `parkY`, `pitchX`, `pitchY` (DeskFrames computes the slots, as in `deskicons::Parking`)
  - `count` and the offsets of the UTF-16 folded parsing names that follow
- The size is fixed with room to grow (e.g. 1 MiB). The DLL copies the set into its own hash set on Update.
- DeskFrames must run unelevated, as it does today (the setup starts it through the desktop), so that Explorer
  can open the mapping.

### 6.5 Hiding without a flash
The desktop list view is a **virtual (owner-data) list view**. This was measured on the work PC (section 2);
check the home PC too.
- Explorer's DefView keeps the items and supplies their text and icons on demand.
- The list view knows items only by **index**:
  - there is no per-item `LVM_INSERTITEMW` and no item `lParam`
  - custom draw passes the index in `dwItemSpec`
  - indexes shift when items come and go, or when DefView re-sorts
- Positions are stored per index in the list view. That is what `LVM_SETITEMPOSITION` changes today.

So the add-in works by index and asks DefView which item an index is.
- **Is index i held?**
  - `IFolderView::Item(i)` → child PIDL → look its bytes up in a cache (`PIDL bytes → held`).
  - On a miss: desktop `IShellFolder::GetDisplayNameOf(SHGDN_FORPARSING)` → fold → look it up in the held set,
    and cache the answer.
  - PIDL bytes change when a file changes (size, date). That only costs a cache miss.
  - Clear the cache on every Update.
- **`ListProc`** (messages DefView sends to the list view):
  - `LVM_SETITEMCOUNT` growing from n to m (new items, or a refresh filling the view): call the original. Then,
    before anything paints, park every held index in n…m−1 with
    `DefSubclassProc(LVM_SETITEMPOSITION32, i, &slot)`. If the experiment shows DefView adds items another way,
    hook that message the same way.
  - `LVM_SETITEMPOSITION` / `LVM_SETITEMPOSITION32` for a held index: substitute its parking slot. That covers
    DefView restoring saved positions (F5) and Fences.
  - `LVM_ARRANGE` (*Sort by*, *Auto arrange*): after the original, park every held index again. Gaps may stay
    where held icons were arranged.
  - `LVM_SETITEMSTATE` that selects (index −1 = Ctrl+A, or a held index): after the original, clear
    `LVIS_SELECTED|LVIS_FOCUSED` on held indexes.
- **`DefViewProc`** (`WM_NOTIFY` from the list view):
  - `NM_CUSTOMDRAW`:
    - At `CDDS_PREPAINT`, OR `CDRF_NOTIFYITEMDRAW` into DefView's answer. Remember whether DefView asked for item
      draws itself.
    - At `CDDS_ITEMPREPAINT`, a held `dwItemSpec` → `CDRF_SKIPDEFAULT`. Anything else gets DefView's own answer
      (or `CDRF_DODEFAULT`).
    - A held item found here that is not parked gets a posted park request.
  - `LVN_ITEMCHANGING` that would select or focus a held index → return TRUE, and the list view refuses the
    change. That covers clicks, arrow keys and the rubber band.
    - If the virtual list view does not send it (experiment), undo the change on `LVN_ITEMCHANGED` /
      `LVN_ODSTATECHANGED` before returning. A following *Delete* then never sees a held item.
  - `LVN_ODFINDITEM` (type-to-select): if DefView answers with a held index, ask it again from the next index.
    Answer −1 after a full lap.
- Keep the paint path cheap: one `Item()` call and one hash lookup per item, and no file-system access.
- Write the code C-style; use `__try/__except` only in leaf functions. Any fault → `status=failed` and detach.

### 6.6 App side – `src\app\explorer_addin.h/.cpp`
- `Start()`, `Stop()`, `Update(heldKeys)`, `Attached()`, `StatusText()`.
- Called from:
  - `App::Init`/`Shutdown`
  - `RefreshDesktopWindows` (new list view → attach again)
  - `UpdateManagedSnapshot` (→ `Update`)
- While attached:
  - `SettleIcons` and the 30 s safety sync for held icons are skipped.
  - `deskicons::Sync` still runs for pushing icons out from under frames and for releasing icons. Its parking
    step finds nothing to do.
- Attach only while something needs hiding:
  - a desktop-mode frame exists, or
  - a folder-mode frame holds a public-desktop link.

  With only folder-mode frames, nothing is injected into Explorer. That matters on managed PCs.
- If the attach fails within ~2 s, or the status turns `failed`: log it, use parking, and show the status in
  settings ("Explorer add-in not available – icons may show for a moment when Explorer refreshes").

### 6.7 Kill switch
- `[General] ExplorerAddin=0` disables the add-in completely (parking only). It is a hidden option, for testing
  and for PCs where security software objects. Mention it in the README.
- Keep the experiment's logging (6.8) behind a second hidden option, `ExplorerAddinLog=1`. Use it to diagnose
  what a future Windows build changed.

### 6.8 Experiment first (go/no-go before building 6.3–6.6)
Build a **logging-only** version of the DLL. Attach, subclass, log, change nothing.
- Log the list view's style once (`0x56203A40` on the work PC). Then log the following, each with the index and
  the parsing name (`IFolderView::Item`), to `%TEMP%\DeskFramesExplorer.log`:
  - messages: `LVM_SETITEMCOUNT`, `LVM_INSERTITEMW`, `LVM_DELETE*`, `LVM_SETITEMPOSITION(32)`, `LVM_ARRANGE`,
    `LVM_SETITEMSTATE`
  - notifications: `NM_CUSTOMDRAW`, `LVN_ITEMCHANGING`/`LVN_ITEMCHANGED`, `LVN_ODSTATECHANGED`, `LVN_ODFINDITEM`
- Save the icon layout first: `DeskFrames.exe /icons-save <file>`. Restore it afterwards with
  `/icons-restore <file>`.
- Drive it with:
  - F5 and an Explorer restart
  - a new desktop file, and a desktop file moved into a folder
  - Ctrl+A, arrow keys and typing a name
  - *Sort by → Name*

  Do each **with Fences running and with Fences exited**.
- Answer:
  1. Is the list view owner-data on Windows 10 too? How does DefView add items: does `LVM_SETITEMCOUNT` grow, or
     are there inserts? Is `IFolderView::Item(i)` already the new item when that message arrives?
  2. Does DefView place icons only through `LVM_SETITEMPOSITION(32)` and `LVM_ARRANGE`, so the subclass sees
     every position change?
  3. Does `CDRF_SKIPDEFAULT` for one index hide only that item (other labels, shadows and the selection intact)?
  4. Does the virtual list view send `LVN_ITEMCHANGING` for single items, or only `LVN_ITEMCHANGED` /
     `LVN_ODSTATECHANGED`?
  5. Does anything fight back (Fences detours, DefView re-applying positions without messages)?
  6. Bonus: from inside Explorer, does `IFolderView::SelectAndPositionItems` work? From outside it returns S_OK
     and does nothing (round 3). If it works, icons put back on the desktop can be placed through DefView,
     which keeps them across F5.
- Record the answers in `SESSION_LOG.md`. If DefView adds or places icons in ways the subclass cannot see, B
  falls back to "custom draw hides, parking re-parks", and the plan text says so.

---

## 7. The switch and conversion

- `App::SetDesktopStore(DesktopStore to)` asks first:
  - to folder: "Move the files of N desktop item frames into their own folders in C:\Users\…\DeskFrames?"
  - to desktop: "Move the files of N desktop item frames back onto the desktop? DeskFrames keeps them hidden there
    while the frames hold them."
- **Desktop → folder** (per frame):
  1. Create the folder.
  2. Run `TakeIntoFolder` with all `Item=` names, in manual order.
  3. Rewrite `Item=` as in-folder names.
  4. Items that failed (in use) are **released** to the desktop and listed in a summary.
- **Folder → desktop** (per frame):
  1. Move every item to the Desktop. Name clashes go through the copy engine's normal dialog.
  2. Links: unhide the originals and delete the links.
  3. Hold the moved items (`Item=` full desktop paths, keeping the order).
  4. Remove the folder if it is empty.
  5. If anything stayed behind, the frame **stays** `Store=folder`, and settings shows
     "Work: 2 items could not be moved – Retry".
- Conversion runs on the UI thread with the copy engine's own progress UI.

## 8. Upgrade, uninstaller, recovery

### 8.1 Upgrade from ≤1.4.1
- No `DesktopStore` in the config:
  - desktop item frames exist → `DesktopStore=desktop`, and every frame `Store=desktop`
  - none exist → `folder`
- One-time tip (`StoreTipShown`): "Desktop item frames can now keep their files in a real folder – no flashing
  icons. Settings → Desktop & behavior."

### 8.2 Uninstaller (`src\setup\setup.cpp`, `DoUninstall` ~862)
- New check box on the first page: **"Put the files from desktop item frames back on the desktop"**, on by
  default.
- The setup does not run DeskFrames' code. It works from `config.ini` and the folders:
  1. For every frame with `Store=folder` in `config.ini`, move each child of its `Folder=` to the Desktop with
     `MoveFileExW`.
     - Use `IFileOperation` for cross-volume moves and for name clashes ("file (2)").
     - Touch only those folders. Anything else the user keeps in `C:\Users\…\DeskFrames` is left alone.
  2. Delete DeskFrames links instead of moving them. Find them from the `Link=` lines, and check the description
     marker too.
  3. Unhide the CLSIDs listed in `hidden-system-icons.txt`.
  4. Remove the emptied frame folders, then the root if it is empty.
  5. If anything stayed (a file in use, or the box was unticked), the last page says where the files are.
- The pinned add-in copy in `%LOCALAPPDATA%\DeskFrames\addin` cannot be deleted while Explorer has it loaded.
  `/purge` deletes what it can; that is fine.

### 8.3 Recovery
*Bring back missing desktop icons* also covers `HideDesktopIcons` entries and stale links (5.5).

## 9. Settings and texts

- **Desktop & behavior**, new section **Desktop item frames**:
  - "Keep their files" – segmented [In the frame's own folder | On the desktop]. Description: "Own folder: dropping
    an icon moves the file into C:\Users\…\DeskFrames\<frame>. Desktop: files stay on the desktop and DeskFrames
    hides their icons."
  - Status line for the add-in (attached / not available / turned off).
  - **Frames** section: the double-click toggle (section 4).
- **Folder page of a desktop item frame:**
  - folder mode: "Folder: C:\Users\…\DeskFrames\Work" plus *Open in Explorer*, and *Put everything back on the
    desktop*
  - both modes: *How it works* text per mode; *Sorting rules* unchanged
- **Frame menu:** *Put all icons back on the desktop* becomes *Put everything back on the desktop* in folder
  mode.

## 10. Tests (at home; back up the icon layout first with `DeskFrames.exe /icons-save <file>` and compare after)

- **Unit** (`features_test` safe phase):
  - `SafeFolderName`/`UniqueChildName` (reserved names, trailing dots, clashes)
  - root computation (normal, redirected, drive root)
  - config round-trip of `Store`, `Link`, `DesktopStore`, `OpenOnDoubleClick`
  - upgrade defaults (8.1)
  - the double-click test (section 4)
- **Folder mode** (`features_test desktop`, only `DFTEST-*` files on the real desktop):
  - Drop a test file from the desktop into a folder-mode frame: the file is in the frame folder, its icon is gone
    from the desktop list view, and the frame shows it at the drop slot.
  - Rearrange own items. *Put back on the desktop*: the file is back near the frame.
  - Remove the frame with *Put back*: files on the desktop and the folder gone. With *Keep*: the folder remains.
  - Rename the frame: the folder is renamed (plus the open-file case: the name is kept).
  - A rule moves a new test file. Hold a test file open for 3 s: the move retries, then succeeds.
  - *Sort now*.
  - A virtual item, using **This PC** (less disruptive than the Recycle Bin): a link is created, `HideDesktopIcons`
    is set and the icon is gone. Put it back: the registry is restored and the icon returns. Always restore in a
    `finally`-style cleanup.
- **Conversion:** three test files desktop → folder → desktop. Order kept, nothing lost.
- **Add-in** (`features_test addin`):
  - The status becomes *attached*.
  - Hold a test icon, run `IShellView::Refresh`, sample its position every 10 ms for 1 s: it is never at a
    visible spot.
  - `LVM_SETITEMSTATE(-1, selected)` (Ctrl+A) → `LVM_GETSELECTEDCOUNT` excludes held icons.
  - Arrow keys and type-to-select never focus a held icon. Test this by sending `WM_KEYDOWN` and `WM_CHAR`
    "DFTEST" to the list view.
  - Detach: icons released.
  - Start a second DeskFrames with `/config <test.ini>` and kill it: the watchdog brings its icons back within
    3 s.
  - `ExplorerAddin=0` → parking is used.
- `tabs_test icons`: the existing desktop-item tests run explicitly with `Store=desktop`, plus a folder-mode
  variant of manual order and draw-around.
- Run everything **with Fences running and with Fences exited**.

## 11. Docs

- **README:**
  - *Using it* table (take in / take out, per mode, double-click)
  - replace *How desktop item frames hide icons* with *Where desktop item frames keep their files* (the two modes
    and the switch) and *The Explorer add-in* (what it does, the fallback, the kill switch)
  - *Files* (`Store=`, `Link=`, `DesktopStore=`, `OpenOnDoubleClick=`, `ExplorerAddin=`, the `DeskFrames` root,
    `addin\`, `hidden-system-icons.txt`)
  - *Source layout* (`src\addin\`, `explorer_addin.*`, `fileops.*`, `addin_protocol.h`)
- `possible-features.md` / `improvements.md`: mark these done.
- `SESSION_LOG.md`: the round 8 entry with the experiment results.
- `product.h` → 1.5.0.

## 12. Order of work (at home)

1. `git pull`; read the end of `SESSION_LOG.md` and this file; `build.bat` must build clean.
2. **Feature 2** (section 4), with its test. It could ship on its own as 1.4.2 if the rest takes longer.
3. **Folder mode** (section 5): config → `fileops` → frame view → take in → links → take out → remove/rename →
   rules → settings texts → tests.
4. **Add-in experiment** (6.8): log, decide, write the results down.
5. **Add-in** (6.2–6.7) → tests with Fences on and off.
6. **Switch and conversion** (section 7), **upgrade/uninstaller/recovery** (section 8), docs (section 11).
7. Full test run; check the icon layout before and after. Then release 1.5.0 with `tools\release.ps1` (only on
   the user's go-ahead). The work PC then gets it through the updater and can test with its own Fences.

## 13. Risks and open questions

- **The add-in runs inside Explorer:** a bug crashes Explorer (the taskbar restarts). Keep it minimal, pinned and
  self-detaching; experiment first (6.8); keep the kill switch.
- **Explorer internals can change:** the add-in relies on how DefView drives its virtual list view (6.5), and a
  Windows update can change that. Any failure falls back to parking, and `ExplorerAddinLog=1` shows what
  changed.
- **Security software** may block or flag the hook-based injection, especially on the managed work PC. Then the
  fallback is parking and the status line says so.
- **Fences coexistence:** both are inside Explorer on both PCs. Test with Fences on and off. If they fight, show a
  notice: "Stardock Fences is running – desktop item frames work best with *In the frame's own folder*."
- **Folder mode changes paths:** Office "recent files" and other references to the old Desktop path break; the
  files themselves are fine. Explain this in the switch's description.
- **All-users shortcuts at work** cannot be moved without admin. The links keep them in the frame, and their
  originals are hidden by the add-in or parking.
- **Moving open files** fails. Interactive moves show the copy engine's *File In Use*; background rule moves
  retry, then give up quietly.
- **ARM64 Windows:** Explorer is ARM64, so the x64 DLL cannot load → parking.
