#include "settings_window.h"
#include "app.h"
#include "frame.h"
#include "shell.h"
#include "ui.h"
#include "updater.h"
#include "hotkeys.h"
#include "rules.h"
#include "layouts.h"
#include "fileops.h"
#include "picture.h"
#include "resource.h"

namespace {

constexpr wchar_t kWndClass[] = L"DeskFrames.Settings";
constexpr wchar_t kPanelClass[] = L"DeskFrames.SettingsPage";
constexpr UINT WM_APP_UPDATESTATE = WM_APP + 60;   // the updater changed: refresh the About page
constexpr UINT WM_APP_REBUILD = WM_APP + 61;       // build the current page again (its texts changed)

enum CtlId : int {
    IdFrameCombo = 1001, IdReset,
    IdSwatches = 1100, IdCustomColor, IdHue, IdSat, IdBright, IdOpacity, IdBlur, IdRadius, IdBorder,
    IdTitleMode = 1200, IdTitleFont, IdTitleSize, IdTitleBold, IdTitleAlign, IdTitleColorAuto, IdTitleColor,
    IdTitleTextAuto, IdTitleText,
    IdView = 1300, IdIconSize, IdSpacing, IdLabelFont, IdLabelSize, IdTextMode, IdTextColor, IdLabelShadow,
    IdLabelLines, IdSort, IdSortDesc, IdFoldersFirst, IdShowHidden, IdThumbs, IdShowExt,
    IdTitleEdit = 1400, IdFolderEdit, IdBrowse, IdOpenExplorer, IdRemoveFrame, IdNewFrame, IdNewDesktopFrame, IdReturnAll,
    IdLock = 1500, IdSnap, IdHoverExpand, IdDrawToCreate, IdPushIcons, IdSaveIcons, IdRestoreIcons, IdAutostart,
    IdOpenOnDblClick, IdDesktopStore, IdAddinStatus, IdTypeInFrames, IdDrawMenu, IdClickRename,
    IdOpenConfig = 1600, IdProjectPage, IdCheckUpdates, IdInstallUpdate, IdCancelUpdate, IdReleasePage, IdAutoUpdate,
    IdQuickHide = 1700, IdQuickHideIcons, IdQuickHideKey, IdPeekKey, IdRecoverIcons,
    IdRules = 1800, IdRuleGroup, IdSortNow,
    IdLayoutName = 1900, IdLayoutSave, IdLayoutList, IdLayoutRestore, IdLayoutDelete, IdMonitorLayouts,
    IdFilterShowOnly = 2000, IdFilterHide, IdFilterOlder, IdFilterMinSize, IdFilterFilesOnly, IdFolderSizes,
    IdRuleEarlier, IdRuleLater, IdLabels, IdUndoRemove, IdCleanup, IdCleanupDays, IdCleanupFrame, IdCleanupNow,
    IdAlsoAdd = 2100, IdSmartCombo, IdMoveToMenu, IdAlsoRemoveFirst = 2110,   // + index of the more folder (up to kMaxMoreRows)
    IdTitleCount = 2300, IdTitleIconKind, IdTitleEmoji, IdTitleItalic, IdTitleUpper, IdTitleSpacing, IdTitleBar, IdGroupByFolder,
    IdNoteEdit, IdNoteShow, IdPanelAll, IdNoteColor, IdNoteHover, IdNotesKey, IdPanelTitle,
    IdPanelFolderOnFirst = 2400,   // + index in the frame's folders: on / off (the frame panel)
    IdPanelForgetFirst = 2440,     // + index: Remove
    IdAnimFade = 2500, IdAnimRoll, IdAnimSpeed, IdIdleFade, IdIdleOpacity, IdGlow, IdGlowAuto, IdGlowColor, IdBackground, IdColor2Auto,
    IdColor2, IdPicture, IdGlass, IdTint, IdTintColor, IdTintStrength,
    IdMergeOnDrop = 2600, IdWheelTabs, IdDragOpensTab, IdTabShape, IdTabWidth, IdTabAccent, IdTabAccentAuto, IdTabAccentColor,
    IdTabIcons, IdTabAdd, IdTabClose, IdTabLines, IdTabNew,
    IdTabLeftFirst = 2700, IdTabRightFirst = 2750, IdTabOwnFirst = 2800,   // + the tab's position (Tabs page: the frame's tabs)
};

const int kTitleSizes[] = {0, 8, 9, 10, 11, 12, 14, 16, 18, 20, 24, 28};
// Filters: the choices of "Hide items not changed for" (days) and "Hide files smaller than" (MB); 0 = off.
const int kOlderDays[] = {0, 1, 7, 30, 90, 365};
constexpr size_t kMaxMoreRows = 20;   // more folders listed on the Folder page
constexpr int kMaxTabRows = 40;       // tabs listed on the Tabs page (IdTab...First + position)
constexpr int kMaxPanelFolders = 21;  // folders listed in the frame panel (its folder + the more ones)
constexpr int kPanelPage = 99;        // the frame panel's "page" (not in the sidebar)
constexpr wchar_t kPopupClass[] = L"DeskFrames.SettingsPopup";
constexpr UINT WM_APP_FULLSETTINGS = WM_APP + 62;   // the frame panel's "All settings…": the settings window instead
const int kCleanupDays[] = {30, 60, 90, 180, 365};
const int kMinSizes[] = {0, 1, 10, 100, 1024};

template <size_t N> int ChoiceIndex(const int (&values)[N], int v) {
    for (size_t i = 0; i < N; ++i)
        if (values[i] == v) return (int)i;
    return 0;
}
const int kLabelSizes[] = {0, 8, 9, 10, 11, 12, 14, 16, 18, 20};

struct NavItem { const wchar_t* text; wchar_t glyph; };
const NavItem kNav[] = {
    {L"Appearance", 0xE790}, {L"Title bar", 0xE8D2}, {L"Tabs", 0xE7C4}, {L"Icons & text", 0xE8B9}, {L"Effects", 0xE706},
    {L"Folder", 0xE8B7}, {L"Behavior", 0xE713}, {L"Desktop", 0xE7F4}, {L"Quick-hide & Peek", 0xE890}, {L"Layouts", 0xE81E},
    {L"About", 0xE946},
};
static_assert(ARRAYSIZE(kNav) == SettingsWindow::PageCount, "a sidebar entry per page");
const wchar_t* const kSubtitles[] = {
    L"Background color, transparency and shape of your frames.",
    L"How the title bar looks and when it is shown.",
    L"Frames merged into one: how their tabs look, how frames become tabs, and a frame's tabs.",
    L"Icon size, labels, sorting and what a frame lists.",
    L"Motion and finishing touches: fades, a glow, glass, gradients and pictures, icon tint.",
    L"What a frame shows - a folder or icons from the desktop - its filters and its note.",
    L"How frames act when you use them, their notes, and starting with Windows. For all frames.",
    L"Drawing frames, desktop icons, where desktop item frames keep their files, clean-up.",
    L"Hide all frames at once - or bring them above your windows for a moment.",
    L"Save your frames and desktop icons as a layout, and keep frames in place when monitors change.",
    L"Version, updates and tips.",
};
static_assert(ARRAYSIZE(kSubtitles) == SettingsWindow::PageCount, "a subtitle per page");
// The sidebar's two groups: the frame pages, then the pages for all of DeskFrames (a small heading above each).
const wchar_t* const kNavGroups[] = {L"Frames", L"DeskFrames"};

enum class RowKind { Control, Slider, Edit, Wide, Text, Memo };   // Memo: an edit box of several lines, the row's width
// Text rows whose text changes while the page is shown (found by this number).
enum DynRow { DynNone = 0, DynRulePreview };
constexpr UINT_PTR kRulePreviewTimer = 7;

struct Row {
    RowKind kind = RowKind::Control;
    std::wstring label, desc;
    std::vector<HWND> ctls;   // right-aligned, left to right
    int ctlW = 0;             // forced width (DIP) for the first control
    HWND edit = nullptr;      // Edit rows: borderless EDIT inside a painted box
    int editW = 380;          // DIP
    std::wstring value;       // Slider rows: value text shown left of the slider
    RECT rc{}, editBox{}, valueRc{};
    int labelRight = 0;
    int dyn = DynNone;
    std::wstring hint;        // more about the option: an (i) after its name shows it when pointed at
    RECT hintRc{};
};

struct Section {
    std::wstring title;
    std::vector<Row> rows;
    RECT header{}, card{};
};

int CALLBACK FontEnumProc(const LOGFONTW* lf, const TEXTMETRICW*, DWORD, LPARAM lp) {
    if (lf->lfFaceName[0] != L'@') reinterpret_cast<std::vector<std::wstring>*>(lp)->push_back(lf->lfFaceName);
    return 1;
}

const std::vector<std::wstring>& FontFamilies() {
    static std::vector<std::wstring> fonts;
    if (fonts.empty()) {
        LOGFONTW lf{};
        lf.lfCharSet = DEFAULT_CHARSET;
        HDC dc = GetDC(nullptr);
        EnumFontFamiliesExW(dc, &lf, &FontEnumProc, reinterpret_cast<LPARAM>(&fonts), 0);
        ReleaseDC(nullptr, dc);
        auto less = [](const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; };
        auto same = [](const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) == 0; };
        std::sort(fonts.begin(), fonts.end(), less);
        fonts.erase(std::unique(fonts.begin(), fonts.end(), same), fonts.end());
    }
    return fonts;
}

int PresetIndex(COLORREF c) {
    for (int i = 0; i < kColorPresetCount; ++i)
        if (kColorPresets[i].color == c) return i;
    return -1;
}

std::wstring Pct(int v) { return std::to_wstring(v) + L"%"; }

void GdiText(Canvas& c, const std::wstring& t, RECT rc, HFONT f, COLORREF col, UINT fmt) {
    HDC dc = c.DC();
    HGDIOBJ old = SelectObject(dc, f);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, col);
    DrawTextW(dc, t.c_str(), (int)t.size(), &rc, fmt | DT_NOPREFIX);
    SelectObject(dc, old);
}

int TextHeight(HFONT f, const std::wstring& t, int width) {
    HDC dc = GetDC(nullptr);
    HGDIOBJ old = SelectObject(dc, f);
    RECT rc{0, 0, width, 0};
    DrawTextW(dc, t.c_str(), (int)t.size(), &rc, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
    return rc.bottom;
}

// ---- Updates card ----------------------------------------------------------------------------
std::wstring LastCheckedText() {
    const int64_t t = App::Get().Global().lastUpdateCheck;
    if (t <= 0) return std::wstring();
    const ULONGLONG ticks = ((ULONGLONG)t + 11644473600ULL) * 10000000ULL;   // 1970 -> 1601, 100 ns units
    const FILETIME ft{(DWORD)ticks, (DWORD)(ticks >> 32)};
    const std::wstring when = FormatDateTime(ft);
    return when.empty() ? std::wstring() : L"Last checked " + when;
}

// Title and detail line of the update status row.
std::pair<std::wstring, std::wstring> UpdateStatusText() {
    using update::State;
    const update::Updater& up = update::Updater::Get();
    const std::wstring current = update::VersionText(update::CurrentVersion());
    const std::wstring latest = update::VersionText(up.Latest().version);
    const std::wstring last = LastCheckedText();
    switch (up.GetState()) {
    case State::Checking:
        return {L"Checking for updates…", L"Asking GitHub for the newest version"};
    case State::UpToDate:
        return {L"DeskFrames is up to date", L"Version " + current + L" is the newest" + (last.empty() ? L"" : L"  ·  " + last)};
    case State::NoRelease:
        return {L"DeskFrames is up to date", L"No release has been published yet" + (last.empty() ? L"" : L"  ·  " + last)};
    case State::Failed:
        return {L"Could not check for updates", up.Error().empty() ? std::wstring(L"Please try again later") : up.Error()};
    case State::Available: {
        std::wstring detail = up.Error();
        if (detail.empty() && up.Latest().assetUrl.empty())
            detail = L"This release has no setup attached - you can download it from the release page";
        if (detail.empty()) {
            const std::wstring date = update::ShortDate(up.Latest().published);
            detail = L"You have version " + current + (date.empty() ? L"" : L"  ·  released " + date);
        }
        return {L"DeskFrames " + latest + L" is available", detail};
    }
    case State::Downloading: {
        const uint64_t got = up.Received(), total = up.Total();
        const int pct = total ? (int)std::min<uint64_t>(100, got * 100 / total) : 0;
        return {L"Downloading DeskFrames " + latest + L"…  " + std::to_wstring(pct) + L"%",
                total ? FormatByteSize(got) + L" of " + FormatByteSize(total) : FormatByteSize(got)};
    }
    case State::Starting:
        return {L"Starting the setup…", L"DeskFrames closes, installs version " + latest + L" and starts again"};
    default:
        return {L"You have version " + current, last.empty() ? std::wstring(L"See whether a newer version is available on GitHub") : last};
    }
}

// Notes of the release on offer (or of this version, once a check confirmed it is the newest).
bool ShowReleaseNotes() {
    using update::State;
    const update::Updater& up = update::Updater::Get();
    if (up.Latest().notes.empty()) return false;
    const State s = up.GetState();
    if (s == State::Available || s == State::Downloading || s == State::Starting) return true;
    return s == State::UpToDate && update::CompareVersions(up.Latest().version, update::CurrentVersion()) == 0;
}

// The Updates card is rebuilt when its rows or buttons change; otherwise only the status text changes.
int UpdateLayoutKey() {
    const update::Updater& up = update::Updater::Get();
    return (int)up.GetState() * 4 + (up.CanInstall() ? 1 : 0) + (ShowReleaseNotes() ? 2 : 0);
}

// Opens a web page from a release; anything that is not on github.com opens the project's releases.
void OpenWebPage(HWND owner, const std::wstring& url) {
    const bool github = _wcsnicmp(url.c_str(), L"https://github.com/", 19) == 0;
    ShellExecuteW(owner, L"open", github ? url.c_str() : DF_RELEASES_URL, nullptr, nullptr, SW_SHOWNORMAL);
}

class Impl {
public:
    HWND hwnd = nullptr, panel = nullptr;
    UINT dpi = 96;
    int page = SettingsWindow::PageAppearance;
    int target = 0;
    bool folderPageForDesktop = false;   // the Folder page was built for a desktop item frame
    bool folderPageOwnFolder = false;    // ... that keeps its files in a folder of its own
    bool folderPageForTab = false;       // ... for a tab of a tabbed frame
    std::vector<int> comboIds;
    std::vector<int> cleanupIds;   // the frames in the "Move them into" list (0 = a new one)
    int navHot = -1;
    bool navTracking = false;
    int scroll = 0, contentH = 0;
    double hue = 0, sat = 0, val = 0;
    bool loading = false;
    std::vector<Section> sections;
    std::vector<HWND> controls;
    std::unordered_map<int, HWND> ctl;
    HWND frameCombo = nullptr, resetLink = nullptr;
    RECT titleRc{}, subtitleRc{}, frameLabelRc{}, noteRc{};
    std::wstring note;
    Canvas canvas, panelCanvas;
    HBRUSH cardBrush = nullptr, whiteBrush = nullptr;
    HICON iconBig = nullptr, iconSmall = nullptr;
    int updateKey = -1, updateSec = -1, updateRow = -1;   // About page: what the Updates card was built for
    bool updateRefreshPosted = false;
    std::vector<std::wstring> peekChoices, hideChoices, notesChoices;   // shortcut combos: config text per entry
    std::vector<std::wstring> layoutNames;                // Layouts page: the saved layouts in the list
    std::wstring tabsKeyBuilt;                            // Tabs page: the frame's tabs it lists (TabsKey)
    std::wstring TabsKey() const;
    HWND hintTip = nullptr;                               // the hints' tooltip
    int tipTools = 0;                                     // ... its tools: one per hint shown (in row order)
    void SyncHints();                                     // the tooltip's tools follow the hints' places
    const wchar_t* HintText(int index) const;
    // The row just added gets a hint (call it before the next Sec(): that may move the sections).
    static void Hint(Section& s, const wchar_t* text) {
        if (!s.rows.empty()) s.rows.back().hint = text;
    }

    int P(int v) const { return MulDiv(v, (int)dpi, 96); }

    bool compact = false;      // the frame panel: no sidebar, a popup under a frame's gear button
    POINT anchor{};            // (its top right corner)
    bool Create(int frameId, int pg, bool asPanel = false, POINT at = POINT{});
    void BuildPanel();
    void FitPanel();           // the panel's size and place for its content
    void LoadTitleExtras(const FrameSettings& s);
    void SetEdit(int id, const std::wstring& text);   // (only when it differs: the caret stays where it is)
    void Destroy();
    void LayoutWindow();
    void SwitchPage(int pg);
    void BuildPage();
    void BuildAppearance();
    void BuildTitle();
    void BuildIcons();
    void BuildEffects();
    void BuildFolder();
    void BuildTabs();
    void BuildBehavior();
    void BuildDesktop();
    void BuildHide();
    void BuildLayouts();
    void BuildAbout();
    void BuildUpdates();
    void RefreshUpdates();
    void CommitRules();
    void CommitFilters();
    void SetDynText(int dyn, const std::wstring& desc);   // a Text row's text (the page is laid out again)
    void UpdateRulePreview();                              // what the typed rules would take from the desktop now
    void UpdateRuleOrderRow();
    void SaveLayout();
    HWND HotkeyCombo(int id, const std::wstring& current, std::vector<std::wstring>& choices);
    void FillFrameCombo();
    void LoadValues();
    void Layout();
    void PositionRow(Row& r);
    void UpdateScrollbar();
    void SetScroll(int y);
    void PaintSidebar(HDC dc);
    void PaintPanel(HDC dc);
    void OnCommand(int id, int code, HWND from);
    void CommitFolder();
    void SetColorFromHsv();
    void SetSliderTexts();
    void SetRowValue(int id, const std::wstring& text);
    void SetRowDesc(int id, const std::wstring& text);
    bool TargetIsDesktopFrame() const;
    bool TargetHasOwnFolder() const;
    bool TargetIsTab() const;
    bool FolderPageStale() const {
        return TargetIsDesktopFrame() != folderPageForDesktop || TargetHasOwnFolder() != folderPageOwnFolder || TargetIsTab() != folderPageForTab ||
               MoreFolderRows() != folderPageMore;
    }
    size_t MoreFolderRows() const { return target ? std::min(Cur().moreFolders.size(), kMaxMoreRows) : 0; }
    size_t folderPageMore = 0;   // rows built for the frame's more folders
    const FrameSettings& Cur() const;
    int NavAt(POINT pt) const;
    RECT NavRect(int i) const;
    bool PerFramePage() const { return page <= SettingsWindow::PageFolder; }

    // control helpers
    HWND Add(HWND h, int id) {
        if (!h) return nullptr;
        controls.push_back(h);
        ctl[id] = h;
        return h;
    }
    HWND C(int id) const {
        auto it = ctl.find(id);
        return it == ctl.end() ? nullptr : it->second;
    }
    HWND Combo(int id, const std::vector<std::wstring>& items) {
        HWND h = ui::CreateCombo(panel, id, P(200), P(320), ui::T().card);
        if (!h) return nullptr;
        for (const auto& s : items) SendMessageW(h, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s.c_str()));
        return Add(h, id);
    }
    HWND MemoCtl(int id) {
        HWND h = CreateWindowExW(0, WC_EDITW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_WANTRETURN | ES_AUTOVSCROLL,
                                 0, 0, P(200), P(60), panel, reinterpret_cast<HMENU>((INT_PTR)id), GetModuleHandleW(nullptr), nullptr);
        SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(ui::Font(ui::FontKind::Body, dpi)), FALSE);
        return Add(h, id);
    }
    HWND EditCtl(int id) {
        HWND h = CreateWindowExW(0, WC_EDITW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, 0, 0, P(200), P(20),
                                 panel, reinterpret_cast<HMENU>((INT_PTR)id), GetModuleHandleW(nullptr), nullptr);
        SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(ui::Font(ui::FontKind::Body, dpi)), FALSE);
        return Add(h, id);
    }
    Section& Sec(const std::wstring& title) {
        sections.push_back(Section{title, {}, {}, {}});
        return sections.back();
    }
    static Row MakeRow(RowKind kind, const std::wstring& label, const std::wstring& desc, std::vector<HWND> ctls) {
        Row r;
        r.kind = kind;
        r.label = label;
        r.desc = desc;
        r.ctls = std::move(ctls);
        return r;
    }
    bool IsCombo(HWND h) const {
        wchar_t cls[32] = {};
        GetClassNameW(h, cls, 32);
        return _wcsicmp(cls, WC_COMBOBOXW) == 0;
    }
    SIZE CtlSize(HWND h, int forcedDip) const {
        if (IsCombo(h)) {
            RECT r{};
            GetWindowRect(h, &r);   // the closed box (the drop-down height is set separately)
            return SIZE{P(forcedDip ? forcedDip : 220), RcH(r)};
        }
        SIZE s = ui::IdealSize(h);
        if (forcedDip) s.cx = P(forcedDip);
        return s;
    }
    void SetVal(int id, int v) { if (HWND h = C(id)) ui::SetValue(h, v); }
    int Val(int id) const { HWND h = C(id); return h ? ui::GetValue(h) : 0; }
    int ComboSel(int id) const { HWND h = C(id); return h ? (int)SendMessageW(h, CB_GETCURSEL, 0, 0) : -1; }
    void SetCombo(int id, int i) { if (HWND h = C(id)) SendMessageW(h, CB_SETCURSEL, (WPARAM)i, 0); }
    void Enable(int id, bool on) { if (HWND h = C(id)) EnableWindow(h, on); }
    void Update(const std::function<void(FrameSettings&)>& fn) { App::Get().UpdateFrames(target, fn); }

    static LRESULT CALLBACK MainProc(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK PanelProc(HWND, UINT, WPARAM, LPARAM);
};

Impl* g_impl = nullptr;

