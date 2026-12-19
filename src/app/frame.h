// A frame: a translucent desktop panel that shows (and navigates) the contents of a folder - or, for a
// desktop item frame, the desktop icons that were pulled into it (the desktop namespace filtered to the
// frame's items; the files stay on the desktop and their desktop icons are hidden while the frame holds them).
#pragma once
#include "common.h"
#include "canvas.h"
#include "config.h"
#include "shell.h"

class FrameDropTarget;
enum class Glyph;

struct Item {
    uint32_t uid = 0;
    PidlPtr child;
    std::wstring name, key, type;
    std::wstring full;           // full parsing name (desktop item frames)
    SFGAOF attrs = 0;
    uint64_t size = 0;
    bool hasSize = false;
    FILETIME mtime{};
    // folders (Details view, option): their size, worked out in the background
    bool sizePending = false;
    bool sizePartial = false;    // measuring stopped early: "at least"
    ULONGLONG sizeAt = 0;        // when it was measured

    // visuals (created lazily, only for items that become visible)
    enum IconState : uint8_t { IconNone, IconPending, IconReady, IconFailed };
    ImagePtr icon;
    IconState iconState = IconNone;
    Mask label, labelShadow;
    int labelKey = -1;           // layout width + view the label was rendered for
    Mask sub[3];                 // secondary texts (tiles / details columns)
    int64_t subKey = -1;

    RECT rc{};                   // layout rect in content coordinates
    bool selected = false;
    // several folders in the frame: which one it is in (0 = the first); -2 = not looked up yet, -1 = unknown
    int source = -2;
    // its label and note (App::LabelOf), looked up again when labels change
    uint32_t tagGen = 0;
    int tagColor = 0;
    bool tagNote = false;
    // icon tint (Settings → Effects): the icon in the tint color, made from `tintSrc` with the settings in `tintKey`
    ImagePtr tinted, tintSrc;
    uint32_t tintKey = 0;
    // its icon shows whether the Recycle Bin is empty (the bin, or a shortcut to it): loaded again when that changes
    bool binIcon = false;
};

class Frame {
public:
    explicit Frame(const FrameSettings& s);
    ~Frame();
    Frame(const Frame&) = delete;
    Frame& operator=(const Frame&) = delete;

    bool Create();
    void Destroy();
    HWND Hwnd() const { return m_hwnd; }
    int Id() const { return m_s.id; }
    const FrameSettings& Settings() const { return m_s; }
    void ApplySettings(const FrameSettings& s);      // live update (handles folder change)
    void SetVisible(bool visible);                   // all frames shown / hidden (tray)
    bool IsShown() const { return m_visible && !m_tabHidden; }   // an inactive tab is never shown
    bool NeedsFolder() const { return m_state == State::NeedsFolder; }
    void Redraw() { Invalidate(); }
    void SetRootFolder(const std::wstring& path);
    void ResetIcons();
    void Refresh();
    void OnFolderTouched();                          // the folder watch saw a change (folderwatch.h)
    void OnExplorerRestarted();                      // a new Explorer: change notifications registered again
    void OnFontsChanged();                           // DPI / system font change
    RECT WindowRect() const { return m_wr; }
    RECT ReservedRect() const;                       // area kept free of desktop icons
    std::wstring DisplayTitle() const { return TitleText(); }
    void Zoom(int steps);                            // Ctrl+wheel: icon size / view ladder
    void BeginTitleRename();                         // inline edit of the title

