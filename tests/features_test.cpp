// DeskFrames - scripted tests for quick-hide, Peek, shortcuts, sorting rules, saved layouts, frame places per
// monitor setup and the crash marker (links the real app sources, replaces main.cpp).
//
// Usage: features_test.exe <empty work folder> [safe|desktop]
//   safe (default)  an isolated configuration in <work folder>; frames only - the desktop icons are not touched
//                   (saving / restoring a layout reads and writes back the icon positions it just read).
//                   Peek darkens the screen for a moment; settings pages are saved as pictures.
//   desktop         also: quick-hide hides the real desktop icons for a moment, and sorting rules take test files
//                   created on the real desktop (deleted at the end). Back up the icon layout first:
//                   DeskFrames.exe /icons-save <file>
// Mouse input is sent as window messages; the real mouse pointer never moves.
#include "app.h"
#include "frame.h"
#include "shell.h"
#include "desktop.h"
#include "hotkeys.h"
#include "rules.h"
#include "layouts.h"
#include "settings_window.h"
#include <wincodec.h>
#include <cstdio>
#include <cstdarg>
#include <fstream>

static int g_pass = 0, g_fail = 0;
static std::wstring g_work;
static std::vector<std::wstring> g_testFiles;

static void Check(bool ok, const wchar_t* fmt, ...) {
    wchar_t buf[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(buf, _TRUNCATE, fmt, ap);
    va_end(ap);
    if (ok) ++g_pass; else ++g_fail;
    wprintf(L"  %s %s\n", ok ? L"ok  " : L"FAIL", buf);
    fflush(stdout);
}

static void Pump(DWORD ms) {
    const ULONGLONG end = GetTickCount64() + ms;
    MSG msg;
    for (;;) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        const ULONGLONG now = GetTickCount64();
        if (now >= end) break;
        MsgWaitForMultipleObjects(0, nullptr, FALSE, (DWORD)std::min<ULONGLONG>(15, end - now), QS_ALLINPUT);
    }
}

static bool PumpUntil(const std::function<bool()>& cond, DWORD timeoutMs) {
    const ULONGLONG end = GetTickCount64() + timeoutMs;
    while (GetTickCount64() < end) {
        if (cond()) return true;
        Pump(20);
    }
    return cond();
}

static void WriteText(const std::wstring& path, const std::string& text) {
    std::ofstream o(path, std::ios::binary);
    o << text;
}

static std::string Utf8(const std::wstring& w) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

static bool FileExists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

static bool SameRect(const RECT& a, const RECT& b) { return EqualRect(&a, &b) != FALSE; }

// ---- private access -------------------------------------------------------------------------------
class FrameTest {
public:
    static bool Loaded(Frame* f) { return f->m_state == Frame::State::Normal && !f->m_loading; }
    static int IndexOfKey(Frame* f, const std::wstring& key) {
        for (size_t i = 0; i < f->m_items.size(); ++i)
            if (_wcsicmp(f->m_items[i]->key.c_str(), key.c_str()) == 0) return (int)i;
        return -1;
    }
    static bool NavigateInto(Frame* f, int i) { return f->TryNavigateInto(i); }   // (what a double-click tries first)
    static size_t Depth(Frame* f) { return f->m_history.size(); }
    static void Back(Frame* f) { f->GoBack(); }
};

class AppTest {
public:
    static App& A() { return App::Get(); }
    static bool Crashed() { return A().m_crashed; }
    static std::wstring LastBalloon() { return A().m_lastBalloon; }
    static HWND Overlay() { return A().m_peekOverlay; }
    static HWND HiddenList() { return A().m_hiddenList; }
    static HWND Ctrl() { return A().m_ctrl; }
    static void DoubleClick() { A().OnDeskDrag(DesktopGesture::DoubleClick, POINT{0, 0}); }
    static std::wstring MonitorSetup() { return A().m_monitorSetup; }
    static void SetMonitorSetup(const std::wstring& s) { A().m_monitorSetup = s; }
    static void MonitorsChanged() { A().OnMonitorsChanged(); }
    static void EnsureOnScreen() { A().EnsureFramesOnScreen(); }
    static bool AboveDesktop(HWND h) { return A().IsAboveDesktop(h, A().DesktopHost()); }
    static void SaveNow() { A().SaveNow(); }
};

static App& A() { return App::Get(); }
static Frame* ById(int id) { return A().FindFrame(id); }
static bool Visible(Frame* f) { return f && f->Hwnd() && IsWindowVisible(f->Hwnd()); }
static bool Topmost(Frame* f) { return f && f->Hwnd() && (GetWindowLongW(f->Hwnd(), GWL_EXSTYLE) & WS_EX_TOPMOST); }

