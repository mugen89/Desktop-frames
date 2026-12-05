// DeskFrames round 4 - scripted test driver (links the real app sources, replaces main.cpp).
// Tabs (merge by dragging, click / wheel / Ctrl+Tab switching, Shift+drag reorder and tear-off, menu
// commands, shared look and place, persistence), manual order in desktop item frames (drops at a
// position, rearranging), drops on tab headers, and "draw a frame around desktop icons".
//
// Usage: tabs_test.exe <workdir> [phase]   phase: tabs (default) | icons | all
// 'icons' and 'all' create test files on the real desktop and hide/show their icons (they are deleted and
// put back at the end): back up the icon layout first (DeskFrames.exe /icons-save <file>).
// Mouse input is synthesized with SendMessage to the frame windows: the real pointer never moves.
#include "app.h"
#include "frame.h"
#include "dragdrop.h"
#include "shell.h"
#include "desktopicons.h"
#include "jobs.h"
#include "settings_window.h"
#include <wincodec.h>
#include <cstdio>
#include <cstdarg>
#include <fstream>

static int g_pass = 0, g_fail = 0;
static std::wstring g_work;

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

static void Note(const wchar_t* fmt, ...) {
    wchar_t buf[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(buf, _TRUNCATE, fmt, ap);
    va_end(ap);
    wprintf(L"       %s\n", buf);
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

// ---- private access -------------------------------------------------------------------------
class FrameTest {
public:
    static std::vector<RECT> TabRects(Frame* f) {   // screen coordinates
        std::vector<RECT> v;
        for (const auto& s : f->TabSlots()) {
            RECT r = s.rc;
            MapWindowPoints(f->Hwnd(), nullptr, reinterpret_cast<POINT*>(&r), 2);
            v.push_back(r);
        }
        return v;
    }
    static std::vector<int> TabIds(Frame* f) {
        std::vector<int> v;
        for (const auto& s : f->TabSlots()) v.push_back(s.id);
        return v;
    }
    static int MergeTarget(Frame* f) { return f->m_mergeTargetId; }
    static bool MergeHover(Frame* f) { return f->m_mergeHover; }
    static bool TabHidden(Frame* f) { return f->m_tabHidden; }
    static int Mode(Frame* f) { return (int)f->m_mode; }
    static bool Moving(Frame* f) { return f->m_mode == Frame::Mode::Moving; }
    static const std::vector<std::wstring>& Enclosed(Frame* f) { return f->m_enclosed; }
    static void KeepEnclosed(Frame* f) { f->DoAction(Frame::ActKeepEnclosed); }
    static std::vector<std::wstring> ActionTexts(Frame* f) {
        std::vector<std::wstring> v;
        for (const auto& a : f->m_actions) v.push_back(a.text);
        return v;
    }
    static void Menu(Frame* f, UINT cmd) { f->HandleMenuCommand(cmd, nullptr, POINT{}, false); }
    static std::vector<std::wstring> Shown(Frame* f) {   // full names in display order
        std::vector<std::wstring> v;
        for (const auto& it : f->m_items) v.push_back(it->full);
        return v;
    }
    static void SetDragSource(Frame* f, bool on) { f->m_dragSource = on; }
    static IDropTarget* DropTarget(Frame* f) { return f->m_drop; }
    static RECT ItemScreenRect(Frame* f, int i) {
        const RECT vr = f->ViewRect();
        RECT r = f->m_items[i]->rc;
        OffsetRect(&r, vr.left, vr.top - f->m_scroll);
        MapWindowPoints(f->Hwnd(), nullptr, reinterpret_cast<POINT*>(&r), 2);
        return r;
    }
    static int TitleH(Frame* f) { return f->m_m.titleH; }
    static int TabsH(Frame* f) { return f->m_m.tabsH; }
    static std::vector<RECT> TabRectsClient(Frame* f) {
        std::vector<RECT> v;
        for (const auto& s : f->TabSlots()) v.push_back(s.rc);
        return v;
    }
    static int ActiveSlot(Frame* f) {
        const auto s = f->TabSlots();
        for (size_t i = 0; i < s.size(); ++i)
            if (s[i].active) return (int)i;
        return -1;
    }
    static std::wstring TitleMaskText(Frame* f) { return f->m_titleMaskText; }
    static RECT ToScreen(Frame* f, RECT r) {
        if (!IsRectEmpty(&r)) MapWindowPoints(f->Hwnd(), nullptr, reinterpret_cast<POINT*>(&r), 2);
        return r;
    }
    static RECT StripRect(Frame* f) { return ToScreen(f, f->TabStripRect()); }
    static RECT AddRect(Frame* f) { return ToScreen(f, f->LayoutTabStrip().add); }
    static RECT MoreRect(Frame* f) { return ToScreen(f, f->LayoutTabStrip().more); }
    static RECT CloseRect(Frame* f, int i) {
        const auto s = f->TabSlots();
        return i >= 0 && i < (int)s.size() ? ToScreen(f, f->TabCloseRect(s[i].rc)) : RECT{};
    }
    static RECT ViewRectScreen(Frame* f) { return ToScreen(f, f->ViewRect()); }
    static int HitAt(Frame* f, POINT screen) {
        POINT c = screen;
        ScreenToClient(f->Hwnd(), &c);
        return (int)f->HitTest(c).kind;
    }
    static bool IsTabCloseAt(Frame* f, POINT screen) { return HitAt(f, screen) == (int)Frame::HitKind::TabClose; }
    static bool IsTitleAt(Frame* f, POINT screen) { return HitAt(f, screen) == (int)Frame::HitKind::Title; }
    static bool IsTabAt(Frame* f, POINT screen) { return HitAt(f, screen) == (int)Frame::HitKind::Tab; }
    static int InsertMark(Frame* f) { return f->m_insertMark; }
    static void EndRename(Frame* f) { f->EndRename(false); }
    static bool Renaming(Frame* f) { return f->m_renameEdit != nullptr; }
    static Image Snapshot(Frame* f) { return f->m_canvas.Snapshot(); }
    static void Render(Frame* f) { f->Render(); }
    static void SetHover(Frame* f, bool on) { f->m_mouseInside = on; f->Invalidate(); }
    static bool Loaded(Frame* f) { return f->m_state == Frame::State::Normal && !f->m_loading; }
    static size_t ItemCount(Frame* f) { return f->m_items.size(); }
    static std::vector<std::wstring> Keys(Frame* f) {   // in-folder names in display order
        std::vector<std::wstring> v;
        for (const auto& it : f->m_items) v.push_back(it->key);
        return v;
    }
    static void SelectOnly(Frame* f, int i) { f->SelectOnly(i); }
    static ComPtr<IDataObject> ItemData(Frame* f, int i) {   // what dragging item i out of the frame carries
        ComPtr<IDataObject> d;
        LPCITEMIDLIST c = f->m_items[i]->child.get();
        if (f->m_folder) f->m_folder->GetUIObjectOf(nullptr, 1, &c, IID_IDataObject, nullptr, reinterpret_cast<void**>(d.GetAddressOf()));
        return d;
    }
};

class AppTest {
public:
    static std::vector<RECT> PushRects() { return App::Get().VisibleFrameRects(); }
    static void DeskDrag(POINT a, POINT b) {
        App::Get().OnDeskDrag(1 /*Begin*/, a);
        App::Get().OnDeskDrag(3 /*End*/, b);
    }
};

// ---- helpers --------------------------------------------------------------------------------
static App& A() { return App::Get(); }

static Frame* ById(int id) { return A().FindFrame(id); }

static Frame* ByTitle(const std::wstring& t) {
    for (const auto& f : A().Frames())
        if (f->DisplayTitle() == t) return f.get();
    return nullptr;
}

static void SendMouse(Frame* f, UINT msg, POINT screen, WPARAM keys) {
    POINT c = screen;
    ScreenToClient(f->Hwnd(), &c);
    SendMessageW(f->Hwnd(), msg, keys, MAKELPARAM((WORD)(SHORT)c.x, (WORD)(SHORT)c.y));
}

static POINT Center(const RECT& r) { return POINT{(r.left + r.right) / 2, (r.top + r.bottom) / 2}; }

static bool Visible(Frame* f) { return f && f->Hwnd() && IsWindowVisible(f->Hwnd()); }

static std::wstring Join(const std::vector<std::wstring>& v) {
    std::wstring s;
    for (const auto& x : v) {
        if (!s.empty()) s += L" | ";
        const size_t slash = x.find_last_of(L'\\');
        s += slash == std::wstring::npos ? x : x.substr(slash + 1);
    }
    return s;
}

static std::wstring Ids(const std::vector<int>& v) {
    std::wstring s;
    for (int x : v) s += (s.empty() ? L"" : L",") + std::to_wstring(x);
    return s;
}

static void WriteText(const std::wstring& path, const std::string& text) {
    std::ofstream o(path, std::ios::binary);
    o << text;
}

static bool SavePng(const Image& img, const std::wstring& path) {
    if (img.Empty()) return false;
    // Composite over a "wallpaper" gradient so translucency is visible.
    std::vector<uint32_t> px(img.px.size());
    for (int y = 0; y < img.h; ++y)
        for (int x = 0; x < img.w; ++x) {
            const uint32_t s = img.px[(size_t)y * img.w + x];
            const int a = s >> 24;
            const int br = 40 + 60 * y / std::max(1, img.h), bg = 90 + 50 * x / std::max(1, img.w), bb = 140;
            const int r = ((s >> 16) & 255) + br * (255 - a) / 255;
            const int g = ((s >> 8) & 255) + bg * (255 - a) / 255;
            const int b = (s & 255) + bb * (255 - a) / 255;
            px[(size_t)y * img.w + x] = 0xFF000000u | (std::min(r, 255) << 16) | (std::min(g, 255) << 8) | std::min(b, 255);
        }
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) return false;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> enc;
    ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(wic->CreateStream(&stream)) || FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) ||
        FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) || FAILED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
        FAILED(enc->CreateNewFrame(&frame, nullptr)) || FAILED(frame->Initialize(nullptr)) ||
        FAILED(frame->SetSize(img.w, img.h)))
        return false;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(frame->SetPixelFormat(&fmt))) return false;
    if (FAILED(frame->WritePixels(img.h, img.w * 4, (UINT)(px.size() * 4), reinterpret_cast<BYTE*>(px.data())))) return false;
    return SUCCEEDED(frame->Commit()) && SUCCEEDED(enc->Commit());
}