    // Tabs. App manages the groups: every tab is a Frame with its own window and contents, and only the
    // group's active tab is shown, in the group's place: its title in the title bar, all the tabs in a strip under
    // it (like a browser's tabs).
    bool IsTabbed() const { return m_s.group != 0; }
    int Group() const { return m_s.group; }
    bool IsActiveTab() const { return m_s.group == 0 || m_s.activeTab; }
    void SetTabState(int group, int tab, bool active);         // membership and position (no window changes)
    void SetTabHidden(bool hidden);                             // shows / hides the window of a tab
    void SetGeometry(const RECT& rect, bool collapsed, bool peek = false);   // the group's shared place
    void ApplyLookFrom(const FrameSettings& s);                 // the group's shared look
    bool IsPeeking() const { return m_peek; }
    int PrevTabId() const { return m_prevTabId; }               // the tab shown before this one
    void SetPrevTabId(int id) { m_prevTabId = id; }
    ImagePtr TitleIcon() const;                                 // what its title shows: the folder's icon, an emoji, none
    std::wstring TitleLine() const;                             // its title as shown: with the item count, UPPERCASE ...
    std::wstring TabLabel() const;                              // its name on its tab (no item count)
    // The frame's note: the note button at the left of the title bar shows it in a card (note_card.h) - pointed at, or
    // clicked to write. Pinned, it is also shown under the title bar (NoteShown).
    void ShowNote(bool edit);                                   // (also the frame menu and the notes shortcut)
    void SetNoteText(const std::wstring& text);                 // what was typed in the card ("" = no note)
    void SetNoteLook(int color, bool pinned);                   // the card's color; also under the title bar
    RECT NoteButtonScreenRect() const;                          // where the card goes
    bool NoteShown() const;                                     // pinned: the strip under the title bar
    // Effects (Settings → Effects): the fades follow Peek, the settings and the frame panel.
    void RefreshEffects();
    std::wstring TipText() const;                               // what the title bar tooltip shows
    int TabIdAt(POINT screenPt) const;                          // tab under a point (frame id), 0 = none
    void SetDropTab(int frameId);                               // drag & drop over a tab header (highlight)
    void SetMergeHover(bool on);                                // another frame would be dropped in as a tab
    void ContinueMoveFrom(POINT screenPt);                      // a tab pulled out of its group follows the mouse

    // Desktop item frames
    bool IsDesktopFrame() const { return m_s.kind == FrameKind::DesktopItems; }
    // Several folders in one frame (a folder frame with more folders): shown through a Windows library file.
    bool HasSeveralFolders() const { return m_s.kind == FrameKind::Folder && !m_s.moreFolders.empty() && !m_s.folder.empty(); }
    std::vector<std::wstring> AllFolders() const;    // its folder and the more folders
    std::vector<std::wstring> ShownFolders() const;  // ... without the ones turned off (Folders in the frame panel)
    std::wstring LibraryFile() const;                // <settings folder>\libraries\Frame<id>.library-ms
    bool KeepsFilesOnDesktop() const { return IsDesktopStore(m_s); }   // its items stay on the desktop (hidden there)
    bool HasOwnFolder() const { return IsFolderStore(m_s); }           // its items are in a folder of its own
    bool IsItemsView() const;                        // a desktop item frame showing its items (not browsing a folder)
    bool IsManualOrder() const { return IsItemsView() && m_s.sort == SortKey::Manual; }
    // A new frame becomes a desktop item frame (taking in `take`, e.g. the icons it was drawn around).
    void MakeDesktopFrame(const std::vector<std::wstring>& take = {});
    void SetEnclosedItems(std::vector<std::wstring> names);    // desktop icons inside a newly drawn frame
    bool HoldsItem(const std::wstring& folded) const;
    // Membership only (App keeps items unique across frames). Inserted before `beforeFolded`, or at the end.
    // (A frame with a folder of its own: its order list - the names of the items in its folder.)
    bool AddItem(const std::wstring& name, const std::wstring& beforeFolded = std::wstring());
    bool RemoveItem(const std::wstring& folded);
    bool RenameItem(const std::wstring& oldFolded, const std::wstring& newName);
    void OnItemsChanged();                           // membership changed: re-list and save
    // Everything the frame holds: desktop store - the parsing names of its items; own folder - the names of
    // everything in its folder (also what it does not show).
    std::vector<std::wstring> ItemNames() const;
    // Own folder: DeskFrames links (see LinkEntry).
    bool IsLinkFile(const std::wstring& name) const;
    void AddLink(const std::wstring& file, const std::wstring& original);
    bool RemoveLink(const std::wstring& file);
    void RenameOwnFolder();                          // own folder: named after the frame's title (if it can be)
    void ExpectDroppedFiles(IDataObject* data);      // other files dropped on it: the shell puts them on the desktop
    void ExpectFilesAt(IDataObject* data, int at);   // own folder: files dropped from elsewhere, at a display position
    bool AdoptWindowOpen(ULONGLONG now) const { return now < m_adoptUntil; }
    ULONGLONG AdoptWindowStart() const { return m_adoptStart; }
    void ExtendAdoptWindow();                        // a new desktop item was just adopted
    // Manual order: where a drop at a screen point goes (display position + marker in content coordinates);
    // false when the point is not over the item area.
    bool InsertSlotAt(POINT screenPt, int& index, RECT& mark) const;
    void SetInsertMark(int index, const RECT& mark = RECT{});   // -1 = none
    std::wstring ItemKeyAt(int index) const;          // folded name of the item shown at a position ("" = none)
    void ArrangeItems(const std::vector<std::wstring>& names, int at);   // move own items to a position

