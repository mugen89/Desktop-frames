// Application controller: owns frames, settings, worker pool, tray icon and desktop integration.
#pragma once
#include "common.h"
#include "canvas.h"
#include "config.h"
#include "worker.h"
#include "desktop.h"
#include "desktopicons.h"

class Frame;
namespace update { enum class Change; }
namespace layouts { struct FramePlace; }

// Per-DPI font set shared by all frames on monitors with that DPI.
struct FontSet {
    UINT dpi = 96;
    HFONT label = nullptr;        // desktop icon label font
    HFONT bold = nullptr;         // semibold variant (titles, tile names)
    HFONT glyph = nullptr;        // icon font for title bar buttons
    HFONT glyphSmall = nullptr;   // smaller icon font (sort arrows)
    int lineH = 16;               // label line height in pixels
    std::unordered_map<uint32_t, Mask> glyphs;
    FontSet() = default;
    FontSet(const FontSet&) = delete;
    FontSet& operator=(const FontSet&) = delete;
    ~FontSet();
    const Mask& GlyphMask(wchar_t ch, bool isSmall);
};

// A cached grayscale-antialiased font (for frame rendering) and its line height.
struct FontInfo {
    HFONT font = nullptr;
    int lineH = 16;
};

// Title bar glyphs (Segoe MDL2 Assets, with plain-text fallbacks)
enum class Glyph { Back, Collapse, Expand, More, Close, SortUp, SortDown, Panel, Add };

struct ColorPreset { const wchar_t* name; COLORREF color; };
extern const ColorPreset kColorPresets[];
extern const int kColorPresetCount;

class App {
public:
    static App& Get();

    bool Init(HINSTANCE inst);
    int Run();
    void Shutdown();

    HINSTANCE Inst() const { return m_inst; }
    HWND Controller() const { return m_ctrl; }
    FontSet& Fonts(UINT dpi);
    // Font cache for frame text. face empty = desktop icon font; heightPx < 0 = character height.
    const FontInfo& GetFont(const std::wstring& face, int heightPx, int weight, bool italic = false);
    LOGFONTW IconTitleFont(UINT dpi) const;
    bool HasGlyphFont() const { return m_glyphFont; }
    wchar_t GlyphChar(Glyph g) const;
    TextRenderer& Text() { return m_text; }
    WorkerPool& Workers() { return m_workers; }
    GlobalSettings& Global() { return m_cfg.global; }
    COLORREF* CustomColors() { return m_customColors; }

    // Global options that need more than a flag flip
    void SetDrawToCreate(bool on);
    void SetPushIcons(bool on);
    void SetAutoUpdate(bool on);                     // daily update check (Settings → About)

    // Quick-hide: all frames - and, as an option, the other desktop icons - disappear until it is turned off
    // again (double-click an empty spot of the desktop, the tray icon or a shortcut).
    bool QuickHidden() const { return m_quickHidden; }
    void SetQuickHidden(bool hidden);
    void SetQuickHideOptions(bool doubleClick, bool icons);
    // Peek: all frames come above the open windows until the user clicks elsewhere or presses Esc.
    bool Peeking() const { return m_peeking; }
    void StartPeek();
    void EndPeek();
    enum HotkeyId : int { HotkeyPeek = 0, HotkeyQuickHide, HotkeyNotes, HotkeyCount };
    void SetHotkey(int which, const std::wstring& text);   // "" = none
    bool HotkeyTaken(int which) const { return which >= 0 && which < HotkeyCount && m_hotkeyTaken[which]; }
    // The notes shortcut: the notes of all frames in their cards - over the windows (Peek), until it is pressed again,
    // Esc or a click elsewhere. False when no frame has a note.
    bool ToggleNotes();

    // Sorting rules of desktop item frames
    Frame* RuleTarget(const std::wstring& name, bool isFolder) const;   // first frame whose rules match
    int SortDesktopNow();                            // files loose desktop icons by the rules; returns how many
    std::vector<Frame*> RuleFrames() const;          // frames with rules, in the order their rules are checked
    void MoveRuleOrder(int frameId, int delta);      // -1 = checked earlier, +1 = later
    struct RulePreview {
        std::vector<std::wstring> mine;              // loose desktop items these rules would take (file names)
        std::vector<std::pair<std::wstring, std::wstring>> earlier;   // they match, but go to (frame title) first
    };
    // What the rules `rules` would take for this frame now (the typed text instead of its saved rules).
    RulePreview PreviewRules(int frameId, const std::wstring& rules) const;