// ------------------------------------------------------------------------------------------
// Title bar previews for the "Show title bar" choice cards
// ------------------------------------------------------------------------------------------
void PaintTitlePreview(Canvas& c, int index, const RECT& a, UINT dpi, const FrameSettings& s) {
    auto P = [dpi](int v) { return MulDiv(v, (int)dpi, 96); };
    const int h = std::max(1, (int)RcH(a));
    c.FillRoundRectFn(a.left, a.top, a.right, a.bottom, (float)P(4), [&](int, int y) {
        return Premul(MixColor(RGB(40, 104, 170), RGB(23, 150, 150), (float)(y - a.top) / h), 255);
    });
    const RECT f{a.left + P(14), a.top + P(10), a.right - P(14), a.bottom - P(8)};
    const int bodyA = Clamp(s.opacity * 255 / 100, 70, 255);
    const int titleA = Clamp(bodyA + 60, 90, 255);
    const COLORREF tb = s.titleColorAuto ? MixColor(s.color, RGB(0, 0, 0), 0.22f) : s.titleColor;
    const int th = P(14);
    const float r = (float)P(std::min(4, s.radius));
    if (index != 2) {
        c.FillRoundRect(f.left, f.top, f.right, f.top + th, r, Premul(tb, titleA), CornerTop);
        c.FillRoundRect(f.left, f.top + th, f.right, f.bottom, r, Premul(s.color, bodyA), CornerBottom);
        const int bw = P(30), cx = (f.left + f.right) / 2;
        c.FillRoundRect(cx - bw / 2, f.top + th / 2 - P(2), cx + bw / 2, f.top + th / 2 + P(2), (float)P(2),
                        Premul(RGB(255, 255, 255), index == 1 ? 255 : 220));
    } else {
        c.FillRoundRect(f.left, f.top, f.right, f.bottom, r, Premul(s.color, bodyA));
        const int gw = P(16), cx = (f.left + f.right) / 2;
        c.FillRoundRect(cx - gw / 2, f.top + P(3), cx + gw / 2, f.top + P(5), 1.f, Premul(RGB(255, 255, 255), 140));
    }
    // a few "icons"
    const int top = f.top + (index != 2 ? th : P(8)) + P(6), sz = P(10), gap = P(8);
    for (int row = 0; row < 2; ++row)
        for (int col = 0; col < 3; ++col) {
            const int x = f.left + P(10) + col * (sz + gap), y = top + row * (sz + gap - P(2));
            if (x + sz > f.right - P(4) || y + sz > f.bottom - P(2)) continue;
            c.FillRoundRect(x, y, x + sz, y + sz, (float)P(2), Premul(RGB(255, 255, 255), 210));
        }
    if (index == 1) {   // mouse pointer over the title bar
        const int ox = (f.left + f.right) / 2 + P(16), oy = f.top + P(4);
        POINT pts[] = {{ox, oy}, {ox, oy + P(12)}, {ox + P(3), oy + P(9)}, {ox + P(5), oy + P(13)},
                       {ox + P(7), oy + P(12)}, {ox + P(5), oy + P(8)}, {ox + P(9), oy + P(8)}};
        HDC dc = c.DC();
        HGDIOBJ ob = SelectObject(dc, GetStockObject(WHITE_BRUSH));
        HGDIOBJ op = SelectObject(dc, GetStockObject(BLACK_PEN));
        Polygon(dc, pts, ARRAYSIZE(pts));
        SelectObject(dc, ob);
        SelectObject(dc, op);
    }
}

// ------------------------------------------------------------------------------------------
// Window lifetime
// ------------------------------------------------------------------------------------------
bool Impl::Create(int frameId, int pg, bool asPanel, POINT at) {
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{sizeof(wc)};
    if (!GetClassInfoExW(inst, kPopupClass, &wc)) {   // (the frame panel: a popup with a shadow)
        wc = WNDCLASSEXW{sizeof(wc)};
        wc.style = CS_DROPSHADOW;
        wc.lpfnWndProc = &Impl::MainProc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kPopupClass;
        RegisterClassExW(&wc);
    }
    if (!GetClassInfoExW(inst, kWndClass, &wc)) {
        wc = WNDCLASSEXW{sizeof(wc)};
        wc.lpfnWndProc = &Impl::MainProc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kWndClass;
        RegisterClassExW(&wc);
        WNDCLASSEXW pc{sizeof(pc)};
        pc.lpfnWndProc = &Impl::PanelProc;
        pc.hInstance = inst;
        pc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        pc.lpszClassName = kPanelClass;
        RegisterClassExW(&pc);
    }
    target = frameId;
    page = (pg >= 0 && pg < SettingsWindow::PageCount) ? pg : SettingsWindow::PageAppearance;
    if (asPanel) {   // the frame panel: under the frame's gear, sized to its content (FitPanel)
        compact = true;
        anchor = at;
        page = kPanelPage;
        hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_CONTROLPARENT, kPopupClass, L"Frame settings", WS_POPUP | WS_BORDER | WS_CLIPCHILDREN,
                               at.x - 300, at.y, 300, 300, nullptr, nullptr, inst, nullptr);
        if (!hwnd) return false;
        dpi = GetDpiForWindow(hwnd);
        panel = CreateWindowExW(WS_EX_CONTROLPARENT, kPanelClass, L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_CLIPCHILDREN, 0, 0, 10, 10, hwnd,
                                nullptr, inst, nullptr);
        cardBrush = CreateSolidBrush(ui::T().card);
        whiteBrush = CreateSolidBrush(RGB(255, 255, 255));
        FitPanel();      // (the width first: the rows are laid out for it)
        BuildPage();
        FitPanel();
        ShowWindow(hwnd, SW_SHOW);
        ForceForeground(hwnd);
        return true;
    }

    POINT pt;
    GetCursorPos(&pt);
    if (Frame* f = App::Get().FindFrame(frameId)) {
        const RECT fr = f->WindowRect();
        pt = POINT{(fr.left + fr.right) / 2, (fr.top + fr.bottom) / 2};
    }
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi);
    UINT mdpi = 96, dummy = 96;
    GetDpiForMonitor(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), MDT_EFFECTIVE_DPI, &mdpi, &dummy);
    const RECT wa = mi.rcWork;
    const int w = std::min(MulDiv(1000, (int)mdpi, 96), (int)RcW(wa) - 40);
    const int h = std::min(MulDiv(760, (int)mdpi, 96), (int)RcH(wa) - 40);
    hwnd = CreateWindowExW(WS_EX_APPWINDOW | WS_EX_CONTROLPARENT, kWndClass, L"DeskFrames Settings",
                           WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, wa.left + (RcW(wa) - w) / 2, wa.top + (RcH(wa) - h) / 2, w, h,
                           nullptr, nullptr, inst, nullptr);
    if (!hwnd) return false;
    dpi = GetDpiForWindow(hwnd);
    LoadIconMetric(inst, MAKEINTRESOURCEW(IDI_APP), LIM_LARGE, &iconBig);
    LoadIconMetric(inst, MAKEINTRESOURCEW(IDI_APP), LIM_SMALL, &iconSmall);
    SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(iconBig));
    SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(iconSmall));
    panel = CreateWindowExW(WS_EX_CONTROLPARENT, kPanelClass, L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_CLIPCHILDREN,
                            0, 0, 10, 10, hwnd, nullptr, inst, nullptr);
    cardBrush = CreateSolidBrush(ui::T().card);
    whiteBrush = CreateSolidBrush(RGB(255, 255, 255));
    LayoutWindow();
    BuildPage();
    ShowWindow(hwnd, SW_SHOW);
    ForceForeground(hwnd);
    return true;
}

void Impl::Destroy() {
    if (hwnd) DestroyWindow(hwnd);
}

int SidebarWidth(UINT dpi) { return MulDiv(268, (int)dpi, 96); }

void Impl::FitPanel() {
    if (!compact || !hwnd) return;
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST), &mi);
    const RECT wa = mi.rcWork;
    const int w = std::min(P(400), (int)RcW(wa) - P(16));
    const int border = 2 * GetSystemMetricsForDpi(SM_CXBORDER, dpi);
    RECT cur{};
    GetWindowRect(hwnd, &cur);
    if (RcW(cur) != w) {   // the width first: the content height depends on it
        SetWindowPos(hwnd, nullptr, 0, 0, w, std::max(P(200), (int)RcH(cur)), SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOMOVE);
        LayoutWindow();
        Layout();
    }
    const int h = std::max(P(120), std::min(contentH + border, (int)RcH(wa) - P(16)));
    int x = anchor.x - w, y = anchor.y + P(4);   // its right edge at the gear
    x = Clamp(x, (int)wa.left + P(8), std::max((int)wa.left + P(8), (int)wa.right - w - P(8)));
    if (y + h > wa.bottom - P(8)) y = std::max((int)wa.top + P(8), (int)wa.bottom - P(8) - h);
    SetWindowPos(hwnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    LayoutWindow();
    Layout();
    InvalidateRect(panel, nullptr, FALSE);
}

void Impl::LayoutWindow() {
    RECT rc;
    GetClientRect(hwnd, &rc);
    const int sw = compact ? 0 : SidebarWidth(dpi);
    MoveWindow(panel, sw, 0, std::max(1, (int)RcW(rc) - sw), RcH(rc), TRUE);
}

void Impl::SwitchPage(int pg) {
    if (pg == page) return;
    page = pg;
    scroll = 0;
    BuildPage();
    InvalidateRect(hwnd, nullptr, FALSE);
}

// ------------------------------------------------------------------------------------------
// Pages
// ------------------------------------------------------------------------------------------
void Impl::BuildPage() {
    loading = true;
    for (HWND c : controls) DestroyWindow(c);
    controls.clear();
    ctl.clear();
    sections.clear();
    note.clear();
    if (frameCombo) { DestroyWindow(frameCombo); frameCombo = nullptr; }
    if (resetLink) { DestroyWindow(resetLink); resetLink = nullptr; }

    if (PerFramePage()) {
        frameCombo = ui::CreateCombo(panel, IdFrameCombo, P(280), P(320), ui::T().bg);
        if (page != SettingsWindow::PageFolder) {
            resetLink = ui::CreateLink(panel, IdReset, L"Reset to defaults");
            ui::SetBackground(resetLink, ui::T().bg);
        }
        FillFrameCombo();
    }
    switch (page) {
    case SettingsWindow::PageAppearance: BuildAppearance(); break;
    case SettingsWindow::PageTitle: BuildTitle(); break;
    case SettingsWindow::PageIcons: BuildIcons(); break;
    case SettingsWindow::PageEffects: BuildEffects(); break;
    case SettingsWindow::PageFolder: BuildFolder(); break;
    case SettingsWindow::PageTabs: BuildTabs(); break;
    case SettingsWindow::PageBehavior: BuildBehavior(); break;
    case SettingsWindow::PageDesktop: BuildDesktop(); break;
    case SettingsWindow::PageHide: BuildHide(); break;
    case SettingsWindow::PageLayouts: BuildLayouts(); break;
    case kPanelPage: BuildPanel(); break;
    default: BuildAbout(); break;
    }
    LoadValues();
    Layout();
    InvalidateRect(panel, nullptr, TRUE);
}

void Impl::BuildAppearance() {
    std::vector<COLORREF> presets;
    for (int i = 0; i < kColorPresetCount; ++i) presets.push_back(kColorPresets[i].color);
    Section& bg = Sec(L"Background color");
    bg.rows.push_back(MakeRow(RowKind::Control, L"Color", L"",
                              {Add(ui::CreateSwatches(panel, IdSwatches, presets, -1), IdSwatches),
                               Add(ui::CreateButton(panel, IdCustomColor, L"Custom…"), IdCustomColor)}));
    bg.rows.push_back(MakeRow(RowKind::Slider, L"Hue", L"", {Add(ui::CreateSlider(panel, IdHue, 0, 360, 0, ui::SliderStyle::Hue), IdHue)}));
    bg.rows.push_back(MakeRow(RowKind::Slider, L"Saturation", L"", {Add(ui::CreateSlider(panel, IdSat, 0, 100, 0, ui::SliderStyle::Saturation), IdSat)}));
    bg.rows.push_back(MakeRow(RowKind::Slider, L"Brightness", L"", {Add(ui::CreateSlider(panel, IdBright, 0, 100, 0, ui::SliderStyle::Brightness), IdBright)}));
    bg.rows.push_back(MakeRow(RowKind::Slider, L"Opacity", L"",
                              {Add(ui::CreateSlider(panel, IdOpacity, 0, 100, 50, ui::SliderStyle::Alpha), IdOpacity)}));
    Hint(bg, L"How much of the wallpaper shows through. The title bar stays a little stronger, so its text stays readable.");
    bg.rows.push_back(MakeRow(RowKind::Control, L"Blur background", L"Blurs the wallpaper and icons behind the frame",
                              {Add(ui::CreateToggle(panel, IdBlur, true), IdBlur)}));
    Hint(bg, L"Windows' own blur, as behind the Start menu. It can't fade: while a frame fades in or out (Effects), the blur is "
             L"off for that moment.");
    Section& shape = Sec(L"Shape");
    shape.rows.push_back(MakeRow(RowKind::Slider, L"Corner radius", L"", {Add(ui::CreateSlider(panel, IdRadius, 0, 20, 8), IdRadius)}));
    shape.rows.push_back(MakeRow(RowKind::Control, L"Border", L"A thin outline around the frame",
                                 {Add(ui::CreateToggle(panel, IdBorder, true), IdBorder)}));
}

void Impl::BuildTitle() {
    Section& tt = Sec(L"Title");
    const bool desk = TargetIsDesktopFrame();
    Row te = MakeRow(RowKind::Edit, L"Text", desk ? L"Empty: “Desktop items”" : L"Empty: the folder's name", {});
    te.edit = EditCtl(IdTitleEdit);
    te.editW = 300;
    SendMessageW(te.edit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(desk ? L"Desktop items" : L"The folder's name"));
    tt.rows.push_back(std::move(te));
    tt.rows.push_back(MakeRow(RowKind::Control, L"Icon", L"The folder's icon, none, or an emoji",
                              {Add(ui::CreateSegmented(panel, IdTitleIconKind, {L"Folder", L"None", L"Emoji"}, 0), IdTitleIconKind)}));
    Hint(tt, L"Emoji: any emoji or symbol, drawn in color. Type or paste it into the box below - Win + . (period) opens Windows' "
             L"emoji panel. Frames with tabs show it on their tab too.");
    Row em = MakeRow(RowKind::Edit, L"Emoji", L"Type or paste one - Win + . opens the emoji panel", {});
    em.edit = EditCtl(IdTitleEmoji);
    em.editW = 120;
    SendMessageW(em.edit, EM_LIMITTEXT, 16, 0);
    tt.rows.push_back(std::move(em));
    tt.rows.push_back(MakeRow(RowKind::Control, L"Show the item count", L"After the name: Downloads · 12",
                              {Add(ui::CreateToggle(panel, IdTitleCount, false), IdTitleCount)}));
    Hint(tt, L"Counts what the frame shows right now - filters and hidden items left out.");
    Section& vis = Sec(L"Show the title bar");
    Row cards = MakeRow(RowKind::Wide, L"", L"", {Add(ui::CreateChoiceCards(panel, IdTitleMode, {L"Always", L"On mouseover", L"Never"}, 0,
        [this](Canvas& c, int i, const RECT& a, UINT d) { PaintTitlePreview(c, i, a, d, Cur()); }), IdTitleMode)});
    vis.rows.push_back(std::move(cards));

    std::vector<std::wstring> fonts{L"Default (same as labels)"};
    for (const auto& f : FontFamilies()) fonts.push_back(f);
    std::vector<std::wstring> sizes{L"Default"};
    for (int i = 1; i < (int)ARRAYSIZE(kTitleSizes); ++i) sizes.push_back(std::to_wstring(kTitleSizes[i]) + L" pt");
    Section& font = Sec(L"Font");
    Row r1 = MakeRow(RowKind::Control, L"Font", L"", {Combo(IdTitleFont, fonts)});
    r1.ctlW = 260;
    font.rows.push_back(std::move(r1));
    Row r2 = MakeRow(RowKind::Control, L"Size", L"", {Combo(IdTitleSize, sizes)});
    r2.ctlW = 140;
    font.rows.push_back(std::move(r2));
    font.rows.push_back(MakeRow(RowKind::Control, L"Bold", L"", {Add(ui::CreateToggle(panel, IdTitleBold, true), IdTitleBold)}));
    font.rows.push_back(MakeRow(RowKind::Control, L"Alignment", L"",
                                {Add(ui::CreateSegmented(panel, IdTitleAlign, {L"Left", L"Center", L"Right"}, 1), IdTitleAlign)}));
    font.rows.push_back(MakeRow(RowKind::Control, L"Italic", L"", {Add(ui::CreateToggle(panel, IdTitleItalic, false), IdTitleItalic)}));
    font.rows.push_back(MakeRow(RowKind::Control, L"UPPERCASE", L"", {Add(ui::CreateToggle(panel, IdTitleUpper, false), IdTitleUpper)}));
    font.rows.push_back(MakeRow(RowKind::Control, L"Letter spacing", L"",
                                {Add(ui::CreateSegmented(panel, IdTitleSpacing, {L"Normal", L"Wide", L"Wider"}, 0), IdTitleSpacing)}));

    Section& col = Sec(L"Colors");
    col.rows.push_back(MakeRow(RowKind::Control, L"Automatic background", L"A darker shade of the frame color",
                               {Add(ui::CreateColorButton(panel, IdTitleColor, RGB(0, 0, 0)), IdTitleColor),
                                Add(ui::CreateToggle(panel, IdTitleColorAuto, true), IdTitleColorAuto)}));
    col.rows.push_back(MakeRow(RowKind::Control, L"Automatic text color", L"White or black, whichever is easier to read",
                               {Add(ui::CreateColorButton(panel, IdTitleText, RGB(255, 255, 255)), IdTitleText),
                                Add(ui::CreateToggle(panel, IdTitleTextAuto, true), IdTitleTextAuto)}));
    Section& more = Sec(L"Size");
    more.rows.push_back(MakeRow(RowKind::Control, L"Height of the title bar", L"",
                                {Add(ui::CreateSegmented(panel, IdTitleBar, {L"Slim", L"Normal", L"Tall"}, 1), IdTitleBar)}));
    Hint(more, L"A frame with tabs: the strip of tabs under the title bar gets slim, normal or tall with it.");
}

void Impl::BuildPanel() {
    // One frame's quick settings, under its gear: its folders, its layout and sort - and the way to all its settings.
    const FrameSettings& s = Cur();
    const Frame* f = App::Get().FindFrame(target);
    if (f && !f->IsDesktopFrame() && !s.folder.empty()) {   // the folders it shows: on / off, Remove, Add
        Section& fo = Sec(L"Folders");
        const std::vector<std::wstring> all = f->AllFolders();
        for (int i = 0; i < (int)all.size() && i < kMaxPanelFolders; ++i) {
            std::wstring name = fileops::FileNameOf(all[i]);
            if (name.empty()) name = all[i];
            std::vector<HWND> ctls;
            if (all.size() > 1) ctls.push_back(Add(ui::CreateButton(panel, IdPanelForgetFirst + i, L"Remove"), IdPanelForgetFirst + i));
            ctls.push_back(Add(ui::CreateToggle(panel, IdPanelFolderOnFirst + i, true), IdPanelFolderOnFirst + i));
            fo.rows.push_back(MakeRow(RowKind::Control, name, all[i], std::move(ctls)));
        }
        fo.rows.push_back(MakeRow(RowKind::Control, L"Group by folder", L"Each folder's items under its name",
                                  {Add(ui::CreateToggle(panel, IdGroupByFolder, false), IdGroupByFolder)}));
        fo.rows.push_back(MakeRow(RowKind::Control, L"Show another folder here", L"",
                                  {Add(ui::CreateButton(panel, IdAlsoAdd, L"Add a folder…"), IdAlsoAdd)}));
    }
    std::vector<std::wstring> views, sorts;
    for (int i = 0; i < (int)ViewMode::Count; ++i) views.push_back(ViewModeName((ViewMode)i));
    for (int i = 0; i < (int)SortKey::Count; ++i) sorts.push_back(SortKeyName((SortKey)i));
    Section& vw = Sec(L"View");
    Row v = MakeRow(RowKind::Control, L"Layout", L"", {Combo(IdView, views)});
    v.ctlW = 190;
    vw.rows.push_back(std::move(v));
    Row so = MakeRow(RowKind::Control, L"Sort by", L"", {Combo(IdSort, sorts)});
    so.ctlW = 190;
    vw.rows.push_back(std::move(so));
    Section& more = Sec(L"Settings");
    more.rows.push_back(MakeRow(RowKind::Control, L"Title", L"Text, icon, font and colors",
                                {Add(ui::CreateButton(panel, IdPanelTitle, L"Title and look…"), IdPanelTitle)}));
    more.rows.push_back(MakeRow(RowKind::Control, L"Everything else", L"Effects, icons, filters, the note …",
                                {Add(ui::CreateButton(panel, IdPanelAll, L"All settings…"), IdPanelAll)}));
}

void Impl::SetEdit(int id, const std::wstring& text) {
    HWND e = C(id);
    if (!e) return;
    const int len = GetWindowTextLengthW(e);
    std::wstring cur((size_t)len + 1, L'\0');
    GetWindowTextW(e, cur.data(), len + 1);
    cur.resize((size_t)len);
    if (cur != text) SetWindowTextW(e, text.c_str());
}

void Impl::LoadTitleExtras(const FrameSettings& s) {
    SetVal(IdTitleCount, s.titleCount ? 1 : 0);
    const int kind = s.titleIcon.empty() ? 0 : (s.titleIcon == L"-" ? 1 : 2);
    SetVal(IdTitleIconKind, kind);
    if (C(IdTitleEmoji) && GetFocus() != C(IdTitleEmoji)) SetEdit(IdTitleEmoji, kind == 2 ? s.titleIcon : std::wstring());
    Enable(IdTitleEmoji, kind == 2 && target != 0);
    SetVal(IdTitleItalic, s.titleItalic ? 1 : 0);
    SetVal(IdTitleUpper, s.titleUpper ? 1 : 0);
    SetVal(IdTitleSpacing, Clamp(s.titleSpacing, 0, 2));
    SetVal(IdTitleBar, Clamp(s.titleBar, 0, 2));
}