static bool AboveInZOrder(HWND upper, HWND lower) {
    for (HWND w = GetWindow(upper, GW_HWNDNEXT); w; w = GetWindow(w, GW_HWNDNEXT))
        if (w == lower) return true;
    return false;
}

static bool SaveWindowPng(HWND hwnd, const std::wstring& file) {
    RECT r{};
    GetWindowRect(hwnd, &r);
    const int w = RcW(r), h = RcH(r);
    if (w <= 0 || h <= 0) return false;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old = SelectObject(dc, bmp);
    PrintWindow(hwnd, dc, PW_RENDERFULLCONTENT);
    SelectObject(dc, old);
    if (bits)
        for (int i = 0; i < w * h; ++i) static_cast<BYTE*>(bits)[i * 4 + 3] = 255;
    bool ok = false;
    ComPtr<IWICImagingFactory> f;
    ComPtr<IWICBitmapEncoder> enc;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IWICStream> stream;
    if (bits && SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f))) &&
        SUCCEEDED(f->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(file.c_str(), GENERIC_WRITE)) &&
        SUCCEEDED(f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) && SUCCEEDED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache)) &&
        SUCCEEDED(enc->CreateNewFrame(&frame, nullptr)) && SUCCEEDED(frame->Initialize(nullptr)) && SUCCEEDED(frame->SetSize(w, h))) {
        WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
        ok = SUCCEEDED(frame->SetPixelFormat(&fmt)) && IsEqualGUID(fmt, GUID_WICPixelFormat32bppBGRA) &&
             SUCCEEDED(frame->WritePixels(h, w * 4, w * h * 4, (BYTE*)bits)) && SUCCEEDED(frame->Commit()) && SUCCEEDED(enc->Commit());
    }
    DeleteObject(bmp);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
    return ok;
}

// ---- unit-level ---------------------------------------------------------------------------------------
static void TestShortcuts() {
    wprintf(L"\n== shortcuts ==\n");
    const hotkeys::Combo a = hotkeys::Parse(L"Ctrl+Alt+Space");
    Check(a.Valid() && a.mods == (MOD_CONTROL | MOD_ALT) && a.vk == VK_SPACE, L"\"Ctrl+Alt+Space\" parsed");
    Check(hotkeys::ToConfig(a) == L"Ctrl+Alt+Space" && hotkeys::Display(a) == L"Ctrl + Alt + Space", L"written back and shown");
    const hotkeys::Combo b = hotkeys::Parse(L"  ctrl + shift + f12 ");
    Check(b.Valid() && hotkeys::ToConfig(b) == L"Ctrl+Shift+F12", L"spaces and lower case: %s", hotkeys::ToConfig(b).c_str());
    Check(!hotkeys::Parse(L"Space").Valid() && !hotkeys::Parse(L"Ctrl+").Valid() && !hotkeys::Parse(L"Ctrl+Foo").Valid() &&
              !hotkeys::Parse(L"").Valid() && hotkeys::Display(hotkeys::Parse(L"")) == L"Off",
          L"no modifier / no key / unknown key / empty = off");
    bool allValid = hotkeys::Choices().front().empty();
    for (size_t i = 1; i < hotkeys::Choices().size(); ++i) allValid &= hotkeys::Parse(hotkeys::Choices()[i]).Valid();
    Check(allValid, L"the %zu choices in settings: Off first, then valid shortcuts", hotkeys::Choices().size());
}

static void TestRules() {
    wprintf(L"\n== sorting rules ==\n");
    const auto parts = rules::Split(L"*.pdf; *.PDF ,Invoice*;;  ");
    Check(parts.size() == 2 && parts[0] == L"*.pdf" && parts[1] == L"Invoice*", L"split: trimmed, empty and duplicate patterns dropped");
    Check(rules::Normalize(L" *.pdf ;Invoice*; ") == L"*.pdf; Invoice*", L"normalized text");
    Check(rules::Matches(L"*.pdf; Invoice*", L"Report.PDF", false) && rules::Matches(L"*.pdf; Invoice*", L"Invoice 12.xlsx", false) &&
              !rules::Matches(L"*.pdf; Invoice*", L"notes.txt", false),
          L"*.pdf matches Report.PDF, Invoice* matches \"Invoice 12.xlsx\", not notes.txt");
    Check(rules::Matches(L"[folders]", L"Projects", true) && !rules::Matches(L"[folders]", L"Projects", false), L"[folders] matches folders only");
    const std::wstring docs = rules::AddPatterns(L"*.pdf", rules::Groups()[0].patterns);
    Check(docs.find(L"*.docx") != std::wstring::npos && docs.find(L"*.pdf") == docs.rfind(L"*.pdf"), L"adding the Documents group: %zu patterns, *.pdf once",
          rules::Split(docs).size());
}