    // Undo removing a frame: for a while after a frame (or a tab, or a frame with its tabs) was removed, it can
    // come back - with its icons, and the files that went back to the desktop from its own folder.
    bool CanUndoRemove() const;
    std::wstring UndoRemoveText() const;             // "frame “Work”" ("" = nothing to undo)
    bool UndoRemove();                               // false = nothing to undo

    // Clean-up suggestions (Settings → Desktop): files on the desktop that nobody opened or changed for
    // a while (not shortcuts, not folders) go into a frame - "Old files" unless another one is chosen.
    std::vector<std::wstring> OldDesktopFiles(int days) const;
    void SuggestCleanup();                           // (about daily) a notification when there are enough of them
    void AskCleanup(HWND owner);                     // notification clicked, tray, settings: asks, then moves them
    int CleanUpNow(const std::vector<std::wstring>& paths);   // into the clean-up frame; returns how many
    Frame* CleanupTarget(bool create);               // that frame (made when `create` and there is none)

    // "Move to frame" in the desktop's right-click menu (Settings → Desktop; movemenu.h)
    void SetMoveToMenu(bool on);
    void UpdateMoveToMenu();                         // registered (or not) as the setting says
    bool MoveToFrame(int frameId, const std::vector<std::wstring>& paths);   // the menu was used

    // Labels and notes on icons (kept in the settings by full path)
    const ItemLabel* LabelOf(const std::wstring& path) const;   // nullptr = none (or the option is off)
    uint32_t LabelsGen() const { return m_labelsGen; }           // changes whenever labels change
    void SetLabelColor(const std::vector<std::wstring>& paths, int color);   // 0 = no color (a note stays)
    void SetLabelNote(const std::wstring& path, const std::wstring& note);   // "" = no note
    void MoveLabel(const std::wstring& from, const std::wstring& to);        // renamed or moved by DeskFrames
    void SetLabelsShown(bool on);

    // Saved layouts (Settings → Layouts, tray) and frame places per monitor setup
    bool SaveLayoutAs(const std::wstring& name, std::wstring& error);
    bool RestoreSavedLayout(const std::wstring& name, std::wstring& error);
    void SetMonitorLayouts(bool on);

    // Desktop icons that are hidden although no frame holds them (e.g. after DeskFrames was ended by force):
    // shows the desktop icons again and puts such icons back. With `report`, says what it did.
    void RecoverDesktopIcons(bool report);

    // Desktop integration / z-order
    HWND DesktopHost();
    bool IsOwnWindow(HWND h) const;
    bool ZOrderAllowed() const { return m_allowZ; }
    void EnsureZOrder();
    void PlaceAboveDesktop(HWND hwnd);
    void RaiseAmongFrames(HWND hwnd);