void Impl::BuildIcons() {
    std::vector<std::wstring> views;
    for (int i = 0; i < (int)ViewMode::Count; ++i) views.push_back(ViewModeName((ViewMode)i));
    Section& view = Sec(L"View");
    Row v = MakeRow(RowKind::Control, L"Layout", L"", {Combo(IdView, views)});
    v.ctlW = 220;
    view.rows.push_back(std::move(v));
    view.rows.push_back(MakeRow(RowKind::Slider, L"Icon size", L"Or Ctrl + mouse wheel over a frame",
                                {Add(ui::CreateSlider(panel, IdIconSize, 16, 256, 48), IdIconSize)}));
    Hint(view, L"16 to 256 pixels. Ctrl + mouse wheel over a frame zooms step by step - below the smallest icons it switches to "
               L"the Small icons, List and Details views. Ctrl+0 resets it.");
    view.rows.push_back(MakeRow(RowKind::Control, L"Spacing", L"",
                                {Add(ui::CreateSegmented(panel, IdSpacing, {L"Compact", L"Normal", L"Wide"}, 1), IdSpacing)}));

    std::vector<std::wstring> fonts{L"Default (desktop font)"};
    for (const auto& f : FontFamilies()) fonts.push_back(f);
    std::vector<std::wstring> sizes{L"Default"};
    for (int i = 1; i < (int)ARRAYSIZE(kLabelSizes); ++i) sizes.push_back(std::to_wstring(kLabelSizes[i]) + L" pt");
    Section& lab = Sec(L"Labels");
    Row f = MakeRow(RowKind::Control, L"Font", L"", {Combo(IdLabelFont, fonts)});
    f.ctlW = 260;
    lab.rows.push_back(std::move(f));
    Row s = MakeRow(RowKind::Control, L"Size", L"", {Combo(IdLabelSize, sizes)});
    s.ctlW = 140;
    lab.rows.push_back(std::move(s));
    lab.rows.push_back(MakeRow(RowKind::Control, L"Text color", L"",
                               {Add(ui::CreateColorButton(panel, IdTextColor, RGB(255, 255, 255)), IdTextColor),
                                Add(ui::CreateSegmented(panel, IdTextMode, {L"Auto", L"Light", L"Dark", L"Custom"}, 0), IdTextMode)}));
    lab.rows.push_back(MakeRow(RowKind::Control, L"Text shadow", L"Keeps light text readable on bright wallpapers",
                               {Add(ui::CreateToggle(panel, IdLabelShadow, true), IdLabelShadow)}));
    lab.rows.push_back(MakeRow(RowKind::Control, L"Lines per name", L"How many lines a long name may use (icon views)",
                               {Add(ui::CreateSegmented(panel, IdLabelLines, {L"1", L"2", L"3"}, 1), IdLabelLines)}));

    std::vector<std::wstring> sorts;
    for (int i = 0; i < (int)SortKey::Count; ++i) sorts.push_back(SortKeyName((SortKey)i));
    Section& content = Sec(L"Content");
    Row so = MakeRow(RowKind::Control, L"Sort by", L"", {Combo(IdSort, sorts)});
    so.ctlW = 220;
    content.rows.push_back(std::move(so));
    content.rows.push_back(MakeRow(RowKind::Control, L"Descending order", L"", {Add(ui::CreateToggle(panel, IdSortDesc, false), IdSortDesc)}));
    content.rows.push_back(MakeRow(RowKind::Control, L"Folders first", L"", {Add(ui::CreateToggle(panel, IdFoldersFirst, true), IdFoldersFirst)}));
    content.rows.push_back(MakeRow(RowKind::Control, L"Show hidden items", L"", {Add(ui::CreateToggle(panel, IdShowHidden, false), IdShowHidden)}));
    content.rows.push_back(MakeRow(RowKind::Control, L"Show thumbnails", L"Picture previews instead of file icons",
                                   {Add(ui::CreateToggle(panel, IdThumbs, true), IdThumbs)}));
    Hint(content, L"Pictures, videos and documents show a small preview, as in Explorer, in the views with icons of 32 pixels or more.");
    content.rows.push_back(MakeRow(RowKind::Control, L"Always show file extensions", L"Otherwise the Windows setting is used",
                                   {Add(ui::CreateToggle(panel, IdShowExt, false), IdShowExt)}));
    Hint(content, L"Shows .txt, .pdf … at the end of file names even when Explorer hides them (Explorer → View → File name extensions).");
    content.rows.push_back(MakeRow(RowKind::Control, L"Folder sizes in the Details view", L"Worked out in the background",
                                   {Add(ui::CreateToggle(panel, IdFolderSizes, false), IdFolderSizes)}));
    Hint(content, L"Each folder's size is added up in the background and shown in the Size column. Very large folders take a moment; "
                  L"a size measured only in part shows as “at least”.");
}

void Impl::BuildEffects() {
    Section& mo = Sec(L"Motion  ·  all frames");
    mo.rows.push_back(MakeRow(RowKind::Control, L"Fade in and out", L"Frames appearing, hiding (quick-hide) and switching tabs",
                              {Add(ui::CreateToggle(panel, IdAnimFade, true), IdAnimFade)}));
    mo.rows.push_back(MakeRow(RowKind::Control, L"Smooth roll-up", L"Rolling a frame up or opening it slides - also the hover peek",
                              {Add(ui::CreateToggle(panel, IdAnimRoll, true), IdAnimRoll)}));
    mo.rows.push_back(MakeRow(RowKind::Control, L"Speed", L"",
                              {Add(ui::CreateSegmented(panel, IdAnimSpeed, {L"Fast", L"Normal", L"Slow"}, 1), IdAnimSpeed)}));
    Section& nu = Sec(L"Fade while not used");
    nu.rows.push_back(MakeRow(RowKind::Control, L"Fade the frame while the mouse is away", L"It comes back as soon as you point at it",
                              {Add(ui::CreateToggle(panel, IdIdleFade, false), IdIdleFade)}));
    Hint(nu, L"A moment after the mouse leaves the frame - and nothing else uses it: a menu, its note, its panel, Peek - it fades to "
             L"the amount below.");
    nu.rows.push_back(MakeRow(RowKind::Slider, L"How much stays visible", L"",
                              {Add(ui::CreateSlider(panel, IdIdleOpacity, 10, 90, 35, ui::SliderStyle::Accent), IdIdleOpacity)}));
    Section& gl = Sec(L"Hover glow");
    gl.rows.push_back(MakeRow(RowKind::Control, L"Light up the edge under the mouse", L"",
                              {Add(ui::CreateToggle(panel, IdGlow, false), IdGlow)}));
    gl.rows.push_back(MakeRow(RowKind::Control, L"Windows accent color", L"Or a color of your own",
                              {Add(ui::CreateColorButton(panel, IdGlowColor, RGB(90, 170, 255)), IdGlowColor),
                               Add(ui::CreateToggle(panel, IdGlowAuto, true), IdGlowAuto)}));
    Section& bg = Sec(L"Background");
    bg.rows.push_back(MakeRow(RowKind::Control, L"Fill", L"The frame's color and opacity are on the Appearance page",
                              {Add(ui::CreateSegmented(panel, IdBackground, {L"Color", L"Gradient", L"Picture"}, 0), IdBackground)}));
    Hint(bg, L"Gradient: from the frame's color down to a darker shade, or to a second color of your own. Picture: any picture "
             L"Windows can read, cut to fill the frame - the frame's opacity applies to it too.");
    bg.rows.push_back(MakeRow(RowKind::Control, L"Gradient: automatic second color", L"A darker shade of the frame color",
                              {Add(ui::CreateColorButton(panel, IdColor2, RGB(0, 0, 0)), IdColor2),
                               Add(ui::CreateToggle(panel, IdColor2Auto, true), IdColor2Auto)}));
    bg.rows.push_back(MakeRow(RowKind::Control, L"Picture", L" ", {Add(ui::CreateButton(panel, IdPicture, L"Choose…"), IdPicture)}));
    bg.rows.push_back(MakeRow(RowKind::Control, L"Glass shine", L"A soft shine at the top, a light edge and a fine grain",
                              {Add(ui::CreateToggle(panel, IdGlass, false), IdGlass)}));
    Section& ic = Sec(L"Icon tint");
    ic.rows.push_back(MakeRow(RowKind::Control, L"All icons in one color", L"A calm, even look - pick the color",
                              {Add(ui::CreateColorButton(panel, IdTintColor, RGB(110, 180, 255)), IdTintColor),
                               Add(ui::CreateToggle(panel, IdTint, false), IdTint)}));
    Hint(ic, L"Every icon in shades of one color: dark parts get a deep shade of it, light parts a light one. The strength mixes "
             L"it with the icons' own colors.");
    ic.rows.push_back(MakeRow(RowKind::Slider, L"Strength", L"",
                              {Add(ui::CreateSlider(panel, IdTintStrength, 10, 100, 100, ui::SliderStyle::Accent), IdTintStrength)}));
}

bool Impl::TargetIsTab() const {
    const Frame* f = App::Get().FindFrame(target);
    return f && f->IsTabbed();
}

bool Impl::TargetIsDesktopFrame() const {
    const Frame* f = App::Get().FindFrame(target);
    return f && f->IsDesktopFrame();
}

bool Impl::TargetHasOwnFolder() const {
    const Frame* f = App::Get().FindFrame(target);
    return f && f->HasOwnFolder();
}

void Impl::BuildFolder() {
    folderPageForDesktop = TargetIsDesktopFrame();
    folderPageForTab = TargetIsTab();
    Section& fr = Sec(L"Frame");   // (its title: the Title bar page)
    folderPageOwnFolder = TargetHasOwnFolder();
    if (folderPageForDesktop && folderPageOwnFolder) {
        fr.rows.push_back(MakeRow(RowKind::Control, L"Its folder", L" ",
                                  {Add(ui::CreateButton(panel, IdReturnAll, L"Put everything back on the desktop"), IdReturnAll)}));
        fr.rows.push_back(MakeRow(RowKind::Text, L"How it works",
                                  L"Drag icons from the desktop into the frame: the files move into the frame's own folder, so "
                                  L"nothing is hidden on the desktop. Drag them out onto the desktop - or right-click → Put back "
                                  L"on the desktop - to move them back. This PC, the Recycle Bin and other system icons stay "
                                  L"where they are: the frame gets a shortcut to them, and the icon on the desktop is hidden while "
                                  L"the shortcut is in the frame. With Sort by → Manual, items stay where you drop them.", {}));
    } else if (folderPageForDesktop) {
        fr.rows.push_back(MakeRow(RowKind::Control, L"Icons from the desktop", L" ",
                                  {Add(ui::CreateButton(panel, IdReturnAll, L"Put all back on the desktop"), IdReturnAll)}));
        fr.rows.push_back(MakeRow(RowKind::Text, L"How it works",
                                  L"Drag icons from the desktop into the frame, and drag them out (or right-click → Put back "
                                  L"on the desktop) to return them. The files stay in your Desktop folder; while the frame "
                                  L"holds an icon it is hidden from the desktop itself. Files dropped from other folders are "
                                  L"moved or copied to the desktop, like dropping them on the desktop. With Sort by → Manual, "
                                  L"icons stay where you drop them: drag them inside the frame to arrange them.", {}));
    } else {
        Row f = MakeRow(RowKind::Edit, L"Folder", L"", {Add(ui::CreateButton(panel, IdBrowse, L"Browse…"), IdBrowse)});
        f.edit = EditCtl(IdFolderEdit);
        f.editW = 420;
        fr.rows.push_back(std::move(f));
        // More folders in the same frame: their items side by side, a small badge shows where each one is.
        folderPageMore = MoreFolderRows();
        for (size_t i = 0; i < folderPageMore; ++i) {
            const int id = IdAlsoRemoveFirst + (int)i;
            const std::wstring& path = Cur().moreFolders[i];   // (its name first: a long path is cut at the end)
            const std::wstring name = fileops::FileNameOf(path);
            fr.rows.push_back(MakeRow(RowKind::Control, L"Also shown here: " + (name.empty() ? path : name), path,
                                      {Add(ui::CreateButton(panel, id, L"Remove"), id)}));
        }
        fr.rows.push_back(MakeRow(RowKind::Control, L"Show another folder in this frame too",
                                  L"Side by side - a small badge shows which folder an item is in",
                                  {Add(ui::CreateButton(panel, IdAlsoAdd, L"Add a folder…"), IdAlsoAdd)}));
        Hint(fr, L"The frame shows the items of all its folders together. New files and things dropped on the frame go into "
                 L"the first folder. Turn a folder off and on in the frame's panel (the gear in its title bar).");
        if (folderPageMore > 0)
            fr.rows.push_back(MakeRow(RowKind::Control, L"Group by folder", L"Each folder's items under its name",
                                      {Add(ui::CreateToggle(panel, IdGroupByFolder, false), IdGroupByFolder)}));
    }
    const Frame* tf = App::Get().FindFrame(target);
    const bool tab = tf && tf->IsTabbed();
    fr.rows.push_back(MakeRow(RowKind::Control, L"", tab ? L"This frame is a tab: removing it keeps the other tabs" : L"",
                              {Add(ui::CreateButton(panel, IdOpenExplorer, L"Open in Explorer"), IdOpenExplorer),
                               Add(ui::CreateButton(panel, IdRemoveFrame, tab ? L"Remove tab" : L"Remove frame"), IdRemoveFrame)}));
    if (folderPageForDesktop) {   // (Sec() may move the sections: `fr` is not used below this point)
        // Sorting rules (like Fences' rules): new desktop items that match go into this frame by themselves.
        Section& ru = Sec(L"Sorting rules");
        Row r = MakeRow(RowKind::Edit, L"Keep these here", L"For new desktop items", {});
        r.edit = EditCtl(IdRules);
        r.editW = 400;
        SendMessageW(r.edit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"e.g. *.pdf; *.docx; Invoice*"));
        ru.rows.push_back(std::move(r));
        Hint(ru, L"File name patterns, separated by ;  - * stands for any text, ? for one character, and a pattern starting with ! "
                 L"leaves those out: *.pdf; !draft*. New items on the desktop that match move into this frame by themselves.");
        Row pv = MakeRow(RowKind::Text, L"On the desktop now", L" ", {});
        pv.dyn = DynRulePreview;
        ru.rows.push_back(std::move(pv));
        std::vector<std::wstring> groups{L"Add a group…"};
        for (const auto& g : rules::Groups()) groups.push_back(g.name);
        Row add = MakeRow(RowKind::Control, L"Add a group of file types", L"Documents, images, installers, shortcuts, folders …",
                          {Combo(IdRuleGroup, groups)});
        add.ctlW = 200;
        ru.rows.push_back(std::move(add));
        ru.rows.push_back(MakeRow(RowKind::Control, L"Rule order", L" ",
                                  {Add(ui::CreateButton(panel, IdRuleEarlier, L"Earlier"), IdRuleEarlier),
                                   Add(ui::CreateButton(panel, IdRuleLater, L"Later"), IdRuleLater)}));
        Hint(ru, L"When the rules of several frames match a new item, the frame that is checked first takes it.");
        ru.rows.push_back(MakeRow(RowKind::Control, L"Icons already on the desktop",
                                  L"Moves the ones that match a frame's rules into that frame",
                                  {Add(ui::CreateButton(panel, IdSortNow, L"Sort now"), IdSortNow)}));
    }
    // Filters: what the frame shows at its top level.
    Section& fi = Sec(L"Filters");
    Row so = MakeRow(RowKind::Edit, L"Show only", L"Matching files; folders stay", {});
    so.edit = EditCtl(IdFilterShowOnly);
    so.editW = 400;
    SendMessageW(so.edit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"e.g. *.pdf; *.docx  (empty: everything)"));
    fi.rows.push_back(std::move(so));
    Hint(fi, L"File name patterns, separated by ; (* is any text, ? one character). Filters work at the frame's top level - a "
             L"folder you open inside the frame shows everything.");
    Row hi = MakeRow(RowKind::Edit, L"Hide", L"Matching files and folders", {});
    hi.edit = EditCtl(IdFilterHide);
    hi.editW = 400;
    SendMessageW(hi.edit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"e.g. *.tmp; ~$*"));
    fi.rows.push_back(std::move(hi));
    Row od = MakeRow(RowKind::Control, L"Hide items not changed for", L"Not created or changed in that time",
                     {Combo(IdFilterOlder, {L"Off", L"1 day", L"1 week", L"1 month", L"3 months", L"1 year"})});
    od.ctlW = 160;
    fi.rows.push_back(std::move(od));
    Hint(fi, L"Uses the newer of the dates the item was made and last changed - a file you just downloaded counts as new.");
    Row ms = MakeRow(RowKind::Control, L"Hide files smaller than", L"", {Combo(IdFilterMinSize, {L"Off", L"1 MB", L"10 MB", L"100 MB", L"1 GB"})});
    ms.ctlW = 160;
    fi.rows.push_back(std::move(ms));
    fi.rows.push_back(MakeRow(RowKind::Control, L"Hide folders", L"Show files only", {Add(ui::CreateToggle(panel, IdFilterFilesOnly, false), IdFilterFilesOnly)}));
    Section& nt = Sec(L"Note");   // the frame's note: the note button at the left of its title bar shows it
    Row memo = MakeRow(RowKind::Memo, L"", L"", {});
    memo.edit = MemoCtl(IdNoteEdit);
    nt.rows.push_back(std::move(memo));
    std::vector<COLORREF> noteColors;
    for (int i = 0; i < kNoteColorCount; ++i) noteColors.push_back(kNoteColors[i].band);
    nt.rows.push_back(MakeRow(RowKind::Control, L"Color", L"", {Add(ui::CreateSwatches(panel, IdNoteColor, noteColors, 0), IdNoteColor)}));
    nt.rows.push_back(MakeRow(RowKind::Control, L"Pin it under the title bar", L"Otherwise it shows when you point at its button",
                              {Add(ui::CreateToggle(panel, IdNoteShow, false), IdNoteShow)}));
    Hint(nt, L"Pinned, the note is always shown in a strip under the title bar. Otherwise it opens in a card when you point at "
             L"the note button at the left of the title bar (Behavior page).");
    Section& nf = Sec(L"New frame");
    std::vector<std::wstring> smart{L"Choose…"};
    for (int i = 0; i < App::SmartCount; ++i) smart.push_back(App::SmartFrameName(i));
    Row sm = MakeRow(RowKind::Control, L"A smart frame", L"A ready-made view: newest files, large files, screenshots",
                     {Combo(IdSmartCombo, smart)});
    sm.ctlW = 200;
    nf.rows.push_back(std::move(sm));
    Hint(nf, L"Added this week: new files in Downloads and on the desktop. Recent downloads: the last 14 days. Large files: 100 MB "
             L"or more. Screenshots: your screenshots as pictures. They are ordinary frames - change anything afterwards.");
    nf.rows.push_back(MakeRow(RowKind::Control, L"Show a folder",
                              L"You can also right-click and drag on an empty part of the desktop",
                              {Add(ui::CreateButton(panel, IdNewFrame, L"New frame…", true), IdNewFrame)}));
    nf.rows.push_back(MakeRow(RowKind::Control, L"Keep icons from the desktop",
                              L"An empty frame - drag desktop icons into it",
                              {Add(ui::CreateButton(panel, IdNewDesktopFrame, L"New desktop items frame"), IdNewDesktopFrame)}));
}

void Impl::BuildTabs() {
    Section& mk = Sec(L"Making tabs  ·  all frames");
    mk.rows.push_back(MakeRow(RowKind::Control, L"Make tabs by dropping a frame onto another",
                              L"Drag a frame by its title bar onto another frame and let go",
                              {Add(ui::CreateToggle(panel, IdMergeOnDrop, true), IdMergeOnDrop)}));
    Hint(mk, L"While you drag, the frame under the mouse gets a blue outline and a tip says “Drop to add as a tab”. "
             L"Off: frames dragged over each other are only moved - handy if frames get merged by accident.");
    mk.rows.push_back(MakeRow(RowKind::Control, L"Mouse wheel over the tabs switches tabs", L"Also over the title bar of a frame with tabs",
                              {Add(ui::CreateToggle(panel, IdWheelTabs, true), IdWheelTabs)}));
    Hint(mk, L"Ctrl+Tab and Ctrl+Shift+Tab switch tabs too, when the frame has the keyboard (click into it first).");
    mk.rows.push_back(MakeRow(RowKind::Control, L"Hold a dragged item over a tab to open it", L"Dropping it on a tab always puts it into that tab",
                              {Add(ui::CreateToggle(panel, IdDragOpensTab, true), IdDragOpensTab)}));
    Hint(mk, L"When you drag files or icons onto a frame with tabs, holding them over a tab for a moment shows that tab - "
             L"so you can drop them exactly where they belong in it.");
    Section& lk = Sec(L"Look");
    lk.rows.push_back(MakeRow(RowKind::Control, L"Shape", L"Square: hard edges  ·  Flat: a line under the tab you see",
                              {Add(ui::CreateSegmented(panel, IdTabShape, {L"Rounded", L"Square", L"Flat"}, 0), IdTabShape)}));
    Hint(lk, L"Rounded and Square: the tab you see is joined to the frame's contents, like a browser's tab. Flat: all tabs sit "
             L"in the strip, and a line under it marks the tab you see.");
    lk.rows.push_back(MakeRow(RowKind::Control, L"Width", L"",
                              {Add(ui::CreateSegmented(panel, IdTabWidth, {L"Same for all", L"Fits the name"}, 0), IdTabWidth)}));
    Hint(lk, L"Same for all: every tab as wide as the longest name needs, like a browser's tabs. Fits the name: short names make "
             L"narrow tabs. Tabs that don't fit get narrower; with too many, ⌄ at the end of the strip lists them all.");
    lk.rows.push_back(MakeRow(RowKind::Control, L"Accent line on the tab you see", L"Along its top edge  ·  flat tabs: the line under it",
                              {Add(ui::CreateToggle(panel, IdTabAccent, false), IdTabAccent)}));
    lk.rows.push_back(MakeRow(RowKind::Control, L"Windows accent color", L"Or a color of your own",
                              {Add(ui::CreateColorButton(panel, IdTabAccentColor, RGB(0, 120, 215)), IdTabAccentColor),
                               Add(ui::CreateToggle(panel, IdTabAccentAuto, true), IdTabAccentAuto)}));
    Hint(lk, L"The accent color chosen in Windows (Settings → Personalization → Colors). Picking a color of your own with the "
             L"button also turns the accent line on.");
    Section& pa = Sec(L"Show on the tabs");
    pa.rows.push_back(MakeRow(RowKind::Control, L"Icons", L"The folder's icon, or the title's emoji",
                              {Add(ui::CreateToggle(panel, IdTabIcons, true), IdTabIcons)}));
    pa.rows.push_back(MakeRow(RowKind::Control, L"+ after the tabs", L"A new tab - also in the frame menu: New tab",
                              {Add(ui::CreateToggle(panel, IdTabAdd, true), IdTabAdd)}));
    Hint(pa, L"A new tab asks what to show, like a new frame: a folder, Desktop icons, or a smart frame (…).");
    pa.rows.push_back(MakeRow(RowKind::Control, L"× on the tab under the mouse", L"Removes that tab - it asks first",
                              {Add(ui::CreateToggle(panel, IdTabClose, true), IdTabClose)}));
    Hint(pa, L"Removing a tab never deletes files, and it can come back for 10 minutes (tray menu → Undo). Right-click a tab → "
             L"Remove tab does the same.");
    pa.rows.push_back(MakeRow(RowKind::Control, L"Lines between tabs", L"", {Add(ui::CreateToggle(panel, IdTabLines, true), IdTabLines)}));
    // The picked frame's tabs: move them, make one a frame of its own again, add one.
    Section& th = Sec(L"This frame's tabs");
    tabsKeyBuilt = TabsKey();
    const Frame* f = App::Get().FindFrame(target);
    if (!f) {
        th.rows.push_back(MakeRow(RowKind::Text, L"Choose a frame", L"Pick one frame at the top to see its tabs and move them.", {}));
    } else if (!f->IsTabbed()) {
        th.rows.push_back(MakeRow(RowKind::Control, L"This frame has no tabs yet", L"Drag another frame onto it by its title bar - or add a tab",
                                  {Add(ui::CreateButton(panel, IdTabNew, L"New tab"), IdTabNew)}));
    } else {
        const std::vector<Frame*> members = App::Get().GroupMembers(f->Group());
        for (int i = 0; i < (int)members.size() && i < kMaxTabRows; ++i) {
            const Frame* m = members[i];
            std::wstring where = m->NeedsFolder() ? std::wstring(L"Asks what to show")
                                                  : m->IsDesktopFrame() ? std::wstring(L"Desktop icons") : m->Settings().folder;
            if (m->IsActiveTab()) where = L"The tab you see  ·  " + where;
            std::wstring name = m->DisplayTitle();
            if (name.empty()) name = L"(no name)";
            th.rows.push_back(MakeRow(RowKind::Control, name, where,
                                      {Add(ui::CreateButton(panel, IdTabLeftFirst + i, L"Move left"), IdTabLeftFirst + i),
                                       Add(ui::CreateButton(panel, IdTabRightFirst + i, L"Move right"), IdTabRightFirst + i),
                                       Add(ui::CreateButton(panel, IdTabOwnFirst + i, L"Separate"), IdTabOwnFirst + i)}));
        }
        th.rows.push_back(MakeRow(RowKind::Control, L"Add a tab", L"It asks what to show", {Add(ui::CreateButton(panel, IdTabNew, L"New tab"), IdTabNew)}));
        Hint(th, L"Separate makes a tab a frame of its own again, next to this one. To rename a tab, pick it at the top and change "
                 L"its title on the Title bar page.");
    }
}

