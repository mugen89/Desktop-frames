// Persistent settings: global options + one section per frame (UTF-8 INI).
#pragma once
#include "common.h"

enum class ViewMode : int { XLarge = 0, Large, Medium, Small, List, Details, Tiles, Count };
// Manual: desktop item frames keep their icons in the order they were put there (drag to arrange);
// anywhere else it sorts by name.
enum class SortKey : int { Name = 0, Date, Type, Size, Manual, Count };
enum class TextMode : int { Auto = 0, Light, Dark, Custom, Count };
enum class TitleMode : int { Always = 0, Hover, Never, Count };
enum class TitleAlign : int { Left = 0, Center, Right, Count };
// Folder: the frame shows a folder (a "portal"). DesktopItems: the frame holds icons pulled in from the
// desktop (a "fence") - where their files are kept depends on its DesktopStore.
enum class FrameKind : int { Folder = 0, DesktopItems, Count };
// Where a desktop item frame keeps its files:
//  Folder   in a folder of its own (<DeskFrames folder>\<frame name>, see fileops::Root): an icon dropped into the
//           frame really moves the file there, and the frame shows that folder - nothing is hidden on the desktop.
//  Desktop  on the desktop: the frame shows the desktop items it holds, and their desktop icons are hidden.
enum class DesktopStore : int { Folder = 0, Desktop, Count };
// What fills a frame's body: its color, a gradient (color -> color2) or a picture (Settings → Effects).
enum class FrameBackground : int { Color = 0, Gradient, Picture, Count };

// A DeskFrames link (folder store): a shortcut in the frame's folder that stands for a desktop item that cannot be
// moved there - This PC, the Recycle Bin, a shortcut on the all-users desktop without administrator rights. The
// original stays where it is and is hidden while the link exists.
struct LinkEntry {
    std::wstring file;                   // the shortcut's file name in the frame's folder ("This PC.lnk")
    std::wstring original;               // parsing name of the item it stands for ("::{20D04FE0-...}")
};

struct FrameSettings {
    int id = 0;
    FrameKind kind = FrameKind::Folder;
    // Folder frames: the folder it shows (parsing name); empty = not chosen yet. Desktop item frames with
    // DesktopStore::Folder: the frame's own folder.
    std::wstring folder;
    std::vector<std::wstring> moreFolders;   // Folder frames: more folders shown in it too (through a Windows library)
    DesktopStore store = DesktopStore::Desktop;   // DesktopItems (configs from before 1.5.0 have no Store= : desktop)
    // DesktopItems, desktop store: parsing names of the desktop items it holds (in the order shown).
    //               folder store: names of the items in its folder, in the order shown (manual order).
    std::vector<std::wstring> items;
    std::vector<LinkEntry> links;        // DesktopItems, folder store: the DeskFrames links in its folder
    std::wstring rules;                  // DesktopItems: sorting rules, e.g. "*.pdf; Invoice*" (see rules.h)
    int ruleOrder = 0;                   // which frame's rules are checked first (1, 2, ...); 0 = after those, in frame order
    std::wstring title;                  // custom title; empty = folder name
    std::wstring titleIcon;              // "" = the folder's own icon, "-" = no icon, else an emoji / symbol ("⭐")
    // The frame's note (lines separated by \n): a button in the title bar shows it in a card (pointed at, or clicked
    // to write); pinned, it is also shown under the title bar all the time.
    std::wstring note;
    bool notePinned = false;
    int noteColor = 0;                   // the card's color: kNoteColors
    std::vector<std::wstring> offFolders;   // Folder frames: folders that are turned off (still listed, not shown)
    RECT rect{};                         // expanded window rect, physical screen pixels

    // Background
    COLORREF color = RGB(22, 30, 40);
    int opacity = 55;                    // 0..100
    bool blur = true;                    // blur whatever is behind the frame (DWM)
    int radius = 8;                      // corner radius, DIP (0..20)
    bool border = true;