static void Capture(Frame* f, const wchar_t* name) {
    FrameTest::Render(f);
    const std::wstring path = g_work + L"\\" + name + L".png";
    Note(L"capture %s -> %s", name, SavePng(FrameTest::Snapshot(f), path) ? path.c_str() : L"(failed)");
}

// Data object for desktop items, made like the desktop's own drags: children of the namespace root.
static ComPtr<IDataObject> DesktopData(const std::vector<std::wstring>& fullNames) {
    ComPtr<IShellFolder> desk;
    SHGetDesktopFolder(&desk);
    ComPtr<IEnumIDList> en;
    std::vector<PidlPtr> keep;
    std::vector<LPCITEMIDLIST> pidls;
    if (desk && SUCCEEDED(desk->EnumObjects(nullptr, SHCONTF_FOLDERS | SHCONTF_NONFOLDERS, &en)) && en) {
        LPITEMIDLIST p = nullptr;
        std::vector<std::pair<std::wstring, PidlPtr>> found;
        while (en->Next(1, &p, nullptr) == S_OK && p) {
            PidlPtr pp(p);
            const std::wstring n = shell::FoldKey(shell::NameOf(desk.Get(), pp.get(), SHGDN_FORPARSING));
            found.emplace_back(n, std::move(pp));
        }
        for (const auto& want : fullNames)
            for (auto& fp : found)
                if (fp.first == shell::FoldKey(want) && fp.second) { pidls.push_back(fp.second.get()); keep.push_back(std::move(fp.second)); break; }
    }
    ComPtr<IDataObject> data;
    if (pidls.size() == fullNames.size())
        desk->GetUIObjectOf(nullptr, (UINT)pidls.size(), pidls.data(), IID_IDataObject, nullptr, reinterpret_cast<void**>(data.GetAddressOf()));
    return data;
}

// Drop through a frame's real drop target (enter, a few moves, drop).
static DWORD DoDrop(Frame* f, IDataObject* data, POINT at, DWORD allowed = DROPEFFECT_MOVE | DROPEFFECT_COPY | DROPEFFECT_LINK,
                    int* markSeen = nullptr) {
    IDropTarget* t = FrameTest::DropTarget(f);
    DWORD e = allowed;
    POINTL p{at.x, at.y};
    t->DragEnter(data, MK_LBUTTON, p, &e);
    e = allowed;
    t->DragOver(MK_LBUTTON, p, &e);
    if (markSeen) *markSeen = FrameTest::InsertMark(f);
    const DWORD overEffect = e;
    e = allowed;
    t->Drop(data, 0, p, &e);
    Pump(50);
    return overEffect;
}

// Desktop icon positions (screen coordinates of the grid cell top-left) via the desktop's view.
static bool IconScreenPos(const std::wstring& full, POINT& out, POINT& spacing) {
    ComPtr<IShellWindows> windows;
    if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&windows)))) return false;
    VARIANT loc;
    VariantInit(&loc);
    loc.vt = VT_I4;
    loc.lVal = CSIDL_DESKTOP;
    VARIANT empty;
    VariantInit(&empty);
    long hwnd = 0;
    ComPtr<IDispatch> disp;
    if (windows->FindWindowSW(&loc, &empty, SWC_DESKTOP, &hwnd, SWFO_NEEDDISPATCH, &disp) != S_OK || !disp) return false;
    ComPtr<IServiceProvider> sp;
    ComPtr<IShellBrowser> browser;
    ComPtr<IShellView> sv;
    ComPtr<IFolderView> view;
    if (FAILED(disp.As(&sp)) || FAILED(sp->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser))) ||
        FAILED(browser->QueryActiveShellView(&sv)) || FAILED(sv.As(&view)))
        return false;
    POINT sp2{};
    view->GetSpacing(&sp2);
    spacing = sp2;
    ComPtr<IShellFolder> desk;
    SHGetDesktopFolder(&desk);
    ComPtr<IEnumIDList> en;
    if (FAILED(view->Items(SVGIO_ALLVIEW, IID_PPV_ARGS(&en))) || !en) return false;
    const DesktopWindows dw = FindDesktopWindows();
    POINT origin{};
    if (dw.listView) ClientToScreen(dw.listView, &origin);
    LPITEMIDLIST p = nullptr;
    while (en->Next(1, &p, nullptr) == S_OK && p) {
        PidlPtr pp(p);
        if (shell::FoldKey(shell::NameOf(desk.Get(), pp.get(), SHGDN_FORPARSING)) != shell::FoldKey(full)) continue;
        POINT pos{};
        if (FAILED(view->GetItemPosition(pp.get(), &pos))) return false;
        out = POINT{pos.x + origin.x, pos.y + origin.y};
        return true;
    }
    return false;
}

// ---- config ---------------------------------------------------------------------------------
static std::string Utf8(const std::wstring& w) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

static void MakeFolder(const std::wstring& dir, const std::vector<std::wstring>& files) {
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    for (const auto& f : files) WriteText(dir + L"\\" + f, "test\r\n");
}

static void WriteConfig(const std::wstring& cfg, const std::wstring& data) {
    // Frames: Alpha (alone), Beta + Gamma (tabs, Gamma shown), Delta (desktop items, alone), Epsilon (alone)
    auto frame = [&](int id, const wchar_t* kind, const std::wstring& folder, const wchar_t* title, int x, int y, int w, int h,
                     const wchar_t* color, int group, int tab, bool active, const wchar_t* sort) {
        std::wstring s = L"\r\n[Frame" + std::to_wstring(id) + L"]\r\nKind=" + kind + L"\r\nFolder=" + folder + L"\r\nTitle=" + title +
                         L"\r\nRect=" + std::to_wstring(x) + L"," + std::to_wstring(y) + L"," + std::to_wstring(w) + L"," + std::to_wstring(h) +
                         L"\r\nColor=" + color + L"\r\nOpacity=80\r\nBlur=0\r\nView=medium\r\nSortBy=" + sort + L"\r\n";
        if (group) s += L"Group=" + std::to_wstring(group) + L"\r\nTab=" + std::to_wstring(tab) + L"\r\nActiveTab=" + (active ? L"1" : L"0") + L"\r\n";
        return s;
    };
    // (no network, no "updated" balloon; ExplorerAddin=0: held icons are parked, nothing goes into Explorer)
    std::wstring t = L"[General]\r\nLocked=0\r\nDrawToCreate=0\r\nHoverExpand=1\r\nSnap=1\r\nPushIcons=0\r\nWelcomed=1\r\nNextId=20\r\n"
                     L"CheckForUpdates=0\r\nLastVersion=" DF_VERSION_STR L"\r\nExplorerAddin=0\r\nCleanupSuggestions=0\r\nAnimateFade=0\r\nAnimateRoll=0\r\n"
                     L"NotesHotkey=\r\n";
    t += frame(1, L"folder", data + L"\\Alpha", L"Alpha", 200, 300, 420, 260, L"#14407D", 0, 0, false, L"name");
    t += frame(2, L"folder", data + L"\\Beta", L"Beta", 700, 300, 420, 260, L"#4A2A7D", 9, 1, false, L"name");
    t += frame(3, L"folder", data + L"\\Gamma", L"Gamma", 700, 300, 420, 260, L"#4A2A7D", 9, 0, true, L"date");
    t += frame(4, L"desktop", L"", L"Delta", 1200, 300, 480, 300, L"#1C5432", 0, 0, false, L"manual");
    t += frame(5, L"folder", data + L"\\Epsilon", L"Epsilon", 200, 650, 420, 260, L"#701C2E", 0, 0, false, L"name");
    WriteText(cfg, Utf8(t));
}