// The tabs the Tabs page lists (rebuilt when they change: moved, added, shown, renamed).
std::wstring Impl::TabsKey() const {
    const Frame* f = App::Get().FindFrame(target);
    if (!f) return L"-";
    if (!f->IsTabbed()) return L"0";
    std::wstring k;
    for (const Frame* m : App::Get().GroupMembers(f->Group()))
        k += std::to_wstring(m->Id()) + (m->IsActiveTab() ? L"*" : L"") + (m->NeedsFolder() ? L"?" : L"") + m->DisplayTitle() + L"|";
    return k;
}

void Impl::BuildBehavior() {
    Section& fr = Sec(L"Frames");
    fr.rows.push_back(MakeRow(RowKind::Control, L"Lock frames", L"Prevent moving and resizing", {Add(ui::CreateToggle(panel, IdLock, false), IdLock)}));
    Hint(fr, L"Locked frames can't be moved or resized; everything else works as usual - opening items, switching tabs, rolling up.");
    fr.rows.push_back(MakeRow(RowKind::Control, L"Snap to screen edges and other frames", L"",
                              {Add(ui::CreateToggle(panel, IdSnap, true), IdSnap)}));
    Hint(fr, L"While you move or resize a frame, its edges stick to the screen's edges and line up with other frames.");
    fr.rows.push_back(MakeRow(RowKind::Control, L"Expand collapsed frames on hover", L"A rolled-up frame opens while the mouse is over it",
                              {Add(ui::CreateToggle(panel, IdHoverExpand, true), IdHoverExpand)}));
    Hint(fr, L"Double-click a title bar to roll a frame up to just its title bar. With this on, pointing at it opens it for a look; "
             L"it rolls up again when the mouse leaves.");
    fr.rows.push_back(MakeRow(RowKind::Control, L"Double-click an empty spot inside a frame to open its folder in Explorer",
                              L"Also in the frame menu: Open in Explorer",
                              {Add(ui::CreateToggle(panel, IdOpenOnDblClick, true), IdOpenOnDblClick)}));
    fr.rows.push_back(MakeRow(RowKind::Control, L"Click the name of a selected item to rename it", L"As in Explorer: click, wait, click the name again",
                              {Add(ui::CreateToggle(panel, IdClickRename, true), IdClickRename)}));
    Hint(fr, L"A second, slow click on the name of the item that is already selected (not a double-click) lets you type a new name "
             L"after a moment. Not with several items selected, or the first click into a frame. F2 renames too.");
    Row ty = MakeRow(RowKind::Control, L"Typing in a frame", L"Jump to a name, or show only the matching items",
                     {Add(ui::CreateSegmented(panel, IdTypeInFrames, {L"Jumps to the item", L"Filters the items"}, 0), IdTypeInFrames)});
    fr.rows.push_back(std::move(ty));
    Hint(fr, L"Click into a frame and type. Jumps: the first item whose name starts with what you type is selected, as in Explorer. "
             L"Filters: only the items whose names contain it stay - Backspace takes a letter back, Esc shows everything again.");
    fr.rows.push_back(MakeRow(RowKind::Control, L"Labels and notes on icons", L"Right-click an icon in a frame: Label, Add a note",
                              {Add(ui::CreateToggle(panel, IdLabels, true), IdLabels)}));
    Hint(fr, L"A label is a colored dot on an icon; a note is a few words shown when you point at it. They stay with the file "
             L"when it moves between frames.");
    fr.rows.push_back(MakeRow(RowKind::Control, L"Offer Undo after removing a frame", L"A notification, and the tray menu for 10 minutes",
                              {Add(ui::CreateToggle(panel, IdUndoRemove, true), IdUndoRemove)}));
    Hint(fr, L"Undo brings back the frame (or tab) with its place, look, settings and icons - and files that were put back on the "
             L"desktop go back into its folder.");
    const GlobalSettings& g = App::Get().Global();
    Section& nn = Sec(L"Frame notes");
    nn.rows.push_back(MakeRow(RowKind::Control, L"Show a frame's note when pointing at its note button",
                              L"The button at the left of the title bar; otherwise a click opens the note",
                              {Add(ui::CreateToggle(panel, IdNoteHover, true), IdNoteHover)}));
    Hint(nn, L"A frame's note is written in a card like a sticky note: click the note button (or frame menu → Add a note to this "
             L"frame…). Its color, and pinning it under the title bar, are in the card and on the Folder page.");
    Row nk = MakeRow(RowKind::Control, L"Notes shortcut", L" ", {HotkeyCombo(IdNotesKey, g.notesKey, notesChoices)});
    nk.ctlW = 200;
    nn.rows.push_back(std::move(nk));
    Hint(nn, L"Shows every frame's note at once, over your windows. Press it again, press Esc or click elsewhere to hide them.");
    Section& st = Sec(L"Startup");
    st.rows.push_back(MakeRow(RowKind::Control, L"Start DeskFrames when I sign in", L"",
                              {Add(ui::CreateToggle(panel, IdAutostart, false), IdAutostart)}));
}

void Impl::BuildDesktop() {
    Section& dr = Sec(L"Drawing frames");
    dr.rows.push_back(MakeRow(RowKind::Control, L"Draw new frames by right-dragging on the desktop",
                              L"A normal right-click still opens the desktop menu",
                              {Add(ui::CreateToggle(panel, IdDrawToCreate, true), IdDrawToCreate)}));
    Hint(dr, L"Hold the right mouse button on an empty part of the desktop, drag a rectangle and let go. Draw it around desktop "
             L"icons and the new frame offers to keep them.");
    dr.rows.push_back(MakeRow(RowKind::Control, L"Choose what a drawn frame shows from a menu",
                              L"When you let go, a menu of the kinds of frame instead of the new frame's buttons",
                              {Add(ui::CreateToggle(panel, IdDrawMenu, false), IdDrawMenu)}));
    Hint(dr, L"Off: the new frame shows buttons - Desktop icons, Choose folder…, Documents … and … for smart frames. On: a menu "
             L"right where you let go; the frame appears once you pick, and closing the menu makes nothing.");
    Section& dk = Sec(L"Desktop icons");
    dk.rows.push_back(MakeRow(RowKind::Control, L"Keep desktop icons out from under frames",
                              L"Covered icons move to the nearest free spot (turns off “Auto arrange icons”)",
                              {Add(ui::CreateToggle(panel, IdPushIcons, true), IdPushIcons)}));
    Hint(dk, L"Desktop icons that a frame would cover move to the nearest free place on the desktop - also when a frame is moved "
             L"or made bigger. Windows' own “Auto arrange icons” would move them back, so it is turned off.");
    dk.rows.push_back(MakeRow(RowKind::Control, L"“Move to frame” in the desktop's right-click menu",
                              L"Right-click desktop icons → Move to frame (a small menu add-on, for you only)",
                              {Add(ui::CreateToggle(panel, IdMoveToMenu, true), IdMoveToMenu)}));
    Hint(dk, L"Adds Move to frame ▸ to the menu of desktop icons in Explorer, listing your desktop item frames. It is set up for "
             L"your user only - no administrator rights - and removed when you turn this off.");
    dk.rows.push_back(MakeRow(RowKind::Control, L"Desktop icon layout", L"Save the icon positions, or put them back later",
                              {Add(ui::CreateButton(panel, IdSaveIcons, L"Save"), IdSaveIcons),
                               Add(ui::CreateButton(panel, IdRestoreIcons, L"Restore"), IdRestoreIcons)}));
    Hint(dk, L"Handy before changing the screen resolution or plugging in a monitor: Restore puts every saved icon back where it was.");
    dk.rows.push_back(MakeRow(RowKind::Control, L"Desktop icons missing?",
                              L"Shows icons that are still hidden although no frame holds them (e.g. after a crash)",
                              {Add(ui::CreateButton(panel, IdRecoverIcons, L"Bring them back"), IdRecoverIcons)}));
    Section& di = Sec(L"Desktop item frames");
    di.rows.push_back(MakeRow(RowKind::Control, L"Keep their files", L"Switching moves their files",
                              {Add(ui::CreateSegmented(panel, IdDesktopStore, {L"In the frame's own folder", L"On the desktop"}, 0),
                                   IdDesktopStore)}));
    Hint(di, L"In the frame's own folder: an icon dropped into a frame really moves into a folder of that frame, so nothing has to "
             L"be hidden on the desktop. On the desktop: files stay in your Desktop folder and their icons are hidden there. "
             L"Switching converts every desktop item frame - it asks first.");
    const GlobalSettings& gs = App::Get().Global();
    di.rows.push_back(MakeRow(RowKind::Text, gs.desktopStore == DesktopStore::Folder ? L"In the frame's own folder" : L"On the desktop",
                              gs.desktopStore == DesktopStore::Folder
                                  ? L"Dropping an icon into a frame moves its file into the frame's folder in " + fileops::RootPath() +
                                        L" - nothing has to be hidden on the desktop, so nothing flashes. This PC, the Recycle Bin and "
                                        L"other system icons get a shortcut in the frame; their desktop icon is hidden with Windows' own "
                                        L"setting while the shortcut is there."
                                  : L"The files stay on the desktop, and DeskFrames hides their icons there. " + App::Get().IconHidingStatus(),
                              {}));
    Section& cu = Sec(L"Clean-up suggestions");
    cu.rows.push_back(MakeRow(RowKind::Control, L"Suggest moving old files off the desktop",
                              L"At most once a week, when 5 or more files have been lying there unused",
                              {Add(ui::CreateToggle(panel, IdCleanup, true), IdCleanup)}));
    Hint(cu, L"A notification offers to move files you haven't opened or changed for a while into a frame. You see the list "
             L"first, and nothing moves without your OK.");
    Row cd = MakeRow(RowKind::Control, L"Files not opened or changed for", L"Shortcuts and folders are left alone",
                     {Combo(IdCleanupDays, {L"30 days", L"60 days", L"90 days", L"180 days", L"1 year"})});
    cd.ctlW = 160;
    cu.rows.push_back(std::move(cd));
    Row cf = MakeRow(RowKind::Control, L"Move them into", L"", {Combo(IdCleanupFrame, {})});
    cf.ctlW = 240;
    cu.rows.push_back(std::move(cf));
    cu.rows.push_back(MakeRow(RowKind::Control, L"Clean up now", L"Shows which files, then moves them",
                              {Add(ui::CreateButton(panel, IdCleanupNow, L"Clean up…"), IdCleanupNow)}));
}

void Impl::BuildHide() {
    const GlobalSettings& g = App::Get().Global();
    Section& qh = Sec(L"Quick-hide");
    qh.rows.push_back(MakeRow(RowKind::Control, L"Double-click an empty spot of the desktop to hide or show all frames",
                              L"Quick-hide, like in Fences - also from the tray icon",
                              {Add(ui::CreateToggle(panel, IdQuickHide, true), IdQuickHide)}));
    Hint(qh, L"Double-click the desktop where there is no icon: all frames fade away; double-click again and they come back. "
             L"DeskFrames always starts with everything shown.");
    qh.rows.push_back(MakeRow(RowKind::Control, L"What quick-hide hides", L"Icons in frames always go too",
                              {Add(ui::CreateSegmented(panel, IdQuickHideIcons, {L"Frames only", L"Frames and desktop icons"}, 0),
                                   IdQuickHideIcons)}));
    Hint(qh, L"Frames and desktop icons: the whole desktop goes empty - only your wallpaper is left.");
    Row hk = MakeRow(RowKind::Control, L"Quick-hide shortcut", L" ", {HotkeyCombo(IdQuickHideKey, g.quickHideKey, hideChoices)});
    hk.ctlW = 200;
    qh.rows.push_back(std::move(hk));
    Hint(qh, L"Works from anywhere, also while windows cover the desktop.");
    Section& pk = Sec(L"Peek");
    Row pr = MakeRow(RowKind::Control, L"Peek shortcut", L" ", {HotkeyCombo(IdPeekKey, g.peekKey, peekChoices)});
    pr.ctlW = 200;
    pk.rows.push_back(std::move(pr));
    Hint(pk, L"All frames come above your windows for a moment, over a dimmed screen, so you can open something without "
             L"minimizing anything. Opening an item, a click elsewhere or Esc ends it. Also in the tray menu.");
}

// A shortcut choice list; `choices` gets the config text of every entry (the current one is added if it is
// not one of the usual choices).
HWND Impl::HotkeyCombo(int id, const std::wstring& current, std::vector<std::wstring>& choices) {
    choices = hotkeys::Choices();
    const std::wstring cur = hotkeys::ToConfig(hotkeys::Parse(current));
    if (!cur.empty() && std::find(choices.begin(), choices.end(), cur) == choices.end()) choices.push_back(cur);
    std::vector<std::wstring> texts;
    for (const auto& c : choices) texts.push_back(hotkeys::Display(hotkeys::Parse(c)));
    return Combo(id, texts);
}