    // Frames
    Frame* FindFrame(int id) const;
    const std::vector<std::unique_ptr<Frame>>& Frames() const { return m_frames; }
    Frame* CreateFrame(const RECT& rc, const std::wstring& folder, FrameKind kind = FrameKind::Folder);
    // One frame - or one tab of a tabbed frame. owner: the window the question belongs to (default: the frame's).
    void RemoveFrame(Frame* f, bool confirm, HWND owner = nullptr);
    void RemoveGroup(Frame* f, bool confirm);        // a tabbed frame with all its tabs
    void CloseFromTitleBar(Frame* f);                // the × button (a tabbed frame asks: this tab or all)
    void NewFrameInteractive(HWND owner);
    void NewDesktopFrame();                          // an empty desktop item frame (named right away)
    // Smart frames: folder frames made ready with several folders, filters and a sort order.
    enum SmartFrame : int { SmartAddedThisWeek = 0, SmartRecentDownloads, SmartLargeFiles, SmartScreenshots, SmartCount };
    static const wchar_t* SmartFrameName(int which);
    static const wchar_t* SmartFrameText(int which);   // what it shows
    Frame* NewSmartFrame(int which, const RECT* where = nullptr);
    bool MakeSmartFrame(Frame* f, int which);        // a new frame (it asks what to show) becomes a smart frame
    // A popup menu of DeskFrames' own (not a shell menu) at a point: the chosen command, 0 = none. (Scripted tests
    // answer it instead: m_menuAnswer.)
    UINT TrackMenu(HMENU menu, UINT flags, POINT at, HWND owner);
    void AddFolderTo(Frame* f, const std::wstring& path);   // a folder frame shows this folder too
    // ... and no longer shows one of its folders (0 = its first folder: the next one takes its place). Nothing in
    // the folder changes.
    void RemoveFolderFrom(Frame* f, int index);
    // ... or turns one of them off / on again: it stays in the frame's list (Folders in the frame panel and menu). The
    // last folder that is on cannot be turned off. Returns false when nothing changed for that reason.
    bool SetFolderShown(Frame* f, int index, bool on);
    // Applies a settings change to one frame (id) or to every frame (id == 0) and saves.
    void UpdateFrames(int id, const std::function<void(FrameSettings&)>& change);
    void SetFramesVisible(bool visible);
    std::vector<RECT> FrameRects(const Frame* except) const;
    void SaveSoon();
    void SaveNow();
    void OpenSettings(int frameId, int page = -1);   // modern settings window (frameId 0 = all frames)
    void OnFramesChanged();                          // frame added/removed/renamed (settings window list)

    // Tabs. A frame dropped onto another one (by its title bar) becomes a tab there, like in Fences: the
    // tabs of a group share one place, size, state and look; only the active tab's window is shown.
    std::vector<Frame*> GroupMembers(int group) const;   // in tab order
    Frame* ActiveTab(int group) const;
    void SwitchTab(Frame* to);                       // show another tab of its group
    void SwitchTabBy(Frame* from, int delta, bool wrap = false);   // next / previous tab
    void MergeInto(Frame* src, Frame* dst);          // src (and all its tabs) become tabs of dst's frame
    void TearOffTab(Frame* tab, POINT cursor, int grabX);   // pulled out of the title bar: own frame, follows the mouse
    void DetachTab(Frame* tab);                      // the tab becomes a frame of its own next to the group
    void MoveTab(Frame* tab, int index);             // another position in the tab strip
    Frame* NewTab(Frame* host);                      // an empty tab that asks for a folder or desktop icons
    // The frame a frame being moved would join when dropped at this point (topmost shown frame under it).
    Frame* MergeTargetAt(POINT screenPt, const Frame* moving) const;
    void OnFrameGeometryChanged(Frame* f);           // moved / resized / collapsed: its tabs follow
    void OnFrameLookChanged(Frame* f);               // appearance / title bar changed: its tabs follow
    void RefreshTabStrip(int group);                 // a tab's title or icon changed: redraw the strip

    // Desktop icons
    // Debounced pass over the desktop icons: park the icons that frames hold, put stray parked icons back,
    // and (option) move other icons out from under frames.
    void RequestIconSync(UINT delayMs = 700);
    void SaveIconLayout(HWND owner);
    void RestoreIconLayout(HWND owner);
    static std::wstring IconLayoutFile();

