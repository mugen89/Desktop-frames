#include "config.h"

namespace {

const wchar_t* const kViewKeys[] = {L"xlarge", L"large", L"medium", L"small", L"list", L"details", L"tiles"};
const wchar_t* const kSortKeys[] = {L"name", L"date", L"type", L"size", L"manual"};
const wchar_t* const kTextKeys[] = {L"auto", L"light", L"dark"};
const wchar_t* const kTitleModeKeys[] = {L"always", L"hover", L"never"};
const wchar_t* const kAlignKeys[] = {L"left", L"center", L"right"};
const wchar_t* const kSpacingKeys[] = {L"compact", L"normal", L"wide"};
const wchar_t* const kKindKeys[] = {L"folder", L"desktop"};
const wchar_t* const kStoreKeys[] = {L"folder", L"desktop"};
const wchar_t* const kBackgroundKeys[] = {L"color", L"gradient", L"picture"};
const wchar_t* const kSpeedKeys[] = {L"fast", L"normal", L"slow"};
const wchar_t* const kTabShapeKeys[] = {L"rounded", L"square", L"flat"};
const wchar_t* const kTabWidthKeys[] = {L"same", L"fit"};

template <size_t N>
int IndexOf(const wchar_t* const (&arr)[N], const std::wstring& v, int def) {
    for (size_t i = 0; i < N; ++i)
        if (_wcsicmp(arr[i], v.c_str()) == 0) return (int)i;
    return def;
}

std::wstring Trim(const std::wstring& s) {
    size_t b = 0, e = s.size();
    while (b < e && iswspace(s[b])) ++b;
    while (e > b && iswspace(s[e - 1])) --e;
    return s.substr(b, e - b);
}

bool ParseBool(const std::wstring& v) { return v == L"1" || _wcsicmp(v.c_str(), L"true") == 0 || _wcsicmp(v.c_str(), L"yes") == 0; }

int ParseInt(const std::wstring& v, int def) {
    if (v.empty()) return def;
    wchar_t* end = nullptr;
    const long r = wcstol(v.c_str(), &end, 10);
    return (end && end != v.c_str()) ? (int)r : def;
}

bool ParseColor(const std::wstring& v, COLORREF& out) {
    std::wstring s = v;
    if (!s.empty() && s[0] == L'#') s.erase(0, 1);
    if (s.size() != 6) return false;
    wchar_t* end = nullptr;
    const unsigned long x = wcstoul(s.c_str(), &end, 16);
    if (!end || *end) return false;
    out = RGB((x >> 16) & 255, (x >> 8) & 255, x & 255);
    return true;
}

std::wstring ColorStr(COLORREF c) {
    wchar_t buf[16];
    swprintf_s(buf, L"#%02X%02X%02X", GetRValue(c), GetGValue(c), GetBValue(c));
    return buf;
}

bool ParseRect(const std::wstring& v, RECT& r) {
    int a[4];
    if (swscanf_s(v.c_str(), L"%d,%d,%d,%d", &a[0], &a[1], &a[2], &a[3]) != 4) return false;
    r = RECT{a[0], a[1], a[0] + a[2], a[1] + a[3]};   // stored as x,y,w,h
    return a[2] > 0 && a[3] > 0;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return std::wstring();
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return std::string();
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring B(bool v) { return v ? L"1" : L"0"; }
std::wstring I(int v) { return std::to_wstring(v); }

} // namespace

const LabelColor kLabelColors[kLabelColorCount + 1] = {
    {L"None", RGB(0, 0, 0)},          {L"Red", RGB(232, 72, 85)},     {L"Orange", RGB(245, 140, 40)},
    {L"Yellow", RGB(238, 196, 30)},   {L"Green", RGB(70, 180, 90)},   {L"Blue", RGB(50, 130, 240)},
    {L"Purple", RGB(150, 90, 220)},   {L"Gray", RGB(140, 140, 140)},
};

// (the colors of Windows' Sticky Notes)
const NoteColor kNoteColors[kNoteColorCount] = {
    {L"Yellow", RGB(255, 247, 209), RGB(255, 235, 153), RGB(32, 32, 32)},
    {L"Green", RGB(228, 249, 224), RGB(196, 239, 188), RGB(32, 32, 32)},
    {L"Pink", RGB(255, 228, 241), RGB(255, 196, 225), RGB(32, 32, 32)},
    {L"Purple", RGB(242, 230, 255), RGB(223, 199, 255), RGB(32, 32, 32)},
    {L"Blue", RGB(226, 241, 255), RGB(191, 223, 255), RGB(32, 32, 32)},
    {L"Gray", RGB(243, 242, 241), RGB(218, 216, 214), RGB(32, 32, 32)},
    {L"Charcoal", RGB(70, 70, 70), RGB(48, 48, 48), RGB(245, 245, 245)},
};

void CopyStyle(const FrameSettings& from, FrameSettings& to) {
    const int id = to.id;
    const FrameKind kind = to.kind;
    const DesktopStore store = to.store;
    std::wstring folder = std::move(to.folder), title = std::move(to.title), rules = std::move(to.rules);
    std::vector<std::wstring> moreFolders = std::move(to.moreFolders), offFolders = std::move(to.offFolders);
    std::wstring titleIcon = std::move(to.titleIcon), note = std::move(to.note);
    const bool notePinned = to.notePinned;
    const int noteColor = to.noteColor;
    const int ruleOrder = to.ruleOrder;
    std::wstring showOnly = std::move(to.showOnly), hidePatterns = std::move(to.hidePatterns);
    const int hideOlderDays = to.hideOlderDays, minSizeMB = to.minSizeMB;
    const bool filesOnly = to.filesOnly;
    std::vector<std::wstring> items = std::move(to.items);
    std::vector<LinkEntry> links = std::move(to.links);
    const RECT rect = to.rect;
    const bool collapsed = to.collapsed;
    const int group = to.group, tab = to.tab;
    const bool activeTab = to.activeTab;
    to = from;
    to.id = id;
    to.kind = kind;
    to.store = store;
    to.folder = std::move(folder);
    to.moreFolders = std::move(moreFolders);
    to.offFolders = std::move(offFolders);
    to.titleIcon = std::move(titleIcon);   // (a frame's own icon and note are not part of its look)
    to.note = std::move(note);
    to.notePinned = notePinned;
    to.noteColor = noteColor;
    to.items = std::move(items);
    to.links = std::move(links);
    to.rules = std::move(rules);
    to.ruleOrder = ruleOrder;
    to.showOnly = std::move(showOnly);   // (filters belong to what a frame shows, not to its look)
    to.hidePatterns = std::move(hidePatterns);
    to.hideOlderDays = hideOlderDays;
    to.minSizeMB = minSizeMB;
    to.filesOnly = filesOnly;
    to.title = std::move(title);
    to.rect = rect;
    to.collapsed = collapsed;
    to.group = group;
    to.tab = tab;
    to.activeTab = activeTab;
}

void CopyLook(const FrameSettings& from, FrameSettings& to) {
    to.color = from.color;
    to.opacity = from.opacity;
    to.blur = from.blur;
    to.radius = from.radius;
    to.border = from.border;
    to.titleMode = from.titleMode;
    to.titleAlign = from.titleAlign;
    to.titleFont = from.titleFont;
    to.titleSize = from.titleSize;
    to.titleBold = from.titleBold;
    to.titleColorAuto = from.titleColorAuto;
    to.titleColor = from.titleColor;
    to.titleTextAuto = from.titleTextAuto;
    to.titleTextColor = from.titleTextColor;
    to.titleCount = from.titleCount;
    to.titleItalic = from.titleItalic;
    to.titleUpper = from.titleUpper;
    to.titleSpacing = from.titleSpacing;
    to.titleBar = from.titleBar;
    to.idleFade = from.idleFade;
    to.idleOpacity = from.idleOpacity;
    to.glow = from.glow;
    to.glowAuto = from.glowAuto;
    to.glowColor = from.glowColor;
    to.glass = from.glass;
    to.background = from.background;
    to.color2Auto = from.color2Auto;
    to.color2 = from.color2;
    to.picture = from.picture;
    to.tint = from.tint;
    to.tintColor = from.tintColor;
    to.tintStrength = from.tintStrength;
    to.tabShape = from.tabShape;
    to.tabWidth = from.tabWidth;
    to.tabAccent = from.tabAccent;
    to.tabAccentAuto = from.tabAccentAuto;
    to.tabAccentColor = from.tabAccentColor;
    to.tabIcons = from.tabIcons;
    to.tabAdd = from.tabAdd;
    to.tabClose = from.tabClose;
    to.tabLines = from.tabLines;
}

// A note in config.ini is one line: "\" and line breaks are escaped.
std::wstring EscapeNote(const std::wstring& note) {
    std::wstring out;
    for (wchar_t ch : note) {
        if (ch == L'\\') out += L"\\\\";
        else if (ch == L'\n') out += L"\\n";
        else if (ch != L'\r') out += ch;
    }
    return out;
}

std::wstring UnescapeNote(const std::wstring& text) {
    std::wstring out;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == L'\\' && i + 1 < text.size()) {
            const wchar_t n = text[++i];
            out += n == L'n' ? L'\n' : n;
        } else {
            out += text[i];
        }
    }
    return out;
}