    // async results (UI thread)
    void OnEnumResult(uint32_t navGen, HRESULT hr, std::vector<ItemInfo>& items);
    void OnIconResult(uint32_t gen, uint32_t uid, ImagePtr img, bool bin);
    void RefreshBinIcons();                          // the Recycle Bin went empty / full: the icons that show it
    void OnTitleIconResult(uint32_t folderGen, ImagePtr img);
    void OnInfoTipResult(uint32_t folderGen, uint32_t uid, const std::wstring& tip);

    // Windows' New menu made an item where the frame's New / Ctrl+Shift+N put it (it says so while it runs, through
    // the menu's site - see NewMenuSite in frame.cpp): once listed, it is selected, scrolled into view and - `edit`, as
    // for a new folder or file but not a shortcut (its wizard names it) - its name can be typed, as in Explorer.
    void OnNewItem(PCIDLIST_ABSOLUTE pidl, bool edit);

    // drag & drop target support (used by FrameDropTarget)
    bool AcceptsDrops() const { return m_state == State::Normal && m_folder; }
    int DropIndexAt(POINT screenPt) const;          // item index that accepts drops, or -1 = background
    HRESULT GetDropTarget(int index, ComPtr<IDropTarget>& out);
    void SetDropHighlight(int index);               // -2 = none, -1 = background
    void DragAutoScroll(POINT screenPt);
    void OnDragEnterFrame();
    void OnDragLeaveFrame();
    bool IsDropOnSelf(int index) const { return m_dragSource && index < 0; }

private:
    enum class State { Loading, Normal, NeedsFolder, Missing };
    enum class HitKind { None, Resize, Title, BtnBack, BtnCollapse, BtnMenu, BtnClose, Item, Empty, ScrollThumb, ScrollTrack, Header, Action, Tab,
                         BtnPanel, Note, BtnNote, TabClose, TabAdd, TabMore };
    struct Hit {
        HitKind kind = HitKind::None;
        int index = -1;   // item / action / header column
        int edge = 0;     // WMSZ_* for resize
        bool operator==(const Hit& o) const { return kind == o.kind && index == o.index && edge == o.edge; }
        bool operator!=(const Hit& o) const { return !(*this == o); }
    };
    enum class Mode { None, PendingMove, Moving, Resizing, PendingItem, PendingRItem, PendingMarquee, Marquee, ScrollDrag, Button,
                      PendingTabDrag, TabDrag };
    struct Metrics {
        int titleH = 26, edge = 5, radius = 7, pad = 6;
        int tabsH = 0, tabGap = 0;   // tabs: the strip under the title bar, and its room above the tabs
        int icon = 48, cellW = 84, cellH = 90, lines = 2, gap = 4, iconTop = 6;
        int rowH = 22, headerH = 0, colDate = 130, colSize = 76, colType = 120;
        int lineH = 16;
        bool grid = true;         // grid of cells vs. single-column rows
        bool horizontal = false;  // icon left of the label (small icons / tiles / list / details)
    };
    struct Action { RECT rc{}; std::wstring text; int id = 0; bool primary = false; Mask mask; };
    enum ActionId { ActBrowse = 1, ActDesktop, ActDocuments, ActDownloads, ActPictures, ActCancel, ActRetry, ActRemove, ActDesktopItems,
                    ActKeepEnclosed, ActMore };
    struct TabSlot { int id = 0; RECT rc{}; bool active = false; Frame* frame = nullptr; };
    struct TabStrip {
        std::vector<TabSlot> slots;   // the tabs in the strip (all of them, unless they don't fit)
        RECT add{};                   // "+": a new tab
        RECT more{};                  // the tabs that don't fit: a list of all tabs (empty when they all fit)
    };
    struct TabMask { int id = 0; std::wstring text; int width = -1; Mask mask; };