static void TestDoubleClick() {
    wprintf(L"\n== double-click detection (quick-hide) ==\n");
    DoubleClickTracker t;
    const bool first = t.Click(POINT{100, 100}, 1000, 500, 4, 4);
    const bool second = t.Click(POINT{102, 101}, 1300, 500, 4, 4);
    const bool third = t.Click(POINT{102, 101}, 1400, 500, 4, 4);
    Check(!first && second && !third, L"click, click within time and distance = double-click; a third click starts over");
    t.Reset();
    const bool far1 = t.Click(POINT{300, 300}, 2000, 500, 4, 4), far2 = t.Click(POINT{310, 300}, 2100, 500, 4, 4);
    t.Reset();
    const bool slow1 = t.Click(POINT{50, 50}, 3000, 500, 4, 4), slow2 = t.Click(POINT{50, 50}, 3600, 500, 4, 4);
    Check(!far1 && !far2 && !slow1 && !slow2, L"too far apart, too slow: no double-click");
    t.Reset();
    const bool wrap1 = t.Click(POINT{5, 5}, 0xFFFFFF00u, 500, 4, 4), wrap2 = t.Click(POINT{5, 5}, 0x00000050u, 500, 4, 4);
    Check(!wrap1 && wrap2, L"works across the tick-count wrap-around");
}

static void TestLayoutFiles() {
    wprintf(L"\n== layout files ==\n");
    std::wstring err;
    Check(layouts::ValidName(L"Work", &err) && layouts::ValidName(L"  Gaming setup 2 ", &err), L"usable names");
    const bool bad = !layouts::ValidName(L"", &err) && !layouts::ValidName(L"a/b", &err) && !layouts::ValidName(L"CON", &err) &&
                     !layouts::ValidName(L"x.", &err) && !layouts::ValidName(std::wstring(61, L'n'), &err);
    Check(bad, L"refused: empty, a/b, CON, trailing period, 61 characters (last: %s)", err.c_str());
    std::vector<layouts::FramePlace> places{{7, RECT{10, 20, 410, 320}, false}, {9, RECT{-500, 40, -100, 300}, true}};
    Check(layouts::SavePlaces(L"TEST|SETUP@96", places), L"frame places saved for a monitor setup");
    std::vector<layouts::FramePlace> back, other;
    const bool loaded = layouts::LoadPlaces(L"TEST|SETUP@96", back);
    Check(loaded && back.size() == 2 && back[1].id == 9 && SameRect(back[1].rect, places[1].rect) && back[1].collapsed,
          L"read back (negative coordinates, roll-up state)");
    Check(!layouts::LoadPlaces(L"ANOTHER|SETUP@96", other), L"another monitor setup has nothing stored");
    const std::wstring setup = layouts::MonitorSetup();
    Check(!setup.empty() && setup == layouts::MonitorSetup(), L"current monitors: %s", setup.c_str());
}

// ---- with the app ----------------------------------------------------------------------------------------
static void WriteConfig(const std::wstring& cfg, const std::wstring& data) {
    auto frame = [&](int id, const wchar_t* kind, const std::wstring& folder, const wchar_t* title, int x, int y, const wchar_t* rules) {
        std::wstring s = L"\r\n[Frame" + std::to_wstring(id) + L"]\r\nKind=" + kind + L"\r\nFolder=" + folder + L"\r\nTitle=" + title +
                         L"\r\nRect=" + std::to_wstring(x) + L"," + std::to_wstring(y) + L",400,240\r\nOpacity=80\r\nBlur=0\r\nView=medium\r\n";
        if (*rules) s += std::wstring(L"Rules=") + rules + L"\r\n";
        return s;
    };
    std::wstring t = L"[General]\r\nDrawToCreate=0\r\nPushIcons=0\r\nWelcomed=1\r\nNextId=20\r\nCheckForUpdates=0\r\nLastVersion=" DF_VERSION_STR
                     L"\r\nQuickHide=1\r\nQuickHideIcons=1\r\nQuickHideTipShown=1\r\nPeekHotkey=Ctrl+Alt+Shift+F11\r\nMonitorLayouts=1\r\n";
    // (QuickHideIcons=1 is how 1.4.0 saved its default: 1.4.1 no longer reads it - quick-hide hides frames only)
    t += frame(1, L"folder", data + L"\\Alpha", L"Alpha", 200, 300, L"");
    t += frame(2, L"folder", data + L"\\Beta", L"Beta", 700, 300, L"");
    // Rules that no real desktop item matches: a test must never take the user's own icons.
    t += frame(3, L"desktop", L"", L"Inbox", 1200, 300, L"DFTEST-inbox*");
    t += frame(4, L"desktop", L"", L"Pictures", 1700, 300, L"DFTEST-pics*");
    WriteText(cfg, Utf8(t));
}