void ResetStyle(FrameSettings& s) {
    CopyStyle(FrameSettings{}, s);
}

const wchar_t* ViewModeName(ViewMode v) {
    static const wchar_t* names[] = {L"Extra large icons", L"Large icons", L"Medium icons", L"Small icons",
                                     L"List", L"Details", L"Tiles"};
    const int i = (int)v;
    return (i >= 0 && i < (int)ViewMode::Count) ? names[i] : L"";
}

const wchar_t* SortKeyName(SortKey s) {
    static const wchar_t* names[] = {L"Name", L"Date modified", L"Type", L"Size", L"Manual (drag to arrange)"};
    const int i = (int)s;
    return (i >= 0 && i < (int)SortKey::Count) ? names[i] : L"";
}

static std::wstring g_configOverride;

void Config::SetFilePathOverride(const std::wstring& path) {
    wchar_t full[MAX_PATH * 2] = {};
    g_configOverride = GetFullPathNameW(path.c_str(), ARRAYSIZE(full), full, nullptr) ? full : path;
}

std::wstring Config::Directory() {
    if (!g_configOverride.empty()) {
        const size_t slash = g_configOverride.find_last_of(L"\\/");
        return slash == std::wstring::npos ? std::wstring(L".") : g_configOverride.substr(0, slash);
    }
    std::wstring base = KnownFolderPath(FOLDERID_LocalAppData);
    if (base.empty()) base = L".";
    return base + L"\\" DF_APPDATA_DIR;
}