// ---- tests ----------------------------------------------------------------------------------
static void TestTabs() {
    wprintf(L"\n== tabs ==\n");
    Frame* alpha = ById(1); Frame* beta = ById(2); Frame* gamma = ById(3); Frame* delta = ById(4); Frame* eps = ById(5);
    Check(alpha && beta && gamma && delta && eps, L"5 frames loaded");
    if (!(alpha && beta && gamma && delta && eps)) return;
    PumpUntil([&] { return FrameTest::Loaded(alpha) && FrameTest::Loaded(beta) && FrameTest::Loaded(gamma) && FrameTest::Loaded(eps); }, 5000);

    // 1. Loaded group
    Check(beta->IsTabbed() && gamma->IsTabbed() && beta->Group() == gamma->Group(), L"Beta and Gamma loaded as one tab group (%d)", gamma->Group());
    Check(Visible(gamma) && !Visible(beta), L"only the active tab (Gamma) is shown");
    Check(Ids(FrameTest::TabIds(gamma)) == L"3,2", L"tab order Gamma, Beta (got %s)", Ids(FrameTest::TabIds(gamma)).c_str());
    Check(FrameTest::TabRects(gamma).size() == 2, L"tab strip has 2 tab headers");
    {
        const RECT wr = gamma->WindowRect();
        const auto rects = FrameTest::TabRects(gamma);
        const int th = FrameTest::TitleH(gamma), sh = FrameTest::TabsH(gamma);
        Check(sh > 0 && rects.size() == 2 && rects[0].top >= wr.top + th && rects[0].bottom == wr.top + th + sh && rects[1].left >= rects[0].right,
              L"the tabs are in a strip under the title bar, side by side (title bar %d px, strip %d px)", th, sh);
        SendMouse(gamma, WM_MOUSEMOVE, POINT{wr.left + 60, wr.top + th / 2}, 0);
        FrameTest::Render(gamma);
        const std::wstring title = FrameTest::TitleMaskText(gamma);
        Check(title == gamma->TitleLine(), L"the title bar shows the shown tab's title only (\"%s\")", title.c_str());
        const RECT vr = FrameTest::ViewRectScreen(gamma);
        Check(vr.top >= wr.top + th + sh, L"the contents start under the strip");
        const RECT strip = FrameTest::StripRect(gamma), add = FrameTest::AddRect(gamma), more = FrameTest::MoreRect(gamma);
        Check(!IsRectEmpty(&add) && add.left >= rects[1].right && IsRectEmpty(&more), L"\"+\" (new tab) after the tabs; no list of tabs (they fit)");
        const POINT freePt{strip.right - 30, (strip.top + strip.bottom) / 2};
        const POINT onTab = Center(rects[1]);
        Check(FrameTest::IsTitleAt(gamma, freePt) && FrameTest::IsTabAt(gamma, onTab),
              L"the free part of the strip acts like the title bar (it moves the frame); a tab is a tab");
        const POINT onTitle{wr.left + 60, wr.top + th / 2};
        Check(gamma->TabIdAt(onTab) == beta->Id() && gamma->TabIdAt(onTitle) == 0 && gamma->TabIdAt(freePt) == 0,
              L"drag and drop finds the tab under the mouse in the strip (not in the title bar)");
    }
    Capture(gamma, L"01_group_loaded");

    // 2. Click on Beta's tab header switches
    {
        const RECT br = FrameTest::TabRects(gamma)[1];
        SendMouse(gamma, WM_LBUTTONDOWN, Center(br), MK_LBUTTON);
        SendMouse(gamma, WM_LBUTTONUP, Center(br), 0);
        Pump(50);
        Check(Visible(beta) && !Visible(gamma) && beta->IsActiveTab() && !gamma->IsActiveTab(), L"click on a tab header shows that tab");
        RECT a = beta->Settings().rect, b = gamma->Settings().rect;
        Check(EqualRect(&a, &b), L"tabs share the frame's place");
    }

    // 3. Drag Alpha by its title bar onto Delta? (no: Delta is a desktop frame - allowed) -> onto Epsilon
    {
        const RECT ar = alpha->WindowRect();
        const POINT grab{ar.left + 40, ar.top + FrameTest::TitleH(alpha) / 2};
        SendMouse(alpha, WM_MOUSEMOVE, grab, 0);
        SendMouse(alpha, WM_LBUTTONDOWN, grab, MK_LBUTTON);
        const RECT er = eps->WindowRect();
        const POINT target = Center(er);
        for (int i = 1; i <= 8; ++i) {
            const POINT p{grab.x + (target.x - grab.x) * i / 8, grab.y + (target.y - grab.y) * i / 8};
            SendMouse(alpha, WM_MOUSEMOVE, p, MK_LBUTTON);
        }
        Check(FrameTest::MergeTarget(alpha) == eps->Id() && FrameTest::MergeHover(eps), L"dragged over Epsilon: Epsilon would take it as a tab");
        Capture(eps, L"02_merge_target");
        Capture(alpha, L"03_merge_dragged");
        SendMouse(alpha, WM_LBUTTONUP, target, 0);
        Pump(80);
        Check(alpha->IsTabbed() && eps->IsTabbed() && alpha->Group() == eps->Group(), L"drop onto Epsilon: Alpha and Epsilon are tabs of one frame");
        Check(Visible(alpha) && !Visible(eps) && alpha->IsActiveTab(), L"the dropped frame is the shown tab");
        RECT a = alpha->Settings().rect, e = eps->Settings().rect;
        Check(EqualRect(&a, &e) && EqualRect(&a, &er), L"it took Epsilon's place");
        Check(alpha->Settings().color == eps->Settings().color, L"it took Epsilon's look (color)");
        Check(!FrameTest::MergeHover(eps) && FrameTest::MergeTarget(alpha) == 0, L"merge highlight cleared");
        Check(Ids(FrameTest::TabIds(alpha)) == L"5,1", L"tab order Epsilon, Alpha (got %s)", Ids(FrameTest::TabIds(alpha)).c_str());
        Capture(alpha, L"04_merged");
    }

    // 4. Drag the whole Beta/Gamma group by its title bar onto the Alpha/Epsilon frame
    {
        Frame* shown = A().ActiveTab(beta->Group());
        const RECT sr = shown->WindowRect();
        const POINT grab{sr.left + 60, sr.top + FrameTest::TitleH(shown) / 2};
        SendMouse(shown, WM_MOUSEMOVE, grab, 0);
        SendMouse(shown, WM_LBUTTONDOWN, grab, MK_LBUTTON);
        const POINT target = Center(alpha->WindowRect());
        for (int i = 1; i <= 8; ++i)
            SendMouse(shown, WM_MOUSEMOVE, POINT{grab.x + (target.x - grab.x) * i / 8, grab.y + (target.y - grab.y) * i / 8}, MK_LBUTTON);
        Check(FrameTest::MergeTarget(shown) == alpha->Id(), L"a tabbed frame dragged by its title bar over another frame moves as a whole");
        SendMouse(shown, WM_LBUTTONUP, target, 0);
        Pump(80);
        const auto members = A().GroupMembers(alpha->Group());
        Check(members.size() == 4, L"all 4 tabs in one frame now (%zu)", members.size());
        std::vector<int> ids;
        for (Frame* m : members) ids.push_back(m->Id());
        Check(Ids(ids) == L"5,1,3,2", L"order Epsilon, Alpha, Gamma, Beta (got %s)", Ids(ids).c_str());
        Check(Visible(shown) && shown->IsActiveTab(), L"the dropped frame's shown tab is shown");
        int visible = 0;
        for (Frame* m : members) visible += Visible(m) ? 1 : 0;
        Check(visible == 1, L"exactly one window of the group is visible (%d)", visible);
        Capture(shown, L"05_four_tabs");
    }

    Frame* shown = A().ActiveTab(alpha->Group());
    const int gid = alpha->Group();

    // 5. Dragging a tab along the strip (as in a browser) reorders: move the first tab to the end
    {
        auto rects = FrameTest::TabRects(shown);
        const POINT grab = Center(rects[0]);
        SendMouse(shown, WM_LBUTTONDOWN, grab, MK_LBUTTON);
        const POINT end{rects.back().right - 4, grab.y};
        for (int i = 1; i <= 10; ++i) SendMouse(shown, WM_MOUSEMOVE, POINT{grab.x + (end.x - grab.x) * i / 10, grab.y}, MK_LBUTTON);
        Capture(shown, L"06_drag_reorder");
        SendMouse(shown, WM_LBUTTONUP, end, 0);
        Pump(30);
        std::vector<int> ids;
        for (Frame* m : A().GroupMembers(gid)) ids.push_back(m->Id());
        Check(Ids(ids) == L"1,3,2,5", L"dragging a tab along the strip moved Epsilon from first to last (got %s)", Ids(ids).c_str());
        Check(A().GroupMembers(gid).size() == 4 && !eps->IsActiveTab(), L"reordering did not switch or detach");
    }

    // 6. Wheel over the title bar and Ctrl+Tab switch tabs
    {
        Frame* before = A().ActiveTab(gid);
        POINT p = Center(FrameTest::TabRects(before)[0]);
        SendMessageW(before->Hwnd(), WM_MOUSEMOVE, 0, 0);   // (inside, for the "on hover" title modes)
        SendMessageW(before->Hwnd(), WM_MOUSEWHEEL, MAKEWPARAM(0, (WORD)(SHORT)-WHEEL_DELTA), MAKELPARAM((WORD)(SHORT)p.x, (WORD)(SHORT)p.y));
        Pump(30);
        Frame* after = A().ActiveTab(gid);
        const auto m = A().GroupMembers(gid);
        const int ib = (int)(std::find(m.begin(), m.end(), before) - m.begin()), ia = (int)(std::find(m.begin(), m.end(), after) - m.begin());
        Check(ia == ib + 1 && Visible(after) && !Visible(before), L"wheel down over the tabs shows the next tab (%d -> %d)", ib, ia);
        // (Ctrl+Tab: GetKeyState can't be faked with SendMessage - call what the keys map to)
        A().SwitchTabBy(after, -1, true);
        Pump(30);
        Check(A().ActiveTab(gid) == before, L"previous tab again (Ctrl+Shift+Tab)");
        Frame* last = m.back();
        A().SwitchTab(last);
        A().SwitchTabBy(last, 1, true);   // wraps around to the first tab
        Pump(30);
        Check(A().ActiveTab(gid) == m.front() && Visible(m.front()), L"Ctrl+Tab on the last tab wraps to the first");
    }

    // 7. Drag a tab out of the strip: it becomes a frame that follows the mouse
    {
        shown = A().ActiveTab(gid);
        auto rects = FrameTest::TabRects(shown);
        auto ids = FrameTest::TabIds(shown);
        // pull out Gamma (not necessarily the shown one)
        int gi = (int)(std::find(ids.begin(), ids.end(), 3) - ids.begin());
        const POINT grab = Center(rects[gi]);
        SendMouse(shown, WM_LBUTTONDOWN, grab, MK_LBUTTON);
        const POINT out1{grab.x + 10, grab.y + 120};
        SendMouse(shown, WM_MOUSEMOVE, POINT{grab.x + 5, grab.y + 10}, MK_LBUTTON);
        SendMouse(shown, WM_MOUSEMOVE, out1, MK_LBUTTON);
        Pump(30);
        Check(!gamma->IsTabbed() && Visible(gamma) && FrameTest::Moving(gamma), L"pulled out: Gamma is a frame of its own, following the mouse");
        Check(A().GroupMembers(gid).size() == 3, L"the frame has 3 tabs left");
        // keep moving it (the torn-off frame has the mouse now) and drop on a free spot
        const POINT free{1500, 760};
        for (int i = 1; i <= 6; ++i)
            SendMouse(gamma, WM_MOUSEMOVE, POINT{out1.x + (free.x - out1.x) * i / 6, out1.y + (free.y - out1.y) * i / 6}, MK_LBUTTON);
        SendMouse(gamma, WM_LBUTTONUP, free, 0);
        Pump(30);
        const RECT gr = gamma->WindowRect();
        Check(PtInRect(&gr, free) && !gamma->IsTabbed() && !FrameTest::Moving(gamma), L"dropped on a free spot: Gamma stays there on its own");
        Capture(gamma, L"07_torn_off");
    }

    // 8. Pull Gamma's frame back onto the group as a tab, via the drop, then menu commands
    {
        shown = A().ActiveTab(gid);
        const RECT gr = gamma->WindowRect();
        const POINT grab{gr.left + 30, gr.top + FrameTest::TitleH(gamma) / 2};
        SendMouse(gamma, WM_LBUTTONDOWN, grab, MK_LBUTTON);
        const POINT target = Center(FrameTest::TabRects(shown)[0]);
        for (int i = 1; i <= 8; ++i)
            SendMouse(gamma, WM_MOUSEMOVE, POINT{grab.x + (target.x - grab.x) * i / 8, grab.y + (target.y - grab.y) * i / 8}, MK_LBUTTON);
        SendMouse(gamma, WM_LBUTTONUP, target, 0);
        Pump(50);
        Check(gamma->Group() == gid && gamma->IsActiveTab() && A().GroupMembers(gid).size() == 4, L"dropped back on the tab strip: a tab again (shown)");

        // menu: move tab left
        auto before = FrameTest::TabIds(gamma);
        FrameTest::Menu(gamma, 0x7041 /*IdTabLeft*/);
        auto after = FrameTest::TabIds(gamma);
        Check(after.size() == 4 && after[2] == gamma->Id(), L"menu: Move tab left (%s -> %s)", Ids(before).c_str(), Ids(after).c_str());
        FrameTest::Menu(gamma, 0x7042 /*IdTabRight*/);
        Check(FrameTest::TabIds(gamma) == before, L"menu: Move tab right puts it back");

        // menu: Move tab to its own frame
        FrameTest::Menu(gamma, 0x7043 /*IdDetachTab*/);
        Pump(30);
        Frame* now = A().ActiveTab(gid);
        Check(!gamma->IsTabbed() && Visible(gamma) && now && Visible(now) && A().GroupMembers(gid).size() == 3,
              L"menu: Move tab to its own frame (group shows %s)", now ? now->DisplayTitle().c_str() : L"-");
        RECT gr2 = gamma->Settings().rect, nr = now->Settings().rect;
        Check(!EqualRect(&gr2, &nr), L"it is placed next to the frame, not on it");
        A().MergeInto(gamma, now);   // back in
        Pump(30);
        Check(gamma->Group() == gid, L"MergeInto puts it back");
    }

    // 9. Shared look and place
    {
        Frame* hidden = nullptr;
        for (Frame* m : A().GroupMembers(gid)) if (!m->IsActiveTab()) { hidden = m; break; }
        A().UpdateFrames(hidden->Id(), [](FrameSettings& s) { s.color = RGB(150, 96, 20); s.opacity = 66; });
        bool same = true;
        for (Frame* m : A().GroupMembers(gid)) same &= m->Settings().color == RGB(150, 96, 20) && m->Settings().opacity == 66;
        Check(same, L"a look change on a hidden tab (settings window) applies to all tabs");
        Frame* act = A().ActiveTab(gid);
        A().UpdateFrames(act->Id(), [](FrameSettings& s) { s.view = ViewMode::Details; });
        Check(hidden->Settings().view != ViewMode::Details, L"the view stays per tab");
        // move the frame with the mouse (by its title bar): the hidden tabs follow when it ends
        const RECT r0 = act->WindowRect();
        const POINT g2{r0.left + 60, r0.top + FrameTest::TitleH(act) / 2};
        SendMouse(act, WM_MOUSEMOVE, g2, 0);
        SendMouse(act, WM_LBUTTONDOWN, g2, MK_LBUTTON);
        SendMouse(act, WM_MOUSEMOVE, POINT{g2.x + 30, g2.y + 40}, MK_LBUTTON);
        SendMouse(act, WM_MOUSEMOVE, POINT{g2.x + 60, g2.y + 80}, MK_LBUTTON);
        SendMouse(act, WM_LBUTTONUP, POINT{g2.x + 60, g2.y + 80}, 0);
        Pump(30);
        RECT ra = act->Settings().rect, rh = hidden->Settings().rect;
        Check(!EqualRect(&ra, &r0) && EqualRect(&ra, &rh), L"moving the frame moves all its tabs (%ld,%ld)", ra.left, ra.top);
        // collapse is shared
        FrameTest::Menu(act, 0x7033 /*IdCollapse*/);
        Check(hidden->Settings().collapsed, L"collapsing the frame collapses all its tabs");
        A().SwitchTab(hidden);
        Pump(30);
        Check(Visible(hidden) && hidden->Settings().collapsed && RcH(hidden->WindowRect()) == FrameTest::TitleH(hidden),
              L"switching tabs while collapsed keeps it collapsed (title bar only)");
        Capture(hidden, L"08_collapsed_tabs");
        FrameTest::Menu(hidden, 0x7033 /*IdCollapse*/);
        Check(!act->Settings().collapsed, L"expanding again expands all tabs");
    }

    // 10. "+" in the strip: a new tab (asks what to show), cancel it; new tab -> folder
    {
        Frame* host = A().ActiveTab(gid);
        const POINT plus = Center(FrameTest::AddRect(host));
        SendMouse(host, WM_MOUSEMOVE, plus, 0);
        SendMouse(host, WM_LBUTTONDOWN, plus, MK_LBUTTON);
        SendMouse(host, WM_LBUTTONUP, plus, 0);
        Pump(50);
        Frame* nt = A().ActiveTab(gid);
        if (nt == host) nt = nullptr;
        Check(nt && nt->IsTabbed() && nt->Group() == gid && nt->IsActiveTab() && nt->NeedsFolder() && Visible(nt) && !Visible(host),
              L"\"+\" in the strip: an empty tab that asks what to show, shown in the frame");
        Check(nt && nt->DisplayTitle() == L"New tab", L"its title is \"New tab\"");
        Capture(nt, L"09_new_tab");
        const int ntId = nt ? nt->Id() : -1;
        A().CloseFromTitleBar(nt);   // nothing chosen yet: just closes (no question)
        Pump(80);
        Check(ById(ntId) == nullptr && Visible(host) && host->IsActiveTab(), L"closing the empty tab shows the previous one again");
        Frame* nt2 = A().NewTab(host);
        nt2->SetRootFolder(g_work + L"\\data\\Zeta");
        Pump(300);
        Check(nt2->IsTabbed() && !nt2->NeedsFolder() && nt2->DisplayTitle() == L"Zeta", L"New tab -> folder: tab \"Zeta\"");
    }

    // 10b. The x of the tab under the mouse; more tabs than fit in a narrow frame
    {
        Frame* host = A().ActiveTab(gid);
        Pump(100);
        const auto rects = FrameTest::TabRects(host);
        const int other = host == A().GroupMembers(gid)[0] ? 1 : 0;
        SendMouse(host, WM_MOUSEMOVE, Center(rects[other]), 0);
        const RECT x = FrameTest::CloseRect(host, other);
        Check(FrameTest::IsTabCloseAt(host, Center(x)), L"the tab under the mouse has its x (Remove tab)");
        SendMouse(host, WM_MOUSEMOVE, Center(x), 0);
        Capture(host, L"10_tab_close");
        const RECT wide = host->Settings().rect;
        RECT narrow = wide;
        narrow.right = narrow.left + 220;
        host->SetGeometry(narrow, false);
        A().OnFrameGeometryChanged(host);
        Pump(30);
        const auto shownTabs = FrameTest::TabIds(host);
        const RECT more = FrameTest::MoreRect(host);
        const bool hasShown = std::find(shownTabs.begin(), shownTabs.end(), host->Id()) != shownTabs.end();
        Check(!IsRectEmpty(&more) && shownTabs.size() < A().GroupMembers(gid).size() && hasShown,
              L"too narrow for all %zu tabs: %zu in the strip (with the one you see) and the list of all tabs",
              A().GroupMembers(gid).size(), shownTabs.size());
        SendMouse(host, WM_MOUSEMOVE, Center(more), 0);
        Capture(host, L"11_more_tabs");
        host->SetGeometry(wide, false);
        A().OnFrameGeometryChanged(host);
        Pump(30);
    }

    // 11. Remove a tab, then the group falls back to a plain frame when one tab is left
    {
        std::vector<Frame*> m = A().GroupMembers(gid);
        const size_t n0 = m.size();
        Frame* shownNow = A().ActiveTab(gid);
        const int removedId = shownNow->Id();
        A().RemoveFrame(shownNow, false);
        Pump(80);
        Frame* next = A().ActiveTab(gid);
        Check(!ById(removedId) && next && Visible(next) && A().GroupMembers(gid).size() == n0 - 1,
              L"Remove tab: the next tab is shown (%zu tabs left)", A().GroupMembers(gid).size());
        while (A().GroupMembers(gid).size() > 1) {
            Frame* any = A().GroupMembers(gid).back();
            A().DetachTab(any);
            Pump(20);
        }
        Check(A().GroupMembers(gid).empty(), L"with one tab left the frame is a plain frame again");
    }
}