    // Title bar
    TitleMode titleMode = TitleMode::Always;
    TitleAlign titleAlign = TitleAlign::Center;
    std::wstring titleFont;              // empty = desktop icon font face
    int titleSize = 0;                   // points, 0 = same as the labels
    bool titleBold = true;
    bool titleColorAuto = true;          // darker shade of the background
    COLORREF titleColor = RGB(17, 23, 31);
    bool titleTextAuto = true;
    COLORREF titleTextColor = RGB(255, 255, 255);
    bool titleCount = false;             // the number of items after the name: "Downloads · 12"
    bool titleItalic = false;
    bool titleUpper = false;             // UPPERCASE
    int titleSpacing = 0;                // letter spacing: 0 normal, 1 wide, 2 wider
    int titleBar = 1;                    // title bar height: 0 slim, 1 normal, 2 tall

    // Effects (Settings → Effects; shared by the tabs of a frame, like the rest of its look)
    bool idleFade = false;               // see-through while the mouse is away from the frame
    int idleOpacity = 35;                // ... how much of it stays visible then: 10..90 %
    bool glow = false;                   // the frame's edge lights up while the mouse is over it
    bool glowAuto = true;                // ... in the Windows accent color (else glowColor)
    COLORREF glowColor = RGB(90, 170, 255);
    bool glass = false;                  // glass shine: a soft shine at the top, a light edge, a fine grain
    FrameBackground background = FrameBackground::Color;
    bool color2Auto = true;              // gradient: from the frame color to a darker shade of it (else color2)
    COLORREF color2 = RGB(40, 20, 70);
    std::wstring picture;                // picture background: an image file
    bool tint = false;                   // icon tint: the icons in one color
    COLORREF tintColor = RGB(110, 180, 255);
    int tintStrength = 100;              // 10..100 %

    // Tabs (Settings → Tabs): how the strip of tabs looks - shared by the tabs of a frame, like the rest of its look
    int tabShape = 0;                    // 0 rounded (like a browser's), 1 square (hard edges), 2 flat (a line under the tab you see)
    int tabWidth = 0;                    // 0 all tabs one width, 1 each as wide as its name
    bool tabAccent = false;              // a colored line on the tab you see
    bool tabAccentAuto = true;           // ... in the Windows accent color (else tabAccentColor)
    COLORREF tabAccentColor = RGB(0, 120, 215);
    bool tabIcons = true;                // the tabs' icons (the folder's icon or the title's emoji)
    bool tabAdd = true;                  // "+" after the tabs: a new tab
    bool tabClose = true;                // the x on the tab under the mouse
    bool tabLines = true;                // thin lines between the tabs

    // Icons & labels
    ViewMode view = ViewMode::Large;
    int iconSize = 0;                    // icon views: size in DIP (16..256), 0 = default for the view
    int spacing = 1;                     // 0 compact, 1 normal, 2 wide
    std::wstring labelFont;              // empty = desktop icon font face
    int labelSize = 0;                   // points, 0 = desktop icon font size
    TextMode text = TextMode::Auto;
    COLORREF textColor = RGB(255, 255, 255);   // used when text == Custom
    bool labelShadow = true;
    int labelLines = 2;                  // 1..3 (icon views)

    // Content
    SortKey sort = SortKey::Name;
    bool sortDesc = false;
    bool foldersFirst = true;
    bool showHidden = false;
    bool thumbnails = true;
    bool showExtensions = false;         // false = follow the Windows setting
    bool folderSizes = false;            // Details view: sizes of folders, worked out in the background
    bool groupByFolder = false;          // several folders: the items in a group per folder, its name over them