static void TestCrashMarker(const std::wstring& marker) {
    wprintf(L"\n== crash safety ==\n");
    Check(AppTest::Crashed(), L"a marker left by an earlier run = it did not end normally");
    const std::wstring said = AppTest::LastBalloon();
    Check(said == L"DeskFrames was not closed properly", L"the tray says so (\"%s\")", said.c_str());
    std::ifstream in(marker);
    std::string pid;
    in >> pid;
    Check(pid == std::to_string(GetCurrentProcessId()), L"the marker now belongs to this run (pid %S)", pid.c_str());
}

static void TestQuickHide() {
    wprintf(L"\n== quick-hide ==\n");
    Check(!A().Global().quickHideIcons, L"a 1.4.0 config (QuickHideIcons=1) now means: quick-hide hides frames only");
    AppTest::SaveNow();
    std::ifstream cfg(g_work + L"\\config.ini");
    const std::string text((std::istreambuf_iterator<char>(cfg)), std::istreambuf_iterator<char>());
    Check(text.find("QuickHideScope=frames") != std::string::npos && text.find("QuickHideIcons=") == std::string::npos,
          L"saved as QuickHideScope=frames");
    std::vector<Frame*> frames;
    for (const auto& f : A().Frames()) frames.push_back(f.get());
    auto allVisible = [&](bool v) { return std::all_of(frames.begin(), frames.end(), [v](Frame* f) { return Visible(f) == v; }); };
    Check(allVisible(true), L"%zu frames shown", frames.size());
    AppTest::DoubleClick();   // what the mouse hook reports for a double-click on an empty spot of the desktop
    Check(A().QuickHidden() && allVisible(false), L"double-click on the desktop: all frames hidden");
    Check(!AppTest::HiddenList(), L"\"also hide the other desktop icons\" is off: the desktop icons stay");
    AppTest::DoubleClick();
    Check(!A().QuickHidden() && allVisible(true), L"double-click again: all frames back");
    A().SetQuickHidden(true);
    Frame* f = A().CreateFrame(RECT{300, 650, 700, 890}, KnownFolderPath(FOLDERID_Documents));
    Check(f && !A().QuickHidden() && allVisible(true), L"a new frame ends quick-hide");
    if (f) A().RemoveFrame(f, false);
    Pump(200);
    A().SetQuickHideOptions(false, false);
    AppTest::DoubleClick();
    Check(!A().QuickHidden(), L"with the double-click option off, a double-click does nothing");
    A().SetQuickHideOptions(true, false);
}