std::wstring Config::FilePath() {
    return g_configOverride.empty() ? Directory() + L"\\" DF_CONFIG_FILE : g_configOverride;
}

bool Config::HasFilePathOverride() { return !g_configOverride.empty(); }

bool Config::LoadFrom(const std::wstring& path) {
    frames.clear();
    global = GlobalSettings{};
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    GetFileSizeEx(h, &size);
    std::string bytes;
    if (size.QuadPart > 0 && size.QuadPart < (16 << 20)) {
        bytes.resize((size_t)size.QuadPart);
        DWORD read = 0;
        if (!ReadFile(h, bytes.data(), (DWORD)bytes.size(), &read, nullptr)) read = 0;
        bytes.resize(read);
    }
    CloseHandle(h);
    if (bytes.size() >= 3 && (unsigned char)bytes[0] == 0xEF && (unsigned char)bytes[1] == 0xBB && (unsigned char)bytes[2] == 0xBF)
        bytes.erase(0, 3);
    const std::wstring text = Utf8ToWide(bytes);

    FrameSettings* cur = nullptr;
    bool inGeneral = false, inLabels = false;
    bool sawDesktopStore = false;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t eol = text.find(L'\n', pos);
        if (eol == std::wstring::npos) eol = text.size();
        std::wstring line = text.substr(pos, eol - pos);
        pos = eol + 1;
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        const std::wstring t = Trim(line);
        if (t.empty() || t[0] == L';' || t[0] == L'#') continue;
        if (t.front() == L'[' && t.back() == L']') {
            const std::wstring sec = t.substr(1, t.size() - 2);
            inGeneral = _wcsicmp(sec.c_str(), L"General") == 0;
            inLabels = _wcsicmp(sec.c_str(), L"Labels") == 0;
            cur = nullptr;
            if (_wcsnicmp(sec.c_str(), L"Frame", 5) == 0) {
                frames.emplace_back();
                cur = &frames.back();
                cur->id = ParseInt(sec.substr(5), 0);
            }
            continue;
        }
        const size_t eq = line.find(L'=');
        if (eq == std::wstring::npos) continue;
        const std::wstring key = Trim(line.substr(0, eq));
        const std::wstring tv = Trim(line.substr(eq + 1));
        if (inLabels) {   // Item=<color>|<path>|<note>
            const size_t a = tv.find(L'|'), b = a == std::wstring::npos ? a : tv.find(L'|', a + 1);
            if (key != L"Item" || b == std::wstring::npos) continue;
            ItemLabel l;
            l.color = Clamp(ParseInt(tv.substr(0, a), 0), 0, kLabelColorCount);
            l.path = Trim(tv.substr(a + 1, b - a - 1));
            l.note = tv.substr(b + 1);
            if (!l.path.empty() && (l.color > 0 || !l.note.empty())) labels.push_back(std::move(l));
            continue;
        }
        if (inGeneral) {
            if (key == L"Locked") global.locked = ParseBool(tv);
            else if (key == L"DrawToCreate") global.drawToCreate = ParseBool(tv);
            else if (key == L"DrawMenu") global.drawMenu = ParseBool(tv);
            else if (key == L"HoverExpand") global.hoverExpand = ParseBool(tv);
            else if (key == L"Snap") global.snap = ParseBool(tv);
            else if (key == L"PushIcons") global.pushIcons = ParseBool(tv);
            else if (key == L"Welcomed") global.welcomed = ParseBool(tv);
            else if (key == L"NextId") global.nextId = std::max(1, ParseInt(tv, 1));
            else if (key == L"CheckForUpdates") global.autoUpdate = ParseBool(tv);
            else if (key == L"LastUpdateCheck") global.lastUpdateCheck = std::max<int64_t>(0, _wcstoi64(tv.c_str(), nullptr, 10));
            else if (key == L"UpdateNotified") global.updateNotified = tv;
            else if (key == L"LastVersion") global.lastVersion = tv;
            else if (key == L"QuickHide") global.quickHide = ParseBool(tv);
            // (1.4.0's QuickHideIcons was on by default: it is not read, so "frames only" applies to everyone)
            else if (key == L"QuickHideScope") global.quickHideIcons = _wcsicmp(tv.c_str(), L"all") == 0;
            else if (key == L"QuickHideTipShown") global.quickHideTipShown = ParseBool(tv);
            else if (key == L"QuickHideHotkey") global.quickHideKey = tv;
            else if (key == L"PeekHotkey") global.peekKey = tv;
            else if (key == L"MonitorLayouts") global.monitorLayouts = ParseBool(tv);
            else if (key == L"MonitorSetup") global.monitorSetup = tv;
            else if (key == L"OpenOnDoubleClick") global.openOnDoubleClick = ParseBool(tv);
            else if (key == L"ClickToRename") global.clickToRename = ParseBool(tv);
            else if (key == L"TypeInFrames") global.typeToFilter = _wcsicmp(tv.c_str(), L"filter") == 0;
            else if (key == L"LabelsAndNotes") global.labels = ParseBool(tv);
            else if (key == L"UndoRemove") global.undoRemove = ParseBool(tv);
            else if (key == L"CleanupSuggestions") global.cleanup = ParseBool(tv);
            else if (key == L"MoveToMenu") global.moveToMenu = ParseBool(tv);
            else if (key == L"AnimateFade") global.animFade = ParseBool(tv);
            else if (key == L"AnimateRoll") global.animRoll = ParseBool(tv);
            else if (key == L"AnimationSpeed") global.animSpeed = IndexOf(kSpeedKeys, tv, 1);
            else if (key == L"NoteOnHover") global.noteHover = ParseBool(tv);
            else if (key == L"MergeTabs") global.mergeOnDrop = ParseBool(tv);
            else if (key == L"WheelSwitchesTabs") global.wheelTabs = ParseBool(tv);
            else if (key == L"DragOpensTab") global.dragOpensTab = ParseBool(tv);
            else if (key == L"NotesHotkey") global.notesKey = tv;
            else if (key == L"CleanupDays") global.cleanupDays = Clamp(ParseInt(tv, 60), 1, 3650);
            else if (key == L"CleanupFrame") global.cleanupFrame = std::max(0, ParseInt(tv, 0));
            else if (key == L"CleanupNotified") global.cleanupNotified = std::max<int64_t>(0, _wcstoi64(tv.c_str(), nullptr, 10));
            else if (key == L"DesktopStore") {
                global.desktopStore = (DesktopStore)IndexOf(kStoreKeys, tv, (int)DesktopStore::Folder);
                sawDesktopStore = true;
            }
            else if (key == L"StoreTipShown") global.storeTipShown = ParseBool(tv);
            else if (key == L"ExplorerAddin") global.explorerAddin = ParseBool(tv);
            else if (key == L"ExplorerAddinLog") global.explorerAddinLog = ParseBool(tv);
            continue;
        }
        if (!cur) continue;
        FrameSettings& f = *cur;
        if (key == L"Kind") f.kind = (FrameKind)IndexOf(kKindKeys, tv, 0);
        else if (key == L"Store") f.store = (DesktopStore)IndexOf(kStoreKeys, tv, (int)DesktopStore::Desktop);
        else if (key == L"Item") {
            const bool dup = std::any_of(f.items.begin(), f.items.end(),
                                         [&](const std::wstring& x) { return _wcsicmp(x.c_str(), tv.c_str()) == 0; });
            if (!tv.empty() && !dup) f.items.push_back(tv);
        }
        else if (key == L"Link") {   // file|original
            const size_t bar = tv.find(L'|');
            if (bar != std::wstring::npos && bar > 0 && bar + 1 < tv.size()) {
                LinkEntry e{Trim(tv.substr(0, bar)), Trim(tv.substr(bar + 1))};
                const bool dup = std::any_of(f.links.begin(), f.links.end(),
                                             [&](const LinkEntry& x) { return _wcsicmp(x.file.c_str(), e.file.c_str()) == 0; });
                if (!e.file.empty() && !e.original.empty() && !dup) f.links.push_back(std::move(e));
            }
        }
        else if (key == L"Folder") f.folder = tv;
        else if (key == L"AlsoFolder") { if (!tv.empty()) f.moreFolders.push_back(tv); }
        else if (key == L"FolderOff") { if (!tv.empty()) f.offFolders.push_back(tv); }
        else if (key == L"TitleIcon") f.titleIcon = tv;
        else if (key == L"Note") f.note = UnescapeNote(tv);
        else if (key == L"NotePinned") f.notePinned = ParseBool(tv);   // (1.7.0's ShowNote= is not read: notes have a button now)
        else if (key == L"NoteColor") f.noteColor = Clamp(ParseInt(tv, 0), 0, kNoteColorCount - 1);
        else if (key == L"FadeWhenIdle") f.idleFade = ParseBool(tv);
        else if (key == L"IdleOpacity") f.idleOpacity = Clamp(ParseInt(tv, 35), 10, 90);
        else if (key == L"Glow") f.glow = ParseBool(tv);
        else if (key == L"GlowColor") f.glowAuto = !ParseColor(tv, f.glowColor);
        else if (key == L"Glass") f.glass = ParseBool(tv);
        else if (key == L"Background") f.background = (FrameBackground)IndexOf(kBackgroundKeys, tv, 0);
        else if (key == L"GradientColor") f.color2Auto = !ParseColor(tv, f.color2);
        else if (key == L"Picture") f.picture = tv;
        else if (key == L"IconTint") f.tint = ParseBool(tv);
        else if (key == L"TintColor") ParseColor(tv, f.tintColor);
        else if (key == L"TintStrength") f.tintStrength = Clamp(ParseInt(tv, 100), 10, 100);
        else if (key == L"TabShape") f.tabShape = IndexOf(kTabShapeKeys, tv, 0);
        else if (key == L"TabWidth") f.tabWidth = IndexOf(kTabWidthKeys, tv, 0);
        else if (key == L"TabAccent") f.tabAccent = ParseBool(tv);
        else if (key == L"TabAccentColor") f.tabAccentAuto = !ParseColor(tv, f.tabAccentColor);
        else if (key == L"TabIcons") f.tabIcons = ParseBool(tv);
        else if (key == L"TabAdd") f.tabAdd = ParseBool(tv);
        else if (key == L"TabClose") f.tabClose = ParseBool(tv);
        else if (key == L"TabLines") f.tabLines = ParseBool(tv);
        else if (key == L"TitleCount") f.titleCount = ParseBool(tv);
        else if (key == L"TitleItalic") f.titleItalic = ParseBool(tv);
        else if (key == L"TitleUpper") f.titleUpper = ParseBool(tv);
        else if (key == L"TitleSpacing") f.titleSpacing = Clamp(ParseInt(tv, 0), 0, 2);
        else if (key == L"TitleBar") f.titleBar = Clamp(ParseInt(tv, 1), 0, 2);
        else if (key == L"GroupByFolder") f.groupByFolder = ParseBool(tv);
        else if (key == L"Rules") f.rules = tv;
        else if (key == L"RuleOrder") f.ruleOrder = Clamp(ParseInt(tv, 0), 0, 100000);
        else if (key == L"Title") f.title = tv;
        else if (key == L"Rect") ParseRect(tv, f.rect);
        else if (key == L"Color") ParseColor(tv, f.color);
        else if (key == L"Opacity") f.opacity = Clamp(ParseInt(tv, f.opacity), 0, 100);
        else if (key == L"Blur") f.blur = ParseBool(tv);
        else if (key == L"Radius") f.radius = Clamp(ParseInt(tv, f.radius), 0, 20);
        else if (key == L"Border") f.border = ParseBool(tv);
        else if (key == L"TitleMode") f.titleMode = (TitleMode)IndexOf(kTitleModeKeys, tv, 0);
        else if (key == L"TitleAlign") f.titleAlign = (TitleAlign)IndexOf(kAlignKeys, tv, 1);
        else if (key == L"TitleFont") f.titleFont = tv;
        else if (key == L"TitleSize") f.titleSize = Clamp(ParseInt(tv, 0), 0, 48);
        else if (key == L"TitleBold") f.titleBold = ParseBool(tv);
        else if (key == L"TitleColor") f.titleColorAuto = !ParseColor(tv, f.titleColor);
        else if (key == L"TitleTextColor") f.titleTextAuto = !ParseColor(tv, f.titleTextColor);
        else if (key == L"View") f.view = (ViewMode)IndexOf(kViewKeys, tv, (int)ViewMode::Large);
        else if (key == L"IconSize") f.iconSize = Clamp(ParseInt(tv, 0), 0, 256);
        else if (key == L"Spacing") f.spacing = IndexOf(kSpacingKeys, tv, 1);
        else if (key == L"LabelFont") f.labelFont = tv;
        else if (key == L"LabelSize") f.labelSize = Clamp(ParseInt(tv, 0), 0, 36);
        else if (key == L"TextColor") {
            if (ParseColor(tv, f.textColor)) f.text = TextMode::Custom;
            else f.text = (TextMode)IndexOf(kTextKeys, tv, 0);
        }
        else if (key == L"LabelShadow") f.labelShadow = ParseBool(tv);
        else if (key == L"LabelLines") f.labelLines = Clamp(ParseInt(tv, 2), 1, 3);
        else if (key == L"SortBy") f.sort = (SortKey)IndexOf(kSortKeys, tv, 0);
        else if (key == L"SortDescending") f.sortDesc = ParseBool(tv);
        else if (key == L"FoldersFirst") f.foldersFirst = ParseBool(tv);
        else if (key == L"ShowHidden") f.showHidden = ParseBool(tv);
        else if (key == L"Thumbnails") f.thumbnails = ParseBool(tv);
        else if (key == L"ShowExtensions") f.showExtensions = ParseBool(tv);
        else if (key == L"FolderSizes") f.folderSizes = ParseBool(tv);
        else if (key == L"ShowOnly") f.showOnly = tv;
        else if (key == L"Hide") f.hidePatterns = tv;
        else if (key == L"HideOlderThan") f.hideOlderDays = Clamp(ParseInt(tv, 0), 0, 36500);
        else if (key == L"MinSize") f.minSizeMB = Clamp(ParseInt(tv, 0), 0, 1 << 20);
        else if (key == L"FilesOnly") f.filesOnly = ParseBool(tv);
        else if (key == L"Collapsed") f.collapsed = ParseBool(tv);
        else if (key == L"Group") f.group = std::max(0, ParseInt(tv, 0));
        else if (key == L"Tab") f.tab = std::max(0, ParseInt(tv, 0));
        else if (key == L"ActiveTab") f.activeTab = ParseBool(tv);
    }
    // Drop broken entries, fix ids.
    int maxId = 0;
    for (auto& f : frames) maxId = std::max(maxId, f.id);
    for (auto& f : frames)
        if (f.id <= 0) f.id = ++maxId;
    frames.erase(std::remove_if(frames.begin(), frames.end(),
                                [](const FrameSettings& f) { return RcW(f.rect) <= 0 || RcH(f.rect) <= 0; }),
                 frames.end());
    // Where desktop item frames keep their files. A config without DesktopStore= is from before 1.5.0: its desktop
    // item frames keep their files on the desktop (as they did) - nothing moves without asking.
    const bool anyDesktopFrames = std::any_of(frames.begin(), frames.end(), [](const FrameSettings& f) { return f.kind == FrameKind::DesktopItems; });
    if (!sawDesktopStore) global.desktopStore = anyDesktopFrames ? DesktopStore::Desktop : DesktopStore::Folder;
    // A desktop item belongs to one frame only (the first one that lists it). Frames with folders of their own list
    // the names of the files in their folder: those only have to be unique in the frame.
    std::vector<std::wstring> seen;
    for (auto& f : frames) {
        if (f.kind != FrameKind::DesktopItems) { f.items.clear(); f.links.clear(); f.rules.clear(); continue; }
        f.moreFolders.clear();   // (folder frames only)
        f.offFolders.clear();
        if (f.store == DesktopStore::Folder) continue;
        f.links.clear();
        f.items.erase(std::remove_if(f.items.begin(), f.items.end(), [&](const std::wstring& k) {
                          const bool dup = std::any_of(seen.begin(), seen.end(),
                                                       [&](const std::wstring& s) { return _wcsicmp(s.c_str(), k.c_str()) == 0; });
                          if (!dup) seen.push_back(k);
                          return dup;
                      }),
                      f.items.end());
    }
    // Tab groups: at least two tabs, positions 0..n-1, exactly one shown, one shared place and state.
    std::unordered_map<int, std::vector<FrameSettings*>> groups;
    for (auto& f : frames)
        if (f.group > 0) groups[f.group].push_back(&f);
    for (auto& [gid, members] : groups) {
        maxId = std::max(maxId, gid);
        if (members.size() < 2) {
            for (FrameSettings* m : members) { m->group = 0; m->tab = 0; m->activeTab = false; }
            continue;
        }
        std::stable_sort(members.begin(), members.end(), [](const FrameSettings* a, const FrameSettings* b) { return a->tab < b->tab; });
        FrameSettings* active = nullptr;
        for (FrameSettings* m : members)
            if (m->activeTab && !active) active = m;
        if (!active) active = members.front();
        for (size_t i = 0; i < members.size(); ++i) {
            members[i]->tab = (int)i;
            members[i]->activeTab = members[i] == active;
            members[i]->rect = active->rect;
            members[i]->collapsed = active->collapsed;
        }
    }
    for (auto& f : frames)
        if (f.group <= 0) { f.group = 0; f.tab = 0; f.activeTab = false; }
    global.nextId = std::max(global.nextId, maxId + 1);
    return true;
}