void Impl::BuildLayouts() {
    Section& sv = Sec(L"Saved layouts");
    Row save = MakeRow(RowKind::Edit, L"Save the current layout", L"Frames and desktop icons",
                       {Add(ui::CreateButton(panel, IdLayoutSave, L"Save", true), IdLayoutSave)});
    save.edit = EditCtl(IdLayoutName);
    save.editW = 240;
    SendMessageW(save.edit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Name, e.g. Work"));
    SendMessageW(save.edit, EM_LIMITTEXT, 60, 0);
    sv.rows.push_back(std::move(save));
    Hint(sv, L"Saves every frame - its place, look, folders, tabs and settings - and where the desktop icons are, under a name.");
    layoutNames = layouts::Names();
    std::vector<std::wstring> names = layoutNames;
    if (names.empty()) names.push_back(L"(none yet)");
    Row list = MakeRow(RowKind::Control, L"Restore a layout", L"Replaces the current frames",
                       {Combo(IdLayoutList, names), Add(ui::CreateButton(panel, IdLayoutRestore, L"Restore"), IdLayoutRestore),
                        Add(ui::CreateButton(panel, IdLayoutDelete, L"Delete"), IdLayoutDelete)});
    list.ctlW = 220;
    sv.rows.push_back(std::move(list));
    Hint(sv, L"The saved frames take the place of the current ones, and the desktop icons go back where they were.");
    Section& mon = Sec(L"Monitors");
    mon.rows.push_back(MakeRow(RowKind::Control, L"Remember where frames are for each monitor setup",
                               L"Frames return to their places when you plug a monitor in or out",
                               {Add(ui::CreateToggle(panel, IdMonitorLayouts, true), IdMonitorLayouts)}));
    Hint(mon, L"For every set of monitors (laptop alone, at the desk with two screens …) DeskFrames remembers where the frames "
              L"were, and puts them back there when that set comes back.");
    Section& tip = Sec(L"Tip");
    tip.rows.push_back(MakeRow(RowKind::Text, L"Layouts in the tray menu",
                               L"Right-click the DeskFrames icon in the notification area → Layouts to switch between saved "
                               L"layouts without opening the settings.", {}));
}

void Impl::CommitFilters() {
    if (target == 0) return;
    auto text = [this](int id) {
        HWND e = C(id);
        if (!e) return std::wstring();
        wchar_t buf[2048] = {};
        GetWindowTextW(e, buf, ARRAYSIZE(buf));
        const std::wstring t = rules::Normalize(buf);
        if (t != buf) SetWindowTextW(e, t.c_str());
        return t;
    };
    const std::wstring only = text(IdFilterShowOnly), hide = text(IdFilterHide);
    if (only == Cur().showOnly && hide == Cur().hidePatterns) return;
    Update([only, hide](FrameSettings& s) {
        s.showOnly = only;
        s.hidePatterns = hide;
    });
}

void Impl::CommitRules() {
    HWND e = C(IdRules);
    if (!e || target == 0) return;
    wchar_t buf[2048] = {};
    GetWindowTextW(e, buf, ARRAYSIZE(buf));
    const std::wstring text = rules::Normalize(buf);
    if (text != buf) SetWindowTextW(e, text.c_str());
    if (text == Cur().rules) return;
    Update([text](FrameSettings& s) { s.rules = text; });
    UpdateRuleOrderRow();   // (a frame with rules now - or none any more)
}

void Impl::SetDynText(int dyn, const std::wstring& desc) {
    for (auto& s : sections)
        for (auto& r : s.rows)
            if (r.dyn == dyn && r.desc != desc) {
                r.desc = desc;
                Layout();   // (it may need another line)
                InvalidateRect(panel, nullptr, FALSE);
                return;
            }
}

static std::wstring Ordinal(int n) {
    const int t = n % 100, u = n % 10;
    const wchar_t* suffix = (t >= 11 && t <= 13) ? L"th" : u == 1 ? L"st" : u == 2 ? L"nd" : u == 3 ? L"rd" : L"th";
    return std::to_wstring(n) + suffix;
}

void Impl::UpdateRulePreview() {
    if (!C(IdRules)) return;
    std::wstring text;
    if (target) {
        wchar_t buf[2048] = {};
        GetWindowTextW(C(IdRules), buf, ARRAYSIZE(buf));
        text = buf;
    }
    std::wstring desc;
    if (target == 0) {
        desc = L"Choose one frame above to see what its rules take.";
    } else if (rules::Split(text).empty()) {
        desc = L"Type file name patterns above: * stands for any text, ? for one character. A pattern that starts with ! "
               L"leaves those out, e.g. *.pdf; !draft*";
    } else {
        const App::RulePreview p = App::Get().PreviewRules(target, text);
        auto list = [](const std::vector<std::wstring>& names) {
            std::wstring s;
            const size_t show = std::min<size_t>(names.size(), 4);
            for (size_t i = 0; i < show; ++i) s += (i ? L", " : L"") + names[i];
            if (names.size() > show) s += L" and " + std::to_wstring(names.size() - show) + L" more";
            return s;
        };
        if (p.mine.empty())
            desc = L"Nothing on the desktop matches now. New items that match will come here by themselves.";
        else
            desc = (p.mine.size() == 1 ? std::wstring(L"1 icon matches: ") : std::to_wstring(p.mine.size()) + L" icons match: ") +
                   list(p.mine) + L". Sort now brings them here.";
        if (!p.earlier.empty())
            desc += L" " + std::to_wstring(p.earlier.size()) + (p.earlier.size() == 1 ? L" more matches but goes" : L" more match but go") +
                    L" to “" + p.earlier.front().second + L"”, whose rules are checked first.";
    }
    SetDynText(DynRulePreview, desc);
}

void Impl::UpdateRuleOrderRow() {
    if (!C(IdRuleEarlier)) return;
    const std::vector<Frame*> order = App::Get().RuleFrames();
    const auto at = std::find_if(order.begin(), order.end(), [this](Frame* f) { return f->Id() == target; });
    const int n = (int)order.size(), i = at == order.end() ? -1 : (int)(at - order.begin());
    std::wstring desc;
    if (target == 0) desc = L"Choose one frame above";
    else if (i < 0) desc = n == 0 ? L"When several frames' rules match, the first one takes the icon" : L"Checked after the frames that have rules";
    else if (n == 1) desc = L"The only frame with rules";
    else desc = Ordinal(i + 1) + L" of " + std::to_wstring(n) + L" frames with rules - the first that matches takes the icon";
    SetRowDesc(IdRuleEarlier, desc);
    Enable(IdRuleEarlier, i > 0);
    Enable(IdRuleLater, i >= 0 && i < n - 1);
}

void Impl::SaveLayout() {
    HWND e = C(IdLayoutName);
    if (!e) return;
    wchar_t buf[256] = {};
    GetWindowTextW(e, buf, ARRAYSIZE(buf));
    std::wstring name = buf;
    while (!name.empty() && iswspace(name.back())) name.pop_back();
    while (!name.empty() && iswspace(name.front())) name.erase(0, 1);
    std::wstring error;
    if (!layouts::ValidName(name, &error)) {
        MessageBoxW(hwnd, error.c_str(), DF_PRODUCT_NAME, MB_OK | MB_ICONWARNING);
        SetFocus(e);
        return;
    }
    const bool exists = std::any_of(layoutNames.begin(), layoutNames.end(), [&](const std::wstring& n) { return _wcsicmp(n.c_str(), name.c_str()) == 0; });
    if (exists && MessageBoxW(hwnd, (L"Replace the saved layout “" + name + L"”?").c_str(), DF_PRODUCT_NAME,
                              MB_OKCANCEL | MB_ICONQUESTION) != IDOK)
        return;
    HCURSOR old = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    const bool ok = App::Get().SaveLayoutAs(name, error);
    SetCursor(old);
    if (!ok) {
        MessageBoxW(hwnd, error.c_str(), DF_PRODUCT_NAME, MB_OK | MB_ICONWARNING);
        return;
    }
    BuildPage();   // the list shows it now
    if (HWND list = C(IdLayoutList))
        for (size_t i = 0; i < layoutNames.size(); ++i)
            if (_wcsicmp(layoutNames[i].c_str(), name.c_str()) == 0) SendMessageW(list, CB_SETCURSEL, i, 0);
    InvalidateRect(hwnd, nullptr, FALSE);
}

void Impl::BuildAbout() {
    Section& a = Sec(L"DeskFrames");
    a.rows.push_back(MakeRow(RowKind::Text, L"DeskFrames " DF_VERSION_STR,
                             L"Folder frames for your desktop. Frames show the contents of a folder right on the desktop, "
                             L"and you can browse into subfolders without opening a window.", {}));
    a.rows.push_back(MakeRow(RowKind::Control, L"Project page", DF_HOMEPAGE_URL + 8,   // without "https://"
                             {Add(ui::CreateButton(panel, IdProjectPage, L"Open"), IdProjectPage)}));
    a.rows.push_back(MakeRow(RowKind::Control, L"Settings file", Config::FilePath(),
                             {Add(ui::CreateButton(panel, IdOpenConfig, L"Open folder"), IdOpenConfig)}));
    BuildUpdates();
    Section& tips = Sec(L"Tips");
    tips.rows.push_back(MakeRow(RowKind::Text, L"Creating frames",
                                L"Right-click and drag on an empty part of the desktop, then pick a folder - or choose "
                                L"“Desktop icons” for a frame that holds icons you drag in from the desktop. Draw the frame "
                                L"around desktop icons and it offers to keep them.", {}));
    tips.rows.push_back(MakeRow(RowKind::Text, L"Desktop item frames",
                                L"Drag icons from the desktop into the frame; drag them out to put them back. Where their "
                                L"files are kept is on the Desktop page: in the frame's own folder (nothing is hidden on the "
                                L"desktop) or on the desktop, with their icons hidden there. Icons stay where you drop them; "
                                L"drag them inside the frame to arrange them.", {}));
    tips.rows.push_back(MakeRow(RowKind::Text, L"Tabs",
                                L"Drag a frame by its title bar onto another frame and drop it there: they become tabs of one "
                                L"frame, in a strip under its title bar. Click a tab (or turn the mouse wheel over the tabs, or "
                                L"press Ctrl+Tab) to switch; drag a tab along the strip to move it, or out of the frame to make it "
                                L"a frame of its own again. The Tabs page changes how they look.", {}));
    tips.rows.push_back(MakeRow(RowKind::Text, L"Browsing",
                                L"Double-click a folder to open it inside the frame. Go back with the ↑ button, Backspace "
                                L"or the mouse back button.", {}));
    tips.rows.push_back(MakeRow(RowKind::Text, L"Zoom",
                                L"Hold Ctrl and turn the mouse wheel over a frame to change the icon size (Ctrl+0 resets it).", {}));
    tips.rows.push_back(MakeRow(RowKind::Text, L"Collapse, rename, remove",
                                L"Double-click a title bar to roll the frame up; hover over it to peek inside. Right-click a "
                                L"frame → Rename frame to name it, and use the × at the right of the title bar to remove it.", {}));
}

void Impl::BuildUpdates() {
    using update::State;
    const update::Updater& up = update::Updater::Get();
    Section& u = Sec(L"Updates");
    std::vector<HWND> buttons;
    switch (up.GetState()) {
    case State::Available:
        buttons.push_back(Add(ui::CreateButton(panel, IdReleasePage, L"Release page"), IdReleasePage));
        if (up.CanInstall()) buttons.push_back(Add(ui::CreateButton(panel, IdInstallUpdate, L"Update now", true), IdInstallUpdate));
        break;
    case State::Downloading:
        buttons.push_back(Add(ui::CreateButton(panel, IdCancelUpdate, L"Cancel"), IdCancelUpdate));
        break;
    case State::Starting:
        break;
    default:
        buttons.push_back(Add(ui::CreateButton(panel, IdCheckUpdates, L"Check for updates"), IdCheckUpdates));
        break;
    }
    const auto status = UpdateStatusText();
    updateSec = (int)sections.size() - 1;
    updateRow = (int)u.rows.size();
    u.rows.push_back(MakeRow(RowKind::Control, status.first, status.second, std::move(buttons)));
    if (ShowReleaseNotes()) {
        const bool offered = up.GetState() != State::UpToDate;
        u.rows.push_back(MakeRow(RowKind::Text,
                                 offered ? L"What's new in " + update::VersionText(up.Latest().version) : std::wstring(L"What's new in this version"),
                                 update::PlainNotes(up.Latest().notes), {}));
    }
    u.rows.push_back(MakeRow(RowKind::Control, L"Check for updates automatically",
                             L"Once a day, DeskFrames asks GitHub for the newest version number - nothing else is sent",
                             {Add(ui::CreateToggle(panel, IdAutoUpdate, true), IdAutoUpdate)}));
    Hint(u, L"A new version is announced with a notification; nothing is installed until you choose Update now.");
    updateKey = UpdateLayoutKey();
}

void Impl::RefreshUpdates() {
    if (page != SettingsWindow::PageAbout) return;
    if (UpdateLayoutKey() != updateKey) {   // other buttons or rows
        BuildPage();
        InvalidateRect(hwnd, nullptr, FALSE);
        return;
    }
    if (updateSec < 0 || updateSec >= (int)sections.size() || updateRow < 0 || updateRow >= (int)sections[updateSec].rows.size()) return;
    Row& r = sections[updateSec].rows[updateRow];
    auto status = UpdateStatusText();
    if (r.label != status.first || r.desc != status.second) {
        r.label = std::move(status.first);
        r.desc = std::move(status.second);
        InvalidateRect(panel, &r.rc, FALSE);
    }
}

void Impl::FillFrameCombo() {
    if (!frameCombo) return;
    SendMessageW(frameCombo, CB_RESETCONTENT, 0, 0);
    comboIds.clear();
    SendMessageW(frameCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"All frames"));
    comboIds.push_back(0);
    int sel = 0;
    bool found = target == 0;
    for (const auto& f : App::Get().Frames()) {
        std::wstring title = f->DisplayTitle();
        if (title.empty()) title = L"(no folder)";
        if (f->IsTabbed()) {   // "Downloads  -  tab 2 of 3"
            const auto members = App::Get().GroupMembers(f->Group());
            const auto pos = std::find(members.begin(), members.end(), f.get());
            title += L"  –  tab " + std::to_wstring((pos - members.begin()) + 1) + L" of " + std::to_wstring(members.size());
        }
        SendMessageW(frameCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(title.c_str()));
        comboIds.push_back(f->Id());
        if (f->Id() == target) { sel = (int)comboIds.size() - 1; found = true; }
    }
    if (!found) {   // the frame we were editing is gone
        target = comboIds.size() > 1 ? comboIds[1] : 0;
        sel = comboIds.size() > 1 ? 1 : 0;
    }
    SendMessageW(frameCombo, CB_SETCURSEL, (WPARAM)sel, 0);
}

const FrameSettings& Impl::Cur() const {
    const auto& frames = App::Get().Frames();
    if (Frame* f = App::Get().FindFrame(target)) return f->Settings();
    if (!frames.empty()) return frames.front()->Settings();
    static const FrameSettings defaults;
    return defaults;
}

void Impl::SetRowValue(int id, const std::wstring& text) {
    HWND h = C(id);
    if (!h) return;
    for (auto& s : sections)
        for (auto& r : s.rows)
            if (!r.ctls.empty() && r.ctls[0] == h && r.value != text) {
                r.value = text;
                InvalidateRect(panel, &r.valueRc, FALSE);
            }
}

void Impl::SetRowDesc(int id, const std::wstring& text) {
    HWND h = C(id);
    if (!h) return;
    for (auto& s : sections)
        for (auto& r : s.rows)
            if (std::find(r.ctls.begin(), r.ctls.end(), h) != r.ctls.end() && r.desc != text) {
                r.desc = text;
                InvalidateRect(panel, &r.rc, FALSE);
            }
}

void Impl::SetSliderTexts() {
    SetRowValue(IdHue, std::to_wstring(Val(IdHue)) + L"°");
    SetRowValue(IdSat, Pct(Val(IdSat)));
    SetRowValue(IdBright, Pct(Val(IdBright)));
    SetRowValue(IdOpacity, Pct(Val(IdOpacity)));
    SetRowValue(IdRadius, std::to_wstring(Val(IdRadius)) + L" px");
    SetRowValue(IdIconSize, std::to_wstring(Val(IdIconSize)) + L" px");
    SetRowValue(IdIdleOpacity, Pct(Val(IdIdleOpacity)));
    SetRowValue(IdTintStrength, Pct(Val(IdTintStrength)));
    for (int id : {IdHue, IdSat, IdBright, IdOpacity})
        if (HWND h = C(id)) ui::SetSliderContext(h, hue, sat, val);
}

void Impl::LoadValues() {
    loading = true;
    const FrameSettings& s = Cur();
    const GlobalSettings& g = App::Get().Global();
    const bool haveFrames = !App::Get().Frames().empty();
    switch (page) {
    case SettingsWindow::PageAppearance: {
        double h, sa, v;
        ui::RgbToHsv(s.color, h, sa, v);
        if (ui::HsvToRgb(hue, sat, val) != s.color) { hue = h; sat = sa; val = v; }   // keep hue for grays
        SetVal(IdSwatches, PresetIndex(s.color));
        SetVal(IdHue, (int)std::lround(hue));
        SetVal(IdSat, (int)std::lround(sat * 100));
        SetVal(IdBright, (int)std::lround(val * 100));
        SetVal(IdOpacity, s.opacity);
        SetVal(IdBlur, s.blur ? 1 : 0);
        SetVal(IdRadius, s.radius);
        SetVal(IdBorder, s.border ? 1 : 0);
        break;
    }
    case SettingsWindow::PageTitle: {
        SetVal(IdTitleMode, (int)s.titleMode);
        int fi = 0;
        const auto& fonts = FontFamilies();
        for (size_t i = 0; i < fonts.size(); ++i)
            if (_wcsicmp(fonts[i].c_str(), s.titleFont.c_str()) == 0) fi = (int)i + 1;
        SetCombo(IdTitleFont, fi);
        int si = 0;
        for (int i = 0; i < (int)ARRAYSIZE(kTitleSizes); ++i)
            if (kTitleSizes[i] == s.titleSize) si = i;
        SetCombo(IdTitleSize, si);
        SetVal(IdTitleBold, s.titleBold ? 1 : 0);
        SetVal(IdTitleAlign, (int)s.titleAlign);
        SetVal(IdTitleColorAuto, s.titleColorAuto ? 1 : 0);
        ui::SetColor(C(IdTitleColor), s.titleColorAuto ? MixColor(s.color, RGB(0, 0, 0), 0.22f) : s.titleColor);
        SetVal(IdTitleTextAuto, s.titleTextAuto ? 1 : 0);
        ui::SetColor(C(IdTitleText), s.titleTextColor);
        LoadTitleExtras(s);
        if (C(IdTitleEdit) && GetFocus() != C(IdTitleEdit)) SetEdit(IdTitleEdit, target ? s.title : std::wstring());
        break;
    }
    case SettingsWindow::PageEffects:
        SetVal(IdAnimFade, g.animFade ? 1 : 0);
        SetVal(IdAnimRoll, g.animRoll ? 1 : 0);
        SetVal(IdAnimSpeed, Clamp(g.animSpeed, 0, 2));
        SetVal(IdIdleFade, s.idleFade ? 1 : 0);
        SetVal(IdIdleOpacity, Clamp(s.idleOpacity, 10, 90));
        SetVal(IdGlow, s.glow ? 1 : 0);
        SetVal(IdGlowAuto, s.glowAuto ? 1 : 0);
        ui::SetColor(C(IdGlowColor), s.glowAuto ? ui::T().accent : s.glowColor);
        SetVal(IdBackground, Clamp((int)s.background, 0, (int)FrameBackground::Count - 1));
        SetVal(IdColor2Auto, s.color2Auto ? 1 : 0);
        ui::SetColor(C(IdColor2), s.color2Auto ? MixColor(s.color, RGB(0, 0, 0), 0.45f) : s.color2);
        SetRowDesc(IdPicture, s.picture.empty() ? std::wstring(L"None chosen yet") : fileops::FileNameOf(s.picture));
        SetVal(IdGlass, s.glass ? 1 : 0);
        SetVal(IdTint, s.tint ? 1 : 0);
        ui::SetColor(C(IdTintColor), s.tintColor);
        SetVal(IdTintStrength, Clamp(s.tintStrength, 10, 100));
        break;
    case kPanelPage: {
        if (const Frame* f = App::Get().FindFrame(target)) {
            const std::vector<std::wstring> all = f->AllFolders(), on = f->ShownFolders();
            for (int i = 0; i < (int)all.size() && i < kMaxPanelFolders; ++i) {
                const bool shown = std::any_of(on.begin(), on.end(), [&](const std::wstring& x) { return fileops::SamePath(x, all[i]); });
                SetVal(IdPanelFolderOnFirst + i, shown ? 1 : 0);
                Enable(IdPanelFolderOnFirst + i, all.size() > 1);   // (a single folder stays on)
            }
            SetVal(IdGroupByFolder, s.groupByFolder ? 1 : 0);
            Enable(IdGroupByFolder, on.size() > 1);
        }
        SetCombo(IdView, (int)s.view);
        SetCombo(IdSort, (int)s.sort);
        break;
    }
    case SettingsWindow::PageIcons: {
        SetCombo(IdView, (int)s.view);
        int dip = s.iconSize;
        if (!dip) dip = s.view == ViewMode::XLarge ? 96 : (s.view == ViewMode::Large || s.view == ViewMode::Tiles) ? 48 : (s.view == ViewMode::Medium ? 32 : 16);
        SetVal(IdIconSize, dip);
        SetVal(IdSpacing, s.spacing);
        int fi = 0;
        const auto& fonts = FontFamilies();
        for (size_t i = 0; i < fonts.size(); ++i)
            if (_wcsicmp(fonts[i].c_str(), s.labelFont.c_str()) == 0) fi = (int)i + 1;
        SetCombo(IdLabelFont, fi);
        int si = 0;
        for (int i = 0; i < (int)ARRAYSIZE(kLabelSizes); ++i)
            if (kLabelSizes[i] == s.labelSize) si = i;
        SetCombo(IdLabelSize, si);
        SetVal(IdTextMode, (int)s.text);
        ui::SetColor(C(IdTextColor), s.textColor);
        SetVal(IdLabelShadow, s.labelShadow ? 1 : 0);
        SetVal(IdLabelLines, Clamp(s.labelLines, 1, 3) - 1);
        SetCombo(IdSort, (int)s.sort);
        SetVal(IdSortDesc, s.sortDesc ? 1 : 0);
        SetVal(IdFoldersFirst, s.foldersFirst ? 1 : 0);
        SetVal(IdShowHidden, s.showHidden ? 1 : 0);
        SetVal(IdThumbs, s.thumbnails ? 1 : 0);
        SetVal(IdShowExt, s.showExtensions ? 1 : 0);
        SetVal(IdFolderSizes, s.folderSizes ? 1 : 0);
        break;
    }
    case SettingsWindow::PageFolder:
        if (HWND e = C(IdFolderEdit)) SetWindowTextW(e, target ? s.folder.c_str() : L"");
        if (HWND e = C(IdRules)) SetWindowTextW(e, target ? s.rules.c_str() : L"");
        if (HWND e = C(IdFilterShowOnly)) SetWindowTextW(e, target ? s.showOnly.c_str() : L"");
        if (HWND e = C(IdFilterHide)) SetWindowTextW(e, target ? s.hidePatterns.c_str() : L"");
        SetCombo(IdFilterOlder, target ? ChoiceIndex(kOlderDays, s.hideOlderDays) : 0);
        SetCombo(IdFilterMinSize, target ? ChoiceIndex(kMinSizes, s.minSizeMB) : 0);
        SetVal(IdFilterFilesOnly, target && s.filesOnly ? 1 : 0);
        SetVal(IdGroupByFolder, s.groupByFolder ? 1 : 0);
        if (C(IdNoteEdit) && GetFocus() != C(IdNoteEdit)) {
            std::wstring text;
            if (target)
                for (wchar_t ch : s.note) {
                    if (ch == L'\n') text += L'\r';
                    text += ch;
                }
            SetEdit(IdNoteEdit, text);
        }
        SetVal(IdNoteShow, s.notePinned ? 1 : 0);
        SetVal(IdNoteColor, Clamp(s.noteColor, 0, kNoteColorCount - 1));
        SetCombo(IdRuleGroup, 0);
        UpdateRulePreview();
        UpdateRuleOrderRow();
        if (C(IdReturnAll)) {
            if (IsFolderStore(s)) {   // the folder and what is in it
                const Frame* f = App::Get().FindFrame(target);
                const size_t n = f ? f->ItemNames().size() : 0;
                SetRowDesc(IdReturnAll, (s.folder.empty() ? std::wstring(L"(no folder)") : s.folder) + L"  ·  " +
                                            (n == 0 ? std::wstring(L"empty") : n == 1 ? std::wstring(L"1 item") : std::to_wstring(n) + L" items"));
            } else {
                const size_t n = s.items.size();
                SetRowDesc(IdReturnAll, n == 0 ? std::wstring(L"None yet - drag icons from the desktop into the frame")
                                      : n == 1 ? std::wstring(L"This frame holds 1 icon")
                                               : L"This frame holds " + std::to_wstring(n) + L" icons");
            }
        }
        break;
    case SettingsWindow::PageTabs:
        SetVal(IdMergeOnDrop, g.mergeOnDrop ? 1 : 0);
        SetVal(IdWheelTabs, g.wheelTabs ? 1 : 0);
        SetVal(IdDragOpensTab, g.dragOpensTab ? 1 : 0);
        SetVal(IdTabShape, Clamp(s.tabShape, 0, 2));
        SetVal(IdTabWidth, Clamp(s.tabWidth, 0, 1));
        SetVal(IdTabAccent, s.tabAccent ? 1 : 0);
        SetVal(IdTabAccentAuto, s.tabAccentAuto ? 1 : 0);
        ui::SetColor(C(IdTabAccentColor), s.tabAccentAuto ? ui::T().accent : s.tabAccentColor);
        SetVal(IdTabIcons, s.tabIcons ? 1 : 0);
        SetVal(IdTabAdd, s.tabAdd ? 1 : 0);
        SetVal(IdTabClose, s.tabClose ? 1 : 0);
        SetVal(IdTabLines, s.tabLines ? 1 : 0);
        if (TabsKey() != tabsKeyBuilt) PostMessageW(hwnd, WM_APP_REBUILD, 0, 0);   // (its tabs changed: listed again)
        break;
    case SettingsWindow::PageBehavior:
    case SettingsWindow::PageDesktop:
    case SettingsWindow::PageHide:
        SetVal(IdLock, g.locked ? 1 : 0);
        SetVal(IdSnap, g.snap ? 1 : 0);
        SetVal(IdHoverExpand, g.hoverExpand ? 1 : 0);
        SetVal(IdOpenOnDblClick, g.openOnDoubleClick ? 1 : 0);
        SetVal(IdClickRename, g.clickToRename ? 1 : 0);
        SetVal(IdTypeInFrames, g.typeToFilter ? 1 : 0);
        SetVal(IdLabels, g.labels ? 1 : 0);
        SetVal(IdUndoRemove, g.undoRemove ? 1 : 0);
        SetVal(IdCleanup, g.cleanup ? 1 : 0);
        SetVal(IdMoveToMenu, g.moveToMenu ? 1 : 0);
        SetCombo(IdCleanupDays, ChoiceIndex(kCleanupDays, g.cleanupDays));
        if (HWND cb = C(IdCleanupFrame)) {   // desktop item frames (the list changes with the frames)
            SendMessageW(cb, CB_RESETCONTENT, 0, 0);
            cleanupIds.assign(1, 0);
            SendMessageW(cb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"A new frame, “Old files”"));
            const Frame* cur = App::Get().CleanupTarget(false);
            int sel = 0;
            for (const auto& f : App::Get().Frames()) {
                if (!f->IsDesktopFrame() || f->NeedsFolder()) continue;
                if (f.get() == cur) sel = (int)cleanupIds.size();
                cleanupIds.push_back(f->Id());
                SendMessageW(cb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(f->DisplayTitle().c_str()));
            }
            SetCombo(IdCleanupFrame, sel);
        }
        for (int id : {IdCleanupDays, IdCleanupFrame}) Enable(id, g.cleanup);
        SetVal(IdDrawToCreate, g.drawToCreate ? 1 : 0);
        SetVal(IdDrawMenu, g.drawMenu ? 1 : 0);
        Enable(IdDrawMenu, g.drawToCreate);
        SetVal(IdPushIcons, g.pushIcons ? 1 : 0);
        SetVal(IdDesktopStore, g.desktopStore == DesktopStore::Desktop ? 1 : 0);
        SetVal(IdAutostart, IsAutostartEnabled() ? 1 : 0);
        SetVal(IdQuickHide, g.quickHide ? 1 : 0);
        SetVal(IdQuickHideIcons, g.quickHideIcons ? 1 : 0);
        SetVal(IdNoteHover, g.noteHover ? 1 : 0);
        for (int which : {(int)App::HotkeyPeek, (int)App::HotkeyQuickHide, (int)App::HotkeyNotes}) {
            const bool peek = which == App::HotkeyPeek, hide = which == App::HotkeyQuickHide;
            const int cid = peek ? IdPeekKey : hide ? IdQuickHideKey : IdNotesKey;
            const std::vector<std::wstring>& choices = peek ? peekChoices : hide ? hideChoices : notesChoices;
            const std::wstring cur = hotkeys::ToConfig(hotkeys::Parse(peek ? g.peekKey : hide ? g.quickHideKey : g.notesKey));
            const auto it = std::find(choices.begin(), choices.end(), cur);
            SetCombo(cid, it == choices.end() ? 0 : (int)(it - choices.begin()));
            std::wstring desc = peek ? L"All frames above your windows until you click elsewhere"
                              : hide ? L"Hides or shows all frames, like the double-click"
                                     : L"Shows the notes of all frames, over your windows";
            if (App::Get().HotkeyTaken(which)) desc = L"Another program uses this shortcut - choose another";
            SetRowDesc(cid, desc);
        }
        break;
    case SettingsWindow::PageLayouts:
        SetVal(IdMonitorLayouts, g.monitorLayouts ? 1 : 0);
        SetCombo(IdLayoutList, 0);
        Enable(IdLayoutList, !layoutNames.empty());
        Enable(IdLayoutRestore, !layoutNames.empty());
        Enable(IdLayoutDelete, !layoutNames.empty());
        break;
    case SettingsWindow::PageAbout:
        SetVal(IdAutoUpdate, g.autoUpdate ? 1 : 0);
        Enable(IdCheckUpdates, update::Updater::Get().GetState() != update::State::Checking);
        break;
    default:
        break;
    }
    // Enable state
    if (PerFramePage()) {
        for (HWND c : controls) EnableWindow(c, haveFrames);
        if (frameCombo) EnableWindow(frameCombo, haveFrames);
        if (resetLink) EnableWindow(resetLink, haveFrames);
        if (page == SettingsWindow::PageFolder) {
            const bool single = target != 0 && haveFrames;
            for (int id : {IdFolderEdit, IdBrowse, IdOpenExplorer, IdRemoveFrame, IdRules, IdRuleGroup, IdFilterShowOnly, IdFilterHide,
                           IdFilterOlder, IdFilterMinSize, IdFilterFilesOnly, IdNoteEdit, IdNoteShow, IdNoteColor, IdGroupByFolder})
                Enable(id, single);
            const Frame* tf = single ? App::Get().FindFrame(target) : nullptr;
            Enable(IdReturnAll, single && (IsFolderStore(s) ? (tf && !tf->ItemNames().empty()) : !s.items.empty()));
            Enable(IdNewFrame, true);
            Enable(IdNewDesktopFrame, true);
            note = !haveFrames ? L"You don't have any frames yet. Right-click and drag on an empty part of the desktop, or use New frame."
                 : (single ? L"" : L"Choose a single frame above to change its folder, filters or note.");
        } else {
            note = haveFrames ? (target == 0 ? L"Changes apply to all frames." : L"")
                              : L"You don't have any frames yet. Right-click and drag on an empty part of the desktop to create one.";
        }
        if (page == SettingsWindow::PageTitle && haveFrames) {
            Enable(IdTitleColor, !s.titleColorAuto);
            Enable(IdTitleText, !s.titleTextAuto);
            Enable(IdTitleEdit, target != 0);   // (each frame has its own title)
            Enable(IdTitleEmoji, target != 0 && Val(IdTitleIconKind) == 2);
        }
        if (page == SettingsWindow::PageEffects && haveFrames) {   // (picking a color turns its effect on)
            Enable(IdGlowAuto, s.glow);
            Enable(IdColor2Auto, s.background == FrameBackground::Gradient);
        }
        if (page == SettingsWindow::PageIcons && haveFrames) Enable(IdTextColor, s.text == TextMode::Custom);
        if (page == SettingsWindow::PageTabs && haveFrames) {
            Enable(IdTabAccentAuto, s.tabAccent);   // (picking a color turns the line on)
            if (const Frame* f = App::Get().FindFrame(target); f && f->IsTabbed()) {   // the first and the last tab go no further
                const int n = (int)App::Get().GroupMembers(f->Group()).size();
                Enable(IdTabLeftFirst, false);
                Enable(IdTabRightFirst + n - 1, false);
            }
            if (const Frame* f = App::Get().FindFrame(target)) Enable(IdTabNew, !f->NeedsFolder());
        }
    }
    SetSliderTexts();
    loading = false;
}