    // Filters (what the frame shows at its top level; see rules.h for the patterns)
    std::wstring showOnly;               // files whose names match ("*.pdf; *.docx"); folders stay; empty = all
    std::wstring hidePatterns;           // files and folders whose names match ("*.tmp; ~$*"; [folders] = all folders)
    int hideOlderDays = 0;               // items not created or changed for this many days are hidden; 0 = off
    int minSizeMB = 0;                   // files smaller than this are hidden; 0 = off
    bool filesOnly = false;              // folders are hidden

    // State
    bool collapsed = false;

    // Tabs: frames dropped onto each other share one place on the desktop and show as tabs of one frame.
    // Every tab keeps its own contents, title and view; position, size, collapse state and the look
    // (Appearance, Title bar and Effects settings) are shared by the group.
    int group = 0;                       // tab group id, 0 = a frame on its own
    int tab = 0;                         // position in the group
    bool activeTab = false;              // the tab that is shown
};

// Copies everything that describes the look/behavior of a frame (not kind, contents, title, position or state).
void CopyStyle(const FrameSettings& from, FrameSettings& to);
// Copies the look that the tabs of one frame share: background, shape and title bar.
void CopyLook(const FrameSettings& from, FrameSettings& to);
std::wstring EscapeNote(const std::wstring& note);     // a frame's note as one config.ini line, and back
std::wstring UnescapeNote(const std::wstring& text);
// Resets the look/behavior of a frame to defaults (keeps kind, contents, title, position and state).
void ResetStyle(FrameSettings& s);
// A frame that has nothing to show yet (drawn on the desktop, folder not picked) is not saved.
inline bool IsUnfinished(const FrameSettings& s) { return s.kind == FrameKind::Folder && s.folder.empty(); }
// The frame shows only part of what it has (Settings → Folder → Filters).
inline bool HasFilters(const FrameSettings& s) {
    return !s.showOnly.empty() || !s.hidePatterns.empty() || s.hideOlderDays > 0 || s.minSizeMB > 0 || s.filesOnly;
}
// A desktop item frame that keeps its files in a folder of its own.
inline bool IsFolderStore(const FrameSettings& s) { return s.kind == FrameKind::DesktopItems && s.store == DesktopStore::Folder; }
// A desktop item frame whose items stay on the desktop (their icons are hidden there).
inline bool IsDesktopStore(const FrameSettings& s) { return s.kind == FrameKind::DesktopItems && s.store == DesktopStore::Desktop; }

struct GlobalSettings {
    bool locked = false;          // frames cannot be moved/resized
    bool drawToCreate = true;     // right-drag on the desktop creates a frame
    bool drawMenu = false;        // ... and a menu at the mouse asks what it shows (instead of the frame's buttons)
    bool hoverExpand = true;      // collapsed frames peek open while hovered
    bool snap = true;             // snap to screen edges and other frames
    bool pushIcons = true;        // move desktop icons out from under frames
    bool welcomed = false;        // first-run hint shown
    int nextId = 1;

    // Updates (GitHub releases)
    bool autoUpdate = true;       // check once a day while running
    int64_t lastUpdateCheck = 0;  // last successful check, seconds since 1970 (UTC)
    std::wstring updateNotified;  // newest version the tray has already announced
    std::wstring lastVersion;     // version that ran last (shows "updated to ..." once after an update)

    // Quick-hide and Peek
    bool quickHide = true;              // double-click an empty spot of the desktop hides/shows all frames
    bool quickHideIcons = false;        // ... and the other desktop icons too (QuickHideScope=all; default: frames only)
    bool quickHideTipShown = false;     // the "double-click again to show them" notification was shown
    std::wstring quickHideKey;          // global shortcut ("Ctrl+Alt+D"), empty = none
    std::wstring peekKey = L"Ctrl+Alt+Space";   // shows all frames above the windows

    // Layouts
    bool monitorLayouts = true;         // remember frame places per monitor setup
    std::wstring monitorSetup;          // the monitor setup the frame places in this file belong to