static void TestPersistence() {
    wprintf(L"\n== persistence ==\n");
    // Make a group of Alpha + Beta, save, load the file into a fresh Config
    Frame* alpha = ById(1); Frame* beta = ById(2);
    if (!alpha || !beta) { Check(false, L"frames for persistence test"); return; }
    if (alpha->IsTabbed()) A().DetachTab(alpha);
    if (beta->IsTabbed()) A().DetachTab(beta);
    Pump(30);
    A().MergeInto(beta, alpha);
    Pump(30);
    A().SaveNow();
    Config c;
    c.Load();
    const FrameSettings* a = nullptr; const FrameSettings* b = nullptr;
    for (const auto& f : c.frames) { if (f.id == 1) a = &f; if (f.id == 2) b = &f; }
    Check(a && b && a->group && a->group == b->group, L"saved tab group (Group=%d)", a ? a->group : -1);
    Check(a && b && a->tab == 0 && b->tab == 1 && !a->activeTab && b->activeTab, L"saved tab order and shown tab");
    Check(a && b && EqualRect(&a->rect, &b->rect), L"saved shared place");
}

// ---- round 13: tab looks, the merging options, the Tabs settings page ------------------------------------------
static uint32_t PixelAt(const Image& img, int x, int y) {
    return (x >= 0 && y >= 0 && x < img.w && y < img.h) ? img.px[(size_t)y * img.w + x] : 0;
}