// ------------------------------------------------------------------------------------------
// Layout & scrolling
// ------------------------------------------------------------------------------------------
void Impl::PositionRow(Row& r) {
    const int pad = P(16);
    int x = r.rc.right - pad;
    const int cy = (r.rc.top + r.rc.bottom) / 2;
    auto place = [&](HWND h, int forcedDip) {
        const SIZE s = CtlSize(h, forcedDip);
        x -= s.cx;
        SetWindowPos(h, nullptr, x, cy - s.cy / 2, s.cx, IsCombo(h) ? P(320) : s.cy, SWP_NOZORDER | SWP_NOACTIVATE);
        x -= P(10);
    };
    switch (r.kind) {
    case RowKind::Wide:
        if (!r.ctls.empty()) {
            const SIZE s = ui::IdealSize(r.ctls[0]);
            SetWindowPos(r.ctls[0], nullptr, r.rc.left + pad, r.rc.top + P(14), s.cx, s.cy, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        r.labelRight = r.rc.left;
        break;
    case RowKind::Slider: {
        if (r.ctls.empty()) break;
        const int w = P(r.ctlW ? r.ctlW : 300);
        const SIZE s = ui::IdealSize(r.ctls[0]);
        x -= w;
        SetWindowPos(r.ctls[0], nullptr, x, cy - s.cy / 2, w, s.cy, SWP_NOZORDER | SWP_NOACTIVATE);
        r.valueRc = RECT{x - P(70), r.rc.top, x - P(10), r.rc.bottom};
        r.labelRight = r.valueRc.left - P(8);
        break;
    }
    case RowKind::Edit: {
        for (size_t i = r.ctls.size(); i-- > 0;) place(r.ctls[i], 0);
        const int minLeft = r.rc.left + P(160);
        const int bw = std::max(P(120), std::min(P(r.editW), x - minLeft));
        r.editBox = RECT{x - bw, cy - P(16), x, cy + P(16)};
        const int eh = TextHeight(ui::Font(ui::FontKind::Body, dpi), L"Ag", 1000) + P(2);
        if (r.edit)
            SetWindowPos(r.edit, nullptr, r.editBox.left + P(10), cy - eh / 2, bw - P(20), eh, SWP_NOZORDER | SWP_NOACTIVATE);
        r.labelRight = r.editBox.left - P(12);
        break;
    }
    case RowKind::Text:
        r.labelRight = r.rc.right - pad;
        break;
    case RowKind::Memo:   // the whole row: a box with the edit inside
        r.editBox = RECT{r.rc.left + pad, r.rc.top + P(12), r.rc.right - pad, r.rc.bottom - P(12)};
        if (r.edit)
            SetWindowPos(r.edit, nullptr, r.editBox.left + P(8), r.editBox.top + P(6), RcW(r.editBox) - P(12), RcH(r.editBox) - P(10),
                         SWP_NOZORDER | SWP_NOACTIVATE);
        r.labelRight = r.rc.left;
        break;
    default:
        for (size_t i = r.ctls.size(); i-- > 0;) place(r.ctls[i], i == 0 ? r.ctlW : 0);
        r.labelRight = x;
        break;
    }
}

void Impl::Layout() {
    RECT rc;
    GetClientRect(panel, &rc);
    const int W = RcW(rc);
    const HFONT body = ui::Font(ui::FontKind::Body, dpi);
    const int lineH = TextHeight(body, L"Ag", 1000);
    const int left = compact ? P(10) : P(36);
    const int right = compact ? std::max(left + P(100), W - P(10)) : std::max(left + P(320), std::min(W - P(36), left + P(880)));
    int y = (compact ? P(2) : P(26)) - scroll;
    if (compact) {   // (the frame panel: no page title)
        titleRc = subtitleRc = RECT{};
    } else {
        titleRc = RECT{left, y, right, y + P(40)};
        y += P(42);
        subtitleRc = RECT{left, y, right, y + P(22)};
        y += P(38);
    }
    if (frameCombo) {
        const int ch = CtlSize(frameCombo, 300).cy;
        frameLabelRc = RECT{left, y, left + P(70), y + ch};
        SetWindowPos(frameCombo, nullptr, left + P(64), y, P(300), P(320), SWP_NOZORDER | SWP_NOACTIVATE);
        if (resetLink) {
            const SIZE s = ui::IdealSize(resetLink);
            SetWindowPos(resetLink, nullptr, left + P(64) + P(300) + P(20), y + (ch - s.cy) / 2, s.cx, s.cy,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
        y += ch + P(16);
    }
    if (!note.empty()) {
        const int nh = TextHeight(ui::Font(ui::FontKind::Body, dpi), note, right - left);
        noteRc = RECT{left, y, right, y + nh};
        y += nh + P(16);
    } else {
        noteRc = RECT{};
    }
    for (Section& s : sections) {
        s.header = RECT{left, y, right, y + P(compact ? 22 : 24)};
        y += P(compact ? 26 : 30);
        const int cardTop = y;
        for (Row& r : s.rows) {
            int h = r.desc.empty() ? P(compact ? 42 : 54) : P(compact ? 52 : 64);
            if (r.kind == RowKind::Wide && !r.ctls.empty()) h = ui::IdealSize(r.ctls[0]).cy + P(28);
            if (r.kind == RowKind::Memo) h = 4 * TextHeight(ui::Font(ui::FontKind::Body, dpi), L"Ag", 1000) + P(44);
            if (r.kind == RowKind::Text)
                h = P(20) + TextHeight(ui::Font(ui::FontKind::BodyStrong, dpi), r.label, right - left - P(32)) +
                    P(4) + TextHeight(ui::Font(ui::FontKind::Body, dpi), r.desc, right - left - P(32)) + P(18);
            if (r.label.empty() && r.kind == RowKind::Control) h = P(56);
            r.rc = RECT{left, y, right, y + h};
            PositionRow(r);
            r.hintRc = RECT{};
            if (!r.hint.empty() && !r.label.empty() && (r.kind == RowKind::Control || r.kind == RowKind::Slider || r.kind == RowKind::Edit)) {
                // (i) right after the label (which gives up room for it): on its line, the upper one when there is a description
                const int lx = r.rc.left + P(18);
                const int lr = std::max(lx + P(40), r.labelRight - P(12)) - P(24);
                const int tw = std::min(ui::TextWidth(body, r.label), std::max(0, lr - lx));
                const int mid = (r.rc.top + r.rc.bottom) / 2;
                const int cy = r.desc.empty() ? mid : mid + P(1) - lineH / 2;
                r.hintRc = RECT{lx + tw + P(4), cy - P(10), lx + tw + P(24), cy + P(10)};
            }
            y += h;
        }
        s.card = RECT{left, cardTop, right, y};
        y += P(compact ? 14 : 30);
    }
    contentH = y + scroll + P(10);
    UpdateScrollbar();
    SyncHints();
}

// The hints' tooltip: a tool per (i) on the page, in row order - their rectangles follow the scrolling; the text comes
// from the rows when the tip shows (TTN_GETDISPINFO).
void Impl::SyncHints() {
    if (!panel) return;
    int n = 0;
    for (const Section& s : sections)
        for (const Row& r : s.rows) n += IsRectEmpty(&r.hintRc) ? 0 : 1;
    if (!hintTip && n == 0) return;
    if (!hintTip) {
        hintTip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP, CW_USEDEFAULT,
                              CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!hintTip) return;
        SendMessageW(hintTip, TTM_SETMAXTIPWIDTH, 0, P(380));
        SendMessageW(hintTip, TTM_SETDELAYTIME, TTDT_INITIAL, 200);
        SendMessageW(hintTip, TTM_SETDELAYTIME, TTDT_AUTOPOP, 30000);
    }
    TTTOOLINFOW ti{};
    ti.cbSize = sizeof(ti);
    ti.hwnd = panel;
    for (int i = n; i < tipTools; ++i) {   // fewer hints than before: the tools beyond them go
        ti.uId = (UINT_PTR)i;
        SendMessageW(hintTip, TTM_DELTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
    }
    int i = 0;
    for (const Section& s : sections)
        for (const Row& r : s.rows) {
            if (IsRectEmpty(&r.hintRc)) continue;
            ti.uFlags = TTF_SUBCLASS;
            ti.uId = (UINT_PTR)i;
            ti.rect = r.hintRc;
            ti.lpszText = LPSTR_TEXTCALLBACKW;
            SendMessageW(hintTip, i < tipTools ? TTM_NEWTOOLRECTW : TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
            ++i;
        }
    tipTools = n;
}

const wchar_t* Impl::HintText(int index) const {
    int i = 0;
    for (const Section& s : sections)
        for (const Row& r : s.rows) {
            if (IsRectEmpty(&r.hintRc)) continue;
            if (i++ == index) return r.hint.c_str();
        }
    return L"";
}

void Impl::UpdateScrollbar() {
    RECT rc;
    GetClientRect(panel, &rc);
    SCROLLINFO si{sizeof(si)};
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    si.nMin = 0;
    si.nMax = std::max(0, contentH - 1);
    si.nPage = (UINT)std::max(1, (int)RcH(rc));
    si.nPos = scroll;
    SetScrollInfo(panel, SB_VERT, &si, TRUE);
}

void Impl::SetScroll(int y) {
    RECT rc;
    GetClientRect(panel, &rc);
    const int maxS = std::max(0, contentH - (int)RcH(rc));
    y = Clamp(y, 0, maxS);
    if (y == scroll) return;
    scroll = y;
    Layout();
    InvalidateRect(panel, nullptr, FALSE);
    UpdateWindow(panel);
}

// ------------------------------------------------------------------------------------------
// Painting
// ------------------------------------------------------------------------------------------
RECT Impl::NavRect(int i) const {
    const int headings = i >= SettingsWindow::PageBehavior ? 2 : 1;   // (the groups' headings above it)
    const int top = P(76) + headings * P(30) + i * P(38);
    return RECT{P(10), top, SidebarWidth(dpi) - P(10), top + P(36)};
}

int Impl::NavAt(POINT pt) const {
    for (int i = 0; i < SettingsWindow::PageCount; ++i) {
        const RECT r = NavRect(i);
        if (PtInRect(&r, pt)) return i;
    }
    return -1;
}

void Impl::PaintSidebar(HDC dc) {
    RECT rc;
    GetClientRect(hwnd, &rc);
    const int w = SidebarWidth(dpi), h = RcH(rc);
    if (w <= 0 || h <= 0 || !canvas.Resize(w, h)) return;
    const ui::Theme& t = ui::T();
    canvas.Clear(Premul(t.bg, 255));
    for (int i = 0; i < SettingsWindow::PageCount; ++i) {
        const RECT r = NavRect(i);
        if (i == page) {
            canvas.FillRoundRect(r.left, r.top, r.right, r.bottom, (float)P(5), Premul(t.navSelected, 255));
            const int bh = P(16);
            canvas.FillRoundRect(r.left, (r.top + r.bottom - bh) / 2, r.left + P(3), (r.top + r.bottom + bh) / 2, 1.5f, Premul(t.accent, 255));
        } else if (i == navHot) {
            canvas.FillRoundRect(r.left, r.top, r.right, r.bottom, (float)P(5), Premul(t.navHover, 255));
        }
    }
    if (iconSmall) DrawIconEx(canvas.DC(), P(22), P(26), iconSmall, P(24), P(24), 0, nullptr, DI_NORMAL);
    GdiText(canvas, L"DeskFrames", RECT{P(56), P(20), w, P(50)}, ui::Font(ui::FontKind::BodyStrong, dpi), t.text,
            DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    GdiText(canvas, L"Settings", RECT{P(56), P(42), w, P(62)}, ui::Font(ui::FontKind::Small, dpi), t.textDim,
            DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    const bool glyphs = App::Get().HasGlyphFont();
    for (int g = 0; g < 2; ++g) {   // "Frames" above the frame pages, "DeskFrames" above the pages for everything
        const RECT first = NavRect(g == 0 ? 0 : SettingsWindow::PageBehavior);
        GdiText(canvas, kNavGroups[g], RECT{first.left + P(14), first.top - P(28), first.right, first.top - P(4)},
                ui::Font(ui::FontKind::Small, dpi), t.textDim, DT_LEFT | DT_BOTTOM | DT_SINGLELINE);
    }
    for (int i = 0; i < SettingsWindow::PageCount; ++i) {
        const RECT r = NavRect(i);
        if (glyphs)
            GdiText(canvas, std::wstring(1, kNav[i].glyph), RECT{r.left + P(14), r.top, r.left + P(40), r.bottom},
                    ui::Font(ui::FontKind::Glyph, dpi), t.text, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        GdiText(canvas, kNav[i].text, RECT{r.left + (glyphs ? P(46) : P(16)), r.top, r.right - P(6), r.bottom},
                ui::Font(i == page ? ui::FontKind::BodyStrong : ui::FontKind::Body, dpi), t.text,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    BitBlt(dc, 0, 0, w, h, canvas.DC(), 0, 0, SRCCOPY);
}

void Impl::PaintPanel(HDC dc) {
    RECT rc;
    GetClientRect(panel, &rc);
    if (RcW(rc) <= 0 || RcH(rc) <= 0 || !panelCanvas.Resize(RcW(rc), RcH(rc))) return;
    Canvas& c = panelCanvas;
    const ui::Theme& t = ui::T();
    c.Clear(Premul(t.bg, 255));
    const float cr = (float)P(7);
    // shapes first (GDI text last, it does not keep alpha)
    for (const Section& s : sections) {
        c.FillRoundRect(s.card.left, s.card.top, s.card.right, s.card.bottom, cr, Premul(t.card, 255));
        c.StrokeRoundRect(s.card.left, s.card.top, s.card.right, s.card.bottom, cr, Premul(t.cardBorder, 255));
        for (size_t i = 0; i + 1 < s.rows.size(); ++i) {
            const RECT& r = s.rows[i].rc;
            c.FillRect(r.left + 1, r.bottom - 1, r.right - 1, r.bottom, Premul(t.separator, 255));
        }
        for (const Row& r : s.rows) {
            if (r.kind != RowKind::Edit && r.kind != RowKind::Memo) continue;
            const bool focus = r.edit && GetFocus() == r.edit;
            const bool en = r.edit && IsWindowEnabled(r.edit);
            const RECT& b = r.editBox;
            c.FillRoundRect(b.left, b.top, b.right, b.bottom, (float)P(5), Premul(en ? RGB(255, 255, 255) : t.bg, 255));
            c.StrokeRoundRect(b.left, b.top, b.right, b.bottom, (float)P(5), Premul(t.controlBorder, 255));
            if (focus) c.FillRect(b.left + P(2), b.bottom - P(2), b.right - P(2), b.bottom, Premul(t.accent, 255));
        }
    }
    // text
    if (!compact) {
        GdiText(c, kNav[page].text, titleRc, ui::Font(ui::FontKind::Title, dpi), t.text, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        GdiText(c, kSubtitles[page], subtitleRc, ui::Font(ui::FontKind::Body, dpi), t.textDim, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    if (frameCombo)
        GdiText(c, L"Frame", frameLabelRc, ui::Font(ui::FontKind::Body, dpi), t.text, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    if (!note.empty())
        GdiText(c, note, noteRc, ui::Font(ui::FontKind::Body, dpi), t.textDim, DT_LEFT | DT_WORDBREAK);
    const HFONT body = ui::Font(ui::FontKind::Body, dpi), smallFont = ui::Font(ui::FontKind::Small, dpi);
    const HFONT strong = ui::Font(ui::FontKind::BodyStrong, dpi);
    const bool glyphs = App::Get().HasGlyphFont();
    for (const Section& s : sections) {
        GdiText(c, s.title, s.header, strong, t.text, DT_LEFT | DT_BOTTOM | DT_SINGLELINE);
        for (const Row& r : s.rows) {
            const int lx = r.rc.left + P(18);
            const int lr = std::max(lx + P(40), r.labelRight - P(12));
            if (r.kind == RowKind::Text) {
                const int th = TextHeight(strong, r.label, r.rc.right - r.rc.left - P(32));
                GdiText(c, r.label, RECT{lx, r.rc.top + P(14), r.rc.right - P(16), r.rc.top + P(14) + th}, strong, t.text, DT_LEFT | DT_WORDBREAK);
                GdiText(c, r.desc, RECT{lx, r.rc.top + P(18) + th, r.rc.right - P(16), r.rc.bottom}, body, t.textDim, DT_LEFT | DT_WORDBREAK);
                continue;
            }
            if (r.kind == RowKind::Wide || r.label.empty()) continue;
            const bool hint = !IsRectEmpty(&r.hintRc);
            const int labelR = hint ? r.hintRc.left : lr;
            if (hint)
                GdiText(c, glyphs ? std::wstring(1, (wchar_t)0xE946) : std::wstring(L"\x24D8"), r.hintRc,
                        glyphs ? ui::Font(ui::FontKind::GlyphSmall, dpi) : smallFont, t.textDim, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            if (r.desc.empty()) {
                GdiText(c, r.label, RECT{lx, r.rc.top, labelR, r.rc.bottom}, body, t.text, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            } else {
                const int mid = (r.rc.top + r.rc.bottom) / 2;
                GdiText(c, r.label, RECT{lx, r.rc.top, labelR, mid + P(1)}, body, t.text, DT_LEFT | DT_BOTTOM | DT_SINGLELINE | DT_END_ELLIPSIS);
                GdiText(c, r.desc, RECT{lx, mid + P(3), lr, r.rc.bottom}, smallFont, t.textDim,
                        DT_LEFT | DT_TOP | DT_SINGLELINE | (r.desc.find(L'\\') != std::wstring::npos ? DT_PATH_ELLIPSIS : DT_END_ELLIPSIS));
            }
            if (r.kind == RowKind::Slider && !r.value.empty())
                GdiText(c, r.value, r.valueRc, body, t.textDim, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        }
    }
    BitBlt(dc, 0, 0, RcW(rc), RcH(rc), c.DC(), 0, 0, SRCCOPY);
}

// ------------------------------------------------------------------------------------------
// Commands
// ------------------------------------------------------------------------------------------
void Impl::SetColorFromHsv() {
    const COLORREF c = ui::HsvToRgb(hue, sat, val);
    SetVal(IdSwatches, PresetIndex(c));
    SetSliderTexts();
    Update([c](FrameSettings& s) { s.color = c; });
}

void Impl::CommitFolder() {
    HWND e = C(IdFolderEdit);
    if (!e || target == 0) return;
    wchar_t buf[2048] = {};
    GetWindowTextW(e, buf, ARRAYSIZE(buf));
    std::wstring folder = buf;
    while (!folder.empty() && iswspace(folder.back())) folder.pop_back();
    while (!folder.empty() && iswspace(folder.front())) folder.erase(0, 1);
    if (folder == Cur().folder) return;
    if (folder.empty() || !shell::ParseName(folder)) {
        MessageBoxW(hwnd, L"That folder could not be found. Please choose an existing folder.", DF_PRODUCT_NAME, MB_OK | MB_ICONWARNING);
        SetWindowTextW(e, Cur().folder.c_str());
        return;
    }
    Update([folder](FrameSettings& s) { s.folder = folder; });
    App::Get().RequestIconSync();
}

bool PickColor(HWND owner, COLORREF& c) {
    CHOOSECOLORW cc{};
    cc.lStructSize = sizeof(cc);
    cc.hwndOwner = owner;
    cc.rgbResult = c;
    cc.lpCustColors = App::Get().CustomColors();
    cc.Flags = CC_FULLOPEN | CC_RGBINIT | CC_ANYCOLOR;
    if (!ChooseColorW(&cc)) return false;
    c = cc.rgbResult;
    return true;
}

void Impl::OnCommand(int id, int code, HWND from) {
    if (loading) return;
    App& app = App::Get();
    if (id >= IdAlsoRemoveFirst && id < IdAlsoRemoveFirst + (int)kMaxMoreRows) {   // a more folder: Remove
        const size_t i = (size_t)(id - IdAlsoRemoveFirst);
        if (code == BN_CLICKED && target) {
            Update([i](FrameSettings& s) {
                if (i < s.moreFolders.size()) s.moreFolders.erase(s.moreFolders.begin() + (ptrdiff_t)i);
            });
            PostMessageW(hwnd, WM_APP_REBUILD, 0, 0);
        }
        return;
    }
    const bool changed = code == ui::CN_CHANGED || code == ui::CN_COMMIT;
    const bool clicked = code == BN_CLICKED;
    const int v = from ? (IsCombo(from) ? (int)SendMessageW(from, CB_GETCURSEL, 0, 0) : ui::GetValue(from)) : 0;
    if (id >= IdPanelFolderOnFirst && id < IdPanelFolderOnFirst + kMaxPanelFolders) {   // the frame panel: a folder on / off
        if (changed && target) {
            Frame* f = app.FindFrame(target);
            if (f && !app.SetFolderShown(f, id - IdPanelFolderOnFirst, v != 0)) SetVal(id, 1);   // (the last one stays on)
            LoadValues();
        }
        return;
    }
    if (id >= IdTabLeftFirst && id < IdTabOwnFirst + kMaxTabRows) {   // the Tabs page: one of the frame's tabs
        if (clicked && target) {
            Frame* f = app.FindFrame(target);
            const std::vector<Frame*> members = f && f->IsTabbed() ? app.GroupMembers(f->Group()) : std::vector<Frame*>{};
            const int kind = (id - IdTabLeftFirst) / 50, i = (id - IdTabLeftFirst) % 50;   // (left, right, separate)
            if (i < (int)members.size()) {
                if (kind == 0) app.MoveTab(members[i], i - 1);
                else if (kind == 1) app.MoveTab(members[i], i + 1);
                else app.DetachTab(members[i]);
                app.SaveSoon();
            }
            PostMessageW(hwnd, WM_APP_REBUILD, 0, 0);
        }
        return;
    }
    if (id >= IdPanelForgetFirst && id < IdPanelForgetFirst + kMaxPanelFolders) {   // ... Remove (from its list)
        if (clicked && target) {
            app.RemoveFolderFrom(app.FindFrame(target), id - IdPanelForgetFirst);
            PostMessageW(hwnd, WM_APP_REBUILD, 0, 0);
        }
        return;
    }
    switch (id) {
    case IdTitleCount: if (changed) Update([v](FrameSettings& s) { s.titleCount = v != 0; }); break;
    case IdTitleItalic: if (changed) Update([v](FrameSettings& s) { s.titleItalic = v != 0; }); break;
    case IdTitleUpper: if (changed) Update([v](FrameSettings& s) { s.titleUpper = v != 0; }); break;
    case IdTitleSpacing: if (changed) Update([v](FrameSettings& s) { s.titleSpacing = Clamp(v, 0, 2); }); break;
    case IdTitleBar: if (changed) Update([v](FrameSettings& s) { s.titleBar = Clamp(v, 0, 2); }); break;
    case IdGroupByFolder: if (changed) Update([v](FrameSettings& s) { s.groupByFolder = v != 0; }); break;
    case IdNoteShow: if (changed && target) Update([v](FrameSettings& s) { s.notePinned = v != 0; }); break;
    case IdNoteColor:
        if (changed && target && v >= 0 && v < kNoteColorCount) Update([v](FrameSettings& s) { s.noteColor = v; });
        break;
    case IdNoteHover:
        if (changed) {
            app.Global().noteHover = v != 0;
            app.SaveSoon();
        }
        break;
    case IdPanelTitle:
        if (clicked) PostMessageW(hwnd, WM_APP_FULLSETTINGS, SettingsWindow::PageTitle, 0);
        break;
    // ---- tabs
    case IdMergeOnDrop:
    case IdWheelTabs:
    case IdDragOpensTab:
        if (changed) {
            GlobalSettings& g = app.Global();
            if (id == IdMergeOnDrop) g.mergeOnDrop = v != 0;
            else if (id == IdWheelTabs) g.wheelTabs = v != 0;
            else g.dragOpensTab = v != 0;
            app.SaveSoon();
        }
        break;
    case IdTabShape: if (changed) Update([v](FrameSettings& s) { s.tabShape = Clamp(v, 0, 2); }); break;
    case IdTabWidth: if (changed) Update([v](FrameSettings& s) { s.tabWidth = Clamp(v, 0, 1); }); break;
    case IdTabAccent:
    case IdTabAccentAuto:
    case IdTabIcons:
    case IdTabAdd:
    case IdTabClose:
    case IdTabLines:
        if (changed) {
            Update([id, v](FrameSettings& s) {
                const bool on = v != 0;
                if (id == IdTabAccent) s.tabAccent = on;
                else if (id == IdTabAccentAuto) s.tabAccentAuto = on;
                else if (id == IdTabIcons) s.tabIcons = on;
                else if (id == IdTabAdd) s.tabAdd = on;
                else if (id == IdTabClose) s.tabClose = on;
                else s.tabLines = on;
            });
            LoadValues();
        }
        break;
    case IdTabAccentColor:
        if (clicked) {
            COLORREF c = ui::GetColor(from);
            if (PickColor(hwnd, c)) {
                Update([c](FrameSettings& s) { s.tabAccentColor = c; s.tabAccentAuto = false; s.tabAccent = true; });
                LoadValues();
            }
        }
        break;
    case IdTabNew:
        if (clicked)
            if (Frame* f = app.FindFrame(target)) app.NewTab(f);   // (it is shown, and asks what to show)
        break;
    // ---- effects
    case IdAnimFade:
    case IdAnimRoll:
    case IdAnimSpeed:
        if (changed) {
            GlobalSettings& g = app.Global();
            if (id == IdAnimFade) g.animFade = v != 0;
            else if (id == IdAnimRoll) g.animRoll = v != 0;
            else g.animSpeed = Clamp(v, 0, 2);
            app.SaveSoon();
        }
        break;
    case IdIdleFade:
        if (changed) {
            Update([v](FrameSettings& s) { s.idleFade = v != 0; });
            LoadValues();
        }
        break;
    case IdIdleOpacity:
        if (changed) {
            SetSliderTexts();
            Update([v](FrameSettings& s) { s.idleOpacity = Clamp(v, 10, 90); });
        }
        break;
    case IdGlow:
    case IdGlowAuto:
    case IdGlass:
    case IdTint:
    case IdColor2Auto:
        if (changed) {
            Update([id, v](FrameSettings& s) {
                const bool on = v != 0;
                if (id == IdGlow) s.glow = on;
                else if (id == IdGlowAuto) s.glowAuto = on;
                else if (id == IdGlass) s.glass = on;
                else if (id == IdTint) s.tint = on;
                else s.color2Auto = on;
            });
            LoadValues();
        }
        break;
    case IdGlowColor:
    case IdColor2:
    case IdTintColor:
        if (clicked) {
            COLORREF c = ui::GetColor(from);
            if (PickColor(hwnd, c)) {
                Update([id, c](FrameSettings& s) {
                    if (id == IdGlowColor) { s.glowColor = c; s.glowAuto = false; s.glow = true; }
                    else if (id == IdColor2) { s.color2 = c; s.color2Auto = false; s.background = FrameBackground::Gradient; }
                    else { s.tintColor = c; s.tint = true; }
                });
                LoadValues();
            }
        }
        break;
    case IdTintStrength:
        if (changed) {
            SetSliderTexts();
            Update([v](FrameSettings& s) { s.tintStrength = Clamp(v, 10, 100); });
        }
        break;
    case IdBackground:
        if (changed) {
            if (v == (int)FrameBackground::Picture && Cur().picture.empty()) {   // no picture yet: one is chosen first
                std::wstring path;
                if (picture::Pick(hwnd, std::wstring(), path) && picture::Load(path))
                    Update([path](FrameSettings& s) { s.picture = path; s.background = FrameBackground::Picture; });
                else if (!path.empty())
                    MessageBoxW(hwnd, L"Windows cannot read this picture. Please choose another one.", DF_PRODUCT_NAME, MB_OK | MB_ICONINFORMATION);
            } else {
                Update([v](FrameSettings& s) { s.background = (FrameBackground)Clamp(v, 0, (int)FrameBackground::Count - 1); });
            }
            LoadValues();
        }
        break;
    case IdPicture:
        if (clicked) {
            std::wstring path;
            if (picture::Pick(hwnd, Cur().picture, path)) {
                if (picture::Load(path)) Update([path](FrameSettings& s) { s.picture = path; s.background = FrameBackground::Picture; });
                else MessageBoxW(hwnd, L"Windows cannot read this picture. Please choose another one.", DF_PRODUCT_NAME, MB_OK | MB_ICONINFORMATION);
                LoadValues();
            }
        }
        break;
    case IdTitleIconKind:
        if (changed && target) {
            std::wstring icon = v == 0 ? std::wstring() : (v == 1 ? std::wstring(L"-") : std::wstring());
            if (v == 2) {   // the emoji typed, or a star to start with
                wchar_t buf[32] = {};
                if (HWND e = C(IdTitleEmoji)) GetWindowTextW(e, buf, ARRAYSIZE(buf));
                icon = buf;
                if (icon.empty() || icon == L"-") {
                    icon = L"⭐";
                    loading = true;
                    SetEdit(IdTitleEmoji, icon);
                    loading = false;
                }
            }
            Update([icon](FrameSettings& s) { s.titleIcon = icon; });
            Enable(IdTitleEmoji, v == 2);
            if (v == 2 && C(IdTitleEmoji)) SetFocus(C(IdTitleEmoji));
        }
        break;
    case IdTitleEmoji:
        if (code == EN_CHANGE && target && Val(IdTitleIconKind) == 2) {
            wchar_t buf[32] = {};
            GetWindowTextW(from, buf, ARRAYSIZE(buf));
            std::wstring icon = buf;
            while (!icon.empty() && iswspace(icon.back())) icon.pop_back();
            while (!icon.empty() && iswspace(icon.front())) icon.erase(0, 1);
            if (icon == L"-") icon.clear();
            Update([icon](FrameSettings& s) { s.titleIcon = icon; });
        }
        if (code == EN_SETFOCUS || code == EN_KILLFOCUS) InvalidateRect(panel, nullptr, FALSE);
        break;
    case IdNoteEdit:
        if (code == EN_CHANGE && target) {   // (the note button and its card follow)
            const int len = GetWindowTextLengthW(from);
            std::wstring raw((size_t)len + 1, L'\0');
            GetWindowTextW(from, raw.data(), len + 1);
            raw.resize((size_t)len);
            std::wstring text;
            for (wchar_t ch : raw)
                if (ch != L'\r') text += ch;
            Update([text](FrameSettings& s) { s.note = text; });
        }
        if (code == EN_SETFOCUS || code == EN_KILLFOCUS) InvalidateRect(panel, nullptr, FALSE);
        break;
    case IdPanelAll:
        if (clicked) PostMessageW(hwnd, WM_APP_FULLSETTINGS, SettingsWindow::PageAppearance, 0);
        break;
    case IdFrameCombo:
        if (code == CBN_SELCHANGE && v >= 0 && v < (int)comboIds.size()) {
            target = comboIds[v];
            if (page == SettingsWindow::PageFolder && FolderPageStale()) {
                BuildPage();   // folder frames and desktop item frames have different rows
                InvalidateRect(hwnd, nullptr, FALSE);
                break;
            }
            LoadValues();
            Layout();
            InvalidateRect(panel, nullptr, FALSE);
        }
        break;
    case IdReset:
        if (clicked && MessageBoxW(hwnd, target ? L"Reset this frame's appearance and layout options to the defaults?"
                                                : L"Reset the appearance and layout options of all frames to the defaults?",
                                   DF_PRODUCT_NAME, MB_OKCANCEL | MB_ICONQUESTION) == IDOK) {
            Update([](FrameSettings& s) { ResetStyle(s); });
            LoadValues();
        }
        break;
    // ---- appearance
    case IdSwatches:
        if (changed && v >= 0 && v < kColorPresetCount) {
            const COLORREF c = kColorPresets[v].color;
            ui::RgbToHsv(c, hue, sat, val);
            SetVal(IdHue, (int)std::lround(hue));
            SetVal(IdSat, (int)std::lround(sat * 100));
            SetVal(IdBright, (int)std::lround(val * 100));
            SetSliderTexts();
            Update([c](FrameSettings& s) { s.color = c; });
        }
        break;
    case IdCustomColor:
        if (clicked) {
            COLORREF c = Cur().color;
            if (PickColor(hwnd, c)) {
                ui::RgbToHsv(c, hue, sat, val);
                LoadValues();
                Update([c](FrameSettings& s) { s.color = c; });
                LoadValues();
            }
        }
        break;
    case IdHue: if (changed) { hue = v; SetColorFromHsv(); } break;
    case IdSat: if (changed) { sat = v / 100.0; SetColorFromHsv(); } break;
    case IdBright: if (changed) { val = v / 100.0; SetColorFromHsv(); } break;
    case IdOpacity: if (changed) { SetSliderTexts(); Update([v](FrameSettings& s) { s.opacity = v; }); } break;
    case IdBlur: if (changed) Update([v](FrameSettings& s) { s.blur = v != 0; }); break;
    case IdRadius: if (changed) { SetSliderTexts(); Update([v](FrameSettings& s) { s.radius = v; }); } break;
    case IdBorder: if (changed) Update([v](FrameSettings& s) { s.border = v != 0; }); break;
    // ---- title bar
    case IdTitleMode: if (changed) Update([v](FrameSettings& s) { s.titleMode = (TitleMode)v; }); break;
    case IdTitleFont:
        if (code == CBN_SELCHANGE && v >= 0) {
            const std::wstring face = v == 0 ? std::wstring() : FontFamilies()[v - 1];
            Update([face](FrameSettings& s) { s.titleFont = face; });
        }
        break;
    case IdTitleSize:
        if (code == CBN_SELCHANGE && v >= 0 && v < (int)ARRAYSIZE(kTitleSizes)) {
            const int pt = kTitleSizes[v];
            Update([pt](FrameSettings& s) { s.titleSize = pt; });
        }
        break;
    case IdTitleBold: if (changed) Update([v](FrameSettings& s) { s.titleBold = v != 0; }); break;
    case IdTitleAlign: if (changed) Update([v](FrameSettings& s) { s.titleAlign = (TitleAlign)v; }); break;
    case IdTitleColorAuto:
        if (changed) {
            Update([v](FrameSettings& s) { s.titleColorAuto = v != 0; });
            LoadValues();
        }
        break;
    case IdTitleColor:
        if (clicked) {
            COLORREF c = ui::GetColor(from);
            if (PickColor(hwnd, c)) {
                Update([c](FrameSettings& s) { s.titleColor = c; s.titleColorAuto = false; });
                LoadValues();
            }
        }
        break;
    case IdTitleTextAuto:
        if (changed) {
            Update([v](FrameSettings& s) { s.titleTextAuto = v != 0; });
            LoadValues();
        }
        break;
    case IdTitleText:
        if (clicked) {
            COLORREF c = ui::GetColor(from);
            if (PickColor(hwnd, c)) {
                Update([c](FrameSettings& s) { s.titleTextColor = c; s.titleTextAuto = false; });
                LoadValues();
            }
        }
        break;
    // ---- icons & text
    case IdView:
        if (code == CBN_SELCHANGE && v >= 0) {
            Update([v](FrameSettings& s) { s.view = (ViewMode)v; s.iconSize = 0; });
            LoadValues();
        }
        break;
    case IdIconSize:
        if (changed) {
            SetSliderTexts();
            Update([v](FrameSettings& s) {
                s.iconSize = v;
                if (v <= 20) { s.view = ViewMode::Small; s.iconSize = 0; }
                else s.view = v <= 40 ? ViewMode::Medium : (v <= 72 ? ViewMode::Large : ViewMode::XLarge);
            });
            SetCombo(IdView, (int)Cur().view);
        }
        break;
    case IdSpacing: if (changed) Update([v](FrameSettings& s) { s.spacing = v; }); break;
    case IdLabelFont:
        if (code == CBN_SELCHANGE && v >= 0) {
            const std::wstring face = v == 0 ? std::wstring() : FontFamilies()[v - 1];
            Update([face](FrameSettings& s) { s.labelFont = face; });
        }
        break;
    case IdLabelSize:
        if (code == CBN_SELCHANGE && v >= 0 && v < (int)ARRAYSIZE(kLabelSizes)) {
            const int pt = kLabelSizes[v];
            Update([pt](FrameSettings& s) { s.labelSize = pt; });
        }
        break;
    case IdTextMode:
        if (changed) {
            Update([v](FrameSettings& s) { s.text = (TextMode)v; });
            Enable(IdTextColor, v == (int)TextMode::Custom);
        }
        break;
    case IdTextColor:
        if (clicked) {
            COLORREF c = ui::GetColor(from);
            if (PickColor(hwnd, c)) {
                Update([c](FrameSettings& s) { s.textColor = c; s.text = TextMode::Custom; });
                LoadValues();
            }
        }
        break;
    case IdLabelShadow: if (changed) Update([v](FrameSettings& s) { s.labelShadow = v != 0; }); break;
    case IdLabelLines: if (changed) Update([v](FrameSettings& s) { s.labelLines = v + 1; }); break;
    case IdSort: if (code == CBN_SELCHANGE && v >= 0) Update([v](FrameSettings& s) { s.sort = (SortKey)v; }); break;
    case IdSortDesc: if (changed) Update([v](FrameSettings& s) { s.sortDesc = v != 0; }); break;
    case IdFoldersFirst: if (changed) Update([v](FrameSettings& s) { s.foldersFirst = v != 0; }); break;
    case IdShowHidden: if (changed) Update([v](FrameSettings& s) { s.showHidden = v != 0; }); break;
    case IdThumbs: if (changed) Update([v](FrameSettings& s) { s.thumbnails = v != 0; }); break;
    case IdShowExt: if (changed) Update([v](FrameSettings& s) { s.showExtensions = v != 0; }); break;
    case IdFolderSizes: if (changed) Update([v](FrameSettings& s) { s.folderSizes = v != 0; }); break;
    // ---- filters
    case IdFilterShowOnly:
    case IdFilterHide:
        if (code == EN_KILLFOCUS) CommitFilters();
        if (code == EN_SETFOCUS || code == EN_KILLFOCUS) InvalidateRect(panel, nullptr, FALSE);
        break;
    case IdFilterOlder:
        if (code == CBN_SELCHANGE && v >= 0 && v < (int)ARRAYSIZE(kOlderDays) && target) {
            const int days = kOlderDays[v];
            Update([days](FrameSettings& s) { s.hideOlderDays = days; });
        }
        break;
    case IdFilterMinSize:
        if (code == CBN_SELCHANGE && v >= 0 && v < (int)ARRAYSIZE(kMinSizes) && target) {
            const int mb = kMinSizes[v];
            Update([mb](FrameSettings& s) { s.minSizeMB = mb; });
        }
        break;
    case IdFilterFilesOnly: if (changed && target) Update([v](FrameSettings& s) { s.filesOnly = v != 0; }); break;
    // ---- folder
    case IdTitleEdit:
        if (code == EN_CHANGE && target) {
            wchar_t buf[512] = {};
            GetWindowTextW(from, buf, ARRAYSIZE(buf));
            const std::wstring title = buf;
            Update([title](FrameSettings& s) { s.title = title; });
        } else if (code == EN_SETFOCUS || code == EN_KILLFOCUS) {
            // Done typing: a frame with a folder of its own renames the folder after the new title.
            if (code == EN_KILLFOCUS && target)
                if (Frame* f = app.FindFrame(target)) f->RenameOwnFolder();
            InvalidateRect(panel, nullptr, FALSE);
        }
        break;
    case IdFolderEdit:
        if (code == EN_KILLFOCUS) CommitFolder();
        if (code == EN_SETFOCUS || code == EN_KILLFOCUS) InvalidateRect(panel, nullptr, FALSE);
        break;
    case IdAlsoAdd:
        if (clicked && target) {
            std::wstring path;
            if (PickFolder(hwnd, KnownFolderPath(FOLDERID_Downloads), L"Choose a folder to show in this frame too", path)) {
                app.AddFolderTo(app.FindFrame(target), path);
                PostMessageW(hwnd, WM_APP_REBUILD, 0, 0);   // (a row for it)
            }
        }
        break;
    case IdSmartCombo:
        if (code == CBN_SELCHANGE && v > 0 && v <= App::SmartCount) {
            SetCombo(IdSmartCombo, 0);
            if (Frame* f = app.NewSmartFrame(v - 1)) {
                target = f->Id();
                FillFrameCombo();
                BuildPage();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        break;
    case IdBrowse:
        if (clicked && target) {
            std::wstring path;
            const std::wstring initial = Cur().folder.empty() ? KnownFolderPath(FOLDERID_Desktop) : Cur().folder;
            if (PickFolder(hwnd, initial, L"Choose a folder for this frame", path)) {
                SetWindowTextW(C(IdFolderEdit), path.c_str());
                CommitFolder();
            }
        }
        break;
    case IdOpenExplorer:
        if (clicked && target) {
            if (TargetIsDesktopFrame() && !IsFolderStore(Cur())) {
                const std::wstring desk = KnownFolderPath(FOLDERID_Desktop);
                if (!desk.empty()) ShellExecuteW(hwnd, L"open", desk.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                break;
            }
            const std::wstring folder = Cur().folder;
            if (!folder.empty()) ShellExecuteW(hwnd, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        break;
    case IdRemoveFrame:
        if (clicked && target)
            if (Frame* f = app.FindFrame(target)) app.RemoveFrame(f, true);
        break;
    case IdNewFrame:
        if (clicked) app.NewFrameInteractive(hwnd);
        break;
    case IdNewDesktopFrame:
        if (clicked) app.NewDesktopFrame();
        break;
    case IdReturnAll:
        if (clicked && target)
            if (Frame* f = app.FindFrame(target)) app.PutBackOnDesktop(f, f->ItemNames(), nullptr);
        break;
    // ---- behavior
    case IdLock: if (changed) { app.Global().locked = v != 0; app.SaveSoon(); } break;
    case IdSnap: if (changed) { app.Global().snap = v != 0; app.SaveSoon(); } break;
    case IdHoverExpand: if (changed) { app.Global().hoverExpand = v != 0; app.SaveSoon(); } break;
    case IdOpenOnDblClick: if (changed) { app.Global().openOnDoubleClick = v != 0; app.SaveSoon(); } break;
    case IdClickRename: if (changed) { app.Global().clickToRename = v != 0; app.SaveSoon(); } break;
    case IdTypeInFrames: if (changed) { app.Global().typeToFilter = v != 0; app.SaveSoon(); } break;
    case IdLabels: if (changed) app.SetLabelsShown(v != 0); break;
    case IdUndoRemove: if (changed) { app.Global().undoRemove = v != 0; app.SaveSoon(); } break;
    case IdMoveToMenu: if (changed) app.SetMoveToMenu(v != 0); break;
    case IdCleanup:
        if (changed) {
            app.Global().cleanup = v != 0;
            app.SaveSoon();
            for (int c : {IdCleanupDays, IdCleanupFrame}) Enable(c, v != 0);
        }
        break;
    case IdCleanupDays:
        if (code == CBN_SELCHANGE && v >= 0 && v < (int)ARRAYSIZE(kCleanupDays)) {
            app.Global().cleanupDays = kCleanupDays[v];
            app.SaveSoon();
        }
        break;
    case IdCleanupFrame:
        if (code == CBN_SELCHANGE && v >= 0 && v < (int)cleanupIds.size()) {
            app.Global().cleanupFrame = cleanupIds[v];
            app.SaveSoon();
        }
        break;
    case IdCleanupNow:
        if (clicked) {
            app.AskCleanup(hwnd);
            LoadValues();
        }
        break;
    case IdDrawToCreate:
        if (changed) app.SetDrawToCreate(v != 0);
        Enable(IdDrawMenu, v != 0);
        break;
    case IdDrawMenu: if (changed) { app.Global().drawMenu = v != 0; app.SaveSoon(); } break;
    case IdDesktopStore:
        if (changed) {
            app.SetDesktopStore(v ? DesktopStore::Desktop : DesktopStore::Folder, hwnd);   // (asks first; "no" keeps it as it was)
            PostMessageW(hwnd, WM_APP_REBUILD, 0, 0);   // the explanation below it changes (rebuilt after this click)
        }
        break;
    case IdPushIcons: if (changed) app.SetPushIcons(v != 0); break;
    case IdSaveIcons: if (clicked) app.SaveIconLayout(hwnd); break;
    case IdRestoreIcons: if (clicked) app.RestoreIconLayout(hwnd); break;
    case IdAutostart: if (changed) SetAutostart(v != 0); break;
    case IdRecoverIcons: if (clicked) app.RecoverDesktopIcons(true); break;
    case IdQuickHide: if (changed) app.SetQuickHideOptions(v != 0, app.Global().quickHideIcons); break;
    case IdQuickHideIcons: if (changed) app.SetQuickHideOptions(app.Global().quickHide, v != 0); break;
    case IdQuickHideKey:
    case IdPeekKey:
    case IdNotesKey: {
        const std::vector<std::wstring>& choices = id == IdPeekKey ? peekChoices : id == IdQuickHideKey ? hideChoices : notesChoices;
        if (code == CBN_SELCHANGE && v >= 0 && v < (int)choices.size()) {
            app.SetHotkey(id == IdPeekKey ? App::HotkeyPeek : id == IdQuickHideKey ? App::HotkeyQuickHide : App::HotkeyNotes, choices[v]);
            LoadValues();   // shows whether another program has that shortcut
            InvalidateRect(panel, nullptr, FALSE);
        }
        break;
    }
    // ---- sorting rules
    case IdRules:
        if (code == EN_KILLFOCUS) CommitRules();
        if (code == EN_SETFOCUS || code == EN_KILLFOCUS) InvalidateRect(panel, nullptr, FALSE);
        if (code == EN_CHANGE) SetTimer(hwnd, kRulePreviewTimer, 250, nullptr);   // (counted once typing pauses)
        break;
    case IdRuleEarlier:
    case IdRuleLater:
        if (clicked && target) {
            CommitRules();
            app.MoveRuleOrder(target, id == IdRuleEarlier ? -1 : 1);
            UpdateRuleOrderRow();
            UpdateRulePreview();
        }
        break;
    case IdRuleGroup:
        if (code == CBN_SELCHANGE && v > 0 && v <= (int)rules::Groups().size() && target) {
            const std::wstring text = rules::AddPatterns(Cur().rules, rules::Groups()[v - 1].patterns);
            Update([text](FrameSettings& s) { s.rules = text; });
            if (HWND e = C(IdRules)) SetWindowTextW(e, text.c_str());
            SetCombo(IdRuleGroup, 0);
            UpdateRuleOrderRow();
        }
        break;
    case IdSortNow:
        if (clicked) {
            CommitRules();
            const bool anyRules = std::any_of(app.Frames().begin(), app.Frames().end(), [](const std::unique_ptr<Frame>& f) {
                return f->IsDesktopFrame() && !f->Settings().rules.empty();
            });
            const int n = anyRules ? app.SortDesktopNow() : 0;
            const std::wstring msg = !anyRules ? std::wstring(L"No frame has sorting rules yet. Type some above, e.g. *.pdf")
                                     : n == 0  ? std::wstring(L"No icon on the desktop matches a frame's sorting rules.")
                                     : n == 1  ? std::wstring(L"1 icon went into its frame.")
                                               : std::to_wstring(n) + L" icons went into their frames.";
            MessageBoxW(hwnd, msg.c_str(), DF_PRODUCT_NAME, MB_OK | MB_ICONINFORMATION);
            LoadValues();
            InvalidateRect(panel, nullptr, FALSE);
        }
        break;
    // ---- layouts
    case IdLayoutSave: if (clicked) SaveLayout(); break;
    case IdLayoutName:
        if (code == EN_SETFOCUS || code == EN_KILLFOCUS) InvalidateRect(panel, nullptr, FALSE);
        break;
    case IdLayoutRestore:
    case IdLayoutDelete: {
        const int sel = ComboSel(IdLayoutList);
        if (!clicked || sel < 0 || sel >= (int)layoutNames.size()) break;
        const std::wstring name = layoutNames[sel];
        if (id == IdLayoutDelete) {
            if (MessageBoxW(hwnd, (L"Delete the saved layout “" + name + L"”?").c_str(), DF_PRODUCT_NAME, MB_OKCANCEL | MB_ICONQUESTION) != IDOK) break;
            layouts::Remove(name);
            BuildPage();
            InvalidateRect(hwnd, nullptr, FALSE);
            break;
        }
        const std::wstring ask = L"Restore the layout “" + name + L"”?\n\nYour frames are replaced by the ones saved in it, and the desktop "
                                 L"icons go back to their saved places. The current layout is kept as “" +
                                 std::wstring(layouts::kBeforeRestore) + L"”.";
        if (MessageBoxW(hwnd, ask.c_str(), DF_PRODUCT_NAME, MB_OKCANCEL | MB_ICONQUESTION) != IDOK) break;
        std::wstring error;
        if (!app.RestoreSavedLayout(name, error)) MessageBoxW(hwnd, error.c_str(), DF_PRODUCT_NAME, MB_OK | MB_ICONWARNING);
        BuildPage();   // ("Before the last restore" is in the list now)
        InvalidateRect(hwnd, nullptr, FALSE);
        break;
    }
    case IdMonitorLayouts: if (changed) app.SetMonitorLayouts(v != 0); break;
    case IdOpenConfig:
        if (clicked) {
            const std::wstring dir = Config::Directory();
            SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
            ShellExecuteW(hwnd, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        break;
    // ---- about / updates (the updater reports back through SettingsWindow::OnUpdateChanged)
    case IdProjectPage: if (clicked) OpenWebPage(hwnd, DF_HOMEPAGE_URL); break;
    case IdReleasePage: if (clicked) OpenWebPage(hwnd, update::Updater::Get().Latest().pageUrl); break;
    case IdCheckUpdates: if (clicked) update::Updater::Get().Check(true); break;
    case IdInstallUpdate: if (clicked) update::Updater::Get().DownloadAndInstall(); break;
    case IdCancelUpdate: if (clicked) update::Updater::Get().Cancel(); break;
    case IdAutoUpdate: if (changed) app.SetAutoUpdate(v != 0); break;
    default:
        break;
    }
    if (id == IdSwatches || id == IdHue || id == IdSat || id == IdBright || id == IdOpacity || id == IdRadius) {
        if (HWND h = C(IdTitleMode)) InvalidateRect(h, nullptr, FALSE);
    }
}

// ------------------------------------------------------------------------------------------
// Window procedures
// ------------------------------------------------------------------------------------------
LRESULT CALLBACK Impl::MainProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    Impl* self = g_impl;
    if (!self || (self->hwnd && self->hwnd != h)) return DefWindowProcW(h, msg, wp, lp);
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        self->PaintSidebar(dc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_SIZE:
        if (self->panel) {
            self->LayoutWindow();
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
        const UINT d = GetDpiForWindow(h);
        mmi->ptMinTrackSize = POINT{MulDiv(760, (int)d, 96), MulDiv(620, (int)d, 96)};   // (the whole sidebar)
        return 0;
    }
    case WM_DPICHANGED: {
        self->dpi = HIWORD(wp);
        const RECT* r = reinterpret_cast<const RECT*>(lp);
        SetWindowPos(h, nullptr, r->left, r->top, RcW(*r), RcH(*r), SWP_NOZORDER | SWP_NOACTIVATE);
        self->LayoutWindow();
        self->BuildPage();
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (!self->navTracking) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, h, 0};
            self->navTracking = TrackMouseEvent(&tme) != FALSE;
        }
        const int hot = self->NavAt(POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
        if (hot != self->navHot) {
            self->navHot = hot;
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        self->navTracking = false;
        if (self->navHot != -1) {
            self->navHot = -1;
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN: {
        const int i = self->NavAt(POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
        if (i >= 0) self->SwitchPage(i);
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT && self->navHot >= 0) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return TRUE;
        }
        break;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE && self->compact) {
            // The frame panel closes when something else is used - not for its own dialogs (colors, folders).
            bool ours = false;
            for (HWND o = reinterpret_cast<HWND>(lp); o && !ours; o = GetWindow(o, GW_OWNER)) ours = o == h;
            if (!ours) PostMessageW(h, WM_CLOSE, 0, 0);
            break;
        }
        if (LOWORD(wp) != WA_INACTIVE && self->panel && !self->loading) {
            // Pick up changes made elsewhere (Ctrl+wheel zoom, frame menus) without rebuilding the page.
            HWND focus = GetFocus();
            if (!focus || (focus != self->C(IdTitleEdit) && focus != self->C(IdFolderEdit) && focus != self->C(IdRules) &&
                           focus != self->C(IdFilterShowOnly) && focus != self->C(IdFilterHide) && focus != self->C(IdTitleEmoji) &&
                           focus != self->C(IdNoteEdit)))
                self->LoadValues();
        }
        break;
    case WM_TIMER:
        if (wp == kRulePreviewTimer) {
            KillTimer(h, kRulePreviewTimer);
            self->UpdateRulePreview();
            return 0;
        }
        break;
    case WM_APP_UPDATESTATE:
        self->updateRefreshPosted = false;
        self->RefreshUpdates();
        return 0;
    case WM_APP_REBUILD: {   // the page's texts depend on a choice just made: built again, where it was scrolled to
        const int keep = self->scroll;
        self->BuildPage();
        self->FitPanel();   // (the frame panel: its size follows its rows)
        self->SetScroll(keep);
        InvalidateRect(self->hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_APP_FULLSETTINGS: {   // the frame panel's buttons: the settings window for that frame instead (wp: the page)
        const int t = self->target;
        DestroyWindow(h);   // (self is gone after this)
        SettingsWindow::Show(t, (int)wp);
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(wp) == IDCANCEL) { DestroyWindow(h); return 0; }       // Esc
        if (LOWORD(wp) == IDOK) {                                        // Enter
            HWND focus = GetFocus();
            if (focus == self->C(IdFolderEdit)) self->CommitFolder();
            else if (focus == self->C(IdRules)) self->CommitRules();
            else if (focus == self->C(IdFilterShowOnly) || focus == self->C(IdFilterHide)) self->CommitFilters();
            else if (focus == self->C(IdLayoutName)) self->SaveLayout();
            return 0;
        }
        break;
    case WM_CLOSE:
        DestroyWindow(h);
        return 0;
    case WM_NCDESTROY: {
        if (self->cardBrush) DeleteObject(self->cardBrush);
        if (self->whiteBrush) DeleteObject(self->whiteBrush);
        if (self->iconBig) DestroyIcon(self->iconBig);
        if (self->iconSmall) DestroyIcon(self->iconSmall);
        g_impl = nullptr;
        delete self;
        return DefWindowProcW(h, msg, wp, lp);
    }
    default:
        break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

LRESULT CALLBACK Impl::PanelProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    Impl* self = g_impl;
    if (!self) return DefWindowProcW(h, msg, wp, lp);
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        self->PaintPanel(dc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_SIZE:
        if (self->panel == h) {
            self->Layout();
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_VSCROLL: {
        SCROLLINFO si{sizeof(si)};
        si.fMask = SIF_ALL;
        GetScrollInfo(h, SB_VERT, &si);
        int y = self->scroll;
        switch (LOWORD(wp)) {
        case SB_LINEUP: y -= self->P(40); break;
        case SB_LINEDOWN: y += self->P(40); break;
        case SB_PAGEUP: y -= (int)si.nPage; break;
        case SB_PAGEDOWN: y += (int)si.nPage; break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION: y = si.nTrackPos; break;
        case SB_TOP: y = 0; break;
        case SB_BOTTOM: y = self->contentH; break;
        default: break;
        }
        self->SetScroll(y);
        return 0;
    }
    case WM_MOUSEWHEEL:
        self->SetScroll(self->scroll - GET_WHEEL_DELTA_WPARAM(wp) * self->P(90) / WHEEL_DELTA);
        return 0;
    case WM_COMMAND:
        self->OnCommand(LOWORD(wp), HIWORD(wp), reinterpret_cast<HWND>(lp));
        return 0;
    case WM_MEASUREITEM:
        if (reinterpret_cast<MEASUREITEMSTRUCT*>(lp)->CtlType != ODT_COMBOBOX) break;
        ui::MeasureComboItem(reinterpret_cast<MEASUREITEMSTRUCT*>(lp), GetDpiForWindow(h));
        return TRUE;
    case WM_DRAWITEM:
        if (reinterpret_cast<const DRAWITEMSTRUCT*>(lp)->CtlType != ODT_COMBOBOX) break;
        ui::DrawComboItem(reinterpret_cast<const DRAWITEMSTRUCT*>(lp));
        return TRUE;
    case WM_CTLCOLOREDIT: {
        HDC dc = reinterpret_cast<HDC>(wp);
        SetTextColor(dc, ui::T().text);
        SetBkColor(dc, RGB(255, 255, 255));
        return reinterpret_cast<LRESULT>(self->whiteBrush);
    }
    case WM_CTLCOLORSTATIC: {   // disabled edits
        HDC dc = reinterpret_cast<HDC>(wp);
        SetTextColor(dc, ui::T().textDisabled);
        SetBkColor(dc, ui::T().bg);
        static HBRUSH bg = CreateSolidBrush(ui::T().bg);
        return reinterpret_cast<LRESULT>(bg);
    }
    case WM_LBUTTONDOWN:
        SetFocus(h);   // clicking empty space leaves an edit box (commits the folder)
        return 0;
    case WM_NOTIFY: {   // a hint's text, when its tooltip shows
        auto* hdr = reinterpret_cast<NMHDR*>(lp);
        if (hdr->code == TTN_GETDISPINFOW && self->hintTip && hdr->hwndFrom == self->hintTip) {
            reinterpret_cast<NMTTDISPINFOW*>(lp)->lpszText = const_cast<wchar_t*>(self->HintText((int)hdr->idFrom));
            return 0;
        }
        break;
    }
    default:
        break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

} // namespace

void SettingsWindow::ShowPanel(int frameId, POINT anchor) {
    if (!App::Get().FindFrame(frameId)) return;
    if (g_impl && g_impl->hwnd) {
        const bool same = g_impl->compact && g_impl->target == frameId;
        DestroyWindow(g_impl->hwnd);   // (the settings window, or another frame's panel)
        if (same) return;              // the gear again: the panel closes
    }
    g_impl = new Impl;
    if (!g_impl->Create(frameId, kPanelPage, true, anchor)) {
        if (g_impl && g_impl->hwnd) DestroyWindow(g_impl->hwnd);
        delete g_impl;
        g_impl = nullptr;
    }
}

bool SettingsWindow::PanelShown(int frameId) { return g_impl && g_impl->hwnd && g_impl->compact && (frameId == 0 || g_impl->target == frameId); }

void SettingsWindow::Show(int frameId, int page) {
    if (g_impl && g_impl->hwnd && g_impl->compact) DestroyWindow(g_impl->hwnd);   // (the frame panel gives way)
    if (g_impl && g_impl->hwnd) {
        Impl* self = g_impl;
        if (frameId && App::Get().FindFrame(frameId)) self->target = frameId;
        if (page >= 0 && page != self->page) {
            self->page = page;
            self->scroll = 0;
        }
        self->BuildPage();
        InvalidateRect(self->hwnd, nullptr, FALSE);
        if (IsIconic(self->hwnd)) ShowWindow(self->hwnd, SW_RESTORE);
        ForceForeground(self->hwnd);
        return;
    }
    g_impl = new Impl;
    if (!g_impl->Create(frameId, page)) {
        if (g_impl && g_impl->hwnd) DestroyWindow(g_impl->hwnd);
        delete g_impl;
        g_impl = nullptr;
    }
}

void SettingsWindow::Close() {
    if (g_impl && g_impl->hwnd) DestroyWindow(g_impl->hwnd);
}

void SettingsWindow::OnFramesChanged() {
    if (!g_impl || !g_impl->hwnd) return;
    if (g_impl->compact) {   // the frame panel: gone with its frame; rows for folders added or removed
        if (!App::Get().FindFrame(g_impl->target)) {
            DestroyWindow(g_impl->hwnd);
            return;
        }
        const Frame* f = App::Get().FindFrame(g_impl->target);
        const int rows = std::min((int)f->AllFolders().size(), kMaxPanelFolders);
        const bool built = g_impl->C(IdPanelFolderOnFirst + rows - 1) && !g_impl->C(IdPanelFolderOnFirst + rows);
        if (!f->IsDesktopFrame() && !built) {
            PostMessageW(g_impl->hwnd, WM_APP_REBUILD, 0, 0);
            return;
        }
    }
    if (g_impl->frameCombo) g_impl->FillFrameCombo();
    if (g_impl->page == PageFolder && g_impl->FolderPageStale()) {
        HWND focus = GetFocus();
        if (focus != g_impl->C(IdTitleEdit)) {   // never rebuild under the user's typing
            g_impl->BuildPage();
            InvalidateRect(g_impl->hwnd, nullptr, FALSE);
            return;
        }
    }
    g_impl->LoadValues();
    g_impl->Layout();
    InvalidateRect(g_impl->panel, nullptr, FALSE);
}

void SettingsWindow::OnUpdateChanged() {
    // Posted, so that a click on "Check for updates" never destroys the button while it is notifying.
    if (!g_impl || !g_impl->hwnd || g_impl->page != PageAbout || g_impl->updateRefreshPosted) return;
    g_impl->updateRefreshPosted = PostMessageW(g_impl->hwnd, WM_APP_UPDATESTATE, 0, 0) != FALSE;
}

bool SettingsWindow::PreTranslate(MSG* msg) {
    if (!g_impl || !g_impl->hwnd) return false;
    if (msg->hwnd != g_impl->hwnd && !IsChild(g_impl->hwnd, msg->hwnd)) return false;
    return IsDialogMessageW(g_impl->hwnd, msg) != FALSE;
}