    static LRESULT CALLBACK WndProcThunk(HWND, UINT, WPARAM, LPARAM);
    LRESULT WndProc(UINT msg, WPARAM wp, LPARAM lp);

    // state / navigation
    void InitFolder();
    void BeginLoad(bool newFolder);
    void NavigateTo(PidlPtr target, bool pushHistory);
    void GoBack();
    // Where an item opens: inside the frame (folders on disk and shortcuts to them), in an Explorer window of its
    // own (the Recycle Bin, This PC ... and shortcuts to them, as from the desktop) or through its default verb.
    enum class OpenKind { InFrame, OwnWindow, Verb };
    OpenKind OpenTargetOf(int index, PidlPtr& target) const;
    bool TryNavigateInto(int index);    // opens it inside the frame if it opens there
    bool OpenFolderItem(int index);     // ... or in its own window; false: neither (use the default verb)
    // Changes in what it shows: Windows' change notifications (through Explorer) and the folder watch (folderwatch.h),
    // which also notices when Explorer has lost the registration.
    void RegisterNotify();              // both, for the folder now shown
    void RegisterShellNotify();         // Windows' change notifications only (again)
    void UnregisterNotify();
    std::vector<std::wstring> WatchedFolders() const;
    void SortItems();
    void RebuildUidMap();
    std::wstring TitleText() const;

    // geometry / layout
    void UpdateMetrics();
    void Layout();
    void LayoutActions();
    RECT ViewRect() const;                 // scrollable item viewport (client coordinates)
    int BandH() const { return m_m.titleH + m_m.tabsH; }   // above the contents: the title bar (+ the tab strip)
    RECT HeaderRect() const;
    bool IsCollapsedNow() const { return m_s.collapsed && !m_peek && !m_rolling; }   // (rolling: drawn open)
    RECT TargetWindowRect() const;
    void ApplyGeometry();
    void ToggleCollapse();
    void SetPeek(bool on);
    int MaxScroll() const;
    void ScrollTo(int y, bool smooth);
    void EnsureVisible(int index);
    bool ScrollbarRects(RECT& track, RECT& thumb) const;
    void DetailsColumns(int left, int right, int x[5]) const;
    void Snap(RECT& r, bool moving, int edge) const;

    // rendering
    void Invalidate();
    void Render();
    void RenderTitle(Canvas& c);
    void RenderTabStripBack(Canvas& c, uint32_t chrome);   // the strip in the title bar's color, the shown tab cut out
    void RenderTabs(Canvas& c);                            // the tabs' names, icons and buttons
    void RenderContent(Canvas& c);
    void RenderItem(Canvas& c, Item& it, int index, int x, int y);
    void RenderHeader(Canvas& c);
    void RenderMessage(Canvas& c, const std::wstring& text, int y);
    void RenderFilterPill(Canvas& c);
    void EnsureLabel(Item& it, int width);
    void EnsureSubText(Item& it, int w0, int w1, int w2);
    void ClearTextCaches();
    bool UseDarkText() const;
    uint32_t TextColor(int alpha) const;
    COLORREF LabelColor() const;
    COLORREF TitleBg() const;
    COLORREF TitleTextRgb() const;
    uint32_t TitleTextColor() const;
    bool TitleShown() const;                 // title band drawn right now (title mode / hover)
    int IconSizeDip() const;
    void RequestIcon(Item& it);
    RECT ButtonRect(HitKind kind) const;
    void DrawGlyph(Canvas& c, Glyph g, const RECT& rc, uint32_t color, bool isSmall = false);