static bool Near(uint32_t px, COLORREF c, int tol = 28) {   // an opaque canvas pixel (0xAARRGGBB) against a color
    return std::abs((int)((px >> 16) & 255) - (int)GetRValue(c)) <= tol && std::abs((int)((px >> 8) & 255) - (int)GetGValue(c)) <= tol &&
           std::abs((int)(px & 255) - (int)GetBValue(c)) <= tol;
}

static std::wstring Hex(uint32_t px) {
    wchar_t b[16];
    swprintf_s(b, L"#%06X", px & 0xFFFFFFu);
    return b;
}

static void TestTabLooks() {
    wprintf(L"\n== tab looks and options ==\n");
    Frame* alpha = ById(1); Frame* beta = ById(2); Frame* eps = ById(5);
    if (!alpha || !beta || !eps || !alpha->IsTabbed() || alpha->Group() != beta->Group()) {
        Check(false, L"Alpha and Beta are tabs of one frame");
        return;
    }
    const int gid = alpha->Group();
    Frame* shown = A().ActiveTab(gid);
    const COLORREF body = RGB(40, 90, 160), chrome = RGB(10, 20, 40), red = RGB(230, 30, 30);
    A().UpdateFrames(shown->Id(), [&](FrameSettings& s) {   // a plain, opaque look for reading pixels
        s.opacity = 100;
        s.color = body;
        s.titleColorAuto = false;
        s.titleColor = chrome;
        s.blur = false;
        s.glass = false;
        s.glow = false;
        s.border = false;
        s.background = FrameBackground::Color;
        s.titleMode = TitleMode::Always;
    });
    Pump(50);
    auto look = [&](const std::function<void(FrameSettings&)>& fn) {
        A().UpdateFrames(shown->Id(), fn);
        Pump(30);
        FrameTest::Render(shown);
        return FrameTest::Snapshot(shown);
    };
    const int ai = FrameTest::ActiveSlot(shown);
    const RECT a = ai >= 0 ? FrameTest::TabRectsClient(shown)[ai] : RECT{};
    // Rounded (the default): its top corner is the strip's color, inside near its foot the body's
    Image img = look([](FrameSettings& s) { s.tabShape = 0; s.tabAccent = false; });
    const uint32_t rCorner = PixelAt(img, a.left, a.top), rInside = PixelAt(img, a.left + 3, a.bottom - 2);
    Check(Near(rCorner, chrome) && Near(rInside, body), L"rounded tab: corner in the strip's color (%s), inside the body's (%s)",
          Hex(rCorner).c_str(), Hex(rInside).c_str());
    SavePng(img, g_work + L"\\12_tab_rounded.png");
    // Square: hard edges - the very corner is the body's color too
    img = look([](FrameSettings& s) { s.tabShape = 1; });
    const uint32_t sCorner = PixelAt(img, a.left, a.top);
    Check(Near(sCorner, body), L"square tab: hard edges (its corner %s is the body's color)", Hex(sCorner).c_str());
    SavePng(img, g_work + L"\\13_tab_square.png");
    // Accent line along the top (own color)
    img = look([&](FrameSettings& s) { s.tabAccent = true; s.tabAccentAuto = false; s.tabAccentColor = red; });
    const uint32_t line = PixelAt(img, (a.left + a.right) / 2, a.top);
    Check(Near(line, red), L"accent line on the tab you see (%s)", Hex(line).c_str());
    SavePng(img, g_work + L"\\14_tab_accent.png");
    // Flat: no cut-out, a line under the tab you see
    img = look([](FrameSettings& s) { s.tabShape = 2; });
    const uint32_t fInside = PixelAt(img, a.left + 3, a.bottom - 8), under = PixelAt(img, (a.left + a.right) / 2, a.bottom - 2);
    Check(Near(fInside, chrome) && Near(under, red), L"flat tabs: the tab sits in the strip (%s), a line under it (%s)",
          Hex(fInside).c_str(), Hex(under).c_str());
    SavePng(img, g_work + L"\\15_tab_flat.png");
    look([](FrameSettings& s) { s.tabShape = 1; s.tabAccent = false; s.tabAccentAuto = true; });
    // Width: the same for all, or each as wide as its name
    auto widths = [&]() {
        std::vector<int> w;
        for (const RECT& r : FrameTest::TabRectsClient(shown)) w.push_back(RcW(r));
        return w;
    };
    const std::vector<int> same = widths();
    look([](FrameSettings& s) { s.tabWidth = 1; });
    const std::vector<int> fit = widths();
    Check(same.size() == 2 && fit.size() == 2 && same[0] == same[1] && fit[0] != fit[1] && std::max(fit[0], fit[1]) <= same[0] &&
              std::min(fit[0], fit[1]) < same[0],
          L"width: the same for all (%d, %d), or each as wide as its name (%d, %d)", same.size() > 1 ? same[0] : 0, same.size() > 1 ? same[1] : 0,
          fit.size() > 1 ? fit[0] : 0, fit.size() > 1 ? fit[1] : 0);
    SavePng(FrameTest::Snapshot(shown), g_work + L"\\16_tab_fit.png");
    // Parts off: icons (narrower tabs), +, x
    look([](FrameSettings& s) { s.tabIcons = false; s.tabAdd = false; s.tabClose = false; });
    const std::vector<int> bare = widths();
    const RECT add = FrameTest::AddRect(shown);
    const auto rects = FrameTest::TabRects(shown);
    const int other = ai == 0 ? 1 : 0;
    SendMouse(shown, WM_MOUSEMOVE, Center(rects[other]), 0);
    const RECT xr = FrameTest::CloseRect(shown, other);
    const bool noX = !FrameTest::IsTabCloseAt(shown, Center(xr));
    Check(bare.size() == 2 && bare[0] < fit[0] && IsRectEmpty(&add) && noX, L"icons, + and x can be turned off (tabs %d and %d px wide)",
          bare.size() > 1 ? bare[0] : 0, bare.size() > 1 ? bare[1] : 0);
    look([](FrameSettings& s) { s.tabIcons = true; s.tabAdd = true; s.tabClose = true; s.tabWidth = 0; s.tabShape = 0; });
    bool shared = true;
    for (Frame* m : A().GroupMembers(gid)) shared &= m->Settings().tabShape == 0 && m->Settings().tabIcons;
    Check(shared, L"the tabs of a frame share their look");

    // The merging options: dropping a frame onto another one can be turned off; so can the wheel
    A().Global().mergeOnDrop = false;
    {
        const RECT er = eps->WindowRect();
        const POINT grab{er.left + 60, er.top + FrameTest::TitleH(eps) / 2};
        const POINT target = Center(shown->WindowRect());
        SendMouse(eps, WM_MOUSEMOVE, grab, 0);
        SendMouse(eps, WM_LBUTTONDOWN, grab, MK_LBUTTON);
        for (int i = 1; i <= 8; ++i)
            SendMouse(eps, WM_MOUSEMOVE, POINT{grab.x + (target.x - grab.x) * i / 8, grab.y + (target.y - grab.y) * i / 8}, MK_LBUTTON);
        const bool none = FrameTest::MergeTarget(eps) == 0;
        SendMouse(eps, WM_LBUTTONUP, target, 0);
        Pump(50);
        Check(none && !eps->IsTabbed(), L"merging off: a frame dropped onto another one is only moved");
        eps->SetGeometry(er, false);   // (back where it was)
        A().OnFrameGeometryChanged(eps);
    }
    A().Global().mergeOnDrop = true;
    A().Global().wheelTabs = false;
    {
        Frame* before = A().ActiveTab(gid);
        const POINT p = Center(FrameTest::TabRects(before)[0]);
        SendMessageW(before->Hwnd(), WM_MOUSEMOVE, 0, 0);
        SendMessageW(before->Hwnd(), WM_MOUSEWHEEL, MAKEWPARAM(0, (WORD)(SHORT)-WHEEL_DELTA), MAKELPARAM((WORD)(SHORT)p.x, (WORD)(SHORT)p.y));
        Pump(30);
        Check(A().ActiveTab(gid) == before, L"wheel switching off: the wheel over the tabs leaves them");
    }
    A().Global().wheelTabs = true;
    // ... and they are kept
    A().UpdateFrames(shown->Id(), [](FrameSettings& s) { s.tabShape = 1; s.tabWidth = 1; s.tabAccent = true; s.tabAccentAuto = false;
                                                         s.tabAccentColor = RGB(1, 2, 3); s.tabLines = false; });
    A().Global().dragOpensTab = false;
    A().SaveNow();
    {
        Config c;
        c.Load();
        const FrameSettings* fs = nullptr;
        for (const auto& f : c.frames) if (f.id == shown->Id()) fs = &f;
        Check(fs && fs->tabShape == 1 && fs->tabWidth == 1 && fs->tabAccent && !fs->tabAccentAuto && fs->tabAccentColor == RGB(1, 2, 3) &&
                  !fs->tabLines && fs->tabIcons && !c.global.dragOpensTab && c.global.mergeOnDrop && c.global.wheelTabs,
              L"the tab looks and the merging options are saved and read back");
    }
    A().Global().dragOpensTab = true;
    A().UpdateFrames(shown->Id(), [](FrameSettings& s) { s.tabShape = 0; s.tabWidth = 0; s.tabAccent = false; s.tabAccentAuto = true; s.tabLines = true; });

    // The Tabs settings page: the frame's tabs, moved and separated from there
    SettingsWindow::Show(shown->Id(), SettingsWindow::PageTabs);
    Pump(400);
    HWND win = FindWindowW(L"DeskFrames.Settings", nullptr);
    HWND panel = win ? FindWindowExW(win, nullptr, L"DeskFrames.SettingsPage", nullptr) : nullptr;
    int hints = 0;
    for (HWND w = FindWindowExW(nullptr, nullptr, TOOLTIPS_CLASSW, nullptr); w; w = FindWindowExW(nullptr, w, TOOLTIPS_CLASSW, nullptr))
        if (GetWindow(w, GW_OWNER) == win) hints += (int)SendMessageW(w, TTM_GETTOOLCOUNT, 0, 0);
    Check(panel && hints >= 6, L"the Tabs page has hints (%d)", hints);
    auto click = [&](int id) {
        HWND b = panel ? GetDlgItem(panel, id) : nullptr;
        if (b) SendMessageW(panel, WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), reinterpret_cast<LPARAM>(b));
        Pump(150);
        return b != nullptr;
    };
    const std::vector<Frame*> order0 = A().GroupMembers(gid);
    const bool moved = click(2750);   // the first tab: Move right
    const std::vector<Frame*> order1 = A().GroupMembers(gid);
    Check(moved && order0.size() == 2 && order1.size() == 2 && order1[0] == order0[1] && order1[1] == order0[0],
          L"Tabs page: Move right puts the first tab second");
    panel = win ? FindWindowExW(win, nullptr, L"DeskFrames.SettingsPage", nullptr) : nullptr;
    const bool separated = click(2801);   // the second tab: Separate
    Check(separated && !alpha->IsTabbed() && !beta->IsTabbed(), L"Tabs page: Separate makes it a frame of its own (one tab left: a plain frame)");
    SettingsWindow::Close();
    Pump(100);
}