    // Desktop item frames.
    // Where a new desktop item frame keeps its files (Settings → Desktop); one that keeps them in a
    // folder of its own gets that folder now.
    void PrepareDesktopFrame(FrameSettings& s);
    // Desktop store: an item (parsing name) belongs to at most one frame.
    // Take in (moves between frames); `at` = position among the icons the frame shows (-1 = at the end).
    void AssignDesktopItems(Frame* to, const std::vector<std::wstring>& names, int at = -1);
    void ReleaseDesktopItems(Frame* from, std::vector<std::wstring> names, const POINT* at);   // back on the desktop
    // Own folder: desktop items dropped onto, drawn around or sorted into the frame move into its folder; items that
    // cannot (This PC, the Recycle Bin, all-users shortcuts without administrator rights) get a DeskFrames link there
    // and the original is hidden. Runs after the current message - never inside a drag & drop. `at` = display
    // position (-1 = at the end); `silent` = no dialogs (sorting rules: a name clash gives "name (2)").
    void TakeIntoFolder(Frame* to, const std::vector<std::wstring>& names, int at = -1, bool silent = false);
    // Back onto the desktop (`names` as Frame::ItemNames gives them): desktop store - the icons are shown again;
    // own folder - the files move to the Desktop folder, DeskFrames links are deleted and their originals shown
    // again. The icons go to `at` (a screen point) or next to the frame.
    void PutBackOnDesktop(Frame* from, const std::vector<std::wstring>& names, const POINT* at);
    // A DeskFrames link that turned up in a frame's folder (moved or copied there from another frame).
    void AdoptLink(Frame* to, const std::wstring& file, const std::wstring& original);
    // Items dragged out of a frame's own folder (file names): if they land on the desktop, they are not new there -
    // sorting rules leave them alone for a while.
    void NoteReturnedToDesktop(const std::vector<std::wstring>& fileNames);
    // System icons DeskFrames hid that no DeskFrames link stands for any more are shown again; the held icons follow.
    void ReconcileLinks();
    // Settings → Desktop: where desktop item frames keep their files. Every desktop item frame is converted
    // (asks first, owned by `owner`): its files move into a folder of its own, or back onto the desktop, where they
    // stay hidden while the frame holds them. False when the user said no.
    bool SetDesktopStore(DesktopStore to, HWND owner);
    // How held desktop icons are hidden right now, as a sentence for the settings.
    std::wstring IconHidingStatus() const;
    // The Explorer add-in (explorer_addin.h): attached while a frame keeps its files on the desktop or icons are held
    // (and [General] ExplorerAddin is not 0); it gets every new held set. Without it, held icons are parked.
    void UpdateAddin();
    bool AddinAttached() const;
    void OnDesktopItemRenamed(const std::wstring& oldName, const std::wstring& newName);
    void OnDesktopItemCreated(const std::wstring& name);   // adopted by a frame that is expecting new items
    void OnDesktopItemsChanged();                           // some frame's items changed
    // Folded names of all items held by frames. Worker jobs read it when they run (under the icon lock),
    // so an icon released a moment ago is never parked again by a job that was queued earlier.
    std::shared_ptr<const deskicons::KeySet> ManagedSnapshot();

private:
    App() = default;
    static LRESULT CALLBACK CtrlProc(HWND, UINT, WPARAM, LPARAM);
    static void CALLBACK WinEventProc(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD);
    static void CALLBACK DeskListEventProc(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD);
    LRESULT OnCtrlMessage(UINT msg, WPARAM wp, LPARAM lp);
    void AddTrayIcon();
    enum class Balloon { None, Welcome, Updated, UpdateAvailable, Info, UndoRemove, Cleanup };
    void ShowBalloon(Balloon kind, const std::wstring& title, const std::wstring& text);
    void ShowTrayMenu(POINT pt);
    void OnUpdateChanged(update::Change change);     // updater state (settings page, tray, exit for the setup)
    bool UpdateCheckDue() const;
    void UpdateDesktopHook();                        // mouse hook for right-drag drawing and quick-hide
    void RegisterHotkeys();
    static LRESULT CALLBACK PeekProc(HWND, UINT, WPARAM, LPARAM);
    void PlaceVeil();                                // Peek: the veil directly under the lowest frame
    void OnMonitorsChanged();                        // the monitor setup changed (debounced)
    void ApplyPlaces(const std::vector<layouts::FramePlace>& places);
    void EnsureFramesOnScreen();
    void ReplaceFrames(std::vector<FrameSettings> frames);   // a restored layout
    std::wstring RunningMarker() const;              // exists while DeskFrames runs (crash detection)
    void RefreshDesktopWindows();
    void OnDeskDrag(WPARAM phase, POINT pt);
    void OnFontsChanged();
    RECT DefaultFrameRect() const;
    bool CheckGlyphFont();
    bool IsAboveDesktop(HWND hwnd, HWND host) const;
    bool IsFrameWindow(HWND h) const;
    void RegisterDesktopNotify();
    // The Recycle Bin's icon shows whether it is empty: Windows switches it in the user's registry, and frames load
    // the icons that show the bin again when that value changes (no shell notification says so).
    void WatchRecycleBin();
    void OnRecycleBinChanged();
    // Drawn on the desktop with "choose from a menu" on: a menu at the mouse asks what the new frame shows.
    void AskDrawnFrame(const RECT& rect, const RECT& drawn, POINT at);
    void CreateDrawnFrame(const RECT& rect, POINT at, const std::vector<std::wstring>& enclosed);
    static bool SmartFolders(int which, std::vector<std::wstring>& folders);
    static void SmartSettings(int which, const std::vector<std::wstring>& folders, FrameSettings& s);
    void SyncIconsNow();
    void SettleIcons(bool afterRelease = false);     // watch held icons for a few seconds after the desktop changed
    void HookDesktopList();                          // refresh detection: the desktop list view re-adds its icons
    std::vector<RECT> VisibleFrameRects() const;
    std::vector<RECT> OtherDesktopWindows();         // other desktop-level windows (fences, widgets)
    void UpdateManagedSnapshot();
    void PostRelease(std::vector<deskicons::Group> groups);
    void ReleaseAllForExit();
    // Own-folder frames. File moves run one after the other on the UI thread, never inside a drag & drop: the copy
    // engine runs dialogs (name clashes, files in use, administrator rights) and its own message loop.
    void QueueFileJob(std::function<void()> job);
    void RunFileJobs();
    struct TakeFailure { std::wstring name; HRESULT hr; };
    // `linkAllUsers`: all-users shortcuts get links right away (no administrator prompt).
    std::vector<TakeFailure> TakeIntoFolderNow(int frameId, const std::vector<std::wstring>& names, const std::wstring& before, bool silent,
                                               bool linkAllUsers = false);
    void ConvertFrame(int id, DesktopStore to);      // see SetDesktopStore
    // Moves items of a frame's folder back to the desktop; their icons are placed at `target` (inside it, or next to
    // it). Returns how many stayed in the folder (in use, skipped).
    int ReturnFromFolder(Frame* from, const std::vector<std::wstring>& names, const RECT& target, bool inside,
                         std::vector<std::pair<std::wstring, std::wstring>>* moved = nullptr);   // (from, to)
    struct RemovedFrame {
        FrameSettings s;          // as it was, with its tab group
        int hostId = 0;           // a tab: another tab of its group then (it goes back into that frame)
        std::vector<std::pair<std::wstring, std::wstring>> moved;   // own folder put back: (in the folder, on the desktop)
    };
    struct UndoRecord {
        std::vector<RemovedFrame> frames;
        ULONGLONG at = 0;
        std::wstring what;        // "frame “Work”"
    };
    std::unique_ptr<UndoRecord> m_undo;
    std::vector<std::pair<int, std::vector<std::wstring>>> m_moveRequests;   // "Move to frame" picks to carry out
    std::wstring m_moveTestDesktop;                  // (tests: a folder that counts as the desktop)
    void RecordRemoval(const std::vector<Frame*>& frames);   // before they go (Undo)
    void PlaceWhenShown(std::vector<std::wstring> keys, const RECT& target, bool inside);   // new desktop icons
    // Sorting rules into frames with a folder of their own: a new desktop file moves 2 s after it appeared - and,
    // while another program still has it open (a download being written), again every 2 s for up to a minute.
    void QueueRuleMove(Frame* to, const std::wstring& name, ULONGLONG delayMs = 2000);
    void RunRuleMoves();
    // Removing frames that have their own folder: put the items back on the desktop, or keep them in the folder?
    enum class FolderChoice { Nothing, PutBack, Keep, Cancel };   // Nothing: no such frame has anything to ask about
    FolderChoice AskAboutFolders(const std::vector<Frame*>& frames, HWND owner);
    void RemoveFrameNow(int id, bool putBack);
    // Takes a tab out of its group: the group shows its next tab if `f` was the one shown, and a group
    // left with one tab becomes a plain frame. `f`'s window is left to the caller (shown or removed).
    void DetachFromGroup(Frame* f);
    void PlaceBelow(HWND h, HWND ref);               // z-order: directly below another window
    void FindEnclosedIcons(int frameId, RECT drawn); // icons a newly drawn frame was drawn around