    // tabs
    RECT TabStripRect() const;                       // the strip under the title bar (client coordinates)
    TabStrip LayoutTabStrip() const;                 // where the tabs and the strip's buttons are
    std::vector<TabSlot> TabSlots() const { return LayoutTabStrip().slots; }
    RECT TabCloseRect(const RECT& tab) const;        // a tab's x (shown while the mouse is on that tab)
    bool TabCloseFits(const RECT& tab) const;
    RECT DraggedTabRect(const TabStrip& ts, const RECT& rc) const;   // a tab being dragged: where the mouse has it
    int TabSlotIndex(const std::vector<TabSlot>& slots, int frameId) const;
    void DragTab(POINT pt);                          // dragging a tab: along the strip, or out of the frame
    void ShowTabList();                              // the tabs that don't fit: a menu of all tabs
    void ShowMoreChoices();                          // the new frame's "…": smart frames
    void UpdateMergeTarget(POINT screenPt);          // moving: another frame under the mouse takes this one as tabs
    void ClearMergeTarget();
    void OnTitleChanged();                           // title text or icon changed (the group's tab strip too)
    void AdoptMonitorDpi();                          // DPI of the monitor the frame's rectangle is on

    // input
    Hit HitTest(POINT pt) const;
    int ItemAt(POINT client) const;
    RECT LabelRect(int index) const;         // where an item's name is drawn (client coordinates, just the text)
    // A second, slow click on the name of the item that was already the selected one (as in Explorer): it is renamed
    // once the double-click time has passed without a double-click.
    void CancelClickRename();
    void OnMouseMove(POINT pt);
    void OnLButtonDown(POINT pt, WPARAM keys);
    void OnLButtonUp(POINT pt);
    void OnLButtonDblClk(POINT pt, WPARAM keys);
    bool OpensFolderOnDoubleClick() const;   // a double-click on empty space opens the folder shown in Explorer
    void OpenShownFolder();                  // ... in an Explorer window, nothing selected
    void OnRButtonDown(POINT pt);
    void OnRButtonUp(POINT pt);
    void OnMouseWheel(int delta, WPARAM keys, POINT screenPt);
    void OnKeyDown(WPARAM vk);
    // Typing in a frame: jump to the item whose name starts with the typed text (as in Explorer: quick typing
    // makes a longer name, the same letter again goes to the next item with it), or - option - show only the
    // items whose name contains it (Backspace / Esc edit and clear it).
    void OnChar(wchar_t ch);
    void JumpToTyped();
    void SetTypeFilter(const std::wstring& text);
    void ApplyTypeFilter();                  // m_items / m_typeHidden follow m_filterText
    bool TypeFilterActive() const { return !m_filterText.empty(); }
    void OnTimer(UINT_PTR id);
    void UpdateHot(const Hit& h);
    void CancelMode();
    void ActivateWindow();
    void DoAction(int id);
    void HandleButton(const Hit& h);
    void OnViewChanged();
    void OnSortChanged();
    void OnAppearanceChanged();
    void PickCustomColor();

    // selection
    void SelectOnly(int index);
    void SelectAll(bool on);
    void SelectRange(int a, int b, bool add);
    void UpdateMarquee(POINT client);
    std::vector<LPCITEMIDLIST> SelectedPidls() const;
    std::vector<int> SelectedIndices() const;
    int SelectionCount() const;
    // Desktop item frames: the selected items - parsing names (desktop store) or names in its folder (own folder).
    std::vector<std::wstring> SelectedItemNames() const;
    bool SelectionHasLinks() const;
    std::wstring OrderKey(const Item& it) const;           // folded: what the order list (items) knows it by
    void SyncFolderItems(const std::vector<ItemInfo>& infos);   // own folder: the order list follows the folder
    bool PassesFilters(const ItemInfo& info) const;        // the frame's filters (its top level)
    std::wstring FilterSummary() const;                    // "show only *.pdf · not older than 7 days" ("" = none)
    void RequestFolderSizes();                             // Details view + option: sizes of the folders shown
    void OnFolderSize(uint32_t folderGen, const std::wstring& key, uint64_t bytes, bool partial);
    void OnOwnItemRenamed(const std::wstring& oldName, const std::wstring& newName);
    void OpenAdoptWindow();                                // keep desktop items created in the next seconds
    void PruneMissingItems(const std::unordered_set<std::wstring>& present);
    IShellFolder* BackgroundFolder() const;                // where New / Paste / drops on the background go
    // The background's shell menu (New, Paste ...), with the site that hears from the New menu (OnNewItem).
    HRESULT BackgroundMenu(ComPtr<IContextMenu>& out);
    // A new item (OnNewItem) waiting to be listed; ShowNewItem: selected (and renamed) once it is - false: not yet.
    struct NewItem {
        std::wstring path;
        bool edit = false;
        ULONGLONG until = 0;
    };
    NewItem m_newItem;
    void AfterNewItem();                                   // right after the command that made it
    bool ShowNewItem();