static std::vector<std::wstring> g_testFiles;

static void CleanupDesktopFiles() {
    for (const auto& f : g_testFiles) DeleteFileW(f.c_str());
}

static void TestManualOrder() {
    wprintf(L"\n== desktop item frames: manual order, drops at a position, drops on tab headers ==\n");
    Frame* delta = ById(4);
    if (!delta) { Check(false, L"Delta exists"); return; }
    if (delta->IsTabbed()) A().DetachTab(delta);
    const std::wstring desk = KnownFolderPath(FOLDERID_Desktop);
    std::vector<std::wstring> names;
    for (int i = 1; i <= 5; ++i) {
        const std::wstring p = desk + L"\\DeskFrames tab test " + std::to_wstring(i) + L".txt";
        WriteText(p, "DeskFrames round 4 test file - safe to delete\r\n");
        g_testFiles.push_back(p);
        names.push_back(p);
    }
    Pump(1500);   // let the desktop show them
    A().AssignDesktopItems(delta, {names[0], names[1], names[2]});
    PumpUntil([&] { return FrameTest::ItemCount(delta) == 3; }, 4000);
    Check(Join(FrameTest::Shown(delta)) == L"DeskFrames tab test 1.txt | DeskFrames tab test 2.txt | DeskFrames tab test 3.txt",
          L"manual order = the order they were taken in (%s)", Join(FrameTest::Shown(delta)).c_str());

    // drop item 4 from the desktop between 1 and 2 (left half of item 2's cell)
    ComPtr<IDataObject> d4 = DesktopData({names[3]});
    Check(d4 != nullptr, L"desktop data object for test 4");
    if (d4) {
        const RECT r1 = FrameTest::ItemScreenRect(delta, 1);
        int mark = -2;
        const DWORD eff = DoDrop(delta, d4.Get(), POINT{r1.left + 4, (r1.top + r1.bottom) / 2}, DROPEFFECT_MOVE | DROPEFFECT_COPY, &mark);
        PumpUntil([&] { return FrameTest::ItemCount(delta) == 4; }, 4000);
        Check(eff == DROPEFFECT_MOVE && mark == 1, L"drag over: move cursor, insert marker at position 1 (effect %lu, mark %d)", eff, mark);
        Check(Join(FrameTest::Shown(delta)) == L"DeskFrames tab test 1.txt | DeskFrames tab test 4.txt | DeskFrames tab test 2.txt | DeskFrames tab test 3.txt",
              L"dropped icon lands where it was dropped (%s)", Join(FrameTest::Shown(delta)).c_str());
    }
    // drag own item 3 to the front (self drag = rearrange)
    {
        ComPtr<IDataObject> d3 = DesktopData({names[2]});
        FrameTest::SetDragSource(delta, true);
        const RECT r0 = FrameTest::ItemScreenRect(delta, 0);
        DoDrop(delta, d3.Get(), POINT{r0.left + 3, (r0.top + r0.bottom) / 2}, DROPEFFECT_MOVE | DROPEFFECT_COPY);
        FrameTest::SetDragSource(delta, false);
        Pump(100);
        Check(Join(FrameTest::Shown(delta)) == L"DeskFrames tab test 3.txt | DeskFrames tab test 1.txt | DeskFrames tab test 4.txt | DeskFrames tab test 2.txt",
              L"dragging an icon inside the frame rearranges it (%s)", Join(FrameTest::Shown(delta)).c_str());
        Check(delta->Settings().items.size() == 4 && shell::FoldKey(delta->Settings().items[0]) == shell::FoldKey(names[2]),
              L"the order is what the frame stores (saved)");
    }
    Capture(delta, L"10_manual_order");

    // Delta becomes a tab next to a folder frame; drop test 5 on Delta's tab header
    Frame* eps = ById(5);
    if (eps && eps->IsTabbed()) A().DetachTab(eps);
    A().MergeInto(eps, delta);   // Epsilon shown, Delta hidden tab
    Pump(50);
    Check(eps->Group() == delta->Group() && Visible(eps) && !Visible(delta), L"Delta is now a hidden tab next to Epsilon");
    ComPtr<IDataObject> d5 = DesktopData({names[4]});
    if (d5) {
        auto ids = FrameTest::TabIds(eps);
        auto rects = FrameTest::TabRects(eps);
        const int di = (int)(std::find(ids.begin(), ids.end(), delta->Id()) - ids.begin());
        const DWORD eff = DoDrop(eps, d5.Get(), Center(rects[di]), DROPEFFECT_MOVE | DROPEFFECT_COPY);
        PumpUntil([&] { return FrameTest::ItemCount(delta) == 5; }, 4000);
        Check(eff == DROPEFFECT_MOVE && delta->HoldsItem(shell::FoldKey(names[4])), L"desktop icon dropped on Delta's tab header goes into Delta");
        Check(Visible(delta) && delta->IsActiveTab(), L"... and Delta's tab is shown afterwards");
    }
    // spring-loaded tab: hold a drag over Epsilon's header -> opens Epsilon
    if (d5) {
        auto ids = FrameTest::TabIds(delta);
        auto rects = FrameTest::TabRects(delta);
        const int ei = (int)(std::find(ids.begin(), ids.end(), eps->Id()) - ids.begin());
        IDropTarget* t = FrameTest::DropTarget(delta);
        DWORD e = DROPEFFECT_MOVE;
        POINTL p{Center(rects[ei]).x, Center(rects[ei]).y};
        t->DragEnter(d5.Get(), MK_LBUTTON, p, &e);
        const ULONGLONG start = GetTickCount64();
        while (GetTickCount64() - start < 1200 && !eps->IsActiveTab()) {
            e = DROPEFFECT_MOVE;
            t->DragOver(MK_LBUTTON, p, &e);
            Pump(50);
        }
        t->DragLeave();
        Check(eps->IsActiveTab() && Visible(eps), L"holding a drag over a tab header opens that tab (%llu ms)", GetTickCount64() - start);
    }
    // icons stay parked while their tab is hidden
    A().SwitchTab(eps);
    Pump(1500);
    const auto held = A().ManagedSnapshot();
    Check(held->count(shell::FoldKey(names[0])) && held->size() >= 5, L"icons of a hidden tab stay hidden from the desktop (%zu held)", held->size());
}