static void TestPeek() {
    wprintf(L"\n== Peek ==\n");
    Frame* alpha = ById(1);
    if (!alpha) { Check(false, L"Alpha exists"); return; }
    // Another program coming to the front ends Peek (on purpose); someone working on this PC can do that
    // during a test - try again then.
    for (int attempt = 1; attempt <= 3; ++attempt) {
        A().StartPeek();
        Pump(150);
        if (A().Peeking()) break;
        wprintf(L"       (attempt %d: Peek ended at once - foreground %p)\n", attempt, (void*)GetForegroundWindow());
    }
    HWND veil = AppTest::Overlay();
    Check(A().Peeking() && veil && IsWindowVisible(veil), L"Peek: a dark veil covers the screen");
    bool topmost = true, aboveVeil = true;
    std::wstring bad;
    for (const auto& f : A().Frames())
        if (f->IsShown()) {
            const bool t = Topmost(f.get()), a = AboveInZOrder(f->Hwnd(), veil);
            if (!t || !a) bad += L" " + f->DisplayTitle() + (t ? L"" : L"(not topmost)") + (a ? L"" : L"(below the veil)");
            topmost &= t;
            aboveVeil &= a;
        }
    Check(topmost && aboveVeil, L"every shown frame is above all windows and above the veil%s%s", bad.c_str(),
          A().Peeking() ? L"" : L" - Peek already ended (another program came to the front)");
    SendMessageW(veil, WM_KEYDOWN, VK_ESCAPE, 0);
    Pump(150);
    Check(!A().Peeking() && !IsWindowVisible(veil) && !Topmost(alpha), L"Esc ends it: veil gone, frames no longer on top");
    Check(AppTest::AboveDesktop(alpha->Hwnd()), L"frames are back on the desktop layer");
    A().StartPeek();
    SendMessageW(veil, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(5, 5));
    Check(!A().Peeking(), L"a click on the veil ends it");
    SendMessageW(AppTest::Ctrl(), WM_HOTKEY, 0x4446 + App::HotkeyPeek, 0);   // (kHotkeyBase in app.cpp)
    const bool on = A().Peeking();
    SendMessageW(AppTest::Ctrl(), WM_HOTKEY, 0x4446 + App::HotkeyPeek, 0);
    Check(on && !A().Peeking(), L"the Peek shortcut starts and ends it");
    A().SetQuickHidden(true);
    A().StartPeek();
    const bool shownDuringPeek = Visible(alpha);
    A().EndPeek();
    Check(shownDuringPeek && !Visible(alpha) && A().QuickHidden(), L"Peek shows quick-hidden frames and hides them again after");
    A().SetQuickHidden(false);
    SendMessageW(AppTest::Ctrl(), WM_HOTKEY, 0x4446 + App::HotkeyQuickHide, 0);
    const bool hid = A().QuickHidden();
    SendMessageW(AppTest::Ctrl(), WM_HOTKEY, 0x4446 + App::HotkeyQuickHide, 0);
    Check(hid && !A().QuickHidden(), L"the quick-hide shortcut toggles quick-hide");
}

static void TestShortcutRegistration() {
    wprintf(L"\n== shortcut registration ==\n");
    Check(!A().HotkeyTaken(App::HotkeyPeek), L"Peek shortcut from the config (Ctrl+Alt+Shift+F11) registered");
    HWND other = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    const bool mine = RegisterHotKey(other, 1, MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, VK_F10) != FALSE;
    A().SetHotkey(App::HotkeyQuickHide, L"Ctrl+Alt+Shift+F10");
    Check(mine && A().HotkeyTaken(App::HotkeyQuickHide), L"a shortcut another program holds is reported as taken");
    UnregisterHotKey(other, 1);
    DestroyWindow(other);
    A().SetHotkey(App::HotkeyQuickHide, L"Ctrl+Alt+Shift+F10");
    Check(!A().HotkeyTaken(App::HotkeyQuickHide), L"... and works once it is free");
    A().SetHotkey(App::HotkeyQuickHide, L"");
    Check(!A().HotkeyTaken(App::HotkeyQuickHide) && A().Global().quickHideKey.empty(), L"set to Off");
}

static void TestRuleTargets() {
    wprintf(L"\n== sorting rules: which frame takes an item ==\n");
    Frame* inbox = ById(3);
    Frame* pics = ById(4);
    if (!inbox || !pics) { Check(false, L"Inbox and Pictures exist"); return; }
    // Broad rules only for these checks - no messages are handled in between, so no real desktop item is taken.
    A().UpdateFrames(3, [](FrameSettings& s) { s.rules = L"*.pdf; Invoice*; [folders]"; });
    A().UpdateFrames(4, [](FrameSettings& s) { s.rules = L"*.png; *.jpg"; });
    const std::wstring desk = KnownFolderPath(FOLDERID_Desktop);
    const bool pdf = A().RuleTarget(desk + L"\\report.PDF", false) == inbox;
    const bool invoice = A().RuleTarget(desk + L"\\Invoice 2026-12.xlsx", false) == inbox;
    const bool jpg = A().RuleTarget(desk + L"\\holiday.jpg", false) == pics;
    const bool folder = A().RuleTarget(desk + L"\\Projects", true) == inbox;
    const bool first = A().RuleTarget(desk + L"\\Invoice scan.png", false) == inbox;
    const bool none = A().RuleTarget(desk + L"\\notes.txt", false) == nullptr;
    A().UpdateFrames(3, [](FrameSettings& s) { s.rules = L"DFTEST-inbox*"; });
    A().UpdateFrames(4, [](FrameSettings& s) { s.rules = L"DFTEST-pics*"; });
    Check(pdf, L"report.PDF -> Inbox (*.pdf)");
    Check(invoice, L"Invoice 2026-12.xlsx -> Inbox (Invoice*)");
    Check(jpg, L"holiday.jpg -> Pictures (*.jpg)");
    Check(folder, L"a folder -> Inbox ([folders])");
    Check(first, L"matches both: the first frame wins");
    Check(none, L"notes.txt matches no rule: stays on the desktop");
}