    // shell operations
    void OpenSelection();
    void OpenItem(int index);
    void InvokeDefaultOnSelection();
    void ShowContextMenu(POINT screen, bool onSelection);
    void BuildFrameMenu(HMENU menu, ComPtr<IContextMenu>& cm, std::vector<HBITMAP>& bitmaps, bool hasFolder, bool shift);
    void HandleMenuCommand(UINT cmd, IContextMenu* cm, POINT pt, bool itemMenu);
    void InvokeShellCommand(IContextMenu* cm, UINT offset, POINT pt, bool itemMenu);
    void InvokeOnSelection(const char* verb);
    void InvokeOnBackground(const char* verb);
    void InvokeVerb(IContextMenu* cm, const char* verb, DWORD mask);
    void BeginRename(int index, bool note = false);   // note: edits the item's note instead of its name
    // Names are typed in the font they are shown in (the label's, or the font standing in for letters it lacks).
    HFONT LabelFont() const { return m_s.view == ViewMode::Tiles ? m_fontLabelBold : m_fontLabel; }
    void UpdateRenameFont();                          // the text typed so far: its font
    std::wstring ItemPath(const Item& it) const;      // full path (labels and notes are kept by it); "" = none
    void UpdateTag(Item& it);
    void RenderTag(Canvas& c, const Item& it, int ix, int iy, int icon);
    void AppendLabelMenu(HMENU menu, std::vector<HBITMAP>& bitmaps);
    int SourceOf(const Item& it) const;              // several folders: the one the item is in (-1 = unknown)
    void RenderSource(Canvas& c, Item& it, int ix, int iy, int icon);
    std::wstring SeveralTitle() const;               // "Downloads + Desktop", "Downloads + 2 more"
    void EndRename(bool commit);
    void BeginItemDrag(bool rightButton);
    void OpenInExplorer();
    void ChangeFolderInteractive();
    void ShowTip(const std::wstring& text);
    void HideTip();
    void RequestInfoTip(int index);