static void TestDrawAround() {
    wprintf(L"\n== draw a frame around desktop icons ==\n");
    const std::wstring desk = KnownFolderPath(FOLDERID_Desktop);
    const std::wstring p = desk + L"\\DeskFrames draw test.txt";
    WriteText(p, "DeskFrames round 4 test file - safe to delete\r\n");
    g_testFiles.push_back(p);
    POINT pos{}, sp{};
    const bool found = PumpUntil([&] { return IconScreenPos(p, pos, sp); }, 6000);
    Check(found, L"test icon on the desktop at %ld,%ld (cell %ldx%ld)", pos.x, pos.y, sp.x, sp.y);
    if (!found) return;
    Pump(2500);   // Explorer (and Stardock Fences) settle new icons
    IconScreenPos(p, pos, sp);
    Note(L"icon now at %ld,%ld", pos.x, pos.y);
    const RECT around{pos.x - 20, pos.y - 20, pos.x + sp.x + 20, pos.y + sp.y + 20};
    const auto inRect = deskicons::ItemsInRect(around);
    bool has = false;
    for (const auto& n : inRect) has |= shell::FoldKey(n) == shell::FoldKey(p);
    Check(has, L"ItemsInRect finds it (%zu icon(s) in the area)", inRect.size());
    const RECT away{pos.x + 3 * sp.x, pos.y + 3 * sp.y, pos.x + 4 * sp.x, pos.y + 4 * sp.y};
    bool notThere = true;
    for (const auto& n : deskicons::ItemsInRect(away)) notThere &= shell::FoldKey(n) != shell::FoldKey(p);
    Check(notThere, L"... and not in an area beside it");

    const size_t before = A().Frames().size();
    AppTest::DeskDrag(POINT{around.left, around.top}, POINT{around.right, around.bottom});
    Check(A().Frames().size() == before + 1, L"drawing on the desktop made a new frame");
    Frame* nf = A().Frames().back().get();
    const bool got = PumpUntil([&] { return !FrameTest::Enclosed(nf).empty(); }, 4000);
    Check(got && nf->NeedsFolder(), L"the new frame knows the %zu icon(s) it was drawn around", FrameTest::Enclosed(nf).size());
    const auto texts = FrameTest::ActionTexts(nf);
    Check(!texts.empty() && texts[0].rfind(L"Keep th", 0) == 0, L"first choice: \"%s\"", texts.empty() ? L"" : texts[0].c_str());
    bool excluded = true;
    const RECT nr = nf->WindowRect();
    for (const RECT& r : AppTest::PushRects()) excluded &= !EqualRect(&r, &nr);
    Check(excluded, L"until something is chosen, the new frame does not push icons away");
    Capture(nf, L"11_drawn_around_icons");
    FrameTest::KeepEnclosed(nf);
    Pump(100);
    if (FrameTest::Renaming(nf)) FrameTest::EndRename(nf);
    Check(nf->IsDesktopFrame() && nf->HoldsItem(shell::FoldKey(p)) && nf->Settings().sort == SortKey::Manual,
          L"\"Keep\": a desktop item frame that holds the icon (manual order)");
    // the icon gets parked (moved off the visible desktop)
    const bool parked = PumpUntil([&] {
        POINT q{}, s2{};
        if (!IconScreenPos(p, q, s2)) return false;
        RECT vs{GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN), 0, 0};
        vs.right = vs.left + GetSystemMetrics(SM_CXVIRTUALSCREEN);
        return q.x >= vs.right;
    }, 5000);
    Check(parked, L"its desktop icon is hidden (parked)");
    PumpUntil([&] { return FrameTest::ItemCount(nf) == 1; }, 3000);
    Capture(nf, L"12_kept_icons");
}