static void TestLayouts() {
    wprintf(L"\n== saved layouts ==\n");
    Frame* alpha = ById(1);
    if (!alpha || !ById(2)) { Check(false, L"Alpha and Beta exist"); return; }
    const RECT before = alpha->Settings().rect;
    std::wstring err;
    Check(A().SaveLayoutAs(L"Test layout", err), L"saved as \"Test layout\" %s", err.c_str());
    Check(FileExists(layouts::ConfigFile(L"Test layout")) && FileExists(layouts::IconsFile(L"Test layout")),
          L"frames and desktop icon positions written to %s", layouts::Dir().c_str());
    const auto names = layouts::Names();
    Check(std::find(names.begin(), names.end(), L"Test layout") != names.end(), L"listed (%zu saved)", names.size());
    RECT moved = before;
    OffsetRect(&moved, 80, 60);
    alpha->SetGeometry(moved, false);
    A().RemoveFrame(ById(2), false);
    PumpUntil([] { return ById(2) == nullptr; }, 2000);
    Check(ById(2) == nullptr && SameRect(ById(1)->Settings().rect, moved), L"changed: Alpha moved, Beta removed");
    Check(A().RestoreSavedLayout(L"Test layout", err), L"restored %s", err.c_str());
    Pump(600);
    Check(ById(2) != nullptr && ById(1) && SameRect(ById(1)->Settings().rect, before), L"Beta is back and Alpha is in its saved place");
    Check(ById(3) && ById(3)->Settings().rules == L"DFTEST-inbox*", L"sorting rules came back with the layout");
    const auto after = layouts::Names();
    Check(std::find(after.begin(), after.end(), std::wstring(layouts::kBeforeRestore)) != after.end(),
          L"the layout before the restore was kept as \"%s\"", layouts::kBeforeRestore);
    err.clear();
    const bool restoredMissing = A().RestoreSavedLayout(L"No such layout", err);   // (before Check: argument order)
    Check(!restoredMissing && !err.empty(), L"a missing layout: \"%s\"", err.c_str());
    Check(layouts::Remove(L"Test layout") && !FileExists(layouts::ConfigFile(L"Test layout")), L"deleted");
}

static void TestMonitorPlaces() {
    wprintf(L"\n== frame places per monitor setup ==\n");
    const std::wstring real = AppTest::MonitorSetup();
    Check(!real.empty() && real == layouts::MonitorSetup(), L"frames are placed for the current monitors");
    Frame* alpha = ById(1);
    if (!alpha) return;
    const RECT now = alpha->Settings().rect;
    RECT stored = now;
    OffsetRect(&stored, 60, 40);
    std::vector<layouts::FramePlace> places;
    for (const auto& f : A().Frames()) places.push_back(layouts::FramePlace{f->Id(), f->Id() == 1 ? stored : f->Settings().rect, false});
    layouts::SavePlaces(real, places);
    AppTest::SetMonitorSetup(L"1920x1080+0+0@96");   // pretend the frames were placed for other monitors
    AppTest::MonitorsChanged();                      // ... and these monitors came back
    Check(SameRect(alpha->Settings().rect, stored) && AppTest::MonitorSetup() == real,
          L"back to a monitor setup seen before: frames go to the places stored for it");
    Frame* beta = ById(2);
    if (beta) {
        beta->SetGeometry(RECT{-31000, -31000, -30600, -30760}, false);   // left on a monitor that is gone
        AppTest::EnsureOnScreen();
        const RECT r = beta->Settings().rect;
        const RECT title{r.left, r.top, r.right, r.top + 20};
        Check(MonitorFromRect(&title, MONITOR_DEFAULTTONULL) != nullptr, L"a frame left off-screen comes back onto a monitor");
    }
    AppTest::SaveNow();
    std::vector<layouts::FramePlace> saved;
    const bool ok = layouts::LoadPlaces(real, saved);
    const auto it = std::find_if(saved.begin(), saved.end(), [](const layouts::FramePlace& p) { return p.id == 1; });
    Check(ok && it != saved.end() && SameRect(it->rect, stored), L"saving keeps the places of the current monitor setup up to date");
}