    friend class AppTest;                            // scripted tests (not part of the app)

    HINSTANCE m_inst = nullptr;
    HWND m_ctrl = nullptr;
    UINT m_msgTaskbarCreated = 0;
    Config m_cfg;
    std::unordered_map<std::wstring, size_t> m_labelIndex;   // FoldKey(path) -> index in m_cfg.labels
    uint32_t m_labelsGen = 1;
    void OnLabelsChanged();                                   // index rebuilt, frames redrawn, saved soon
    void PruneLabels();                                       // labels of items that are gone
    std::vector<std::unique_ptr<Frame>> m_frames;
    std::unordered_map<UINT, std::unique_ptr<FontSet>> m_fonts;
    std::unordered_map<std::wstring, FontInfo> m_fontCache;
    ULONG m_desktopNotify = 0;
    int m_desktopNotifyRefused = 0;      // registrations Windows refused in a row
    ULONGLONG m_desktopNotifyNext = 0;   // ... the next try not before this
    HKEY m_binKey = nullptr;             // the Recycle Bin's DefaultIcon key (or the key above it, until it exists)
    bool m_binKeyExact = false;
    HANDLE m_binEvent = nullptr, m_binWait = nullptr;
    std::wstring m_binIcon;              // its value when last looked at
    bool m_drawMenuOpen = false;         // the menu of a drawn frame is open
    std::function<UINT(HMENU)> m_menuAnswer;   // scripted tests: what TrackMenu's menus are answered with
    TextRenderer m_text;
    WorkerPool m_workers;
    DesktopWindows m_desk;
    DesktopGesture m_gesture;
    DragOverlay m_overlay;
    POINT m_dragStart{};
    HWINEVENTHOOK m_fgHook = nullptr;
    HWINEVENTHOOK m_listHook = nullptr;
    HWND m_hookedList = nullptr;
    std::mutex m_managedLock;
    std::shared_ptr<const deskicons::KeySet> m_managed = std::make_shared<deskicons::KeySet>();
    std::deque<std::function<void()>> m_fileJobs;
    bool m_fileJobRunning = false;
    deskicons::KeySet m_keepHidden;     // desktop items that stay hidden while a conversion moves them into a frame's folder
    HWND m_addinFailedFor = nullptr;    // the desktop list view the add-in could not attach to (parking there)
    bool m_inUpdateAddin = false;
    struct RuleMove { int frameId = 0; std::wstring name; ULONGLONG first = 0, next = 0; };
    std::vector<RuleMove> m_ruleMoves;
    // Desktop items that came back out of a frame's folder a moment ago (folded, until when): sorting rules leave
    // them on the desktop - they are not new.
    std::unordered_map<std::wstring, ULONGLONG> m_returned;
    bool m_desktopFramesUsed = false;   // this session had desktop item frames (stray parked icons are possible)
    bool m_syncBusy = false, m_syncAgain = false;
    ULONGLONG m_syncFirstAsked = 0;     // pending sync: when it was first requested (bounded debounce)
    int m_moveStreak = 0;               // consecutive syncs that had to move icons (re-checked, capped)
    std::atomic<ULONGLONG> m_settleUntil{0};   // watch held icons closely until then (after desktop changes)
    std::atomic<bool> m_settling{false};
    std::atomic<bool> m_stopping{false};
    int m_zTicks = 0;
    HICON m_trayIcon = nullptr;
    Balloon m_balloon = Balloon::None;  // the tray notification being shown (what a click on it does)
    std::wstring m_lastBalloon;         // title of the last notification (diagnostics, tests)
    bool m_updateCacheCleaned = false;
    bool m_quickHidden = false;
    HWND m_hiddenList = nullptr;        // the desktop icon view that quick-hide hid
    bool m_peeking = false;
    bool m_peekShowedFrames = false;    // Peek showed quick-hidden frames (hide them again afterwards)
    bool m_peekForNotes = false;        // Peek was started by the notes shortcut
    HWND m_peekOverlay = nullptr;
    bool m_hotkeyTaken[HotkeyCount] = {};
    std::wstring m_monitorSetup;        // the monitor setup the frames are placed for
    bool m_crashed = false;             // the last run did not end normally
    COLORREF m_customColors[16] = {};
    bool m_glyphFont = false;
    bool m_framesVisible = true;
    bool m_ready = false;
    bool m_shuttingDown = false;
    bool m_inZOrder = false;
    bool m_allowZ = false;
};