bool Config::SaveTo(const std::wstring& path) const {
    std::wstring out;
    out += L"; DeskFrames configuration - written automatically\r\n";
    out += L"[General]\r\n";
    out += L"Locked=" + B(global.locked) + L"\r\n";
    out += L"DrawToCreate=" + B(global.drawToCreate) + L"\r\n";
    out += L"DrawMenu=" + B(global.drawMenu) + L"\r\n";
    out += L"HoverExpand=" + B(global.hoverExpand) + L"\r\n";
    out += L"Snap=" + B(global.snap) + L"\r\n";
    out += L"PushIcons=" + B(global.pushIcons) + L"\r\n";
    out += L"Welcomed=" + B(global.welcomed) + L"\r\n";
    out += L"NextId=" + I(global.nextId) + L"\r\n";
    out += L"CheckForUpdates=" + B(global.autoUpdate) + L"\r\n";
    out += L"LastUpdateCheck=" + std::to_wstring(global.lastUpdateCheck) + L"\r\n";
    if (!global.updateNotified.empty()) out += L"UpdateNotified=" + global.updateNotified + L"\r\n";
    if (!global.lastVersion.empty()) out += L"LastVersion=" + global.lastVersion + L"\r\n";
    out += L"QuickHide=" + B(global.quickHide) + L"\r\n";
    out += std::wstring(L"QuickHideScope=") + (global.quickHideIcons ? L"all" : L"frames") + L"\r\n";
    out += L"QuickHideTipShown=" + B(global.quickHideTipShown) + L"\r\n";
    out += L"QuickHideHotkey=" + global.quickHideKey + L"\r\n";
    out += L"PeekHotkey=" + global.peekKey + L"\r\n";
    out += L"MonitorLayouts=" + B(global.monitorLayouts) + L"\r\n";
    if (!global.monitorSetup.empty()) out += L"MonitorSetup=" + global.monitorSetup + L"\r\n";
    out += L"OpenOnDoubleClick=" + B(global.openOnDoubleClick) + L"\r\n";
    out += L"ClickToRename=" + B(global.clickToRename) + L"\r\n";
    out += std::wstring(L"TypeInFrames=") + (global.typeToFilter ? L"filter" : L"jump") + L"\r\n";
    out += std::wstring(L"DesktopStore=") + kStoreKeys[Clamp((int)global.desktopStore, 0, (int)DesktopStore::Count - 1)] + L"\r\n";
    out += L"StoreTipShown=" + B(global.storeTipShown) + L"\r\n";
    out += L"LabelsAndNotes=" + B(global.labels) + L"\r\n";
    out += L"UndoRemove=" + B(global.undoRemove) + L"\r\n";
    out += L"CleanupSuggestions=" + B(global.cleanup) + L"\r\n";
    out += L"MoveToMenu=" + B(global.moveToMenu) + L"\r\n";
    out += L"AnimateFade=" + B(global.animFade) + L"\r\n";
    out += L"AnimateRoll=" + B(global.animRoll) + L"\r\n";
    out += std::wstring(L"AnimationSpeed=") + kSpeedKeys[Clamp(global.animSpeed, 0, 2)] + L"\r\n";
    out += L"NoteOnHover=" + B(global.noteHover) + L"\r\n";
    out += L"MergeTabs=" + B(global.mergeOnDrop) + L"\r\n";
    out += L"WheelSwitchesTabs=" + B(global.wheelTabs) + L"\r\n";
    out += L"DragOpensTab=" + B(global.dragOpensTab) + L"\r\n";
    out += L"NotesHotkey=" + global.notesKey + L"\r\n";
    out += L"CleanupDays=" + I(global.cleanupDays) + L"\r\n";
    if (global.cleanupFrame > 0) out += L"CleanupFrame=" + I(global.cleanupFrame) + L"\r\n";
    if (global.cleanupNotified > 0) out += L"CleanupNotified=" + std::to_wstring(global.cleanupNotified) + L"\r\n";
    if (!global.explorerAddin) out += L"ExplorerAddin=0\r\n";           // (hidden options: written only when changed)
    if (global.explorerAddinLog) out += L"ExplorerAddinLog=1\r\n";
    for (const auto& f : frames) {
        out += L"\r\n[Frame" + I(f.id) + L"]\r\n";
        out += std::wstring(L"Kind=") + kKindKeys[Clamp((int)f.kind, 0, (int)FrameKind::Count - 1)] + L"\r\n";
        if (f.kind == FrameKind::DesktopItems)
            out += std::wstring(L"Store=") + kStoreKeys[Clamp((int)f.store, 0, (int)DesktopStore::Count - 1)] + L"\r\n";
        out += L"Folder=" + f.folder + L"\r\n";
        for (const auto& m : f.moreFolders) out += L"AlsoFolder=" + m + L"\r\n";
        for (const auto& m : f.offFolders) out += L"FolderOff=" + m + L"\r\n";
        if (!f.titleIcon.empty()) out += L"TitleIcon=" + f.titleIcon + L"\r\n";
        if (!f.note.empty()) out += L"Note=" + EscapeNote(f.note) + L"\r\n";
        if (f.notePinned) out += L"NotePinned=1\r\n";
        if (f.noteColor) out += L"NoteColor=" + I(f.noteColor) + L"\r\n";
        if (f.idleFade) out += L"FadeWhenIdle=1\r\n";
        if (f.idleOpacity != 35) out += L"IdleOpacity=" + I(f.idleOpacity) + L"\r\n";
        if (f.glow) out += L"Glow=1\r\n";
        if (!f.glowAuto) out += L"GlowColor=" + ColorStr(f.glowColor) + L"\r\n";
        if (f.glass) out += L"Glass=1\r\n";
        if (f.background != FrameBackground::Color)
            out += std::wstring(L"Background=") + kBackgroundKeys[Clamp((int)f.background, 0, (int)FrameBackground::Count - 1)] + L"\r\n";
        if (!f.color2Auto) out += L"GradientColor=" + ColorStr(f.color2) + L"\r\n";
        if (!f.picture.empty()) out += L"Picture=" + f.picture + L"\r\n";
        if (f.tint) out += L"IconTint=1\r\n";
        if (f.tintColor != FrameSettings{}.tintColor) out += L"TintColor=" + ColorStr(f.tintColor) + L"\r\n";
        if (f.tintStrength != 100) out += L"TintStrength=" + I(f.tintStrength) + L"\r\n";
        if (f.tabShape) out += std::wstring(L"TabShape=") + kTabShapeKeys[Clamp(f.tabShape, 0, 2)] + L"\r\n";
        if (f.tabWidth) out += std::wstring(L"TabWidth=") + kTabWidthKeys[Clamp(f.tabWidth, 0, 1)] + L"\r\n";
        if (f.tabAccent) out += L"TabAccent=1\r\n";
        if (!f.tabAccentAuto) out += L"TabAccentColor=" + ColorStr(f.tabAccentColor) + L"\r\n";
        if (!f.tabIcons) out += L"TabIcons=0\r\n";
        if (!f.tabAdd) out += L"TabAdd=0\r\n";
        if (!f.tabClose) out += L"TabClose=0\r\n";
        if (!f.tabLines) out += L"TabLines=0\r\n";
        if (f.titleCount) out += L"TitleCount=1\r\n";
        if (f.titleItalic) out += L"TitleItalic=1\r\n";
        if (f.titleUpper) out += L"TitleUpper=1\r\n";
        if (f.titleSpacing) out += L"TitleSpacing=" + I(f.titleSpacing) + L"\r\n";
        if (f.titleBar != 1) out += L"TitleBar=" + I(f.titleBar) + L"\r\n";
        if (f.groupByFolder) out += L"GroupByFolder=1\r\n";
        if (f.kind == FrameKind::DesktopItems) {
            for (const auto& it : f.items) out += L"Item=" + it + L"\r\n";
            if (f.store == DesktopStore::Folder)
                for (const auto& l : f.links) out += L"Link=" + l.file + L"|" + l.original + L"\r\n";
            if (!f.rules.empty()) out += L"Rules=" + f.rules + L"\r\n";
            if (!f.rules.empty() && f.ruleOrder > 0) out += L"RuleOrder=" + I(f.ruleOrder) + L"\r\n";
        }
        out += L"Title=" + f.title + L"\r\n";
        out += L"Rect=" + I(f.rect.left) + L"," + I(f.rect.top) + L"," + I(RcW(f.rect)) + L"," + I(RcH(f.rect)) + L"\r\n";
        out += L"Color=" + ColorStr(f.color) + L"\r\n";
        out += L"Opacity=" + I(f.opacity) + L"\r\n";
        out += L"Blur=" + B(f.blur) + L"\r\n";
        out += L"Radius=" + I(f.radius) + L"\r\n";
        out += L"Border=" + B(f.border) + L"\r\n";
        out += std::wstring(L"TitleMode=") + kTitleModeKeys[Clamp((int)f.titleMode, 0, 2)] + L"\r\n";
        out += std::wstring(L"TitleAlign=") + kAlignKeys[Clamp((int)f.titleAlign, 0, 2)] + L"\r\n";
        out += L"TitleFont=" + f.titleFont + L"\r\n";
        out += L"TitleSize=" + I(f.titleSize) + L"\r\n";
        out += L"TitleBold=" + B(f.titleBold) + L"\r\n";
        out += L"TitleColor=" + (f.titleColorAuto ? std::wstring(L"auto") : ColorStr(f.titleColor)) + L"\r\n";
        out += L"TitleTextColor=" + (f.titleTextAuto ? std::wstring(L"auto") : ColorStr(f.titleTextColor)) + L"\r\n";
        out += std::wstring(L"View=") + kViewKeys[Clamp((int)f.view, 0, (int)ViewMode::Count - 1)] + L"\r\n";
        out += L"IconSize=" + I(f.iconSize) + L"\r\n";
        out += std::wstring(L"Spacing=") + kSpacingKeys[Clamp(f.spacing, 0, 2)] + L"\r\n";
        out += L"LabelFont=" + f.labelFont + L"\r\n";
        out += L"LabelSize=" + I(f.labelSize) + L"\r\n";
        out += L"TextColor=" + (f.text == TextMode::Custom ? ColorStr(f.textColor) : std::wstring(kTextKeys[Clamp((int)f.text, 0, 2)])) + L"\r\n";
        out += L"LabelShadow=" + B(f.labelShadow) + L"\r\n";
        out += L"LabelLines=" + I(f.labelLines) + L"\r\n";
        out += std::wstring(L"SortBy=") + kSortKeys[Clamp((int)f.sort, 0, (int)SortKey::Count - 1)] + L"\r\n";
        out += L"SortDescending=" + B(f.sortDesc) + L"\r\n";
        out += L"FoldersFirst=" + B(f.foldersFirst) + L"\r\n";
        out += L"ShowHidden=" + B(f.showHidden) + L"\r\n";
        out += L"Thumbnails=" + B(f.thumbnails) + L"\r\n";
        out += L"ShowExtensions=" + B(f.showExtensions) + L"\r\n";
        if (f.folderSizes) out += L"FolderSizes=1\r\n";
        if (!f.showOnly.empty()) out += L"ShowOnly=" + f.showOnly + L"\r\n";
        if (!f.hidePatterns.empty()) out += L"Hide=" + f.hidePatterns + L"\r\n";
        if (f.hideOlderDays > 0) out += L"HideOlderThan=" + I(f.hideOlderDays) + L"\r\n";
        if (f.minSizeMB > 0) out += L"MinSize=" + I(f.minSizeMB) + L"\r\n";
        if (f.filesOnly) out += L"FilesOnly=1\r\n";
        out += L"Collapsed=" + B(f.collapsed) + L"\r\n";
        if (f.group > 0) {
            out += L"Group=" + I(f.group) + L"\r\n";
            out += L"Tab=" + I(f.tab) + L"\r\n";
            out += L"ActiveTab=" + B(f.activeTab) + L"\r\n";
        }
    }
    if (!labels.empty()) {
        out += L"\r\n[Labels]\r\n";
        for (const auto& l : labels) out += L"Item=" + I(l.color) + L"|" + l.path + L"|" + l.note + L"\r\n";
    }
    const std::string bytes = WideToUtf8(out);

    const size_t slash = path.find_last_of(L"\\/");
    if (slash != std::wstring::npos) SHCreateDirectoryExW(nullptr, path.substr(0, slash).c_str(), nullptr);
    const std::wstring tmp = path + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const BOOL ok = WriteFile(h, bytes.data(), (DWORD)bytes.size(), &written, nullptr) && written == bytes.size();
    FlushFileBuffers(h);
    CloseHandle(h);
    if (!ok) { DeleteFileW(tmp.c_str()); return false; }
    return MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}
