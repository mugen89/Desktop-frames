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
// desktop - the files stay on the desktop, the frame shows them and their desktop icons are hidden.
enum class FrameKind : int { Folder = 0, DesktopItems, Count };

struct FrameSettings {
    int id = 0;
    FrameKind kind = FrameKind::Folder;
    std::wstring folder;                 // root folder (parsing name); empty = not chosen yet
    std::vector<std::wstring> items;     // DesktopItems: parsing names of the desktop items it holds
    std::wstring rules;                  // DesktopItems: sorting rules, e.g. "*.pdf; Invoice*" (see rules.h)
    std::wstring title;                  // custom title; empty = folder name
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

    // State
    bool collapsed = false;

    // Tabs: frames dropped onto each other share one place on the desktop and show as tabs of one frame.
    // Every tab keeps its own contents, title and view; position, size, collapse state and the look
    // (Appearance and Title bar settings) are shared by the group.
    int group = 0;                       // tab group id, 0 = a frame on its own
    int tab = 0;                         // position in the group
    bool activeTab = false;              // the tab that is shown
};

// Copies everything that describes the look/behavior of a frame (not kind, contents, title, position or state).
void CopyStyle(const FrameSettings& from, FrameSettings& to);
// Copies the look that the tabs of one frame share: background, shape and title bar.
void CopyLook(const FrameSettings& from, FrameSettings& to);
// Resets the look/behavior of a frame to defaults (keeps kind, contents, title, position and state).
void ResetStyle(FrameSettings& s);
// A frame that has nothing to show yet (drawn on the desktop, folder not picked) is not saved.
inline bool IsUnfinished(const FrameSettings& s) { return s.kind == FrameKind::Folder && s.folder.empty(); }

struct GlobalSettings {
    bool locked = false;          // frames cannot be moved/resized
    bool drawToCreate = true;     // right-drag on the desktop creates a frame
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
};

class Config {
public:
    GlobalSettings global;
    std::vector<FrameSettings> frames;

    static std::wstring Directory();
    static std::wstring FilePath();
    static void SetFilePathOverride(const std::wstring& path);   // "/config <file>" (testing, portable use)
    bool Load() { return LoadFrom(FilePath()); }
    bool Save() const { return SaveTo(FilePath()); }
    bool LoadFrom(const std::wstring& path);   // also used for saved layouts
    bool SaveTo(const std::wstring& path) const;
};

const wchar_t* ViewModeName(ViewMode v);
const wchar_t* SortKeyName(SortKey s);