// The same with a frame that keeps its files in a folder of its own: desktop icons dropped onto it move into its
// folder, where they were dropped; its own items dragged inside it are arranged; drawing a frame around a desktop
// icon and keeping it moves the file into the new frame's folder. (The folders are in the work folder.)
static void TestOwnFolderDrops() {
    wprintf(L"\n== a frame with a folder of its own: drops at a position, arranging, drawing around icons ==\n");
    A().Global().desktopStore = DesktopStore::Folder;
    Frame* f = A().CreateFrame(RECT{1200, 700, 1680, 1000}, L"", FrameKind::DesktopItems);
    if (!f || !f->HasOwnFolder()) { Check(false, L"a frame with a folder of its own"); return; }
    A().UpdateFrames(f->Id(), [](FrameSettings& s) { s.title = L"Own"; });
    f->RenameOwnFolder();
    const std::wstring folder = f->Settings().folder;
    PumpUntil([&] { return FrameTest::Loaded(f); }, 3000);
    const std::wstring desk = KnownFolderPath(FOLDERID_Desktop);
    std::vector<std::wstring> names;
    for (int i = 1; i <= 3; ++i) {
        const std::wstring p = desk + L"\\DeskFrames own test " + std::to_wstring(i) + L".txt";
        WriteText(p, "DeskFrames round 8 test file - safe to delete\r\n");
        g_testFiles.push_back(p);
        names.push_back(p);
    }
    Pump(1500);   // let the desktop show them
    ComPtr<IDataObject> d12 = DesktopData({names[0], names[1]});
    const RECT fr = f->WindowRect();
    const DWORD eff = DoDrop(f, d12.Get(), POINT{(fr.left + fr.right) / 2, (fr.top + fr.bottom) / 2}, DROPEFFECT_MOVE | DROPEFFECT_COPY);
    PumpUntil([&] { return FrameTest::ItemCount(f) == 2; }, 6000);
    Check(d12 && eff == DROPEFFECT_MOVE && Join(FrameTest::Keys(f)) == L"DeskFrames own test 1.txt | DeskFrames own test 2.txt" &&
              GetFileAttributesW((folder + L"\\DeskFrames own test 1.txt").c_str()) != INVALID_FILE_ATTRIBUTES &&
              GetFileAttributesW(names[0].c_str()) == INVALID_FILE_ATTRIBUTES,
          L"two desktop icons dropped onto it: the files are in its folder (%s)", Join(FrameTest::Keys(f)).c_str());
    ComPtr<IDataObject> d3 = DesktopData({names[2]});
    if (d3 && FrameTest::ItemCount(f) == 2) {
        const RECT r1 = FrameTest::ItemScreenRect(f, 1);
        int mark = -2;
        const DWORD e3 = DoDrop(f, d3.Get(), POINT{r1.left + 4, (r1.top + r1.bottom) / 2}, DROPEFFECT_MOVE | DROPEFFECT_COPY, &mark);
        PumpUntil([&] { return FrameTest::ItemCount(f) == 3; }, 6000);
        const std::wstring got = Join(FrameTest::Keys(f));
        Check(e3 == DROPEFFECT_MOVE && mark == 1 && got == L"DeskFrames own test 1.txt | DeskFrames own test 3.txt | DeskFrames own test 2.txt",
              L"a third dropped between them lands there (mark %d): %s", mark, got.c_str());
    } else {
        Check(false, L"desktop data object for test 3");
    }
    if (FrameTest::ItemCount(f) == 3) {   // its own item 2 dragged to the front
        FrameTest::SelectOnly(f, 2);
        ComPtr<IDataObject> own = FrameTest::ItemData(f, 2);
        const RECT r0 = FrameTest::ItemScreenRect(f, 0);
        FrameTest::SetDragSource(f, true);
        int mark = -2;
        const DWORD e = DoDrop(f, own.Get(), POINT{r0.left + 3, (r0.top + r0.bottom) / 2}, DROPEFFECT_MOVE | DROPEFFECT_COPY, &mark);
        FrameTest::SetDragSource(f, false);
        Pump(100);
        const std::wstring got = Join(FrameTest::Keys(f));
        const auto& order = f->Settings().items;
        Check(e == DROPEFFECT_MOVE && mark == 0 && got == L"DeskFrames own test 2.txt | DeskFrames own test 1.txt | DeskFrames own test 3.txt" &&
                  !order.empty() && order[0] == L"DeskFrames own test 2.txt",
              L"its own item dragged inside it is arranged, the order saved by name (%s)", got.c_str());
    }
    Capture(f, L"13_own_folder");

    // Drawn around a desktop icon, "Keep": the file moves into the new frame's folder.
    const std::wstring p = desk + L"\\DeskFrames own draw test.txt";
    WriteText(p, "DeskFrames round 8 test file - safe to delete\r\n");
    g_testFiles.push_back(p);
    POINT pos{}, sp{};
    const bool found = PumpUntil([&] { return IconScreenPos(p, pos, sp); }, 6000);
    if (!found) { Check(false, L"draw test icon on the desktop"); return; }
    Pump(2500);
    IconScreenPos(p, pos, sp);
    const RECT around{pos.x - 20, pos.y - 20, pos.x + sp.x + 20, pos.y + sp.y + 20};
    AppTest::DeskDrag(POINT{around.left, around.top}, POINT{around.right, around.bottom});
    Frame* nf = A().Frames().back().get();
    PumpUntil([&] { return !FrameTest::Enclosed(nf).empty(); }, 4000);
    FrameTest::KeepEnclosed(nf);
    Pump(100);
    if (FrameTest::Renaming(nf)) FrameTest::EndRename(nf);
    const std::wstring nfolder = nf->Settings().folder;
    const bool kept = PumpUntil([&] { return FrameTest::ItemCount(nf) == 1 && GetFileAttributesW(p.c_str()) == INVALID_FILE_ATTRIBUTES; }, 6000);
    Check(kept && nf->HasOwnFolder() && GetFileAttributesW((nfolder + L"\\DeskFrames own draw test.txt").c_str()) != INVALID_FILE_ATTRIBUTES,
          L"drawn around a desktop icon, \"Keep\": the file is in the new frame's folder (%s)", nfolder.c_str());
    A().RemoveFrame(nf, false);   // (the files stay in the frames' folders, in the work folder)
    A().RemoveFrame(f, false);
    Pump(500);
    A().Global().desktopStore = DesktopStore::Desktop;
}

int wmain(int argc, wchar_t** argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (argc < 2) { wprintf(L"usage: tabs_test <workdir> [tabs|icons|all]   (icons/all use the real desktop)\n"); return 2; }
    g_work = argv[1];
    const std::wstring phase = argc > 2 ? argv[2] : L"tabs";
    const std::wstring data = g_work + L"\\data";
    MakeFolder(data + L"\\Alpha", {L"alpha one.txt", L"alpha two.txt"});
    MakeFolder(data + L"\\Beta", {L"beta.txt"});
    MakeFolder(data + L"\\Gamma", {L"gamma 1.txt", L"gamma 2.txt", L"gamma 3.txt"});
    MakeFolder(data + L"\\Epsilon", {L"eps.txt"});
    MakeFolder(data + L"\\Zeta", {L"zeta.txt"});
    const std::wstring cfg = g_work + L"\\config.ini";
    WriteConfig(cfg, data);
    Config::SetFilePathOverride(cfg);
    SetInstanceSuffix(L".TEST4");
    EnableLog(true);
    if (FAILED(OleInitialize(nullptr))) return 1;
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES | ICC_BAR_CLASSES | ICC_WIN95_CLASSES};
    InitCommonControlsEx(&icc);
    App& app = App::Get();
    if (!app.Init(GetModuleHandleW(nullptr))) { wprintf(L"Init failed\n"); return 1; }
    Pump(800);
    if (phase == L"all" || phase == L"tabs") {
        TestTabs();
        TestPersistence();
        TestTabLooks();
    }
    if (phase == L"all" || phase == L"icons") {
        TestManualOrder();
        TestDrawAround();
        TestOwnFolderDrops();
    }
    wprintf(L"\n== shutdown ==\n");
    app.Shutdown();   // puts the icons that frames hold back on the desktop
    CleanupDesktopFiles();
    OleUninitialize();
    wprintf(L"\nRESULT: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