    // Frames
    bool openOnDoubleClick = true;      // double-click an empty spot inside a frame: its folder opens in Explorer
    bool clickToRename = true;          // a slow second click on the selected item's name renames it (as in Explorer)
    // Typing in a frame: false = jumps to the item whose name starts with what was typed (as in Explorer);
    // true = shows only the items whose name contains it (TypeInFrames=jump|filter).
    bool typeToFilter = false;

    // Desktop item frames
    // Where they keep their files (Settings → Desktop). New installs: in folders of their own; a
    // config from before 1.5.0 that has desktop item frames: on the desktop, as before (no files move unasked).
    DesktopStore desktopStore = DesktopStore::Folder;
    bool storeTipShown = false;         // the "files can now be kept in a folder" note after an update was shown
    bool labels = true;                 // labels and notes on icons (Settings → Behavior)
    bool undoRemove = true;             // after removing a frame: "Undo" in a notification and the tray menu
    // Clean-up suggestions: files lying on the desktop that nobody opened or changed for a while go into a frame.
    bool cleanup = true;
    int cleanupDays = 60;
    int cleanupFrame = 0;               // the frame they go into; 0 / gone = a new "Old files" frame
    int64_t cleanupNotified = 0;        // when the last suggestion was shown (time_t)
    bool moveToMenu = true;             // "Move to frame" in the desktop's right-click menu (movemenu.h)

    // Effects (Settings → Effects; all frames)
    bool animFade = true;               // frames fade in and out (shown, hidden, quick-hide, switching tabs)
    bool animRoll = true;               // rolling a frame up or opening it slides (also the hover peek)
    int animSpeed = 1;                  // 0 fast, 1 normal, 2 slow
    // Tabs (Settings → Tabs; all frames)
    bool mergeOnDrop = true;            // a frame dropped onto another one becomes a tab there
    bool wheelTabs = true;              // the mouse wheel over the tabs (or a tabbed frame's title bar) switches tabs
    bool dragOpensTab = true;           // something dragged and held over a tab opens that tab
    // Frame notes
    bool noteHover = true;              // pointing at a frame's note button shows its note
    std::wstring notesKey = L"Ctrl+Alt+N";   // shows the notes of all frames (over the windows); "" = none
    bool explorerAddin = true;          // (hidden) hide held desktop icons from inside Explorer; 0 = parking only
    bool explorerAddinLog = false;      // (hidden) the Explorer add-in writes %TEMP%\DeskFramesExplorer.log
};

// A colored label and/or a short note on a file or folder (right-click an icon in a frame: Label, Note).
struct ItemLabel {
    std::wstring path;   // full path (parsing name) of the item
    int color = 0;       // 1..kLabelColorCount; 0 = no color (a note only)
    std::wstring note;   // one line
};
struct LabelColor {
    const wchar_t* name;
    COLORREF rgb;
};
constexpr int kLabelColorCount = 7;
extern const LabelColor kLabelColors[kLabelColorCount + 1];   // [1..7]; [0] = none
// The colors of frame notes (like sticky notes): the card, its top band and its text.
struct NoteColor {
    const wchar_t* name;
    COLORREF body, band, text;
};
constexpr int kNoteColorCount = 7;
extern const NoteColor kNoteColors[kNoteColorCount];

class Config {
public:
    GlobalSettings global;
    std::vector<FrameSettings> frames;
    std::vector<ItemLabel> labels;

    static std::wstring Directory();
    static std::wstring FilePath();
    static void SetFilePathOverride(const std::wstring& path);   // "/config <file>" (testing, portable use)
    static bool HasFilePathOverride();
    bool Load() { return LoadFrom(FilePath()); }
    bool Save() const { return SaveTo(FilePath()); }
    bool LoadFrom(const std::wstring& path);   // also used for saved layouts
    bool SaveTo(const std::wstring& path) const;
};

const wchar_t* ViewModeName(ViewMode v);
const wchar_t* SortKeyName(SortKey s);