    friend class FrameDropTarget;
    friend class FrameTest;      // scripted tests (not part of the app)
    static LRESULT CALLBACK RenameEditProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);

    // ---- data ----
    HWND m_hwnd = nullptr;
    FrameSettings m_s;
    UINT m_dpi = 96;
    Metrics m_m;
    HFONT m_fontLabel = nullptr, m_fontLabelBold = nullptr, m_fontTitle = nullptr;   // owned by App's cache
    HFONT m_fontTab = nullptr;   // the tabs' names: the title's font, not bold
    int m_titleLineH = 16;
    int m_zoomAccum = 0;
    RECT m_wr{};                 // current window rect (collapsed => title bar only)
    bool m_peek = false;
    bool m_visible = true;
    bool m_tabHidden = false;    // an inactive tab: its window stays hidden

    // tabs
    int m_pressTabId = 0;        // tab header pressed (a click shows that tab)
    int m_dragTabId = 0;         // Shift+drag: the tab being moved
    int m_dragTabGrabX = 0;      // where in its header it was grabbed (client x offset)
    int m_dragTabX = 0;          // mouse x while dragging it (client)
    int m_mergeTargetId = 0;     // moving: the frame this one would be added to as tabs
    bool m_mergeHover = false;   // this frame would take a frame dropped on it as tabs
    int m_dropTabId = 0;         // drag & drop over this tab header
    int m_wheelAccum = 0;        // mouse wheel over the tab strip
    int m_prevTabId = 0;         // closing this tab goes back to that one (like a browser)
    std::vector<TabMask> m_tabMasks;

    // desktop item frames
    std::vector<std::wstring> m_enclosed;   // a new frame drawn around desktop icons: those icons
    int m_insertMark = -1;                  // manual order: drop position marker
    RECT m_insertRc{};                      // marker, content coordinates

    State m_state = State::Loading;
    PidlPtr m_root, m_cur;
    std::vector<PidlPtr> m_history;
    ComPtr<IShellFolder> m_folder;
    ComPtr<IShellFolder> m_deskDir;          // desktop item frames: the user's Desktop folder (file system)
    std::unordered_map<std::wstring, ULONGLONG> m_missingSince;   // items not found on the desktop (folded name)
    std::unordered_set<std::wstring> m_notLinks;  // own folder: shortcuts known not to be DeskFrames links (folded)
    ULONGLONG m_adoptStart = 0, m_adoptUntil = 0;
    std::wstring m_curName, m_curPath;
    std::wstring m_curFsPath;    // the shown folder's file system path ("" for virtual folders)
    ImagePtr m_titleIcon;
    uint32_t m_navGen = 0;       // bumps on every (re)load
    uint32_t m_folderGen = 0;    // bumps when the displayed folder changes
    std::shared_ptr<std::atomic<uint32_t>> m_token;   // icon generation, checked by workers
    ULONG m_notifyId = 0;
    ULONGLONG m_notifyAt = 0;    // the last change notification (or registration)
    ULONG m_notifyCount = 0;     // change notifications received
    int m_notifyRetries = 0;     // registrations Windows refused in a row (after a few, the next try waits longer)
    int m_notifyHeals = 0;       // registered again for want of notifications, none since (each next time waits longer)
    ULONGLONG m_touchedAt = 0;   // the folder watch's first change not yet checked against the notifications
    bool m_loading = false;
    bool m_showLoading = false;

    std::vector<std::unique_ptr<Item>> m_items;            // shown, in display order
    std::vector<std::unique_ptr<Item>> m_typeHidden;       // hidden by the typed filter (back when it is cleared)
    std::wstring m_typed;                                  // jump: what was typed, and when
    ULONGLONG m_typedAt = 0;
    std::wstring m_filterText;                             // filter: what was typed
    std::unordered_map<uint32_t, Item*> m_byUid;
    uint32_t m_nextUid = 1;
    int m_anchor = -1, m_focus = -1;
    int m_cols = 1;
    int m_contentH = 0;
    int m_scroll = 0, m_scrollTarget = 0;
    std::vector<Action> m_actions;

    Hit m_hot, m_press;
    Mode m_mode = Mode::None;
    POINT m_downPt{}, m_downScreen{};
    RECT m_downRect{};
    int m_downScroll = 0;
    int m_resizeEdge = 0;
    int m_pressedItem = -1;
    bool m_deferSelect = false;
    RECT m_marquee{};            // content coordinates
    std::vector<uint8_t> m_marqueeBase;
    bool m_marqueeToggle = false;
    bool m_tracking = false;
    bool m_mouseInside = false;
    bool m_active = false;
    bool m_menuOpen = false;
    int m_dropHighlight = -2;
    bool m_dragSource = false;
    bool m_dragOver = false;
    FrameDropTarget* m_drop = nullptr;

    HWND m_tip = nullptr;
    bool m_tipShown = false;
    std::wstring m_tipText;

    HWND m_renameEdit = nullptr;
    std::wstring m_clickRenameKey;   // a slow click on the selected item's name: that item (its key), renamed soon
    bool m_renameTitle = false;  // the edit renames the frame (title), not an item
    bool m_renameNote = false;   // the edit is an item's note (m_notePath)
    std::wstring m_notePath;
    uint32_t m_renameUid = 0;
    uint32_t m_renameSession = 0;
    std::wstring m_renameOriginal;
    HFONT m_renameFont = nullptr;
    HFONT m_renameFontOf = nullptr;   // an item's name or note: the shown font m_renameFont was made from

    ComPtr<IContextMenu2> m_cm2;
    ComPtr<IContextMenu3> m_cm3;

    Canvas m_canvas;
    Mask m_titleMask;
    std::wstring m_titleMaskText;
    int m_titleMaskW = -1;
    Mask m_msgMask;
    std::wstring m_msgText;
    int m_msgW = -1;
    Mask m_filterMask;                   // the typed filter's pill
    bool m_library = false;              // it shows a library of its folders (several folders)
    std::vector<Mask> m_sourceMasks;     // the letters of the source badges
    // Several folders, grouped by folder: a header over each folder's items (content coordinates).
    struct FolderGroup {
        int source = -1;
        int first = 0, count = 0;
        RECT rc{};
    };
    std::vector<FolderGroup> m_groups;
    std::unordered_map<std::wstring, Mask> m_groupMasks;
    bool GroupsShown() const;
    int SourceIndex(Item& it) const;     // it.source, looked up once
    void LayoutGroups(int avail);
    void RenderGroups(Canvas& c, const RECT& vr);
    int NavigateGrouped(int cur, UINT vk) const;   // arrow keys over grouped items (rows no longer line up)
    // The frame's note, under the title bar.
    int m_noteH = 0;
    Mask m_noteMask;
    std::wstring m_noteMaskText;
    int m_noteMaskW = -1;
    void UpdateNoteHeight();
    RECT NoteRect() const;
    void RenderNote(Canvas& c);
    bool NoteButtonShown() const;        // the note button: with a note, or under the mouse
    void RenderNoteButton(Canvas& c, uint32_t fg, COLORREF ink);
    bool m_noteWasOpen = false;          // the card was open for writing when the note button was pressed: it closes
    // An emoji as the title's icon (drawn in color with DirectWrite), made when needed.
    mutable ImagePtr m_titleEmoji;
    mutable std::wstring m_titleEmojiKey;
    int TitleSpacingPx() const;
    std::wstring m_filterMaskText;
    int m_filterMaskW = -1;
    Mask m_headerMasks[4];
    int m_headerW[4] = {-1, -1, -1, -1};

    // Effects (Settings → Effects): fading in and out, rolling, fading while not used, the hover glow.
    struct Anim {
        float from = 1.f, to = 1.f, value = 1.f;
        ULONGLONG start = 0;
        int ms = 0;
        bool Running() const { return ms > 0; }
        void Set(float v) { from = to = value = v; ms = 0; }
        void Start(float target, int durationMs);
        void Step(ULONGLONG now);
    };
    Anim m_show;                         // 0 hidden .. 1 shown
    Anim m_idle;                         // 1 in use .. the "not used" opacity
    Anim m_glow{0.f, 0.f, 0.f};          // 0 .. 1
    Anim m_roll{0.f, 0.f, 0.f};          // a roll's progress 0 .. 1
    int m_rollFromH = 0, m_rollToH = 0;
    bool m_rolling = false;              // rolling up or open: drawn open, as tall as m_wr
    bool m_hideAfterFade = false;        // fading out: hidden at the end
    bool m_blurOn = false;
    ULONGLONG m_idleSince = 0;           // not in use since (fade while not used)
    bool FadeOn() const;
    bool RollOn() const;
    int AnimMs(int fast, int normal, int slow) const;   // by the speed setting
    void StartAnim();                    // the animation timer runs while something moves
    void OnAnimTick();
    int EffectiveAlpha() const;          // the window's alpha: shown, not used, see-through while dragged onto a frame
    void PushAlpha();                    // only the window's alpha changes (no new picture)
    void UpdateBlur();                   // blur behind only while the frame is fully there
    void FadeInWindow();                 // shown: fades in from where it is
    void HideWindow();                   // fades out, then hidden
    void StartRoll(const RECT& from, int oldTitleH);   // rolled up / opened: slides from `from` to its new size
    void FinishRoll();
    bool InUse() const;                  // the mouse, the keyboard, a menu, a card, the panel, Peek ...
    void UpdateIdle();
    void StartIdle(float target);
    void UpdateGlow();
    COLORREF GlowRgb() const;
    COLORREF Color2() const;             // the gradient's second color
    void FillBody(Canvas& c, int top, int bottom, unsigned corners, int bodyA);   // color, gradient or picture
    void RenderGlass(Canvas& c, int H);
    ImagePtr m_picture;                  // the background picture as read, and fitted to the body
    std::wstring m_pictureFile;
    Image m_pictureFit;
    bool EnsurePicture(int w, int h);
};