static void TestSettingsPages() {
    wprintf(L"\n== settings pages (pictures in the work folder) ==\n");
    auto shot = [](int frameId, int page, const wchar_t* name, bool bottom) {
        SettingsWindow::Show(frameId, page);
        Pump(500);
        HWND win = FindWindowW(L"DeskFrames.Settings", nullptr);
        if (win && bottom)
            if (HWND panel = FindWindowExW(win, nullptr, L"DeskFrames.SettingsPage", nullptr)) {
                SendMessageW(panel, WM_VSCROLL, SB_BOTTOM, 0);
                Pump(200);
            }
        Check(win && SaveWindowPng(win, g_work + L"\\" + name + L".png"), L"%s.png", name);
    };
    shot(0, SettingsWindow::PageBehavior, L"settings_behavior", true);
    shot(0, SettingsWindow::PageLayouts, L"settings_layouts", false);
    shot(3, SettingsWindow::PageFolder, L"settings_rules", true);
    SettingsWindow::Close();
    Pump(100);
}

static SFGAOF AttrsOf(LPCITEMIDLIST abs) {
    ComPtr<IShellFolder> parent;
    LPCITEMIDLIST last = nullptr;
    SFGAOF a = SFGAO_FOLDER | SFGAO_STREAM | SFGAO_FILESYSTEM;
    if (!abs || FAILED(SHBindToParent(abs, IID_PPV_ARGS(&parent), &last)) || FAILED(parent->GetAttributesOf(1, &last, &a))) return 0;
    return a;
}

static bool MakeShortcut(const std::wstring& lnk, LPCITEMIDLIST target) {
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> file;
    return target && SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) &&
           SUCCEEDED(link->SetIDList(target)) && SUCCEEDED(link.As(&file)) && SUCCEEDED(file->Save(lnk.c_str(), TRUE));
}

static void TestSpecialFolders(const std::wstring& data) {
    wprintf(L"\n== special folders open in their own window, real folders inside the frame ==\n");
    PidlPtr bin = shell::ParseName(L"::{645FF040-5081-101B-9F08-00AA002F954E}");
    PidlPtr pc = shell::ParseName(L"::{20D04FE0-3AEA-1069-A2D8-08002B30309D}");
    PidlPtr alpha = shell::ParseName(data + L"\\Alpha");
    Check(bin && (AttrsOf(bin.get()) & SFGAO_FOLDER) && !shell::OpensInFrame(AttrsOf(bin.get())),
          L"the Recycle Bin is a folder, but it is not opened inside a frame");
    Check(pc && !shell::OpensInFrame(AttrsOf(pc.get())), L"neither is This PC");
    Check(alpha && shell::OpensInFrame(AttrsOf(alpha.get())), L"a folder on disk is");
    // A folder frame with a shortcut to the Recycle Bin, one to a folder, and a .zip file.
    const std::wstring links = data + L"\\Links";
    SHCreateDirectoryExW(nullptr, links.c_str(), nullptr);
    const bool made = MakeShortcut(links + L"\\Recycle Bin.lnk", bin.get()) && MakeShortcut(links + L"\\Alpha.lnk", alpha.get());
    WriteText(links + L"\\archive.zip", std::string("PK\x05\x06", 4) + std::string(18, '\0'));   // an empty zip archive
    Check(made, L"test shortcuts made");
    Frame* f = A().CreateFrame(RECT{260, 700, 660, 940}, links);
    const bool loaded = f && PumpUntil([&] { return FrameTest::Loaded(f) && FrameTest::IndexOfKey(f, L"archive.zip") >= 0; }, 6000);
    Check(loaded, L"frame on the test folder loaded");
    if (!loaded) return;
    const int iBin = FrameTest::IndexOfKey(f, L"Recycle Bin.lnk"), iAlpha = FrameTest::IndexOfKey(f, L"Alpha.lnk");
    const int iZip = FrameTest::IndexOfKey(f, L"archive.zip");
    const bool binStays = iBin >= 0 && !FrameTest::NavigateInto(f, iBin) && FrameTest::Depth(f) == 0;
    Check(binStays, L"a shortcut to the Recycle Bin is not opened inside the frame (it opens its own window)");
    const bool zipStays = iZip >= 0 && !FrameTest::NavigateInto(f, iZip) && FrameTest::Depth(f) == 0;
    Check(zipStays, L"a .zip file is not browsed inside the frame");
    const bool alphaIn = iAlpha >= 0 && FrameTest::NavigateInto(f, iAlpha) && FrameTest::Depth(f) == 1;
    Check(alphaIn, L"a shortcut to a folder still opens inside the frame");
    FrameTest::Back(f);
    A().RemoveFrame(f, false);
    Pump(300);
}

// ---- with the real desktop (opt-in) --------------------------------------------------------------------
static void TestQuickHideIcons() {
    wprintf(L"\n== quick-hide with the desktop icons (real desktop, for a moment) ==\n");
    const DesktopWindows d = FindDesktopWindows();
    if (!d.listView || !IsWindowVisible(d.listView) || ExplorerHidesDesktopIcons()) { Check(false, L"desktop icons visible to start with"); return; }
    A().SetQuickHideOptions(true, true);
    A().SetQuickHidden(true);
    const bool hidden = !IsWindowVisible(d.listView) && AppTest::HiddenList() == d.listView;
    A().SetQuickHidden(false);
    Check(hidden, L"the desktop icons were hidden with the frames");
    Check(IsWindowVisible(d.listView) && !AppTest::HiddenList(), L"... and are back");
    A().SetQuickHideOptions(true, false);
}

static void TestRulesOnDesktop() {
    wprintf(L"\n== sorting rules on the real desktop ==\n");
    Frame* inbox = ById(3);
    if (!inbox) { Check(false, L"Inbox exists"); return; }
    // Only names that the test files have: the user's own desktop icons must never be taken.
    A().UpdateFrames(3, [](FrameSettings& s) { s.rules = L"DFTEST-rule*.pdf"; });
    A().UpdateFrames(4, [](FrameSettings& s) { s.rules = L""; });
    const std::wstring desk = KnownFolderPath(FOLDERID_Desktop);
    const std::wstring pdf = desk + L"\\DFTEST-rule DeskFrames test.pdf";
    WriteText(pdf, "DeskFrames round 6 test file - safe to delete\r\n");
    g_testFiles.push_back(pdf);
    const bool taken = PumpUntil([&] { return inbox->HoldsItem(shell::FoldKey(pdf)); }, 8000);
    Check(taken, L"a new matching file on the desktop went into Inbox by itself");
    const std::wstring txt = desk + L"\\DFTEST-sort DeskFrames test.txt";
    WriteText(txt, "DeskFrames round 6 test file - safe to delete\r\n");
    g_testFiles.push_back(txt);
    Pump(2500);
    Check(!inbox->HoldsItem(shell::FoldKey(txt)), L"a new file that matches no rule stays on the desktop");
    A().UpdateFrames(3, [](FrameSettings& s) { s.rules = L"DFTEST-rule*.pdf; DFTEST-sort*"; });
    const int n = A().SortDesktopNow();
    Check(n == 1 && inbox->HoldsItem(shell::FoldKey(txt)), L"after a new rule, \"Sort now\" moved exactly that one in (%d)", n);
}

int wmain(int argc, wchar_t** argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (argc < 2) {
        wprintf(L"usage: features_test <empty work folder> [safe|desktop]\n");
        return 2;
    }
    g_work = argv[1];
    const std::wstring phase = argc > 2 ? argv[2] : L"safe";
    SHCreateDirectoryExW(nullptr, g_work.c_str(), nullptr);
    const std::wstring data = g_work + L"\\data";
    for (const wchar_t* d : {L"Alpha", L"Beta"}) {
        SHCreateDirectoryExW(nullptr, (data + L"\\" + d).c_str(), nullptr);
        WriteText(data + L"\\" + d + L"\\" + d + L".txt", "test\r\n");
    }
    const std::wstring cfg = g_work + L"\\config.ini";
    WriteConfig(cfg, data);
    Config::SetFilePathOverride(cfg);
    SetInstanceSuffix(L".TEST6");
    EnableLog(true);
    const std::wstring marker = Config::Directory() + L"\\running.marker";
    WriteText(marker, "12345");   // as if an earlier run had crashed

    TestShortcuts();
    TestRules();
    TestDoubleClick();
    TestLayoutFiles();

    if (FAILED(OleInitialize(nullptr))) return 1;
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES | ICC_BAR_CLASSES | ICC_WIN95_CLASSES};
    InitCommonControlsEx(&icc);
    App& app = App::Get();
    if (!app.Init(GetModuleHandleW(nullptr))) { wprintf(L"Init failed\n"); return 1; }
    Pump(800);
    TestCrashMarker(marker);
    TestQuickHide();
    TestPeek();
    TestShortcutRegistration();
    TestRuleTargets();
    TestLayouts();
    TestMonitorPlaces();
    TestSpecialFolders(data);
    TestSettingsPages();
    if (phase == L"desktop") {
        TestQuickHideIcons();
        TestRulesOnDesktop();
    }
    wprintf(L"\n== shutdown ==\n");
    app.Shutdown();
    for (const auto& f : g_testFiles) DeleteFileW(f.c_str());
    Check(!FileExists(marker), L"a normal exit removes the running marker");
    OleUninitialize();
    wprintf(L"\nRESULT: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
