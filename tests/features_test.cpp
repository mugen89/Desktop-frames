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
//   windows         also: double-clicks open real Explorer windows (the test folder, the Recycle Bin) - each is
//                   closed again as soon as it is found
//   addin           also: the Explorer add-in in the real explorer.exe - a test icon held through F5 and Ctrl+A, and
//                   a second DeskFrames (build\bin) ended by force (its add-in shows its icon again). A copy of the
//                   add-in stays loaded, idle, in Explorer until it restarts.
//   explorer        only: measures what the calls DeskFrames makes into Explorer cost Explorer's memory
//                   (read-only: reads the desktop icons' positions many times)
//   changes         only: files deleted or moved out of a frame's folder (also with its change notifications
//                   lost) and slow clicks that rename - test folders, nothing on the desktop
//   names           only: names with letters the label font lacks (a similar font), new items selected and named
//                   (New, Ctrl+Shift+N) - test folders, nothing on the desktop
// Mouse input is sent as window messages; the real mouse pointer never moves.
#include "app.h"
#include "frame.h"
#include "shell.h"
#include "desktop.h"
#include "desktopicons.h"
#include "hotkeys.h"
#include "rules.h"
#include "layouts.h"
#include "settings_window.h"
#include "ui.h"
#include "fileops.h"
#include "explorer_addin.h"
#include "addin_protocol.h"
#include "foldersize.h"
#include "folderwatch.h"
#include "move_menu.h"
#include "movemenu.h"
#include "note_card.h"
#include <wincodec.h>
#include <exdisp.h>
#include <shlguid.h>
#include <psapi.h>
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

static bool SaveImagePng(const Image& img, const std::wstring& file);

// ---- private access -------------------------------------------------------------------------------
class FrameTest {
public:
    static bool Loaded(Frame* f) { return f->m_state == Frame::State::Normal && !f->m_loading; }
    // round 12
    static bool BinIcon(Frame* f, int i) { return i >= 0 && i < (int)f->m_items.size() && f->m_items[i]->binIcon; }
    static bool IconReady(Frame* f, int i) { return i >= 0 && i < (int)f->m_items.size() && f->m_items[i]->iconState == Item::IconReady; }
    static void Render(Frame* f) { f->Render(); }
    static std::vector<std::wstring> ActionTexts(Frame* f) {
        std::vector<std::wstring> v;
        for (const auto& a : f->m_actions) v.push_back(a.text);
        return v;
    }
    static void More(Frame* f) { f->DoAction(Frame::ActMore); }
    static void EndTitleRename(Frame* f) { f->EndRename(false); }
    // Names (in-folder parsing names) of the items shown, in display order, joined with " | ".
    static std::wstring Shown(Frame* f) {
        std::wstring s;
        for (const auto& it : f->m_items) s += (s.empty() ? L"" : L" | ") + it->key;
        return s;
    }
    static size_t ItemCount(Frame* f) { return f->m_items.size(); }
    static std::wstring FocusKey(Frame* f) {   // the focused (and selected) item's name in its folder
        return f->m_focus >= 0 && f->m_focus < (int)f->m_items.size() && f->m_items[f->m_focus]->selected ? f->m_items[f->m_focus]->key
                                                                                                            : std::wstring();
    }
    static void Type(Frame* f, const std::wstring& text) {
        for (wchar_t ch : text) SendMessageW(f->Hwnd(), WM_CHAR, ch, 1);
    }
    static void Key(Frame* f, WPARAM vk) { SendMessageW(f->Hwnd(), WM_KEYDOWN, vk, 1); }
    static uint64_t ItemSize(Frame* f, int i) { return f->m_items[i]->hasSize ? f->m_items[i]->size : UINT64_MAX; }
    static std::wstring ItemPath(Frame* f, int i) { return f->ItemPath(*f->m_items[i]); }
    static int TitleH(Frame* f) { return f->m_m.titleH; }
    static int NoteH(Frame* f) { return f->m_noteH; }
    static int ViewTop(Frame* f) { return f->ViewRect().top; }
    static size_t Groups(Frame* f) { return f->m_groups.size(); }
    static RECT GroupRect(Frame* f, size_t g) { return f->m_groups[g].rc; }
    static RECT ItemRect(Frame* f, int i) { return f->m_items[i]->rc; }
    static int SourceAt(Frame* f, int i) { return f->SourceIndex(*f->m_items[i]); }
    static int Focus(Frame* f) { return f->m_focus; }
    static void SetFocusItem(Frame* f, int i) { f->SelectOnly(i); f->m_focus = f->m_anchor = i; }
    static int ItemAtContent(Frame* f, POINT content) {   // an item by its place in the content (scrolled to the top)
        const RECT vr = f->ViewRect();
        return f->ItemAt(POINT{vr.left + content.x, vr.top + content.y - f->m_scroll});
    }
    static bool ClickGear(Frame* f) {   // the title bar's gear button: hover, press, release
        f->m_mouseInside = true;
        const RECT b = f->ButtonRect(Frame::HitKind::BtnPanel);
        const Frame::Hit h = f->HitTest(POINT{(b.left + b.right) / 2, (b.top + b.bottom) / 2});
        if (h.kind != Frame::HitKind::BtnPanel) return false;
        f->HandleButton(h);
        return true;
    }
    // The note button at the left of the title bar: there (a hit) without the mouse over the frame?
    static bool NoteButtonHit(Frame* f) {
        const RECT b = f->ButtonRect(Frame::HitKind::BtnNote);
        return f->HitTest(POINT{(b.left + b.right) / 2, (b.top + b.bottom) / 2}).kind == Frame::HitKind::BtnNote;
    }
    static void HoverNoteButton(Frame* f) {   // the mouse on the note button (as WM_MOUSEMOVE would find it)
        f->m_mouseInside = true;
        Frame::Hit h;
        h.kind = Frame::HitKind::BtnNote;
        f->UpdateHot(h);
    }
    static void ClickNoteButton(Frame* f) {   // pressed and released on it
        f->m_noteWasOpen = notecard::Editing(f->Id());
        Frame::Hit h;
        h.kind = Frame::HitKind::BtnNote;
        f->HandleButton(h);
    }
    static void SetHover(Frame* f, bool inside) {   // the mouse over the frame or away (effects)
        f->m_mouseInside = inside;
        f->m_hot = Frame::Hit{};
        f->UpdateGlow();
        f->UpdateIdle();
        f->Invalidate();
    }
    static int Alpha(Frame* f) { return f->EffectiveAlpha(); }
    static bool BlurOn(Frame* f) { return f->m_blurOn; }
    static bool Rolling(Frame* f) { return f->m_rolling; }
    static float Glow(Frame* f) { return f->m_glow.value; }
    static void ToggleCollapse(Frame* f) { f->ToggleCollapse(); }
    static Image Pixels(Frame* f) {
        f->Render();
        return f->m_canvas.Snapshot();
    }
    static ImagePtr Tinted(Frame* f, int i) { return i < (int)f->m_items.size() ? f->m_items[i]->tinted : nullptr; }
    static ImagePtr Icon(Frame* f, int i) { return i < (int)f->m_items.size() ? f->m_items[i]->icon : nullptr; }
    static int Source(Frame* f, int i) { return f->SourceOf(*f->m_items[i]); }
    static bool Capture(Frame* f, const std::wstring& file) {
        f->Render();
        return SaveImagePng(f->m_canvas.Snapshot(), file);
    }
    static int TagColor(Frame* f, int i) { return f->m_items[i]->tagColor; }
    static bool TagNote(Frame* f, int i) { return f->m_items[i]->tagNote; }
    static void Select(Frame* f, int i) { f->SelectOnly(i); }
    static void MenuCommand(Frame* f, UINT cmd) { f->HandleMenuCommand(cmd, nullptr, POINT{0, 0}, true); }
    // The Label / Note part of the item menu for the selection: its texts, joined with " | ".
    static std::wstring LabelMenu(Frame* f) {
        HMENU m = CreatePopupMenu();
        std::vector<HBITMAP> bitmaps;
        f->AppendLabelMenu(m, bitmaps);
        std::wstring s;
        for (int i = 0; i < GetMenuItemCount(m); ++i) {
            wchar_t buf[128] = {};
            GetMenuStringW(m, i, buf, ARRAYSIZE(buf), MF_BYPOSITION);
            s += (s.empty() ? L"" : L" | ") + std::wstring(buf[0] ? buf : L"-");
        }
        DestroyMenu(m);
        for (HBITMAP b : bitmaps) DeleteObject(b);
        return s;
    }
    // round 14: the frame's change notifications lost (Explorer dropped the registration; the frame does not know)
    static ULONG LoseNotify(Frame* f) {
        if (f->m_notifyId) SHChangeNotifyDeregister(f->m_notifyId);
        return f->m_notifyId;
    }
    static ULONG NotifyId(Frame* f) { return f->m_notifyId; }
    static ULONG NotifyCount(Frame* f) { return f->m_notifyCount; }
    static ULONGLONG NotifyAt(Frame* f) { return f->m_notifyAt; }
    static bool RetryPending(Frame* f) { return f->m_notifyRetries > 0; }   // (refused: its retry timer runs)
    // round 14: clicks on an item's name or icon
    static POINT LabelPoint(Frame* f, int i) {
        const RECT r = f->LabelRect(i);
        return POINT{(r.left + r.right) / 2, (r.top + r.bottom) / 2};
    }
    static POINT IconPoint(Frame* f, int i) {
        const RECT vr = f->ViewRect();
        const RECT& rc = f->m_items[i]->rc;
        const int x = vr.left + rc.left, y = vr.top + rc.top - f->m_scroll, icon = f->m_m.icon;
        if (!f->m_m.horizontal) return POINT{x + RcW(rc) / 2, y + f->m_m.iconTop + icon / 2};
        return POINT{x + Px(6, f->m_dpi) + icon / 2, y + RcH(rc) / 2};
    }
    static void Click(Frame* f, POINT pt, WPARAM keys = 0) {
        SendMessageW(f->Hwnd(), WM_LBUTTONDOWN, MK_LBUTTON | keys, MAKELPARAM(pt.x, pt.y));
        SendMessageW(f->Hwnd(), WM_LBUTTONUP, keys, MAKELPARAM(pt.x, pt.y));
    }
    static void SetInUse(Frame* f, bool on) { SendMessageW(f->Hwnd(), WM_ACTIVATE, on ? WA_ACTIVE : WA_INACTIVE, 0); }
    static bool RenamingItem(Frame* f) { return f->m_renameEdit && !f->m_renameTitle && !f->m_renameNote; }
    static std::wstring RenameText(Frame* f) {
        if (!RenamingItem(f)) return std::wstring();
        wchar_t buf[260] = {};
        GetWindowTextW(f->m_renameEdit, buf, ARRAYSIZE(buf));
        return buf;
    }
    static void SetRenameText(Frame* f, const std::wstring& t) {
        if (f->m_renameEdit) SetWindowTextW(f->m_renameEdit, t.c_str());
    }
    static void EndRename(Frame* f, bool commit) { f->EndRename(commit); }
    static int SelectedCount(Frame* f) { return f->SelectionCount(); }
    static void NoteEdit(Frame* f, int i, const std::wstring& text, bool commit) {
        f->BeginRename(i, true);
        if (f->m_renameEdit) SetWindowTextW(f->m_renameEdit, text.c_str());
        f->EndRename(commit);
    }
    static void Arrange(Frame* f, const std::vector<std::wstring>& names, int at) { f->ArrangeItems(names, at); }
    static bool Missing(Frame* f) { return f->m_state == Frame::State::Missing; }
    static void Retry(Frame* f) { f->DoAction(Frame::ActRetry); }
    static int IndexOfKey(Frame* f, const std::wstring& key) {
        for (size_t i = 0; i < f->m_items.size(); ++i)
            if (_wcsicmp(f->m_items[i]->key.c_str(), key.c_str()) == 0) return (int)i;
        return -1;
    }
    static bool NavigateInto(Frame* f, int i) { return f->TryNavigateInto(i); }   // (what a double-click tries first)
    static size_t Depth(Frame* f) { return f->m_history.size(); }
    static void Back(Frame* f) { f->GoBack(); }
    enum Opens { InFrame, OwnWindow, Verb };
    // How item i opens; `target` gets the comparison form of the folder's parsing name.
    static Opens OpensAs(Frame* f, int i, std::wstring* target = nullptr) {
        PidlPtr t;
        const Frame::OpenKind k = f->OpenTargetOf(i, t);
        if (target) *target = t ? shell::FoldKey(shell::ParsingName(t.get())) : std::wstring();
        return k == Frame::OpenKind::InFrame ? InFrame : k == Frame::OpenKind::OwnWindow ? OwnWindow : Verb;
    }
    // A point (client coordinates) on item i - or, for i < 0, on empty space; false if there is none.
    static bool FindPoint(Frame* f, int i, POINT& out) {
        RECT rc{};
        GetClientRect(f->Hwnd(), &rc);
        for (int y = rc.bottom - 24; y >= rc.top + 4; y -= 4)
            for (int x = rc.left + 24; x < rc.right - 24; x += 4) {
                const Frame::Hit h = f->HitTest(POINT{x, y});
                if (i < 0 ? h.kind == Frame::HitKind::Empty : (h.kind == Frame::HitKind::Item && h.index == i)) {
                    out = POINT{x, y};
                    return true;
                }
            }
        return false;
    }
    // A double-click as window messages (`keys`: MK_CONTROL / MK_SHIFT held); returns how long the frame took to
    // handle it (ms).
    static DWORD DoubleClick(Frame* f, POINT pt, WPARAM keys = 0) {
        const LPARAM lp = MAKELPARAM(pt.x, pt.y);
        SendMessageW(f->Hwnd(), WM_LBUTTONDOWN, MK_LBUTTON | keys, lp);
        SendMessageW(f->Hwnd(), WM_LBUTTONUP, keys, lp);
        const ULONGLONG t0 = GetTickCount64();
        SendMessageW(f->Hwnd(), WM_LBUTTONDBLCLK, MK_LBUTTON | keys, lp);
        const DWORD took = (DWORD)(GetTickCount64() - t0);
        SendMessageW(f->Hwnd(), WM_LBUTTONUP, keys, lp);
        return took;
    }
    // Round 15: label fonts, new items.
    static HFONT LabelFont(Frame* f) { return f->LabelFont(); }
    static int LineH(Frame* f) { return f->m_m.lineH; }
    static const Mask& Label(Frame* f, int i) { return f->m_items[i]->label; }
    static void BeginRename(Frame* f, int i) { f->BeginRename(i); }
    static HWND RenameEdit(Frame* f) { return f->m_renameEdit; }
    static LOGFONTW RenameFont(Frame* f) {   // the rename box's font
        LOGFONTW lf{};
        HFONT h = f->m_renameEdit ? reinterpret_cast<HFONT>(SendMessageW(f->m_renameEdit, WM_GETFONT, 0, 0)) : nullptr;
        if (h) GetObjectW(h, sizeof(lf), &lf);
        return lf;
    }
    static std::wstring RenamingKey(Frame* f) {   // the item whose name is being typed
        auto it = f->m_byUid.find(f->m_renameUid);
        return RenamingItem(f) && it != f->m_byUid.end() ? it->second->key : std::wstring();
    }
    static int Scroll(Frame* f) { return f->m_scrollTarget; }
    static void ScrollTo(Frame* f, int y) { f->ScrollTo(y, false); }
    static int MaxScroll(Frame* f) { return f->MaxScroll(); }
    static bool InView(Frame* f, int i) {   // item i wholly in the frame's view (where it is scrolled to)
        if (i < 0 || i >= (int)f->m_items.size()) return false;
        const RECT& rc = f->m_items[i]->rc;
        return rc.top >= f->m_scrollTarget && rc.bottom <= f->m_scrollTarget + RcH(f->ViewRect());
    }
    static bool Selected(Frame* f, int i) { return i >= 0 && i < (int)f->m_items.size() && f->m_items[i]->selected; }
    static void NewFolderKey(Frame* f) { f->InvokeOnBackground("NewFolder"); }   // what Ctrl+Shift+N does
    // The New menu said it made an item: as from the frame's New → (and the select / edit it asked for).
    static void NewItem(Frame* f, PCIDLIST_ABSOLUTE pidl, bool edit) {
        f->OnNewItem(pidl, edit);
        f->AfterNewItem();
    }
    // A command of the frame's background menu - by its verb, also in the New submenu - as when it is clicked.
    static bool BackgroundCommand(Frame* f, const wchar_t* verb) {
        ComPtr<IContextMenu> cm;
        if (FAILED(f->BackgroundMenu(cm))) return false;
        HMENU menu = CreatePopupMenu();
        constexpr UINT first = 1, last = 0x6FFF;   // (the frame's kShellFirst .. kShellLast)
        UINT found = 0;
        if (SUCCEEDED(cm->QueryContextMenu(menu, 0, first, last, CMF_NORMAL))) {
            ComPtr<IContextMenu3> cm3;
            cm.As(&cm3);
            std::function<void(HMENU)> walk = [&](HMENU m) {
                for (int i = 0; i < GetMenuItemCount(m) && !found; ++i) {
                    MENUITEMINFOW mii{sizeof(mii)};
                    mii.fMask = MIIM_ID | MIIM_SUBMENU;
                    GetMenuItemInfoW(m, i, TRUE, &mii);
                    if (mii.hSubMenu) {   // (opened: the New menu fills its submenu then)
                        LRESULT r = 0;
                        if (cm3) cm3->HandleMenuMsg2(WM_INITMENUPOPUP, reinterpret_cast<WPARAM>(mii.hSubMenu), MAKELPARAM(i, FALSE), &r);
                        walk(mii.hSubMenu);
                        continue;
                    }
                    wchar_t v[128] = {};
                    if (mii.wID >= first && mii.wID <= last &&
                        SUCCEEDED(cm->GetCommandString(mii.wID - first, GCS_VERBW, nullptr, reinterpret_cast<LPSTR>(v), ARRAYSIZE(v))) &&
                        _wcsicmp(v, verb) == 0)
                        found = mii.wID;
                }
            };
            walk(menu);
            if (found) f->HandleMenuCommand(found, cm.Get(), POINT{0, 0}, false);
        }
        IUnknown_SetSite(cm.Get(), nullptr);
        DestroyMenu(menu);
        return found != 0;
    }
};

class AppTest {
public:
    static App& A() { return App::Get(); }
    // round 12
    static void SetMenuAnswer(std::function<UINT(HMENU)> fn) { A().m_menuAnswer = std::move(fn); }
    static void SetBinIconValue(const std::wstring& v) { A().m_binIcon = v; }
    static std::wstring BinIconValue() { return A().m_binIcon; }
    static bool BinWatched() { return A().m_binKey && A().m_binWait && A().m_binEvent; }
    static void DeskDrag(POINT a, POINT b) {
        A().OnDeskDrag(DesktopGesture::Begin, a);
        A().OnDeskDrag(DesktopGesture::End, b);
    }
    static bool Crashed() { return A().m_crashed; }
    static void PruneLabels() { A().PruneLabels(); }
    static void RecordRemoval(const std::vector<Frame*>& frames) { A().RecordRemoval(frames); }
    static void ClearBalloon() { A().m_lastBalloon.clear(); }
    static void SetMoveTestDesktop(const std::wstring& dir) { A().m_moveTestDesktop = dir; }
    static std::vector<ItemLabel>& Labels() { return A().m_cfg.labels; }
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
    // Own folders
    static std::vector<App::TakeFailure> TakeNow(Frame* f, const std::vector<std::wstring>& names, int at, bool silent) {
        return A().TakeIntoFolderNow(f->Id(), names, at >= 0 ? f->ItemKeyAt(at) : std::wstring(), silent);
    }
    static void RuleMove(Frame* f, const std::wstring& name, ULONGLONG delayMs) { A().QueueRuleMove(f, name, delayMs); }
    static size_t PendingRuleMoves() { return A().m_ruleMoves.size(); }
    static void RemoveNow(int id, bool putBack) { A().RemoveFrameNow(id, putBack); }
    static void Convert(int id, DesktopStore to) {   // what Settings → "Keep their files" does after the question
        A().m_cfg.global.desktopStore = to;
        A().ConvertFrame(id, to);
    }
    static bool FileJobsIdle() { return A().m_fileJobs.empty() && !A().m_fileJobRunning; }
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

// A frame's picture (its canvas, over a gradient so that translucency shows) as a PNG.
static bool SaveImagePng(const Image& img, const std::wstring& file) {
    if (img.Empty()) return false;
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
    ComPtr<IWICImagingFactory> f;
    ComPtr<IWICBitmapEncoder> enc;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IWICStream> stream;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f))) || FAILED(f->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromFilename(file.c_str(), GENERIC_WRITE)) || FAILED(f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) ||
        FAILED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache)) || FAILED(enc->CreateNewFrame(&frame, nullptr)) ||
        FAILED(frame->Initialize(nullptr)) || FAILED(frame->SetSize(img.w, img.h)))
        return false;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    return SUCCEEDED(frame->SetPixelFormat(&fmt)) && SUCCEEDED(frame->WritePixels(img.h, img.w * 4, (UINT)(px.size() * 4), (BYTE*)px.data())) &&
           SUCCEEDED(frame->Commit()) && SUCCEEDED(enc->Commit());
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

static void TestFolderNames() {
    wprintf(L"\n== frame folders: names and where they are ==\n");
    using fileops::SafeFolderName;
    Check(SafeFolderName(L"Work") == L"Work" && SafeFolderName(L"a/b:c*?") == L"a_b_c__" && SafeFolderName(L"  Tabs \t") == L"Tabs",
          L"plain names stay; forbidden characters become _ (\"%s\")", SafeFolderName(L"a/b:c*?").c_str());
    Check(SafeFolderName(L"CON") == L"CON_" && SafeFolderName(L"nul.txt") == L"nul_.txt" && SafeFolderName(L"LPT9") == L"LPT9_" &&
              SafeFolderName(L"COM0") == L"COM0" && SafeFolderName(L"Console") == L"Console",
          L"reserved device names get a _ (CON, nul.txt, LPT9), others do not (COM0, Console)");
    Check(SafeFolderName(L"Notes...") == L"Notes" && SafeFolderName(L"") == L"Desktop items" && SafeFolderName(L" . . ") == L"Desktop items",
          L"no trailing dots or spaces; nothing left = \"Desktop items\"");
    Check(SafeFolderName(std::wstring(100, L'x')).size() == 80, L"at most 80 characters");
    const std::wstring dir = g_work + L"\\names";
    SHCreateDirectoryExW(nullptr, (dir + L"\\Work").c_str(), nullptr);
    SHCreateDirectoryExW(nullptr, (dir + L"\\Work 2").c_str(), nullptr);
    WriteText(dir + L"\\a.txt", "x");
    Check(fileops::UniqueChildName(dir, L"Work") == L"Work 3" && fileops::UniqueChildName(dir, L"Play") == L"Play",
          L"a name that is taken gets a number (Work -> %s)", fileops::UniqueChildName(dir, L"Work").c_str());
    Check(fileops::UniqueChildName(dir, L"a.txt", true) == L"a (2).txt" && fileops::UniqueChildName(dir, L"Work", false, dir + L"\\Work") == L"Work",
          L"files: \"a (2).txt\"; the folder being renamed counts as free");
    const std::wstring desk = KnownFolderPath(FOLDERID_Desktop);
    const std::wstring def = fileops::DefaultRoot();
    Check(fileops::SamePath(def, fileops::ParentOf(desk) + L"\\DeskFrames"), L"the frames' folders are next to the Desktop folder: %s", def.c_str());
    const std::wstring root = fileops::Root();
    Check(fileops::SamePath(root, g_work + L"\\DeskFrames") && fileops::FolderExists(root),
          L"an instance with its own config file keeps them next to it: %s", root.c_str());
}

static void TestStoreConfig() {
    wprintf(L"\n== where desktop item frames keep their files (config) ==\n");
    const std::wstring file = g_work + L"\\store-test.ini";
    Config c;
    c.global.desktopStore = DesktopStore::Folder;
    c.global.openOnDoubleClick = false;
    c.global.storeTipShown = true;
    FrameSettings f;
    f.id = 5;
    f.kind = FrameKind::DesktopItems;
    f.store = DesktopStore::Folder;
    f.folder = g_work + L"\\DeskFrames\\Work";
    f.items = {L"b.txt", L"This PC.lnk", L"a.txt"};
    f.links = {LinkEntry{L"This PC.lnk", L"::{20D04FE0-3AEA-1069-A2D8-08002B30309D}"}};
    f.rect = RECT{10, 10, 410, 310};
    c.frames.push_back(f);
    FrameSettings g = f;   // another frame with a folder of its own may have a file of the same name
    g.id = 6;
    g.folder = g_work + L"\\DeskFrames\\Play";
    g.items = {L"a.txt"};
    g.links.clear();
    c.frames.push_back(g);
    c.SaveTo(file);
    Config d;
    d.LoadFrom(file);
    const bool same = d.frames.size() == 2 && d.frames[0].store == DesktopStore::Folder && d.frames[0].folder == f.folder &&
                      d.frames[0].items == f.items && d.frames[0].links.size() == 1 && d.frames[0].links[0].file == L"This PC.lnk" &&
                      d.frames[0].links[0].original == f.links[0].original && d.frames[1].items == g.items;
    Check(same, L"Store, Folder, Item (in-folder names, both frames keep a.txt) and Link= read back");
    Check(d.global.desktopStore == DesktopStore::Folder && !d.global.openOnDoubleClick && d.global.storeTipShown,
          L"DesktopStore, OpenOnDoubleClick and StoreTipShown read back");
    // A config from 1.4.x: desktop item frames, no DesktopStore / Store - they keep their files on the desktop.
    WriteText(file, "[General]\r\nWelcomed=1\r\n\r\n[Frame1]\r\nKind=desktop\r\nFolder=\r\nItem=C:\\Users\\x\\Desktop\\a.txt\r\n"
                    "Rect=10,10,400,300\r\n\r\n[Frame2]\r\nKind=folder\r\nFolder=C:\\\r\nRect=500,10,400,300\r\n");
    d.LoadFrom(file);
    Check(d.global.desktopStore == DesktopStore::Desktop && d.frames.size() == 2 && d.frames[0].store == DesktopStore::Desktop &&
              d.frames[0].items.size() == 1,
          L"a 1.4 config with desktop item frames: files stay on the desktop (DesktopStore=desktop)");
    WriteText(file, "[General]\r\nWelcomed=1\r\n\r\n[Frame2]\r\nKind=folder\r\nFolder=C:\\\r\nRect=500,10,400,300\r\n");
    d.LoadFrom(file);
    Check(d.global.desktopStore == DesktopStore::Folder, L"... without any: new desktop item frames get folders of their own");
    Check(d.global.openOnDoubleClick, L"double-click opens the folder by default");
    DeleteFileW(file.c_str());
}

// ---- with the app ----------------------------------------------------------------------------------------
static void WriteConfig(const std::wstring& cfg, const std::wstring& data) {
    auto frame = [&](int id, const wchar_t* kind, const std::wstring& folder, const wchar_t* title, int x, int y, const wchar_t* rules) {
        std::wstring s = L"\r\n[Frame" + std::to_wstring(id) + L"]\r\nKind=" + kind + L"\r\nFolder=" + folder + L"\r\nTitle=" + title +
                         L"\r\nRect=" + std::to_wstring(x) + L"," + std::to_wstring(y) + L",400,240\r\nOpacity=80\r\nBlur=0\r\nView=medium\r\n";
        if (*rules) s += std::wstring(L"Rules=") + rules + L"\r\n";
        return s;
    };
    // (ExplorerAddin=0: nothing goes into Explorer - the "addin" phase turns it on. CleanupSuggestions=0: no
    // suggestion ever offers to move real desktop files into a test frame.)
    std::wstring t = L"[General]\r\nDrawToCreate=0\r\nPushIcons=0\r\nWelcomed=1\r\nNextId=20\r\nCheckForUpdates=0\r\nLastVersion=" DF_VERSION_STR
                     L"\r\nQuickHide=1\r\nQuickHideIcons=1\r\nQuickHideTipShown=1\r\nPeekHotkey=Ctrl+Alt+Shift+F11\r\nMonitorLayouts=1\r\n"
                     L"ExplorerAddin=0\r\nCleanupSuggestions=0\r\nAnimateFade=0\r\nAnimateRoll=0\r\nNotesHotkey=Ctrl+Alt+Shift+F9\r\n";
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
    // (Peek cancels itself when Windows keeps the foreground elsewhere - a test run in the background, while
    // someone works, sometimes gets that answer: try again.)
    for (int i = 0; i < 4 && !A().Peeking(); ++i) {
        if (i) Pump(400);
        A().StartPeek();
    }
    const bool peekStarted = A().Peeking();
    const bool shownDuringPeek = Visible(alpha);
    A().EndPeek();
    const bool hiddenAfter = !Visible(alpha) && A().QuickHidden();
    Check(shownDuringPeek && hiddenAfter, L"Peek shows quick-hidden frames and hides them again after (peek %d, shown %d, hidden after %d)",
          peekStarted, shownDuringPeek, hiddenAfter);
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
    A().UpdateFrames(3, [](FrameSettings& s) { s.rules = L"*.pdf; !draft*"; });
    const bool except = A().RuleTarget(desk + L"/draft 2.pdf", false) == nullptr && A().RuleTarget(desk + L"/final.pdf", false) == inbox;
    // Rule order: Pictures' rules checked first.
    A().UpdateFrames(3, [](FrameSettings& s) { s.rules = L"*.pdf; Invoice*"; });
    const bool before = A().RuleFrames().size() == 2 && A().RuleFrames()[0] == inbox;
    A().MoveRuleOrder(4, -1);
    const bool moved = A().RuleFrames()[0] == pics && pics->Settings().ruleOrder == 1 && inbox->Settings().ruleOrder == 2;
    const bool reordered = A().RuleTarget(desk + L"/Invoice scan.png", false) == pics;
    A().MoveRuleOrder(4, -1);   // (already first: nothing changes)
    const bool stays = A().RuleFrames()[0] == pics;
    A().MoveRuleOrder(4, 1);
    const bool back = A().RuleFrames()[0] == inbox;
    A().UpdateFrames(3, [](FrameSettings& s) { s.rules = L"DFTEST-inbox*"; });
    A().UpdateFrames(4, [](FrameSettings& s) { s.rules = L"DFTEST-pics*"; });
    Check(pdf, L"report.PDF -> Inbox (*.pdf)");
    Check(invoice, L"Invoice 2026-12.xlsx -> Inbox (Invoice*)");
    Check(jpg, L"holiday.jpg -> Pictures (*.jpg)");
    Check(folder, L"a folder -> Inbox ([folders])");
    Check(first, L"matches both: the first frame wins");
    Check(none, L"notes.txt matches no rule: stays on the desktop");
    Check(except, L"exceptions: \"*.pdf; !draft*\" takes final.pdf, not \"draft 2.pdf\"");
    Check(before && moved && reordered && stays && back, L"rule order: Pictures moved earlier takes \"Invoice scan.png\"; moved back");

    // What typed rules would take from the desktop now (a stand-in desktop folder).
    const std::wstring fake = g_work + L"\\fake-desktop";
    SHCreateDirectoryExW(nullptr, fake.c_str(), nullptr);
    for (const wchar_t* n : {L"DFTEST-a.pdf", L"DFTEST-draft.pdf", L"DFTEST-b.docx", L"DFTEST-c.txt"}) WriteText(fake + L"\\" + n, "x");
    rules::SetTestDesktop(fake);
    A().UpdateFrames(4, [](FrameSettings& s) { s.rules = L"DFTEST*.pdf; !*draft*"; s.ruleOrder = 1; });
    A().UpdateFrames(3, [](FrameSettings& s) { s.ruleOrder = 2; });
    const App::RulePreview p = A().PreviewRules(3, L"DFTEST*.pdf; DFTEST*.docx");
    const App::RulePreview none2 = A().PreviewRules(3, L"*.nothing-here");
    rules::SetTestDesktop(L"");
    A().UpdateFrames(4, [](FrameSettings& s) { s.rules = L"DFTEST-pics*"; s.ruleOrder = 0; });
    A().UpdateFrames(3, [](FrameSettings& s) { s.ruleOrder = 0; });
    std::vector<std::wstring> mine = p.mine;
    std::sort(mine.begin(), mine.end());
    const bool preview = mine.size() == 2 && mine[0] == L"DFTEST-b.docx" && mine[1] == L"DFTEST-draft.pdf" && p.earlier.size() == 1 &&
                         p.earlier[0].first == L"DFTEST-a.pdf" && p.earlier[0].second == pics->DisplayTitle() && none2.mine.empty();
    Check(preview, L"rule preview: 2 desktop items for these rules; DFTEST-a.pdf goes to the frame checked first (%zu, %zu)", p.mine.size(),
          p.earlier.size());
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
    // scroll: false = top, true = bottom (or, through pages, that many pages down from the top)
    auto shot = [](int frameId, int page, const wchar_t* name, bool bottom, int pages = 0) {
        SettingsWindow::Show(frameId, page);
        Pump(500);
        HWND win = FindWindowW(L"DeskFrames.Settings", nullptr);
        if (win)
            if (HWND panel = FindWindowExW(win, nullptr, L"DeskFrames.SettingsPage", nullptr)) {
                SendMessageW(panel, WM_VSCROLL, bottom ? SB_BOTTOM : SB_TOP, 0);
                for (int i = 0; i < pages; ++i) SendMessageW(panel, WM_VSCROLL, SB_PAGEDOWN, 0);
                Pump(200);
            }
        Check(win && SaveWindowPng(win, g_work + L"\\" + name + L".png"), L"%s.png", name);
    };
    shot(0, SettingsWindow::PageBehavior, L"settings_behavior", false);
    shot(0, SettingsWindow::PageBehavior, L"settings_behavior_bottom", true);
    shot(0, SettingsWindow::PageDesktop, L"settings_desktop", false);
    shot(0, SettingsWindow::PageDesktop, L"settings_desktop_bottom", true);
    shot(0, SettingsWindow::PageHide, L"settings_hide", false);
    shot(1, SettingsWindow::PageTabs, L"settings_tabs", false);
    shot(1, SettingsWindow::PageTabs, L"settings_tabs_bottom", true);
    {   // hints: an (i) after some options' names, explained when pointed at (a tooltip tool for each)
        HWND win = FindWindowW(L"DeskFrames.Settings", nullptr);
        int tools = 0;
        for (HWND w = FindWindowExW(nullptr, nullptr, TOOLTIPS_CLASSW, nullptr); w; w = FindWindowExW(nullptr, w, TOOLTIPS_CLASSW, nullptr))
            if (win && GetWindow(w, GW_OWNER) == win) tools += (int)SendMessageW(w, TTM_GETTOOLCOUNT, 0, 0);
        Check(tools >= 6, L"the settings pages have hints (the Tabs page: %d)", tools);
        const int pages = SettingsWindow::PageCount;
        Check(pages == 11 && SettingsWindow::PageTabs < SettingsWindow::PageFolder && SettingsWindow::PageDesktop > SettingsWindow::PageBehavior,
              L"the pages: the frame pages (with Tabs), then Behavior, Desktop, Quick-hide & Peek, Layouts, About");
    }
    shot(0, SettingsWindow::PageLayouts, L"settings_layouts", false);
    shot(3, SettingsWindow::PageFolder, L"settings_rules", true);
    shot(3, SettingsWindow::PageFolder, L"settings_rules_top", false);
    shot(3, SettingsWindow::PageIcons, L"settings_icons", true);
    shot(1, SettingsWindow::PageEffects, L"settings_effects", false);
    shot(1, SettingsWindow::PageEffects, L"settings_effects_bottom", true);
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
    // (A desktop item frame holding the Recycle Bin asks the desktop folder - SHBindToParent's parent here.)
    const bool own = shell::IsVirtualFolder(AttrsOf(bin.get())) && shell::IsVirtualFolder(AttrsOf(pc.get())) &&
                     !shell::IsVirtualFolder(AttrsOf(alpha.get()));
    Check(own, L"the Recycle Bin and This PC open in their own window; a folder on disk does not");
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
    std::wstring binTarget;
    const bool binOwn = iBin >= 0 && FrameTest::OpensAs(f, iBin, &binTarget) == FrameTest::OwnWindow &&
                        binTarget == shell::FoldKey(L"::{645FF040-5081-101B-9F08-00AA002F954E}");
    Check(binOwn, L"... it opens the Recycle Bin in a window of its own (target %s)", binTarget.c_str());
    const bool kinds = iZip >= 0 && iAlpha >= 0 && FrameTest::OpensAs(f, iZip) == FrameTest::Verb &&
                       FrameTest::OpensAs(f, iAlpha) == FrameTest::InFrame;
    Check(kinds, L"the .zip file gets its default verb, the folder shortcut the frame");
    POINT empty{};
    Check(FrameTest::FindPoint(f, -1, empty), L"the frame has empty space to double-click (at %ld,%ld)", empty.x, empty.y);
    const bool alphaIn = iAlpha >= 0 && FrameTest::NavigateInto(f, iAlpha) && FrameTest::Depth(f) == 1;
    Check(alphaIn, L"a shortcut to a folder still opens inside the frame");
    FrameTest::Back(f);
    A().RemoveFrame(f, false);
    Pump(300);
}

// A double-click on an empty spot of a frame opens the folder it shows (windows are not opened: the test hook
// reports what would open).
static void TestOpenOnDoubleClick(const std::wstring& data) {
    wprintf(L"\n== double-click an empty spot: the frame's folder opens in Explorer ==\n");
    std::vector<std::pair<std::wstring, size_t>> opened;
    shell::SetOpenFolderHookForTests([&](const std::wstring& folder, size_t selected) { opened.emplace_back(shell::FoldKey(folder), selected); });
    Frame* alpha = ById(1);
    Frame* inbox = ById(3);   // a desktop item frame that keeps its files on the desktop
    POINT pt{}, inboxPt{};
    const bool found = alpha && inbox && PumpUntil([&] { return FrameTest::Loaded(alpha) && FrameTest::Loaded(inbox); }, 5000) &&
                       FrameTest::FindPoint(alpha, -1, pt) && FrameTest::FindPoint(inbox, -1, inboxPt);
    Check(found, L"Alpha and Inbox have empty space (Alpha at %ld,%ld)", pt.x, pt.y);
    if (!found) { shell::SetOpenFolderHookForTests(nullptr); return; }
    const DWORD took = FrameTest::DoubleClick(alpha, pt);
    const bool one = opened.size() == 1 && opened[0].first == shell::FoldKey(data + L"\\Alpha") && opened[0].second == 0;
    Check(one, L"a double-click opens Alpha's folder, nothing selected (%zu opened, %lu ms)", opened.size(), took);
    opened.clear();
    FrameTest::DoubleClick(alpha, pt, MK_CONTROL);
    FrameTest::DoubleClick(alpha, pt, MK_SHIFT);
    Check(opened.empty(), L"not with Ctrl or Shift held (they add to the selection)");
    FrameTest::DoubleClick(inbox, inboxPt);
    Check(opened.empty(), L"not in a frame that keeps its files on the desktop (it would open the whole Desktop folder)");
    A().Global().openOnDoubleClick = false;
    FrameTest::DoubleClick(alpha, pt);
    A().Global().openOnDoubleClick = true;
    Check(opened.empty(), L"not with the option turned off");
    shell::SetOpenFolderHookForTests(nullptr);
}

static bool Exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

static void SetFileAge(const std::wstring& path, int days) {   // created and changed `days` ago
    HANDLE h = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    ULARGE_INTEGER t{};
    t.LowPart = now.dwLowDateTime;
    t.HighPart = now.dwHighDateTime;
    t.QuadPart -= (ULONGLONG)days * 864000000000ULL;
    const FILETIME ft{t.LowPart, t.HighPart};
    SetFileTime(h, &ft, &ft, &ft);
    CloseHandle(h);
}

// A frame's filters (patterns with exceptions, age, size, folders) and folder sizes in the Details view.
static void TestFilters(const std::wstring& data) {
    wprintf(L"\n== filters and folder sizes ==\n");
    Check(rules::Matches(L"*.pdf; !draft*", L"report.pdf", false) && !rules::Matches(L"*.pdf; !draft*", L"draft 2.pdf", false) &&
              !rules::Matches(L"!*.tmp", L"a.txt", false) && rules::Shows(L"!*.tmp", L"a.txt", false) && !rules::Shows(L"!*.tmp", L"a.tmp", false),
          L"patterns with exceptions: \"*.pdf; !draft*\"; exceptions alone take nothing as a rule, hide them as a filter");
    const std::wstring dir = data + L"\\Filtered";
    SHCreateDirectoryExW(nullptr, (dir + L"\\Sub\\Deeper").c_str(), nullptr);
    for (const wchar_t* n : {L"report.pdf", L"draft.pdf", L"notes.txt", L"old.txt"}) WriteText(dir + L"\\" + n, "x");
    WriteText(dir + L"\\big.bin", std::string(2 << 20, 'b'));
    WriteText(dir + L"\\Sub\\a.bin", std::string(3000, 'a'));
    WriteText(dir + L"\\Sub\\Deeper\\b.bin", std::string(5000, 'b'));
    SetFileAge(dir + L"\\old.txt", 400);
    Frame* f = A().CreateFrame(RECT{260, 700, 760, 990}, dir);
    const int id = f ? f->Id() : 0;
    auto shown = [&](size_t n) { return PumpUntil([&] { return FrameTest::Loaded(f) && FrameTest::ItemCount(f) == n; }, 4000); };
    Check(f && shown(6), L"6 items without filters");
    if (!f) return;
    A().UpdateFrames(id, [](FrameSettings& s) { s.showOnly = L"*.pdf; !draft*"; });
    const bool onlyPdf = shown(2) && FrameTest::IndexOfKey(f, L"report.pdf") >= 0 && FrameTest::IndexOfKey(f, L"Sub") >= 0;
    Check(onlyPdf, L"show only \"*.pdf; !draft*\": report.pdf - and the folder stays (%s)", FrameTest::Shown(f).c_str());
    A().UpdateFrames(id, [](FrameSettings& s) { s.showOnly.clear(); s.hidePatterns = L"[folders]; *.pdf"; });
    const bool hid = shown(3) && FrameTest::IndexOfKey(f, L"Sub") < 0;
    Check(hid, L"hide \"[folders]; *.pdf\" (%s)", FrameTest::Shown(f).c_str());
    A().UpdateFrames(id, [](FrameSettings& s) { s.hidePatterns.clear(); s.minSizeMB = 1; s.filesOnly = true; });
    const bool big = shown(1) && FrameTest::IndexOfKey(f, L"big.bin") == 0;
    Check(big, L"files of 1 MB or more, no folders (%s)", FrameTest::Shown(f).c_str());
    A().UpdateFrames(id, [](FrameSettings& s) { s.minSizeMB = 0; s.filesOnly = false; s.hideOlderDays = 30; });
    const bool recent = shown(5) && FrameTest::IndexOfKey(f, L"old.txt") < 0;
    Check(recent, L"not changed for 30 days: old.txt hidden (%s)", FrameTest::Shown(f).c_str());
    const std::wstring tip = f->TipText();
    Check(tip.find(L"Filters: items changed in the last 30 days") != std::wstring::npos, L"the tooltip says what the frame shows (\"%s\")", tip.c_str());
    A().UpdateFrames(id, [](FrameSettings& s) { s.hideOlderDays = 0; s.view = ViewMode::Details; s.folderSizes = true; });
    const bool sized = PumpUntil([&] {
        const int i = FrameTest::IndexOfKey(f, L"Sub");
        return i >= 0 && FrameTest::ItemSize(f, i) == 8000;
    }, 6000);
    bool partial = true;
    const uint64_t direct = foldersize::Measure(dir + L"\\Sub", partial);
    Check(sized && direct == 8000 && !partial, L"Details view: the folder's size is worked out in the background (8000 bytes, subfolders included)");
    A().RemoveFrame(f, false);
    Pump(300);
}

// Several folders in one frame (a Windows library of them), and the smart frames built on it.
static void TestSeveralFolders(const std::wstring& data) {
    wprintf(L"\n== several folders in one frame, smart frames ==\n");
    const std::wstring one = data + L"\\LibOne", two = data + L"\\LibTwo";
    SHCreateDirectoryExW(nullptr, (one + L"\\Sub").c_str(), nullptr);
    SHCreateDirectoryExW(nullptr, two.c_str(), nullptr);
    WriteText(one + L"\\one-a.txt", "1");
    WriteText(one + L"\\one-b.txt", "1");
    WriteText(two + L"\\two-a.txt", "2");
    Frame* f = A().CreateFrame(RECT{260, 700, 760, 990}, one);
    if (!f || !PumpUntil([&] { return FrameTest::Loaded(f) && FrameTest::ItemCount(f) == 3; }, 4000)) {
        Check(false, L"a frame showing one folder");
        return;
    }
    const int id = f->Id();
    A().AddFolderTo(f, two);
    A().AddFolderTo(f, two);   // (once is enough)
    const bool both = PumpUntil([&] { return FrameTest::Loaded(f) && FrameTest::ItemCount(f) == 4; }, 6000);
    const std::wstring lib = f->LibraryFile();
    Check(both && f->Settings().moreFolders.size() == 1 && Exists(lib), L"another folder added: the frame shows both (%s)", FrameTest::Shown(f).c_str());
    Check(f->DisplayTitle() == L"LibOne + LibTwo", L"its title: \"%s\"", f->DisplayTitle().c_str());
    const int ia = FrameTest::IndexOfKey(f, L"one-a.txt"), ib = FrameTest::IndexOfKey(f, L"two-a.txt");
    const bool paths = ia >= 0 && ib >= 0 && fileops::SamePath(FrameTest::ItemPath(f, ib), two + L"\\two-a.txt") &&
                       FrameTest::Source(f, ia) == 0 && FrameTest::Source(f, ib) == 1;
    Check(paths, L"each item knows its real path and folder: %s", ib >= 0 ? FrameTest::ItemPath(f, ib).c_str() : L"-");
    Check(FrameTest::Capture(f, g_work + L"\\several_folders.png"), L"several_folders.png");
    WriteText(two + L"\\two-new.txt", "2");   // (no notification sent by hand: the frame watches both folders)
    const bool live = PumpUntil([&] { return FrameTest::ItemCount(f) == 5; }, 8000);
    Check(live, L"a new file in the second folder shows up by itself (%s)", FrameTest::Shown(f).c_str());
    A().UpdateFrames(id, [](FrameSettings& s) { s.showOnly = L"two*"; });
    const bool filtered = PumpUntil([&] { return FrameTest::ItemCount(f) == 3; }, 4000);   // (Sub stays: folders do)
    Check(filtered, L"filters work across the folders (%s)", FrameTest::Shown(f).c_str());
    A().UpdateFrames(id, [](FrameSettings& s) { s.showOnly.clear(); s.moreFolders.clear(); });
    const bool single = PumpUntil([&] { return FrameTest::Loaded(f) && FrameTest::ItemCount(f) == 3; }, 4000);
    Check(single && f->DisplayTitle() == L"LibOne", L"the other folder removed: one folder again (%s)", FrameTest::Shown(f).c_str());
    A().UpdateFrames(id, [&](FrameSettings& s) { s.moreFolders = {two}; });
    PumpUntil([&] { return FrameTest::Loaded(f) && FrameTest::ItemCount(f) == 5; }, 6000);

    // Taking a folder out again - in Settings → Folder (Remove next to it) ...
    SettingsWindow::Show(id, SettingsWindow::PageFolder);
    Pump(500);
    HWND win = FindWindowW(L"DeskFrames.Settings", nullptr);
    HWND panel = win ? FindWindowExW(win, nullptr, L"DeskFrames.SettingsPage", nullptr) : nullptr;
    HWND remove = panel ? GetDlgItem(panel, 2110) : nullptr;   // (IdAlsoRemoveFirst: the first more folder)
    Check(win && remove && SaveWindowPng(win, g_work + L"\\settings_several_folders.png"),
          L"Settings → Folder lists the other folder with a Remove button (settings_several_folders.png)");
    if (remove) SendMessageW(panel, WM_COMMAND, MAKEWPARAM(2110, BN_CLICKED), reinterpret_cast<LPARAM>(remove));
    const bool removedThere = PumpUntil([&] { return f->Settings().moreFolders.empty() && FrameTest::Loaded(f) && FrameTest::ItemCount(f) == 3; }, 5000);
    Pump(300);   // (the page is built again without that row)
    const bool rowGone = panel && !GetDlgItem(panel, 2110);
    Check(removedThere && rowGone, L"... Remove: the frame shows its first folder only, the row is gone");
    SettingsWindow::Close();
    Pump(100);

    // ... or turned off for a while - frame menu → Folders in this frame: it stays in the list, and comes back.
    A().AddFolderTo(f, two);
    PumpUntil([&] { return FrameTest::Loaded(f) && FrameTest::ItemCount(f) == 5; }, 6000);
    FrameTest::MenuCommand(f, 0x7440 + 1);   // the second folder: off
    const bool secondOff = PumpUntil([&] { return f->Settings().moreFolders.size() == 1 && f->Settings().offFolders.size() == 1 &&
                                                  FrameTest::Loaded(f) && FrameTest::ItemCount(f) == 3; }, 5000);
    FrameTest::MenuCommand(f, 0x7440 + 1);   // ... on again
    const bool secondOn = PumpUntil([&] { return f->Settings().offFolders.empty() && FrameTest::Loaded(f) && FrameTest::ItemCount(f) == 5; }, 5000);
    FrameTest::MenuCommand(f, 0x7440 + 0);   // the first one off: the frame shows the second one only
    const bool firstOff = PumpUntil([&] {
        return FrameTest::Loaded(f) && FrameTest::IndexOfKey(f, L"two-a.txt") >= 0 && FrameTest::IndexOfKey(f, L"one-a.txt") < 0;
    }, 5000);
    const bool lastStays = !A().SetFolderShown(f, 1, false) && fileops::SamePath(f->Settings().folder, one);
    FrameTest::MenuCommand(f, 0x7440 + 0);
    const bool allOn = PumpUntil([&] { return f->Settings().offFolders.empty() && FrameTest::Loaded(f) && FrameTest::ItemCount(f) == 5; }, 5000);
    Check(secondOff && secondOn && firstOff && lastStays && allOn,
          L"frame menu → Folders in this frame: off (kept in the list) and on again; the last one stays on (%s)", FrameTest::Shown(f).c_str());
    A().RemoveFrame(f, false);
    Pump(300);
    Check(!Exists(lib), L"a removed frame's library file goes");

    // Smart frames: ready-made folder frames (they read the real folders - nothing in them changes).
    const RECT where{260, 700, 760, 990};
    Frame* w = A().NewSmartFrame(App::SmartAddedThisWeek, &where);
    const bool week = w && w->Settings().title == L"Added this week" && fileops::SamePath(w->Settings().folder, KnownFolderPath(FOLDERID_Downloads)) &&
                      w->Settings().moreFolders.size() == 1 && w->Settings().hideOlderDays == 7 && w->Settings().filesOnly &&
                      w->Settings().sort == SortKey::Date && w->Settings().sortDesc;
    Check(week, L"smart frame \"Added this week\": Downloads + Desktop, the last 7 days, files, newest first");
    if (w) A().RemoveFrame(w, false);
    Frame* l = A().NewSmartFrame(App::SmartLargeFiles, &where);
    const bool large = l && l->Settings().minSizeMB == 100 && l->Settings().sort == SortKey::Size && l->Settings().view == ViewMode::Details &&
                       l->Settings().moreFolders.size() >= 1;
    Check(large, L"smart frame \"Large files\": 100 MB or more, largest first, in %zu folders", l ? l->Settings().moreFolders.size() + 1 : 0);
    if (l) A().RemoveFrame(l, false);
    Pump(300);
}

// "Move to frame" in Explorer's menu: the handler in DeskFramesExplorer.dll, used here directly (nothing is registered
// for Explorer), with a stand-in desktop folder; the registration itself goes into a test key.
static ComPtr<IDataObject> FilesData(const std::vector<std::wstring>& paths) {
    std::vector<PidlPtr> pidls;
    std::vector<LPCITEMIDLIST> raw;
    for (const auto& p : paths) {
        pidls.push_back(shell::ParseName(p));
        if (!pidls.back()) return nullptr;
        raw.push_back(pidls.back().get());
    }
    ComPtr<IShellItemArray> items;
    ComPtr<IDataObject> data;
    if (FAILED(SHCreateShellItemArrayFromIDLists((UINT)raw.size(), raw.data(), &items)) ||
        FAILED(items->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&data))))
        return nullptr;
    return data;
}

static void TestMoveMenu() {
    wprintf(L"\n== Move to frame (the Explorer menu handler, used directly) ==\n");
    const std::wstring dll = explorer_addin::ExtractDll();
    const std::wstring testRoot = L"Software\\DeskFrames-test\\Classes";
    const bool reg = !dll.empty() && move_menu::Register(dll, testRoot) && fileops::SamePath(move_menu::RegisteredDll(testRoot), dll);
    move_menu::Unregister(L"C:\\Somewhere else", testRoot);
    const bool kept = !move_menu::RegisteredDll(testRoot).empty();
    move_menu::Unregister(fileops::ParentOf(dll), testRoot);
    const bool removed = move_menu::RegisteredDll(testRoot).empty();
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\DeskFrames-test");
    RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\DeskFrames-test");
    Check(reg && kept && removed, L"registration (in a test key): written; another copy's left alone; removed");

    const std::wstring fake = g_work + L"\\menu-desktop", elsewhere = g_work + L"\\menu-elsewhere";
    SHCreateDirectoryExW(nullptr, fake.c_str(), nullptr);
    SHCreateDirectoryExW(nullptr, elsewhere.c_str(), nullptr);
    WriteText(fake + L"\\DFTEST-m1.txt", "m");
    WriteText(fake + L"\\DFTEST-m2.txt", "m");
    WriteText(elsewhere + L"\\DFTEST-x.txt", "x");
    const DesktopStore store = A().Global().desktopStore;
    A().Global().desktopStore = DesktopStore::Folder;
    Frame* f = A().CreateFrame(RECT{300, 650, 760, 930}, L"", FrameKind::DesktopItems);
    A().Global().desktopStore = store;
    if (!f || !f->HasOwnFolder()) { Check(false, L"a desktop item frame to move into"); return; }
    const int id = f->Id();
    A().UpdateFrames(id, [](FrameSettings& s) { s.title = L"Menu target"; });
    if ((f = A().FindFrame(id)) != nullptr) f->RenameOwnFolder();
    A().SaveNow();   // (the handler reads the frames from the settings file)
    SetEnvironmentVariableW(movemenu::kEnvControllerClass, ControllerClassName().c_str());
    SetEnvironmentVariableW(movemenu::kEnvConfig, Config::FilePath().c_str());
    SetEnvironmentVariableW(movemenu::kEnvDesktop, fake.c_str());
    AppTest::SetMoveTestDesktop(fake);

    bool noMenu = false, menuOk = false, invoked = false;
    std::wstring menuText, items;
    HMODULE mod = LoadLibraryW(dll.c_str());
    using GetClassFn = HRESULT(STDAPICALLTYPE*)(REFCLSID, REFIID, void**);
    const auto getClass = mod ? reinterpret_cast<GetClassFn>(GetProcAddress(mod, "DllGetClassObject")) : nullptr;
    {
        ComPtr<IClassFactory> factory;
        ComPtr<IShellExtInit> init;
        ComPtr<IContextMenu> cm;
        if (getClass && SUCCEEDED(getClass(movemenu::kClsid, IID_PPV_ARGS(&factory))) &&
            SUCCEEDED(factory->CreateInstance(nullptr, IID_PPV_ARGS(&init))) && SUCCEEDED(init.As(&cm))) {
            if (auto other = FilesData({elsewhere + L"\\DFTEST-x.txt"})) {
                init->Initialize(nullptr, other.Get(), nullptr);
                HMENU m = CreatePopupMenu();
                const HRESULT hr = cm->QueryContextMenu(m, 0, 1, 0x7FFF, CMF_NORMAL);
                noMenu = SUCCEEDED(hr) && HRESULT_CODE(hr) == 0 && GetMenuItemCount(m) == 0;
                DestroyMenu(m);
            }
            if (auto desk = FilesData({fake + L"\\DFTEST-m1.txt", fake + L"\\DFTEST-m2.txt"})) {
                init->Initialize(nullptr, desk.Get(), nullptr);
                HMENU m = CreatePopupMenu();
                const HRESULT hr = cm->QueryContextMenu(m, 0, 1, 0x7FFF, CMF_NORMAL);
                wchar_t buf[128] = L"";
                GetMenuStringW(m, 0, buf, ARRAYSIZE(buf), MF_BYPOSITION);
                menuText = buf;
                int target = -1;
                if (HMENU sub = GetSubMenu(m, 0))
                    for (int i = 0; i < GetMenuItemCount(sub); ++i) {
                        GetMenuStringW(sub, i, buf, ARRAYSIZE(buf), MF_BYPOSITION);
                        items += (items.empty() ? L"" : L", ") + std::wstring(buf);
                        if (wcscmp(buf, L"Menu target") == 0) target = i;
                    }
                menuOk = SUCCEEDED(hr) && HRESULT_CODE(hr) >= 2 && menuText == L"Move to fra&me" && target >= 0;
                if (target >= 0) {
                    CMINVOKECOMMANDINFO ici{sizeof(ici)};
                    ici.lpVerb = MAKEINTRESOURCEA(target);
                    ici.nShow = SW_SHOWNORMAL;
                    invoked = SUCCEEDED(cm->InvokeCommand(&ici));
                }
                DestroyMenu(m);
            }
        }
    }
    const std::wstring folder = f ? f->Settings().folder : std::wstring();
    const bool moved = invoked && PumpUntil([&] {
        return Exists(folder + L"\\DFTEST-m1.txt") && Exists(folder + L"\\DFTEST-m2.txt") && !Exists(fake + L"\\DFTEST-m1.txt");
    }, 8000);
    for (const wchar_t* v : {movemenu::kEnvControllerClass, movemenu::kEnvConfig, movemenu::kEnvDesktop}) SetEnvironmentVariableW(v, nullptr);
    AppTest::SetMoveTestDesktop(L"");
    if (mod) FreeLibrary(mod);
    Check(noMenu, L"items that are not on the desktop: no menu");
    Check(menuOk, L"items on the desktop: \"%s\" with the frames: %s", menuText.c_str(), items.c_str());
    Check(moved, L"picking “Menu target” moves both files into that frame's folder (%s)", folder.c_str());
    if ((f = A().FindFrame(id)) != nullptr) A().RemoveFrame(f, false);   // (its folder stays: the test folder)
    Pump(300);
}

// Round 10: the title's options, the frame's note, grouping by folder and the frame panel (the gear).
static void TestTitleAndNote(const std::wstring& data) {
    wprintf(L"\n== title options and the frame's note ==\n");
    const std::wstring dir = data + L"\\TitleTest";
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    for (const wchar_t* n : {L"a.txt", L"b.txt", L"c.txt"}) WriteText(dir + L"\\" + n, "t");
    Frame* f = A().CreateFrame(RECT{260, 700, 760, 990}, dir);
    if (!f || !PumpUntil([&] { return FrameTest::Loaded(f) && FrameTest::ItemCount(f) == 3; }, 4000)) {
        Check(false, L"a frame for the title tests");
        return;
    }
    const int id = f->Id();
    const int normalH = FrameTest::TitleH(f);
    A().UpdateFrames(id, [](FrameSettings& s) { s.titleCount = true; });
    const std::wstring counted = f->TitleLine();
    A().UpdateFrames(id, [](FrameSettings& s) { s.titleUpper = true; });
    const std::wstring upper = f->TitleLine();
    Check(counted == L"TitleTest  ·  3" && upper == L"TITLETEST  ·  3", L"item count and UPPERCASE: \"%s\", \"%s\"", counted.c_str(),
          upper.c_str());
    A().UpdateFrames(id, [](FrameSettings& s) { s.titleIcon = L"-"; });
    const bool none = !f->TitleIcon();
    A().UpdateFrames(id, [](FrameSettings& s) { s.titleIcon = L"⭐"; });
    const ImagePtr star = f->TitleIcon();
    Check(none && star && star->w >= 14, L"title icon: none, then an emoji drawn in color (%dx%d)", star ? star->w : 0, star ? star->h : 0);
    A().UpdateFrames(id, [](FrameSettings& s) { s.titleBar = 0; });
    const int slim = FrameTest::TitleH(f);
    A().UpdateFrames(id, [](FrameSettings& s) { s.titleBar = 2; s.titleItalic = true; s.titleSpacing = 2; });
    const int tall = FrameTest::TitleH(f);
    Check(slim < normalH && tall > normalH, L"title bar height: slim %d < normal %d < tall %d px", slim, normalH, tall);

    // The frame's note: a button at the left of the title bar; its card shows the note (pointed at) or writes it (clicked).
    const int topBefore = FrameTest::ViewTop(f);
    const bool noButton = !FrameTest::NoteButtonHit(f);   // (no note, the mouse elsewhere: no button)
    A().UpdateFrames(id, [](FrameSettings& s) { s.note = L"Bills to pay\nby Friday"; });
    Pump(100);
    const bool button = FrameTest::NoteButtonHit(f);
    Check(noButton && button && !f->NoteShown() && FrameTest::ViewTop(f) == topBefore,
          L"with a note, its button is in the title bar (the items stay where they are)");
    FrameTest::HoverNoteButton(f);
    const bool hoverCard = PumpUntil([&] { return notecard::Shown(id); }, 1500);
    Pump(120);   // (painted)
    HWND card = notecard::Window(id);
    std::wstring shownText;
    if (HWND e = notecard::Edit(id)) {
        wchar_t buf[256] = {};
        GetWindowTextW(e, buf, ARRAYSIZE(buf));
        shownText = buf;
    }
    const bool reading = hoverCard && card && IsWindowVisible(card) && !notecard::Editing(id);
    Check(reading && shownText == L"Bills to pay\r\nby Friday", L"pointing at the button shows the note in its card, for reading");
    Check(card && SaveWindowPng(card, g_work + L"\\note_card.png"), L"note_card.png");
    FrameTest::SetHover(f, false);   // (the real mouse is somewhere else: the card goes again)
    const bool gone = PumpUntil([&] { return !notecard::Window(id); }, 3000);
    Check(gone, L"... and goes again when the mouse is elsewhere");
    FrameTest::ClickNoteButton(f);
    Pump(150);
    HWND edit = notecard::Edit(id);
    const bool editing = notecard::Editing(id) && edit;
    if (edit) {   // (typing sends EN_CHANGE; a several-line edit does not for text set by a program)
        SetWindowTextW(edit, L"Typed in the card\r\nwith C:\\path");
        SendMessageW(GetParent(edit), WM_COMMAND, MAKEWPARAM(1, EN_CHANGE), reinterpret_cast<LPARAM>(edit));
    }
    const bool saved = PumpUntil([&] { return f->Settings().note == L"Typed in the card\nwith C:\\path"; }, 2000);
    Check(editing && saved, L"a click on the button: the card takes the keyboard, and what is typed is saved as you type");
    notecard::Click(id, notecard::PartColorFirst + 3);
    notecard::Click(id, notecard::PartPin);
    Pump(100);
    const int noteH = FrameTest::NoteH(f), topPinned = FrameTest::ViewTop(f);
    Check(f->Settings().noteColor == 3 && f->Settings().notePinned && f->NoteShown() && noteH > 0 && topPinned == topBefore + noteH,
          L"the card's color and pin: pinned, the note is also under the title bar (%d px; the items %d px lower)", noteH, topPinned - topBefore);
    if (HWND c2 = notecard::Window(id)) SaveWindowPng(c2, g_work + L"\\note_card_writing.png");
    Check(FrameTest::Capture(f, g_work + L"\\title_note.png"), L"title_note.png");
    if (edit) SendMessageW(edit, WM_KEYDOWN, VK_ESCAPE, 0);
    const bool closed = PumpUntil([&] { return !notecard::Window(id); }, 1500);
    Check(closed && f->Settings().note == L"Typed in the card\nwith C:\\path", L"Esc closes the card; the note stays");
    FrameTest::MenuCommand(f, 0x7461);   // the frame menu: Edit the frame's note… (IdFrameNote)
    Pump(100);
    const bool fromMenu = notecard::Editing(id);
    notecard::Click(id, notecard::PartDelete);
    Pump(100);
    const bool deleted = f->Settings().note.empty();
    notecard::Hide(id, false);
    Pump(100);
    Check(fromMenu && deleted && !f->NoteShown() && !FrameTest::NoteButtonHit(f) && FrameTest::ViewTop(f) == topBefore,
          L"from the frame menu; Delete empties it: no note, no strip, no button");
    A().UpdateFrames(id, [](FrameSettings& s) { s.note = L"Kept\\one"; s.noteColor = 5; s.notePinned = true; });
    A().SaveNow();
    Config saved2;
    bool round = saved2.LoadFrom(Config::FilePath());
    const FrameSettings* fs = nullptr;
    for (const auto& x : saved2.frames)
        if (x.id == id) fs = &x;
    round = round && fs && fs->note == L"Kept\\one" && fs->noteColor == 5 && fs->notePinned && fs->titleCount && fs->titleUpper &&
            fs->titleIcon == L"⭐" && fs->titleBar == 2 && fs->titleItalic && fs->titleSpacing == 2 && saved2.global.notesKey == L"Ctrl+Alt+Shift+F9";
    Check(round, L"kept in the settings: Note=, NoteColor, NotePinned, TitleCount, TitleUpper, TitleIcon, TitleBar, TitleItalic, TitleSpacing, NotesHotkey");
    // The notes shortcut: the notes of all frames, over the windows; pressed again, they go.
    A().UpdateFrames(id, [](FrameSettings& s) { s.note = L"Shortcut note"; s.notePinned = false; });
    Check(!A().HotkeyTaken(App::HotkeyNotes), L"notes shortcut from the config (Ctrl+Alt+Shift+F9) registered");
    SendMessageW(AppTest::Ctrl(), WM_HOTKEY, 0x4446 + App::HotkeyNotes, 0);
    Pump(200);
    const bool all = notecard::Shown(id) && notecard::AnySticky();
    const bool peeked = A().Peeking();
    SendMessageW(AppTest::Ctrl(), WM_HOTKEY, 0x4446 + App::HotkeyNotes, 0);
    Pump(200);
    Check(all && !notecard::Window(id) && !A().Peeking(), L"the notes shortcut shows every frame's note (over the windows: %s), and again hides them",
          peeked ? L"yes" : L"no - another program kept the foreground");
    A().UpdateFrames(id, [](FrameSettings& s) { s.note.clear(); });

    // The gear: this frame's panel.
    const bool clicked = FrameTest::ClickGear(f);
    Pump(400);
    const bool shown = SettingsWindow::PanelShown(id) && FindWindowW(L"DeskFrames.SettingsPopup", nullptr);
    FrameTest::ClickGear(f);   // (again: it closes)
    Pump(200);
    Check(clicked && shown && !SettingsWindow::PanelShown(id), L"the title bar's gear opens the frame panel, a second click closes it");
    A().RemoveFrame(f, false);
    Pump(300);
}

static void TestGroupsAndPanel(const std::wstring& data) {
    wprintf(L"\n== several folders: grouped by folder; the frame panel ==\n");
    const std::wstring one = data + L"\\GroupOne", two = data + L"\\GroupTwo";
    SHCreateDirectoryExW(nullptr, (one + L"\\Sub").c_str(), nullptr);
    SHCreateDirectoryExW(nullptr, two.c_str(), nullptr);
    for (const wchar_t* n : {L"a1.txt", L"a2.txt", L"a3.txt", L"a4.txt"}) WriteText(one + L"\\" + n, "1");
    for (const wchar_t* n : {L"b1.txt", L"b2.txt"}) WriteText(two + L"\\" + n, "2");
    Frame* f = A().CreateFrame(RECT{260, 600, 700, 990}, one);
    if (!f || !PumpUntil([&] { return FrameTest::Loaded(f) && FrameTest::ItemCount(f) == 5; }, 4000)) {
        Check(false, L"a frame for grouping");
        return;
    }
    const int id = f->Id();
    A().AddFolderTo(f, two);
    PumpUntil([&] { return FrameTest::Loaded(f) && FrameTest::ItemCount(f) == 7; }, 6000);
    A().UpdateFrames(id, [](FrameSettings& s) { s.groupByFolder = true; s.sort = SortKey::Name; s.foldersFirst = true; });
    Pump(200);
    bool ordered = FrameTest::Groups(f) == 2;
    for (int i = 0; i < 7 && ordered; ++i) ordered = FrameTest::SourceAt(f, i) == (i < 5 ? 0 : 1);
    const RECT g2 = ordered ? FrameTest::GroupRect(f, 1) : RECT{};
    const bool below = ordered && g2.top >= FrameTest::ItemRect(f, 4).bottom && FrameTest::ItemRect(f, 5).top >= g2.bottom;
    Check(ordered && below, L"grouped by folder: 2 groups, each folder's items under its heading (%s)", FrameTest::Shown(f).c_str());
    const RECT r6 = FrameTest::ItemRect(f, 6);
    const int hit = FrameTest::ItemAtContent(f, POINT{(r6.left + r6.right) / 2, (r6.top + r6.bottom) / 2});
    FrameTest::SetFocusItem(f, 4);   // the last item of the first group ...
    FrameTest::Key(f, VK_DOWN);       // ... down: into the second group
    const int down = FrameTest::Focus(f);
    Check(hit == 6 && down >= 5 && FrameTest::SourceAt(f, down) == 1, L"clicks and arrow keys find the items across the headings (%d, %d)", hit, down);
    Check(FrameTest::Capture(f, g_work + L"\\grouped.png"), L"grouped.png");

    // The frame panel (the gear): its folders, its layout and sort, and the way to its settings.
    const RECT wr = f->WindowRect();
    SettingsWindow::ShowPanel(id, POINT{wr.right - 40, wr.top + 30});
    Pump(500);
    HWND win = FindWindowW(L"DeskFrames.SettingsPopup", nullptr);
    HWND panel = win ? FindWindowExW(win, nullptr, L"DeskFrames.SettingsPage", nullptr) : nullptr;
    auto ctl = [&](int cid) { return panel ? GetDlgItem(panel, cid) : nullptr; };
    auto set = [&](int cid, int value) {   // a control changed by the user
        HWND c = ctl(cid);
        if (!c) return false;
        ui::SetValue(c, value);
        SendMessageW(panel, WM_COMMAND, MAKEWPARAM(cid, ui::CN_CHANGED), reinterpret_cast<LPARAM>(c));
        return true;
    };
    // (2400.. folders on / off, 2441 Remove, 2307 group by folder, 1300 layout, 1309 sort, 2314 Title and look…, 2310 All settings…)
    const bool built = win && ctl(2400) && ctl(2401) && ctl(2441) && ctl(2307) && ctl(1300) && ctl(1309) && ctl(2314) && ctl(2310);
    const bool noTitle = !ctl(2300) && !ctl(1202) && !ctl(2308);   // (the title options and the note are elsewhere now)
    Check(built && noTitle && SaveWindowPng(win, g_work + L"\\frame_panel.png"),
          L"the frame panel: both folders, grouping, layout and sort, buttons to the settings - no title options (frame_panel.png)");
    RECT pr{};
    if (win) GetWindowRect(win, &pr);
    Check(win && pr.right <= wr.right && pr.right >= wr.right - 120 && pr.top >= wr.top && RcH(pr) < 600,
          L"... at the gear, its right edge at the frame's, small (%d x %d)", RcW(pr), RcH(pr));
    set(2401, 0);   // the second folder: off
    const bool off = PumpUntil([&] { return FrameTest::Loaded(f) && FrameTest::ItemCount(f) == 5 && f->Settings().offFolders.size() == 1; }, 5000);
    set(2400, 0);   // the first one too: refused (the toggle goes back on)
    Pump(200);
    const bool refused = ctl(2400) && ui::GetValue(ctl(2400)) == 1 && f->Settings().offFolders.size() == 1;
    set(2401, 1);
    const bool on = PumpUntil([&] { return FrameTest::Loaded(f) && FrameTest::ItemCount(f) == 7 && f->Settings().offFolders.empty(); }, 5000);
    if (HWND cb = ctl(1300)) {
        SendMessageW(cb, CB_SETCURSEL, (WPARAM)ViewMode::List, 0);
        SendMessageW(panel, WM_COMMAND, MAKEWPARAM(1300, CBN_SELCHANGE), reinterpret_cast<LPARAM>(cb));
    }
    Pump(200);
    const bool list = f->Settings().view == ViewMode::List;
    Check(off && refused && on && list, L"in the panel: a folder off and on (the last one stays on), the layout (%d %d %d %d)", off, refused, on, list);
    if (HWND b = ctl(2314)) SendMessageW(panel, WM_COMMAND, MAKEWPARAM(2314, BN_CLICKED), reinterpret_cast<LPARAM>(b));
    Pump(500);
    HWND sw = FindWindowW(L"DeskFrames.Settings", nullptr);
    HWND sp = sw ? FindWindowExW(sw, nullptr, L"DeskFrames.SettingsPage", nullptr) : nullptr;
    const bool titlePage = !FindWindowW(L"DeskFrames.SettingsPopup", nullptr) && sp && GetDlgItem(sp, 1400) && GetDlgItem(sp, 2300) &&
                           GetDlgItem(sp, 2301) && IsWindowEnabled(GetDlgItem(sp, 1400));
    if (sw) SaveWindowPng(sw, g_work + L"\\settings_title.png");
    SettingsWindow::Close();
    Pump(200);
    Check(titlePage, L"\"Title and look…\": the settings window, on the Title bar page - the title's text, icon and count first (settings_title.png)");
    A().UpdateFrames(id, [](FrameSettings& s) { s.view = ViewMode::Medium; });
    A().UpdateFrames(id, [](FrameSettings& s) { s.groupByFolder = false; });
    Pump(100);
    Check(FrameTest::Groups(f) == 0, L"Group by folder off: no headings");
    A().RemoveFrame(f, false);
    Pump(300);
}

static uint32_t PixelAt(const Image& im, int x, int y) {
    return (x >= 0 && y >= 0 && x < im.w && y < im.h) ? im.px[(size_t)y * im.w + x] : 0;
}
static int Ch(uint32_t px, int shift) { return (int)((px >> shift) & 255); }   // 16 red, 8 green, 0 blue (premultiplied)

// ---- round 12: the Recycle Bin's icon, the new frame's "…", the menu of a drawn frame ---------------------------
static std::wstring MenuText(HMENU m, int pos) {
    wchar_t buf[256] = {};
    GetMenuStringW(m, (UINT)pos, buf, 256, MF_BYPOSITION);
    return buf;
}

static std::wstring MenuTexts(HMENU m) {   // "a | b | Sub > (x | y)"
    std::wstring s;
    for (int i = 0, n = GetMenuItemCount(m); i < n; ++i) {
        const std::wstring t = MenuText(m, i);
        if (t.empty()) continue;   // (separators)
        s += (s.empty() ? L"" : L" | ") + t;
        if (HMENU sub = GetSubMenu(m, i)) s += L" > (" + MenuTexts(sub) + L")";
    }
    return s;
}

static UINT MenuIdOf(HMENU m, const std::wstring& text) {   // (also in its submenus; 0 = none)
    for (int i = 0, n = GetMenuItemCount(m); i < n; ++i) {
        if (HMENU sub = GetSubMenu(m, i)) {
            if (const UINT id = MenuIdOf(sub, text)) return id;
            continue;
        }
        if (MenuText(m, i) == text) return GetMenuItemID(m, i);
    }
    return 0;
}

static void TestRecycleBin(const std::wstring& data) {
    wprintf(L"\n== the Recycle Bin's icon ==\n");
    PidlPtr bin;
    {
        PIDLIST_ABSOLUTE p = nullptr;
        if (SUCCEEDED(SHGetKnownFolderIDList(FOLDERID_RecycleBinFolder, 0, nullptr, &p))) bin.reset(p);
    }
    const std::wstring dir = data + L"\\BinTest";
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    WriteText(dir + L"\\Readme.txt", "test\r\n");
    const std::wstring link = bin ? fileops::CreateLink(bin.get(), dir, L"Recycle Bin") : std::wstring();   // (as DeskFrames makes them)
    const std::wstring fileLink = dir + L"\\Readme - Shortcut.lnk";
    {
        ComPtr<IShellLinkW> sl;
        ComPtr<IPersistFile> pf;
        if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&sl))) &&
            SUCCEEDED(sl->SetPath((dir + L"\\Readme.txt").c_str())) && SUCCEEDED(sl.As(&pf)))
            pf->Save(fileLink.c_str(), TRUE);
    }
    Check(bin && shell::IsRecycleBin(bin.get()) && shell::ShowsRecycleBin(bin.get()), L"the Recycle Bin is recognized");
    const bool viaLink = !link.empty() && shell::ShowsRecycleBin(shell::ParseName(dir + L"\\" + link).get());
    Check(viaLink, L"... and a shortcut to it (\"%s\")", link.c_str());
    const bool notFiles = !shell::ShowsRecycleBin(shell::ParseName(dir + L"\\Readme.txt").get()) &&
                          !shell::ShowsRecycleBin(shell::ParseName(fileLink).get());
    Check(notFiles, L"a file and a shortcut to a file are not the bin");
    Check(AppTest::BinWatched(), L"the bin's icon value is watched (now \"%s\")", AppTest::BinIconValue().c_str());

    Frame* f = A().CreateFrame(RECT{340, 260, 760, 560}, dir);
    if (!f) { Check(false, L"a frame for the bin test"); return; }
    PumpUntil([&] { return FrameTest::Loaded(f) && FrameTest::ItemCount(f) == 3; }, 5000);
    const int ib = FrameTest::IndexOfKey(f, link), it = FrameTest::IndexOfKey(f, L"Readme.txt");
    PumpUntil([&] { FrameTest::Render(f); return FrameTest::IconReady(f, ib) && FrameTest::IconReady(f, it); }, 5000);
    Check(FrameTest::BinIcon(f, ib) && !FrameTest::BinIcon(f, it) && !FrameTest::BinIcon(f, FrameTest::IndexOfKey(f, L"Readme - Shortcut.lnk")),
          L"the frame knows which icon shows the bin");
    const ImagePtr before = FrameTest::Icon(f, ib), txtBefore = FrameTest::Icon(f, it);
    // the bin went empty or full (what the watch reports): the icons that show it are loaded again - only those
    AppTest::SetBinIconValue(L"(test)");
    PostMessageW(AppTest::Ctrl(), WM_DF_BINCHANGED, 0, 0);
    const bool again = PumpUntil([&] { FrameTest::Render(f); return FrameTest::IconReady(f, ib) && FrameTest::Icon(f, ib) != before; }, 5000);
    Check(again && FrameTest::Icon(f, ib) && FrameTest::Icon(f, it) == txtBefore,
          L"the bin's icon changing loads the icon that shows it again, and only that one");
    Check(AppTest::BinIconValue() != L"(test)", L"... and the watch has the value again");
    FrameTest::Capture(f, g_work + L"\\bin_frame.png");
    A().RemoveFrame(f, false);
    Pump(150);
}

static void TestNewFrameChoices() {
    wprintf(L"\n== a new frame's choices: \"...\" (smart frames) ==\n");
    Frame* f = A().CreateFrame(RECT{340, 260, 920, 600}, std::wstring());
    if (!f) { Check(false, L"a new frame"); return; }
    Pump(150);
    const auto texts = FrameTest::ActionTexts(f);
    const bool more = texts.size() >= 2 && texts[texts.size() - 2] == L"…" && texts.back() == L"Cancel";
    Check(f->NeedsFolder() && more, L"a new frame offers \"…\" before Cancel (%zu choices)", texts.size());
    FrameTest::Capture(f, g_work + L"\\new_frame_choices.png");
    std::wstring seen;
    AppTest::SetMenuAnswer([&](HMENU m) {
        seen = MenuTexts(m);
        return MenuIdOf(m, L"Recent downloads");
    });
    FrameTest::More(f);
    AppTest::SetMenuAnswer(nullptr);
    Check(seen.find(L"Added this week") != std::wstring::npos && seen.find(L"Screenshots") != std::wstring::npos,
          L"\"…\" lists the smart frames (%s)", seen.c_str());
    const FrameSettings& s = f->Settings();
    const bool smart = !f->NeedsFolder() && s.title == L"Recent downloads" && s.hideOlderDays == 14 && s.sort == SortKey::Date &&
                       s.sortDesc && fileops::SamePath(s.folder, KnownFolderPath(FOLDERID_Downloads));
    Check(smart, L"... and the new frame became the one picked, in its place");
    A().RemoveFrame(f, false);
    Pump(150);
}

static void TestDrawMenu() {
    wprintf(L"\n== drawing a frame on the desktop: the menu (option) ==\n");
    // (answered by the test - with "Desktop icons" only: icons of the real desktop never go into a test frame)
    const POINT a{1380, 880}, b{1690, 1140};
    const size_t before = A().Frames().size();
    A().Global().drawMenu = true;
    std::wstring seen;
    bool asked = false;
    AppTest::SetMenuAnswer([&](HMENU m) {
        asked = true;
        seen = MenuTexts(m);
        return MenuIdOf(m, L"Desktop icons");
    });
    AppTest::DeskDrag(a, b);
    PumpUntil([&] { return asked; }, 4000);
    Pump(200);
    AppTest::SetMenuAnswer(nullptr);
    A().Global().drawMenu = false;
    Check(asked && seen.rfind(L"Desktop icons", 0) == 0 && seen.find(L"Documents") != std::wstring::npos &&
              seen.find(L"Smart frame > (Added this week") != std::wstring::npos,
          L"letting go shows a menu of the kinds of frame (%s)", seen.c_str());
    Frame* nf = A().Frames().size() > before ? A().Frames().back().get() : nullptr;
    const RECT r = nf ? nf->Settings().rect : RECT{};
    Check(nf && nf->IsDesktopFrame() && !nf->NeedsFolder() && r.left == a.x && r.top == a.y && r.right == b.x && r.bottom == b.y,
          L"the frame is made where it was drawn, of the kind picked (desktop icons)");
    if (nf) {
        FrameTest::EndTitleRename(nf);
        A().RemoveFrame(nf, false);
        Pump(150);
    }
    // cancelled: nothing is made
    AppTest::SetMenuAnswer([](HMENU) { return 0u; });
    A().Global().drawMenu = true;
    AppTest::DeskDrag(a, b);
    Pump(600);
    AppTest::SetMenuAnswer(nullptr);
    A().Global().drawMenu = false;
    Check(A().Frames().size() == before, L"the menu closed without a choice: no frame");
    // off (the default): the new frame asks with its buttons, as before
    AppTest::DeskDrag(a, b);
    Pump(200);
    Frame* plain = A().Frames().size() > before ? A().Frames().back().get() : nullptr;
    Check(plain && plain->NeedsFolder(), L"without the option, the drawn frame asks with its buttons");
    if (plain) {
        A().RemoveFrame(plain, false);
        Pump(150);
    }
    // the option is kept
    A().Global().drawMenu = true;
    AppTest::SaveNow();
    Config c;
    c.Load();
    A().Global().drawMenu = false;
    AppTest::SaveNow();
    Check(c.global.drawMenu, L"DrawMenu=1 is saved and read back");
}

static void TestEffects(const std::wstring& data) {
    wprintf(L"\n== effects ==\n");
    GlobalSettings& g = A().Global();
    g.animFade = true;
    g.animRoll = true;
    g.animSpeed = 0;   // (fast)
    const std::wstring dir = data + L"\\EffectsTest";
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    for (const wchar_t* n : {L"one.txt", L"two.txt", L"three.txt"}) WriteText(dir + L"\\" + n, "e");
    Frame* f = A().CreateFrame(RECT{300, 640, 720, 940}, dir);
    const int a0 = f ? FrameTest::Alpha(f) : -1;
    const bool loaded = f && PumpUntil([&] { return FrameTest::Loaded(f) && FrameTest::ItemCount(f) == 3; }, 4000);
    const bool full = f && PumpUntil([&] { return FrameTest::Alpha(f) == 255; }, 1500);
    Check(f && loaded && a0 < 255 && full, L"a new frame fades in (alpha %d at first, then 255)", a0);
    if (!f || !loaded) {
        g.animFade = g.animRoll = false;
        return;
    }
    const int id = f->Id();
    A().UpdateFrames(id, [](FrameSettings& s) { s.opacity = 100; s.blur = true; s.color = RGB(20, 40, 80); s.border = false; });
    Pump(100);
    const bool blurFull = FrameTest::BlurOn(f);
    A().SetQuickHidden(true);
    Pump(40);
    const bool stillThere = Visible(f), blurOff = !FrameTest::BlurOn(f);
    const bool hidden = PumpUntil([&] { return !Visible(f); }, 1500);
    A().SetQuickHidden(false);
    const bool backVisible = Visible(f);
    const int aBack = FrameTest::Alpha(f);
    const bool backFull = PumpUntil([&] { return FrameTest::Alpha(f) == 255 && FrameTest::BlurOn(f); }, 1500);
    Check(blurFull && stillThere && blurOff && hidden && backVisible && aBack < 255 && backFull,
          L"quick-hide: fades out, then hidden; back: fades in - Windows' blur only while it is fully there (%d %d %d %d %d %d %d)", blurFull,
          stillThere, blurOff, hidden, backVisible, aBack, backFull);
    A().UpdateFrames(id, [](FrameSettings& s) { s.blur = false; });

    // Rolling up and open slides.
    const int fullH = RcH(f->WindowRect());
    FrameTest::ToggleCollapse(f);
    Pump(40);
    const int midH = RcH(f->WindowRect());
    const bool rolling = FrameTest::Rolling(f);
    const bool up = PumpUntil([&] { return !FrameTest::Rolling(f) && RcH(f->WindowRect()) == FrameTest::TitleH(f); }, 1500);
    FrameTest::ToggleCollapse(f);
    const bool down = PumpUntil([&] { return !FrameTest::Rolling(f) && RcH(f->WindowRect()) == fullH; }, 1500);
    Check(rolling && midH < fullH && midH > FrameTest::TitleH(f) && up && down, L"rolling up and open slides (%d px on the way from %d to %d, and back)",
          midH, fullH, FrameTest::TitleH(f));

    // Fade while not used.
    FrameTest::SetHover(f, false);
    A().UpdateFrames(id, [](FrameSettings& s) { s.idleFade = true; s.idleOpacity = 30; });
    const bool faded = PumpUntil([&] { return FrameTest::Alpha(f) <= 80; }, 4000);
    const int fadedA = FrameTest::Alpha(f);
    SendMessageW(f->Hwnd(), WM_MOUSEMOVE, 0, MAKELPARAM(40, 80));   // the mouse comes
    const bool woke = PumpUntil([&] { return FrameTest::Alpha(f) == 255; }, 1000);
    Check(faded && woke, L"fade while not used: down to %d (30%%) with the mouse away, back to full when it comes", fadedA);
    A().UpdateFrames(id, [](FrameSettings& s) { s.idleFade = false; });
    PumpUntil([&] { return FrameTest::Alpha(f) == 255; }, 1000);

    // Hover glow.
    A().UpdateFrames(id, [](FrameSettings& s) { s.glow = true; s.glowAuto = false; s.glowColor = RGB(255, 0, 0); });
    const Image before = FrameTest::Pixels(f);
    FrameTest::SetHover(f, true);
    const bool lit = PumpUntil([&] { return FrameTest::Glow(f) >= 0.999f; }, 1000);
    const Image lighted = FrameTest::Pixels(f);
    const uint32_t e0 = PixelAt(before, 0, before.h / 2), e1 = PixelAt(lighted, 0, lighted.h / 2);
    Check(lit && Ch(e1, 16) > Ch(e1, 8) + 80 && Ch(e1, 16) > Ch(e0, 16) + 80, L"hover glow: the edge lights up in the glow color (red %d -> %d)",
          Ch(e0, 16), Ch(e1, 16));
    Check(FrameTest::Capture(f, g_work + L"\\effects_glow.png"), L"effects_glow.png");
    FrameTest::SetHover(f, false);
    const bool dark = PumpUntil([&] { return FrameTest::Glow(f) <= 0.001f; }, 1000);
    A().UpdateFrames(id, [](FrameSettings& s) { s.glow = false; });
    Check(dark, L"... and goes out when the mouse leaves");

    // Glass shine: lighter at the top, a fine grain.
    const Image plain = FrameTest::Pixels(f);
    A().UpdateFrames(id, [](FrameSettings& s) { s.glass = true; });
    const Image glass = FrameTest::Pixels(f);
    const int gx = plain.w - 30, gyTop = FrameTest::TitleH(f) + 4, gyLow = plain.h - 10;
    auto lum = [](uint32_t px) { return Ch(px, 16) + Ch(px, 8) + Ch(px, 0); };
    const bool shine = lum(PixelAt(glass, gx, gyTop)) > lum(PixelAt(plain, gx, gyTop)) + 20;
    int grain = 0, flat = 0;
    for (int i = 0; i < 60; ++i) {
        grain += PixelAt(glass, plain.w - 80 + i, gyLow) != PixelAt(glass, plain.w - 79 + i, gyLow);
        flat += PixelAt(plain, plain.w - 80 + i, gyLow) != PixelAt(plain, plain.w - 79 + i, gyLow);
    }
    Check(shine && grain > 20 && flat == 0, L"glass shine: lighter at the top, a fine grain (%d of 60 neighbours differ, %d without it)", grain, flat);
    Check(FrameTest::Capture(f, g_work + L"\\effects_glass.png"), L"effects_glass.png");
    A().UpdateFrames(id, [](FrameSettings& s) { s.glass = false; });

    // Gradient and picture backgrounds.
    A().UpdateFrames(id, [](FrameSettings& s) {
        s.background = FrameBackground::Gradient;
        s.color = RGB(0, 0, 255);
        s.color2Auto = false;
        s.color2 = RGB(255, 0, 0);
    });
    const Image grad = FrameTest::Pixels(f);
    const uint32_t gt = PixelAt(grad, grad.w - 30, FrameTest::TitleH(f) + 3), gb = PixelAt(grad, grad.w - 30, grad.h - 4);
    Check(Ch(gt, 0) > Ch(gt, 16) + 100 && Ch(gb, 16) > Ch(gb, 0) + 100, L"gradient: the frame color at the top, the second color at the bottom");
    Check(FrameTest::Capture(f, g_work + L"\\effects_gradient.png"), L"effects_gradient.png");
    Image pic;   // green on the left, red on the right
    pic.w = 64;
    pic.h = 48;
    pic.px.resize((size_t)pic.w * pic.h);
    for (int y = 0; y < pic.h; ++y)
        for (int x = 0; x < pic.w; ++x) pic.px[(size_t)y * pic.w + x] = x < pic.w / 2 ? 0xFF00C000u : 0xFFC00000u;
    const std::wstring picFile = g_work + L"\\picture.png";
    const bool picSaved = SaveImagePng(pic, picFile);
    A().UpdateFrames(id, [&](FrameSettings& s) { s.background = FrameBackground::Picture; s.picture = picFile; });
    const Image withPic = FrameTest::Pixels(f);
    const uint32_t pl = PixelAt(withPic, 20, withPic.h - 20), pr = PixelAt(withPic, withPic.w - 20, withPic.h - 20);
    Check(picSaved && Ch(pl, 8) > Ch(pl, 16) + 60 && Ch(pr, 16) > Ch(pr, 8) + 60, L"picture background: the picture fills the frame (cut to fit)");
    Check(FrameTest::Capture(f, g_work + L"\\effects_picture.png"), L"effects_picture.png");
    A().UpdateFrames(id, [](FrameSettings& s) { s.picture = L"C:\\no such picture.png"; });
    const Image missing = FrameTest::Pixels(f);
    const uint32_t pm = PixelAt(missing, missing.w - 30, missing.h - 20);
    Check(Ch(pm, 0) > Ch(pm, 8) + 100, L"a picture that cannot be read: the frame color instead");

    // Icon tint.
    A().UpdateFrames(id, [](FrameSettings& s) {
        s.background = FrameBackground::Color;
        s.tint = true;
        s.tintColor = RGB(255, 40, 40);
        s.tintStrength = 100;
    });
    const bool tinted = PumpUntil([&] {
        FrameTest::Pixels(f);   // (draws the icons: their tinted copies are made)
        return FrameTest::Tinted(f, 0) != nullptr;
    }, 4000);
    double dOrig = 0, dTint = 0;
    int n = 0;
    if (tinted) {
        const ImagePtr t = FrameTest::Tinted(f, 0), o = FrameTest::Icon(f, 0);
        for (size_t i = 0; o && t && i < t->px.size() && i < o->px.size(); ++i) {
            if ((t->px[i] >> 24) < 128) continue;
            dTint += Ch(t->px[i], 16) - Ch(t->px[i], 8);
            dOrig += Ch(o->px[i], 16) - Ch(o->px[i], 8);
            ++n;
        }
    }
    Check(tinted && n > 0 && dTint / n > dOrig / std::max(1, n) + 30, L"icon tint: the icons in the tint color (red - green: %.0f before, %.0f after)",
          n ? dOrig / n : 0.0, n ? dTint / n : 0.0);
    Check(FrameTest::Capture(f, g_work + L"\\effects_tint.png"), L"effects_tint.png");

    // Kept in the settings.
    A().UpdateFrames(id, [&](FrameSettings& s) {
        s.idleFade = true;
        s.idleOpacity = 45;
        s.glow = true;
        s.glowAuto = false;
        s.glowColor = RGB(1, 2, 3);
        s.glass = true;
        s.background = FrameBackground::Gradient;
        s.color2 = RGB(4, 5, 6);
        s.picture = picFile;
        s.tintColor = RGB(7, 8, 9);
        s.tintStrength = 60;
    });
    g.animSpeed = 2;
    g.noteHover = false;
    A().SaveNow();
    Config saved;
    bool round = saved.LoadFrom(Config::FilePath());
    const FrameSettings* fs = nullptr;
    for (const auto& x : saved.frames)
        if (x.id == id) fs = &x;
    round = round && fs && fs->idleFade && fs->idleOpacity == 45 && fs->glow && !fs->glowAuto && fs->glowColor == RGB(1, 2, 3) && fs->glass &&
            fs->background == FrameBackground::Gradient && !fs->color2Auto && fs->color2 == RGB(4, 5, 6) && fs->picture == picFile && fs->tint &&
            fs->tintColor == RGB(7, 8, 9) && fs->tintStrength == 60 && saved.global.animFade && saved.global.animRoll &&
            saved.global.animSpeed == 2 && !saved.global.noteHover;
    Check(round, L"kept in the settings: FadeWhenIdle, IdleOpacity, Glow, GlowColor, Glass, Background, GradientColor, Picture, IconTint, TintColor, "
                 L"TintStrength, AnimateFade, AnimateRoll, AnimationSpeed, NoteOnHover");
    g.animSpeed = 0;
    g.noteHover = true;
    A().UpdateFrames(id, [](FrameSettings& s) { s.idleFade = false; s.glow = false; s.glass = false; s.background = FrameBackground::Color; s.tint = false; });

    // Tabs: the tab shown before fades out above the new one.
    Frame* other = A().CreateFrame(RECT{780, 640, 1140, 900}, dir);
    PumpUntil([&] { return other && FrameTest::Loaded(other) && FrameTest::Alpha(other) == 255; }, 4000);
    if (other) {
        A().MergeInto(other, f);
        Pump(300);
        Frame* shown = f->IsActiveTab() ? f : other;
        Frame* next = shown == f ? other : f;
        A().SwitchTab(next);
        Pump(20);
        const bool both = Visible(shown) && Visible(next);
        const bool swapped = PumpUntil([&] { return !Visible(shown); }, 1500) && Visible(next);
        Check(both && swapped, L"switching tabs: the tab shown before fades out above the new one");
        A().RemoveGroup(next, false);
    } else {
        A().RemoveFrame(f, false);
    }
    Pump(300);
    g.animFade = false;
    g.animRoll = false;
    g.animSpeed = 1;
}

// Clean-up suggestions, with a stand-in desktop folder: old loose files go into an "Old files" frame.
static void TestCleanup() {
    wprintf(L"\n== clean-up suggestions (a stand-in desktop) ==\n");
    const std::wstring fake = g_work + L"\\cleanup-desktop";
    SHCreateDirectoryExW(nullptr, (fake + L"\\Old folder").c_str(), nullptr);
    const std::vector<std::wstring> oldNames{L"DFTEST-a.pdf", L"DFTEST-b.docx", L"DFTEST-c.txt", L"DFTEST-d.xlsx", L"DFTEST-e.zip"};
    for (const auto& n : oldNames) {
        WriteText(fake + L"\\" + n, "x");
        SetFileAge(fake + L"\\" + n, 100);
    }
    for (const wchar_t* n : {L"DFTEST-app.lnk", L"~$DFTEST.docx"}) {
        WriteText(fake + L"\\" + n, "x");
        SetFileAge(fake + L"\\" + n, 100);
    }
    WriteText(fake + L"\\DFTEST-new.txt", "x");
    SetFileAge(fake + L"\\Old folder", 100);
    rules::SetTestDesktop(fake);
    const std::vector<std::wstring> old = A().OldDesktopFiles(60);
    Check(old.size() == 5 && fileops::FileNameOf(old[0]) == L"DFTEST-a.pdf",
          L"5 old files - not the new one, the shortcut, the Office lock file or the folder (%zu)", old.size());
    Check(A().OldDesktopFiles(365).empty(), L"none of them older than a year");

    AppTest::ClearBalloon();
    A().SuggestCleanup();   // (turned off in the test config)
    const bool quietOff = AppTest::LastBalloon().empty();
    A().Global().cleanup = true;
    A().Global().cleanupNotified = 0;
    A().SuggestCleanup();
    const bool suggested = AppTest::LastBalloon() == L"Clean up the desktop?" && A().Global().cleanupNotified > 0;
    AppTest::ClearBalloon();
    A().SuggestCleanup();
    const bool weekly = AppTest::LastBalloon().empty();
    A().Global().cleanup = false;
    Check(quietOff && suggested && weekly, L"suggested only when turned on, and at most once a week");

    const DesktopStore store = A().Global().desktopStore;
    A().Global().desktopStore = DesktopStore::Folder;
    const bool none = A().CleanupTarget(false) == nullptr;
    const int n = A().CleanUpNow(old);
    Frame* f = A().CleanupTarget(false);
    const bool made = none && f && f->Settings().title == L"Old files" && f->HasOwnFolder();
    const std::wstring folder = f ? f->Settings().folder : std::wstring();
    const bool moved = PumpUntil([&] {
        return std::all_of(oldNames.begin(), oldNames.end(), [&](const std::wstring& x) { return Exists(folder + L"\\" + x) && !Exists(fake + L"\\" + x); });
    }, 8000);
    Check(n == 5 && made && moved && Exists(fake + L"\\DFTEST-new.txt"), L"an \"Old files\" frame is made; the 5 files move into its folder (%s)",
          folder.c_str());
    Check(A().Global().cleanupFrame == (f ? f->Id() : -1) && A().CleanupTarget(true) == f, L"the next clean-up uses that frame again");
    A().Global().desktopStore = store;
    rules::SetTestDesktop(L"");
    if (f) A().RemoveFrame(f, false);   // (its folder stays: the test folder)
    Pump(300);
}

// Undo removing a frame: a frame, a tab of a frame (back at its place in the tab strip), a frame with its tabs.
static std::wstring TabIds(Frame* f) {
    std::wstring s;
    if (!f || !f->IsTabbed()) return L"(no tabs)";
    for (Frame* m : A().GroupMembers(f->Group())) s += (s.empty() ? L"" : L",") + std::to_wstring(m->Id());
    return s;
}

static void TestUndoRemove(const std::wstring& data) {
    wprintf(L"\n== undo removing a frame ==\n");
    const std::wstring da = data + L"\\UndoA", db = data + L"\\UndoB", dc = data + L"\\UndoC";
    for (const auto& d : {da, db, dc}) SHCreateDirectoryExW(nullptr, d.c_str(), nullptr);
    Frame* a = A().CreateFrame(RECT{300, 650, 700, 900}, da);
    if (!a) { Check(false, L"a frame to remove"); return; }
    const int ida = a->Id();
    A().UpdateFrames(ida, [](FrameSettings& s) { s.title = L"Undo A"; s.color = RGB(10, 120, 60); });
    const FrameSettings before = a->Settings();
    AppTest::RecordRemoval({a});
    A().RemoveFrame(a, false);
    const bool gone = PumpUntil([&] { return !A().FindFrame(ida); }, 2000);
    const std::wstring balloon = AppTest::LastBalloon(), what = A().UndoRemoveText();
    const bool undone = A().UndoRemove();
    a = A().FindFrame(ida);
    const bool same = a && a->Settings().title == L"Undo A" && fileops::SamePath(a->Settings().folder, da) &&
                      SameRect(a->Settings().rect, before.rect) && a->Settings().color == before.color;
    Check(gone && undone && same && !A().CanUndoRemove(), L"a removed frame comes back as it was: same id, folder, place and look");
    Check(balloon == L"Removed the frame “Undo A”" && what == L"frame “Undo A”", L"the notification: \"%s\" (tray menu: Undo: remove %s)",
          balloon.c_str(), what.c_str());
    if (!a) return;

    // A tab in the middle of a frame's tabs.
    Frame* b = A().CreateFrame(RECT{300, 650, 700, 900}, db);
    Frame* c = A().CreateFrame(RECT{760, 650, 1160, 900}, dc);
    if (!b || !c) { Check(false, L"frames for tabs"); return; }
    const int idb = b->Id(), idc = c->Id();
    A().MergeInto(c, b);
    A().MergeInto(a, b);
    Pump(200);
    const std::wstring tabs = TabIds(b);
    AppTest::RecordRemoval({c});
    A().RemoveFrame(c, false);
    PumpUntil([&] { return !A().FindFrame(idc); }, 2000);
    const std::wstring without = TabIds(A().FindFrame(idb));
    const std::wstring tabWhat = A().UndoRemoveText();
    A().UndoRemove();
    c = A().FindFrame(idc);
    const std::wstring after = TabIds(A().FindFrame(idb));
    const bool tabBack = c && after == tabs && A().ActiveTab(c->Group()) == c && without != tabs;
    Check(tabBack && tabWhat == L"tab “UndoC”", L"a removed tab comes back to its place in the tab strip, shown (%s → %s → %s)",
          tabs.c_str(), without.c_str(), after.c_str());

    // The whole frame with its tabs; the tab shown before is shown again.
    b = A().FindFrame(idb);
    A().SwitchTab(b);
    Pump(100);
    AppTest::RecordRemoval(A().GroupMembers(b->Group()));
    A().RemoveGroup(b, false);
    PumpUntil([&] { return !A().FindFrame(idb) && !A().FindFrame(idc) && !A().FindFrame(ida); }, 2000);
    const bool allGone = !A().FindFrame(idb) && !A().FindFrame(idc) && !A().FindFrame(ida);
    const std::wstring groupWhat = A().UndoRemoveText();
    A().UndoRemove();
    b = A().FindFrame(idb);
    const std::wstring rebuilt = TabIds(b);
    const bool groupBack = allGone && b && rebuilt == tabs && A().ActiveTab(b->Group()) == b;
    Check(groupBack && groupWhat == L"frame with 3 tabs", L"a frame with 3 tabs comes back with its tabs in order, the same one shown (%s)",
          rebuilt.c_str());

    A().Global().undoRemove = false;   // turned off: nothing to undo
    b = A().FindFrame(idb);
    if (b) AppTest::RecordRemoval(A().GroupMembers(b->Group()));
    if (b) A().RemoveGroup(b, false);
    Pump(300);
    Check(!A().CanUndoRemove() && !A().UndoRemove(), L"with Undo turned off, a removal leaves nothing to undo");
    A().Global().undoRemove = true;
}

// Labels and notes on icons: kept by full path in the settings, drawn on the icon, follow renames.
static void TestLabels(const std::wstring& data) {
    wprintf(L"\n== labels and notes ==\n");
    const std::wstring dir = data + L"\\Labeled";
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    WriteText(dir + L"\\alpha.txt", "a");
    WriteText(dir + L"\\beta.txt", "b");
    Frame* f = A().CreateFrame(RECT{260, 700, 760, 990}, dir);
    if (!f || !PumpUntil([&] { return FrameTest::Loaded(f) && FrameTest::ItemCount(f) == 2; }, 4000)) {
        Check(false, L"a frame with two files");
        return;
    }
    const int ia = FrameTest::IndexOfKey(f, L"alpha.txt");
    const std::wstring a = dir + L"\\alpha.txt";
    Check(fileops::SamePath(FrameTest::ItemPath(f, ia), a), L"an item's path: %s", FrameTest::ItemPath(f, ia).c_str());
    FrameTest::Select(f, ia);
    const std::wstring menu = FrameTest::LabelMenu(f);
    Check(menu == L"- | La&bel | Add a &note…", L"the item menu: Label and Add a note (%s)", menu.c_str());
    FrameTest::MenuCommand(f, 0x7400 + 5);   // Label → Blue
    FrameTest::NoteEdit(f, ia, L"  call Ann\r\nback ", true);
    const ItemLabel* l = A().LabelOf(a);
    const bool set = l && l->color == 5 && l->note == L"call Ann  back";
    Check(set, L"label Blue and a note (one line) on alpha.txt");
    f->Redraw();
    Pump(200);
    const bool drawn = FrameTest::TagColor(f, ia) == 5 && FrameTest::TagNote(f, ia) && FrameTest::TagColor(f, 1 - ia) == 0;
    Check(drawn, L"the frame draws the label and the note mark (only on alpha.txt)");
    FrameTest::MenuCommand(f, 0x7400 + 1);   // (and beta.txt red, for the picture)
    FrameTest::Select(f, 1 - ia);
    FrameTest::MenuCommand(f, 0x7400 + 1);
    FrameTest::Select(f, ia);
    FrameTest::MenuCommand(f, 0x7400 + 5);
    Check(FrameTest::Capture(f, g_work + L"\\labels.png"), L"labels.png");
    A().UpdateFrames(f->Id(), [](FrameSettings& s) { s.view = ViewMode::Details; });
    Pump(300);
    Check(FrameTest::Capture(f, g_work + L"\\labels_details.png"), L"labels_details.png");
    A().UpdateFrames(f->Id(), [](FrameSettings& s) { s.view = ViewMode::Medium; });
    A().SetLabelColor({dir + L"\\beta.txt"}, 0);
    Check(FrameTest::LabelMenu(f) == L"- | La&bel | Edit &note…", L"the item menu then offers: Edit note");
    FrameTest::NoteEdit(f, ia, L"ignored", false);
    Check(A().LabelOf(a) && A().LabelOf(a)->note == L"call Ann  back", L"Esc in the note edit keeps the note");

    // A file DeskFrames moves keeps its label (the move hook), and so does one renamed elsewhere and moved back.
    A().MoveLabel(a, dir + L"\\renamed.txt");
    const bool moved = !A().LabelOf(a) && A().LabelOf(dir + L"\\renamed.txt");
    A().MoveLabel(dir + L"\\renamed.txt", a);
    Check(moved && A().LabelOf(a), L"a moved item keeps its label");

    A().SaveNow();
    Config saved;
    const bool loaded = saved.LoadFrom(Config::FilePath());
    const bool inFile = loaded && saved.labels.size() == 1 && fileops::SamePath(saved.labels[0].path, a) && saved.labels[0].color == 5 &&
                        saved.labels[0].note == L"call Ann  back";
    Check(inFile, L"kept in the settings: [Labels] Item=5|...alpha.txt|call Ann  back");

    A().SetLabelsShown(false);
    f->Redraw();
    Pump(150);
    const bool hidden = !A().LabelOf(a) && FrameTest::TagColor(f, ia) == 0;
    A().SetLabelsShown(true);
    Check(hidden, L"labels and notes turned off: not drawn (they stay in the settings)");

    // Gone files lose their labels at the next start; items of a missing drive or folder keep them.
    AppTest::Labels().push_back(ItemLabel{dir + L"\\gone.txt", 1, L""});
    AppTest::Labels().push_back(ItemLabel{dir + L"\\no such folder\\x.txt", 2, L""});
    AppTest::PruneLabels();
    const bool pruned = !A().LabelOf(dir + L"\\gone.txt") && A().LabelOf(dir + L"\\no such folder\\x.txt") && A().LabelOf(a);
    Check(pruned, L"at start: the label of a deleted file goes; one in a folder that is not there stays");
    A().SetLabelColor({dir + L"\\no such folder\\x.txt"}, 0);
    FrameTest::MenuCommand(f, 0x7400);   // Label → No label (the note stays)
    const bool noColor = A().LabelOf(a) && A().LabelOf(a)->color == 0 && !A().LabelOf(a)->note.empty();
    FrameTest::NoteEdit(f, ia, L"", true);
    Check(noColor && !A().LabelOf(a) && AppTest::Labels().empty(), L"No label, then an empty note: nothing is kept");
    A().RemoveFrame(f, false);
    Pump(300);
}

// Typing in a frame: jumps to the item (as in Explorer) or, as an option, filters the items.
static void TestTyping(const std::wstring& data) {
    wprintf(L"\n== typing in a frame: jump to an item, or filter ==\n");
    const std::wstring dir = data + L"\\Typing";
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    for (const wchar_t* n : {L"apple.txt", L"banana.txt", L"blueberry.txt", L"cherry.txt", L"Ябълка.txt"}) WriteText(dir + L"\\" + n, "x");
    Frame* f = A().CreateFrame(RECT{260, 700, 660, 940}, dir);
    const bool loaded = f && PumpUntil([&] { return FrameTest::Loaded(f) && FrameTest::ItemCount(f) == 5; }, 5000);
    Check(loaded, L"a frame with 5 items");
    if (!loaded) return;
    FrameTest::Type(f, L"b");
    const std::wstring b1 = FrameTest::FocusKey(f);
    FrameTest::Type(f, L"b");
    const std::wstring b2 = FrameTest::FocusKey(f);
    Check(b1 == L"banana.txt" && b2 == L"blueberry.txt", L"a letter goes to the next item that starts with it, again: the one after (%s, %s)",
          b1.c_str(), b2.c_str());
    Pump(1100);   // (a pause starts a new name)
    FrameTest::Type(f, L"ch");
    const std::wstring ch = FrameTest::FocusKey(f);
    Pump(1100);
    FrameTest::Type(f, L"я");
    const std::wstring ya = FrameTest::FocusKey(f);
    Check(ch == L"cherry.txt" && ya == L"Ябълка.txt", L"quick typing makes a name (%s); any alphabet, any case (%s)", ch.c_str(), ya.c_str());
    A().Global().typeToFilter = true;
    FrameTest::Type(f, L"berry");
    const size_t shown = FrameTest::ItemCount(f);
    const std::wstring sel = FrameTest::FocusKey(f);
    FrameTest::Key(f, VK_BACK);
    const size_t afterBack = FrameTest::ItemCount(f);
    FrameTest::Type(f, L"x");
    const size_t none = FrameTest::ItemCount(f);
    FrameTest::Key(f, VK_ESCAPE);
    const size_t all = FrameTest::ItemCount(f);
    Check(shown == 1 && sel == L"blueberry.txt" && afterBack == 1 && none == 0 && all == 5,
          L"filter: \"berry\" leaves 1 item, selected (%s); Backspace edits, Esc shows all again (%zu, %zu, %zu, %zu)", sel.c_str(), shown,
          afterBack, none, all);
    FrameTest::Type(f, L"an");
    const size_t an = FrameTest::ItemCount(f);
    SendMessageW(f->Hwnd(), WM_ACTIVATE, WA_INACTIVE, 0);   // another window came to the front
    const size_t back = FrameTest::ItemCount(f);
    Check(an == 1 && back == 5, L"a filter ends when the frame is left (%zu, then %zu)", an, back);
    A().Global().typeToFilter = false;
    A().RemoveFrame(f, false);
    Pump(300);
}

// ---- files that leave a frame's folder (round 14) ----------------------------------------------------------
static HRESULT ShellDelete(const std::wstring& path) {   // as Explorer deletes - for good, never to the Recycle Bin
    ComPtr<IFileOperation> op;
    ComPtr<IShellItem> item;
    HRESULT hr = CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&op));
    if (SUCCEEDED(hr)) hr = op->SetOperationFlags(FOF_NO_UI);
    if (SUCCEEDED(hr)) hr = SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item));
    if (SUCCEEDED(hr)) hr = op->DeleteItem(item.Get(), nullptr);
    if (SUCCEEDED(hr)) hr = op->PerformOperations();
    return hr;
}

static HRESULT ShellMove(const std::wstring& path, const std::wstring& toFolder) {   // as Explorer moves
    std::vector<fileops::MoveResult> r;
    return fileops::Move({path}, toFolder, nullptr, fileops::MoveSilent, r);
}

// How long until `name` is no longer shown in the frame (ms); -1 = still there after `ms`.
// Test files only: a folder inside the work folder, emptied (it stays).
static void EmptyTestFolder(const std::wstring& dir) {
    if (dir.size() <= g_work.size() + 1 || _wcsnicmp(dir.c_str(), g_work.c_str(), g_work.size()) != 0 || dir[g_work.size()] != L'\\') return;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        const std::wstring n = fd.cFileName;
        if (n == L"." || n == L"..") continue;
        const std::wstring p = dir + L"\\" + n;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            EmptyTestFolder(p);
            RemoveDirectoryW(p.c_str());
        } else {
            SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL);
            DeleteFileW(p.c_str());
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

// Whether Windows' change notifications work right now, for a window of the test's own: -1 registration refused,
// 0 nothing reported, 1 a change in `dir` (made through the shell) was reported. (On a bad day Explorer refuses or
// drops registrations - nothing DeskFrames does.)
static int WindowsNotifiesNow(const std::wstring& dir) {
    static constexpr UINT kMsg = WM_APP + 77;
    static int got = 0;
    WNDCLASSW wc{};
    wc.lpfnWndProc = [](HWND h, UINT m, WPARAM wp, LPARAM lp) -> LRESULT {
        if (m != kMsg) return DefWindowProcW(h, m, wp, lp);
        PIDLIST_ABSOLUTE* pidls = nullptr;
        LONG ev = 0;
        if (HANDLE lock = SHChangeNotification_Lock(reinterpret_cast<HANDLE>(wp), static_cast<DWORD>(lp), &pidls, &ev))
            SHChangeNotification_Unlock(lock);
        ++got;
        return 0;
    };
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"DFTest.NotifyProbe";
    RegisterClassW(&wc);   // (the second time it is there already)
    HWND w = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, wc.hInstance, nullptr);
    PIDLIST_ABSOLUTE pidl = nullptr;
    SHParseDisplayName(dir.c_str(), nullptr, &pidl, 0, nullptr);
    SHChangeNotifyEntry e{pidl, FALSE};
    const ULONG id = w && pidl ? SHChangeNotifyRegister(w, SHCNRF_ShellLevel | SHCNRF_InterruptLevel | SHCNRF_NewDelivery, SHCNE_ALLEVENTS,
                                                       kMsg, 1, &e)
                               : 0;
    int result = -1;
    if (id) {
        got = 0;
        const std::wstring p = dir + L"\\notify probe.txt";
        WriteText(p, "x");
        ShellDelete(p);
        result = PumpUntil([] { return got > 0; }, 3000) ? 1 : 0;
        SHChangeNotifyDeregister(id);
    }
    if (pidl) CoTaskMemFree(pidl);
    if (w) DestroyWindow(w);
    return result;
}

static long long GoneAfter(Frame* f, const std::wstring& name, DWORD ms) {
    const ULONGLONG t0 = GetTickCount64();
    return PumpUntil([&] { return FrameTest::IndexOfKey(f, name) < 0; }, ms) ? (long long)(GetTickCount64() - t0) : -1;
}

static long long ShownAfter(Frame* f, const std::wstring& name, DWORD ms) {
    const ULONGLONG t0 = GetTickCount64();
    return PumpUntil([&] { return FrameTest::IndexOfKey(f, name) >= 0; }, ms) ? (long long)(GetTickCount64() - t0) : -1;
}

// One frame through the ways a file leaves its folder (or comes in): by another program, through the shell (as
// Explorer does it), into a folder of its own; then the same with the frame's change notifications lost.
static void FolderChangesIn(Frame* f, const std::wstring& dir, const wchar_t* what) {
    const std::wstring sub = dir + L"\\Sub", out = g_work + L"\\ChangesOut " + what;
    SHCreateDirectoryExW(nullptr, out.c_str(), nullptr);
    Check(folderwatch::WatchedCount(f->Id()) == 1, L"%s: its folder is watched (%zu)", what, folderwatch::WatchedCount(f->Id()));
    const long long del = (DeleteFileW((dir + L"\\a.txt").c_str()), GoneAfter(f, L"a.txt", 6000));
    Check(del >= 0, L"%s: a file another program deletes leaves the frame (%lld ms)", what, del);
    const long long mov = (MoveFileW((dir + L"\\b.txt").c_str(), (sub + L"\\b.txt").c_str()), GoneAfter(f, L"b.txt", 6000));
    Check(mov >= 0, L"%s: a file another program moves into its subfolder leaves it (%lld ms)", what, mov);
    const HRESULT hd = ShellDelete(dir + L"\\c.txt");
    const long long sdel = GoneAfter(f, L"c.txt", 6000);
    Check(SUCCEEDED(hd) && sdel >= 0, L"%s: deleted through the shell, as in Explorer (%lld ms, 0x%08lx)", what, sdel, (unsigned long)hd);
    const HRESULT hm = ShellMove(dir + L"\\d.txt", sub);
    const long long smov = GoneAfter(f, L"d.txt", 6000);
    Check(SUCCEEDED(hm) && smov >= 0, L"%s: moved into its subfolder through the shell (%lld ms, 0x%08lx)", what, smov, (unsigned long)hm);
    const HRESULT ho = ShellMove(dir + L"\\e.txt", out);
    const long long sout = GoneAfter(f, L"e.txt", 6000);
    Check(SUCCEEDED(ho) && sout >= 0, L"%s: moved to another folder through the shell (%lld ms, 0x%08lx)", what, sout, (unsigned long)ho);

    // Windows' change notifications go through Explorer, which sometimes drops a registration (seen on this PC: a
    // registration that failed, one that never reported anything). The frame must still notice.
    // (A registration Windows refused is retried - this part needs one to lose. On a bad day Windows refuses them for
    // a minute or more: then the frame has none anyway - the same case.)
    const bool hadOne = PumpUntil([&] { return FrameTest::NotifyId(f) != 0; }, 90000);
    if (!hadOne) wprintf(L"       (%s: Windows refused its change notifications for 90 s)\n", what);
    const ULONG lost = hadOne ? FrameTest::LoseNotify(f) : 0;
    const long long ldel = (DeleteFileW((dir + L"\\f.txt").c_str()), GoneAfter(f, L"f.txt", 8000));
    const long long lmov = (MoveFileW((dir + L"\\g.txt").c_str(), (out + L"\\g.txt").c_str()), GoneAfter(f, L"g.txt", 8000));
    WriteText(dir + L"\\h.txt", "x");
    const long long lnew = ShownAfter(f, L"h.txt", 8000);
    Check(ldel >= 0 && lmov >= 0 && lnew >= 0,
          L"%s: without its change notifications, a delete, a move out and a new file still show (%lld, %lld, %lld ms)", what, ldel, lmov, lnew);
    // Renamed by another program, not a word to Windows: in a frame's own order it keeps its place.
    if (f->HasOwnFolder()) {
        const std::wstring was = FrameTest::Shown(f);
        MoveFileW(sub.c_str(), (dir + L"\\Sub renamed").c_str());
        const bool kept = PumpUntil([&] { return FrameTest::Shown(f).rfind(L"Sub renamed |", 0) == 0; }, 8000);
        Check(was.rfind(L"Sub |", 0) == 0 && kept, L"%s: a folder another program renames keeps its place (%s -> %s)", what, was.c_str(),
              FrameTest::Shown(f).c_str());
    }
    // ... and the frame registers again (the change came, the notification did not): a change is reported again.
    // (On a bad day Windows drops the new registration too, or refuses one: the frame then registers again at a later
    // change it finds unreported, or retries - up to 3 rounds here, with a change every 2 s meanwhile.)
    ULONG id = lost, before = 0;
    bool renewed = false, notified = false;
    long long after = -1;
    int rounds = 0, more = 0;
    for (;;) {
        ULONGLONG next = GetTickCount64() + 2000;
        renewed = PumpUntil([&] {
            if (rounds && FrameTest::NotifyCount(f) > before) return notified = true;   // (it came late: it works)
            if (GetTickCount64() >= next) {
                WriteText(dir + L"\\more" + std::to_wstring(++more) + L".txt", "x");
                next = GetTickCount64() + 2000;
            }
            return FrameTest::NotifyId(f) && FrameTest::NotifyId(f) != id;
        }, 90000);
        if (notified || !renewed || rounds == 3) break;
        ++rounds;
        id = FrameTest::NotifyId(f);
        const std::wstring n = L"r" + std::to_wstring(rounds) + L".txt";
        WriteText(dir + L"\\" + n, "x");
        if (ShownAfter(f, n, 6000) < 0) break;
        before = FrameTest::NotifyCount(f);
        const HRESULT hr = ShellDelete(dir + L"\\" + n);   // (the shell reports its own changes: the surest notification)
        after = SUCCEEDED(hr) ? GoneAfter(f, n, 6000) : -1;
        if (after < 0) break;
        if ((notified = PumpUntil([&] { return FrameTest::NotifyCount(f) > before; }, 2500))) break;
    }
    // Not seen: Windows' doing or the frame's? A window of the test's own asks Windows the same. (The change itself must
    // have shown - that is the folder watch's part.)
    const bool good = renewed && after >= 0 && notified;
    const int windows = good || (after < 0 && rounds) ? 1 : WindowsNotifiesNow(dir);
    if (!good && windows != 1)
        wprintf(L"  skip %s: registered again (%lu -> %lu, round %d), no notification seen - Windows %s a window of the test's own too right "
                L"now (the folder watch kept the frame up to date)\n",
                what, lost, FrameTest::NotifyId(f), rounds, windows < 0 ? L"refuses" : L"reports nothing to");
    else
        Check(good, L"%s: registered again (%lu -> %lu), its notifications come again (%lld ms, round %d)", what, lost, FrameTest::NotifyId(f),
              after, rounds);
    // Explorer restarted (TaskbarCreated): registered again, listed again. (One Windows refuses: tried again later.)
    const ULONG old = FrameTest::NotifyId(f);
    const ULONGLONG t0 = GetTickCount64();
    f->OnExplorerRestarted();
    const ULONG now = FrameTest::NotifyId(f);
    Check(FrameTest::NotifyAt(f) >= t0 && (now != old || !old) && (now || FrameTest::RetryPending(f)),
          L"%s: a new Explorer: registered again (%lu -> %lu%s)", what, old, now, now ? L"" : L", refused: tried again soon");
}

static void TestFolderChanges(const std::wstring& data) {
    wprintf(L"\n== files deleted or moved out of a frame's folder leave the frame ==\n");
    const wchar_t* names[] = {L"a.txt", L"b.txt", L"c.txt", L"d.txt", L"e.txt", L"f.txt", L"g.txt"};
    // A folder frame.
    const std::wstring dir = data + L"\\Changes";
    SHCreateDirectoryExW(nullptr, (dir + L"\\Sub").c_str(), nullptr);
    for (const wchar_t* n : names) WriteText(dir + L"\\" + n, "x");
    Frame* f = A().CreateFrame(RECT{260, 700, 660, 940}, dir);
    const bool loaded = f && PumpUntil([&] { return FrameTest::Loaded(f) && FrameTest::ItemCount(f) == 8; }, 5000);
    Check(loaded, L"a folder frame with 8 items");
    if (loaded) FolderChangesIn(f, dir, L"folder frame");
    if (f) A().RemoveFrame(f, false);
    Pump(300);

    // A desktop item frame with a folder of its own (test files, not the desktop).
    const DesktopStore store = A().Global().desktopStore;
    A().Global().desktopStore = DesktopStore::Folder;
    Frame* o = A().CreateFrame(RECT{300, 650, 760, 930}, L"", FrameKind::DesktopItems);
    A().Global().desktopStore = store;
    if (!o || !o->HasOwnFolder()) { Check(false, L"a desktop item frame with a folder of its own"); return; }
    if (o) FrameTest::EndTitleRename(o);
    const std::wstring own = o->Settings().folder;
    SHCreateDirectoryExW(nullptr, (own + L"\\Sub").c_str(), nullptr);
    for (const wchar_t* n : names) WriteText(own + L"\\" + n, "x");
    const bool ownLoaded = PumpUntil([&] { return FrameTest::Loaded(o) && FrameTest::ItemCount(o) == 8; }, 8000);
    Check(ownLoaded, L"a desktop item frame with a folder of its own, 8 items (%zu)", FrameTest::ItemCount(o));
    if (ownLoaded) FolderChangesIn(o, own, L"own folder");
    // (its folder emptied and gone: the next desktop item frame's folder gets the same name)
    EmptyTestFolder(own);
    AppTest::RemoveNow(o->Id(), false);
    const bool gone = PumpUntil([&] { return RemoveDirectoryW(own.c_str()) || !fileops::FolderExists(own); }, 5000);
    if (!gone) wprintf(L"       (its folder %s could not be removed)\n", own.c_str());
    Pump(300);
}

// As in Explorer: click an item, wait, click its name again - its name can be typed (once the double-click time has
// passed without a double-click).
static void TestClickRename(const std::wstring& data) {
    wprintf(L"\n== a slow second click on the selected item's name renames it ==\n");
    const std::wstring dir = data + L"\\ClickRename";
    SHCreateDirectoryExW(nullptr, (dir + L"\\Folder").c_str(), nullptr);
    for (const wchar_t* n : {L"alpha.txt", L"beta.txt"}) WriteText(dir + L"\\" + n, "x");
    Frame* f = A().CreateFrame(RECT{260, 700, 660, 940}, dir);
    const bool loaded = f && PumpUntil([&] { return FrameTest::Loaded(f) && FrameTest::ItemCount(f) == 3; }, 5000);
    Check(loaded, L"a frame with a folder and 2 files");
    if (!loaded) return;
    Pump(300);   // (labels drawn: the names' places are known)
    const DWORD wait = GetDoubleClickTime() + 400;
    auto idx = [&](const wchar_t* key) { return FrameTest::IndexOfKey(f, key); };
    auto cancel = [&] {
        if (FrameTest::RenamingItem(f)) FrameTest::EndRename(f, false);
        Pump(50);
    };

    // The first click into a frame only selects; the next slow click on the name renames - after a moment.
    FrameTest::SetInUse(f, false);
    FrameTest::Click(f, FrameTest::LabelPoint(f, idx(L"alpha.txt")));
    Pump(wait);
    const bool firstNot = !FrameTest::RenamingItem(f) && FrameTest::FocusKey(f) == L"alpha.txt";
    FrameTest::SetInUse(f, true);   // (in use now - as when that click made it the active window)
    FrameTest::Click(f, FrameTest::LabelPoint(f, idx(L"alpha.txt")));
    const bool notAtOnce = !FrameTest::RenamingItem(f);
    Pump(wait);
    const std::wstring text = FrameTest::RenameText(f);
    Check(firstNot && notAtOnce && text == L"alpha.txt",
          L"first click selects (%d), the second on the name renames after the double-click time (%d, \"%s\")", firstNot, notAtOnce,
          text.c_str());
    cancel();

    // Not: on the icon; a double-click (it opens); two items selected; a key pressed meanwhile; the option off.
    FrameTest::SetInUse(f, true);
    FrameTest::Click(f, FrameTest::IconPoint(f, idx(L"alpha.txt")));
    Pump(wait);
    const bool onIcon = FrameTest::RenamingItem(f);
    cancel();
    FrameTest::SetInUse(f, true);
    const int folder = idx(L"Folder");
    const POINT fp = FrameTest::LabelPoint(f, folder);
    FrameTest::Click(f, fp);   // (selects it)
    FrameTest::Click(f, fp);   // a slow click ...
    SendMessageW(f->Hwnd(), WM_LBUTTONDBLCLK, MK_LBUTTON, MAKELPARAM(fp.x, fp.y));   // ... that turns into a double-click
    SendMessageW(f->Hwnd(), WM_LBUTTONUP, 0, MAKELPARAM(fp.x, fp.y));
    Pump(wait);
    const bool dblRenamed = FrameTest::RenamingItem(f);
    const size_t depth = FrameTest::Depth(f);
    cancel();
    if (depth) {
        FrameTest::Back(f);
        PumpUntil([&] { return FrameTest::Loaded(f) && FrameTest::ItemCount(f) == 3; }, 4000);
        Pump(200);
    }
    FrameTest::SetInUse(f, true);
    FrameTest::Click(f, FrameTest::LabelPoint(f, idx(L"alpha.txt")));
    FrameTest::Click(f, FrameTest::LabelPoint(f, idx(L"beta.txt")), MK_CONTROL);
    const int two = FrameTest::SelectedCount(f);
    FrameTest::Click(f, FrameTest::LabelPoint(f, idx(L"beta.txt")));
    Pump(wait);
    const bool withTwo = FrameTest::RenamingItem(f);
    cancel();
    FrameTest::SetInUse(f, true);
    FrameTest::Click(f, FrameTest::LabelPoint(f, idx(L"alpha.txt")));
    FrameTest::Click(f, FrameTest::LabelPoint(f, idx(L"alpha.txt")));
    FrameTest::Key(f, VK_DOWN);
    Pump(wait);
    const bool afterKey = FrameTest::RenamingItem(f);
    cancel();
    A().Global().clickToRename = false;
    FrameTest::SetInUse(f, true);
    FrameTest::Click(f, FrameTest::LabelPoint(f, idx(L"alpha.txt")));
    FrameTest::Click(f, FrameTest::LabelPoint(f, idx(L"alpha.txt")));
    Pump(wait);
    const bool optionOff = FrameTest::RenamingItem(f);
    cancel();
    A().Global().clickToRename = true;
    Check(!onIcon && !dblRenamed && depth == 1 && two == 2 && !withTwo && !afterKey && !optionOff,
          L"not on the icon (%d), not a double-click - it opened the folder (%d, depth %zu), not with %d selected (%d), not after a key "
          L"(%d), not with the option off (%d)",
          onIcon, dblRenamed, depth, two, withTwo, afterKey, optionOff);

    // A name typed there renames the file - also when another program saved a file there meanwhile (the frame lists
    // its folder again only after the rename).
    FrameTest::SetInUse(f, true);
    FrameTest::Click(f, FrameTest::LabelPoint(f, idx(L"beta.txt")));
    FrameTest::Click(f, FrameTest::LabelPoint(f, idx(L"beta.txt")));
    Pump(wait);
    const bool editing = FrameTest::RenamingItem(f);
    WriteText(dir + L"\\delta.txt", "x");
    Pump(folderwatch::kIntervalMs + 800);   // (Windows' notification and the folder watch have seen it)
    const bool stillEditing = FrameTest::RenamingItem(f);
    FrameTest::SetRenameText(f, L"gamma.txt");
    FrameTest::EndRename(f, true);
    const bool renamed = PumpUntil([&] { return FileExists(dir + L"\\gamma.txt") && idx(L"gamma.txt") >= 0 && idx(L"delta.txt") >= 0; }, 5000);
    Check(editing && stillEditing && renamed && !FileExists(dir + L"\\beta.txt"),
          L"a name typed there renames the file (beta.txt -> gamma.txt), also with a file saved there meanwhile (%d, %d, %d)", editing,
          stillEditing, renamed);
    A().RemoveFrame(f, false);
    Pump(300);
}

// Ink in a mask: its sum, and the first and last rows with ink (-1: none).
struct Ink {
    long long sum = 0;
    int top = -1, bottom = -1;
};
static Ink InkOf(const Mask& m) {
    Ink r;
    for (int y = 0; y < m.h; ++y)
        for (int x = 0; x < m.w; ++x) {
            const uint8_t v = m.a[(size_t)y * m.w + x];
            r.sum += v;
            if (v > 96) {
                if (r.top < 0) r.top = y;
                r.bottom = y;
            }
        }
    return r;
}

// What GDI alone draws (DrawText in the font, Windows' own fallback for letters it lacks): the ink of it.
static long long GdiInk(HFONT font, const std::wstring& text) {
    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = 600;
    bi.bmiHeader.biHeight = -80;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ ob = SelectObject(dc, bmp), of = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    RECT rc{1, 1, 599, 79};
    DrawTextW(dc, text.c_str(), (int)text.size(), &rc, DT_SINGLELINE | DT_LEFT | DT_NOPREFIX);
    GdiFlush();
    long long sum = 0;
    const uint32_t* px = static_cast<const uint32_t*>(bits);
    for (int i = 0; i < 600 * 80; ++i) sum += (px[i] >> 8) & 0xFF;
    SelectObject(dc, of);
    SelectObject(dc, ob);
    DeleteObject(bmp);
    DeleteDC(dc);
    return sum;
}

static bool FontInstalled(const wchar_t* face) {
    LOGFONTW lf{};
    lf.lfCharSet = DEFAULT_CHARSET;
    wcscpy_s(lf.lfFaceName, face);
    bool found = false;
    HDC dc = GetDC(nullptr);
    EnumFontFamiliesExW(dc, &lf, [](const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM lp) -> int {
        *reinterpret_cast<bool*>(lp) = true;
        return 0;
    }, reinterpret_cast<LPARAM>(&found), 0);
    ReleaseDC(nullptr, dc);
    return found;
}

// Names with letters the label font does not have (the user's "Arial Rounded MT Bold" has no Cyrillic): drawn in a
// similar font that has them - as heavy and as large, on the same baseline - not in Windows' thin, smaller fallback;
// the rename box types them in the font they are shown in.
static void TestLabelFonts(const std::wstring& data) {
    wprintf(L"\n== letters the label font lacks: a similar font, as heavy and as large ==\n");
    const wchar_t* face = L"Arial Rounded MT Bold";
    if (!FontInstalled(face) || !FontInstalled(L"Arial")) {
        wprintf(L"  (skipped: %s or Arial is not installed)\n", face);
        return;
    }
    const std::wstring dir = data + L"\\Fonts";
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    const wchar_t* latin = L"Maiet Code.txt";
    const wchar_t* mixed = L"Подобрения-KBM.xlsx";
    const wchar_t* cyrLong = L"Списък на Проектите 2026.xlsx";
    for (const wchar_t* n : {latin, mixed, cyrLong, L"3 Software.txt", L"Ελληνικά.txt"}) WriteText(dir + L"\\" + n, "x");
    Frame* f = A().CreateFrame(RECT{260, 300, 760, 560}, dir);
    if (!f) return;
    A().UpdateFrames(f->Id(), [&](FrameSettings& s) {
        s.labelFont = face;
        s.labelSize = 10;
    });
    const bool loaded = PumpUntil([&] { return FrameTest::Loaded(f) && FrameTest::ItemCount(f) == 5; }, 5000);
    Check(loaded, L"a frame in %s with Latin, Cyrillic and Greek names", face);
    if (!loaded) return;
    Pump(300);
    TextRenderer& tr = A().Text();
    const HFONT label = FrameTest::LabelFont(f);
    const HFONT forLatin = tr.FontFor(label, latin), forMixed = tr.FontFor(label, mixed), forGreek = tr.FontFor(label, L"Ελληνικά.txt");
    LOGFONTW own{}, si{};
    GetObjectW(label, sizeof(own), &own);
    GetObjectW(forMixed, sizeof(si), &si);
    Check(forLatin == label && forMixed != label && forGreek != label && _wcsicmp(own.lfFaceName, face) == 0 &&
              _wcsicmp(si.lfFaceName, L"Arial") == 0 && si.lfWeight == FW_BOLD,
          L"Latin names in %s; a name with Cyrillic - all of it - in %s, weight %ld (it looks bold: weight %ld), Greek too (%d)",
          own.lfFaceName, si.lfFaceName, si.lfWeight, own.lfWeight, forGreek != label);

    // As large and on the same baseline: a Latin x and a Cyrillic х.
    Mask xl, xc;
    tr.Render(label, L"x", 200, 0, DT_SINGLELINE | DT_LEFT | DT_NOPREFIX, xl);
    tr.Render(label, L"\x0445", 200, 0, DT_SINGLELINE | DT_LEFT | DT_NOPREFIX, xc);
    const Ink il = InkOf(xl), ic = InkOf(xc);
    const int hl = il.bottom - il.top + 1, hc = ic.bottom - ic.top + 1;
    Check(il.top >= 0 && ic.top >= 0 && std::abs(hl - hc) <= 1 && std::abs(il.bottom - ic.bottom) <= 1,
          L"as large, on the same baseline: x %d px tall (baseline %d), the Cyrillic one %d px (baseline %d)", hl, il.bottom, hc, ic.bottom);
    // As heavy: the stand-in's own letters weigh what the font's do (n, the same letters in both).
    Mask nl, nc;
    tr.Render(label, L"nnnnnnnnnn", 400, 0, DT_SINGLELINE | DT_LEFT | DT_NOPREFIX, nl);
    tr.Render(forMixed, L"nnnnnnnnnn", 400, 0, DT_SINGLELINE | DT_LEFT | DT_NOPREFIX, nc);
    const double weight = (double)InkOf(nc).sum / std::max(1LL, InkOf(nl).sum);
    // What Windows alone drew (the screenshot): the same Cyrillic word much lighter.
    Mask cw;
    tr.Render(label, L"Подобрения", 400, 0, DT_SINGLELINE | DT_LEFT | DT_NOPREFIX, cw);
    const long long now = InkOf(cw).sum, before = GdiInk(label, L"Подобрения");
    Check(weight > 0.8 && weight < 1.25 && now > before * 13 / 10,
          L"as heavy: its n's have %.2f of the ink of the font's own; the Cyrillic word has %.2f of the ink Windows' fallback gave it",
          weight, (double)now / std::max(1LL, before));
    // A long Cyrillic name still gets its two lines.
    const int li = FrameTest::IndexOfKey(f, cyrLong);
    const Ink two = li >= 0 ? InkOf(FrameTest::Label(f, li)) : Ink{};
    Check(two.top >= 0 && two.bottom - two.top + 1 > FrameTest::LineH(f) * 3 / 2,
          L"a long Cyrillic name in two lines (%d px of text, lines of %d px)", two.bottom - two.top + 1, FrameTest::LineH(f));
    FrameTest::Capture(f, g_work + L"\\17_label_fonts.png");

    // The rename box: the name's own font - and the stand-in as soon as such letters are typed.
    const int lat = FrameTest::IndexOfKey(f, latin), cyr = FrameTest::IndexOfKey(f, mixed);
    FrameTest::SetInUse(f, true);
    FrameTest::BeginRename(f, lat);
    const LOGFONTW e1 = FrameTest::RenameFont(f);
    FrameTest::SetRenameText(f, L"Тест.txt");
    const LOGFONTW e2 = FrameTest::RenameFont(f);
    FrameTest::EndRename(f, false);
    FrameTest::BeginRename(f, cyr);
    const LOGFONTW e3 = FrameTest::RenameFont(f);
    FrameTest::EndRename(f, false);
    Check(_wcsicmp(e1.lfFaceName, face) == 0 && e1.lfHeight == own.lfHeight && _wcsicmp(e2.lfFaceName, L"Arial") == 0 &&
              _wcsicmp(e3.lfFaceName, L"Arial") == 0 && FileExists(dir + L"\\" + latin),
          L"the rename box: %s (%ld) for a Latin name, %s once Cyrillic is typed, %s for a Cyrillic name", e1.lfFaceName, e1.lfHeight,
          e2.lfFaceName, e3.lfFaceName);
    A().RemoveFrame(f, false);
    Pump(300);
}

// New → Folder, New → Text Document and Ctrl+Shift+N: the new item is selected, scrolled into view and its name can be
// typed, as in Explorer (Windows' New menu tells the frame which item it made); its new name keeps it in view.
static void TestNewItems(const std::wstring& data) {
    wprintf(L"\n== a new folder or file: selected, in view, its name typed ==\n");
    const std::wstring dir = data + L"\\NewItems";
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    for (int i = 1; i <= 40; ++i) {
        wchar_t n[32];
        swprintf_s(n, L"file %02d.txt", i);
        WriteText(dir + L"\\" + n, "x");
    }
    Frame* f = A().CreateFrame(RECT{260, 300, 700, 520}, dir);   // (small: it scrolls)
    if (!f) return;
    A().UpdateFrames(f->Id(), [](FrameSettings& s) { s.foldersFirst = false; });   // a new folder sorts by its name
    const bool loaded = PumpUntil([&] { return FrameTest::Loaded(f) && FrameTest::ItemCount(f) == 40; }, 5000);
    Check(loaded && FrameTest::MaxScroll(f) > 0, L"a frame with 40 files that scrolls (%d)", FrameTest::MaxScroll(f));
    if (!loaded) return;
    Pump(300);

    // Ctrl+Shift+N, scrolled to the top: "New folder" goes after "file 40.txt" - out of view. (What the key does: the
    // keys held can't be faked here - the frames share their input state with Explorer's desktop.)
    FrameTest::ScrollTo(f, 0);
    FrameTest::SetInUse(f, true);
    FrameTest::NewFolderKey(f);
    bool renaming = PumpUntil([&] { return FrameTest::RenamingItem(f); }, 5000);
    int ni = FrameTest::IndexOfKey(f, L"New folder");
    Check(FileExists(dir + L"\\New folder") && renaming && FrameTest::RenamingKey(f) == L"New folder" &&
              FrameTest::RenameText(f) == L"New folder" && ni == 40 && FrameTest::Focus(f) == ni && FrameTest::Selected(f, ni) &&
              FrameTest::SelectedCount(f) == 1 && FrameTest::InView(f, ni) && FrameTest::Scroll(f) > 0 &&
              GetFocus() == FrameTest::RenameEdit(f),
          L"Ctrl+Shift+N: \"New folder\" made, selected (%d of %d), focused, scrolled into view (%d, scroll %d), its name typed (%d: \"%s\")",
          FrameTest::Selected(f, ni), FrameTest::SelectedCount(f), FrameTest::InView(f, ni), FrameTest::Scroll(f), renaming,
          FrameTest::RenameText(f).c_str());
    // Its new name puts it at the top: still the selected, focused item - in view there.
    FrameTest::SetRenameText(f, L"a Software 3");
    FrameTest::EndRename(f, true);
    const bool moved = PumpUntil([&] { return FileExists(dir + L"\\a Software 3") && FrameTest::IndexOfKey(f, L"a Software 3") == 0; }, 5000);
    Pump(300);
    ni = FrameTest::IndexOfKey(f, L"a Software 3");
    Check(moved && ni == 0 && FrameTest::Focus(f) == 0 && FrameTest::Selected(f, 0) && FrameTest::InView(f, 0) && FrameTest::Scroll(f) == 0,
          L"named \"a Software 3\": first in the order, still selected and focused, scrolled back to it (scroll %d)", FrameTest::Scroll(f));

    // New → Text Document from the frame's menu (scrolled away from where it lands): its name without the extension.
    FrameTest::ScrollTo(f, FrameTest::MaxScroll(f));
    const bool invoked = FrameTest::BackgroundCommand(f, L".txt");
    renaming = PumpUntil([&] { return FrameTest::RenamingItem(f); }, 5000);
    DWORD s0 = 0, s1 = 0;
    if (FrameTest::RenameEdit(f)) SendMessageW(FrameTest::RenameEdit(f), EM_GETSEL, reinterpret_cast<WPARAM>(&s0), reinterpret_cast<LPARAM>(&s1));
    ni = FrameTest::IndexOfKey(f, L"New Text Document.txt");
    Check(invoked && renaming && FrameTest::RenamingKey(f) == L"New Text Document.txt" && s0 == 0 && s1 == 17 && FrameTest::InView(f, ni) &&
              FrameTest::Focus(f) == ni,
          L"New → Text Document: its name typed, the name without .txt selected (%lu-%lu), in view (%d)", s0, s1, FrameTest::InView(f, ni));
    FrameTest::EndRename(f, false);   // (Esc: it keeps its name)
    Pump(200);
    Check(FileExists(dir + L"\\New Text Document.txt") && FrameTest::Selected(f, FrameTest::IndexOfKey(f, L"New Text Document.txt")),
          L"Esc: \"New Text Document.txt\" stays, selected");

    // Only "select it" (a new shortcut - its wizard names it): selected and in view, its name not typed.
    WriteText(dir + L"\\made by a wizard.txt", "x");
    PIDLIST_ABSOLUTE made = ILCreateFromPathW((dir + L"\\made by a wizard.txt").c_str());
    FrameTest::ScrollTo(f, 0);
    if (made) FrameTest::NewItem(f, made, false);
    ILFree(made);
    const bool selected = PumpUntil([&] {
        const int i = FrameTest::IndexOfKey(f, L"made by a wizard.txt");
        return i >= 0 && FrameTest::Focus(f) == i && FrameTest::Selected(f, i);
    }, 5000);
    Pump(200);
    Check(selected && !FrameTest::RenamingItem(f) && FrameTest::InView(f, FrameTest::IndexOfKey(f, L"made by a wizard.txt")),
          L"told only to select it: selected and in view, not renamed (%d)", FrameTest::RenamingItem(f));
    A().RemoveFrame(f, false);
    Pump(300);

    // A desktop item frame with a folder of its own: New → Folder goes into its folder, at the end of its order.
    const DesktopStore store = A().Global().desktopStore;
    A().Global().desktopStore = DesktopStore::Folder;
    Frame* o = A().CreateFrame(RECT{300, 650, 760, 930}, L"", FrameKind::DesktopItems);
    A().Global().desktopStore = store;
    if (!o || !o->HasOwnFolder()) {
        Check(false, L"a desktop item frame with a folder of its own");
        return;
    }
    const std::wstring folder = o->Settings().folder;
    WriteText(folder + L"\\DFTEST-one.txt", "x");
    PumpUntil([&] { return FrameTest::Loaded(o) && FrameTest::ItemCount(o) == 1; }, 6000);
    FrameTest::SetInUse(o, true);
    const bool viaMenu = FrameTest::BackgroundCommand(o, L"NewFolder");
    renaming = PumpUntil([&] { return FrameTest::RenamingItem(o); }, 5000);
    Check(viaMenu && renaming && FrameTest::RenamingKey(o) == L"New folder" && FrameTest::Shown(o) == L"DFTEST-one.txt | New folder",
          L"its own folder: New → Folder at the end of its order, its name typed (%s)", FrameTest::Shown(o).c_str());
    FrameTest::SetRenameText(o, L"DFTEST-folder");
    FrameTest::EndRename(o, true);
    const bool kept = PumpUntil([&] { return fileops::FolderExists(folder + L"\\DFTEST-folder") && FrameTest::Shown(o) == L"DFTEST-one.txt | DFTEST-folder"; }, 5000);
    Check(kept, L"named: it keeps its place (%s)", FrameTest::Shown(o).c_str());
    DeleteFileW((folder + L"\\DFTEST-one.txt").c_str());   // (an empty frame folder goes with its frame)
    RemoveDirectoryW((folder + L"\\DFTEST-folder").c_str());
    AppTest::RemoveNow(o->Id(), false);
    Pump(300);
}

// Desktop item frames that keep their files in a folder of their own - with stand-ins for desktop files (files in
// a test folder): nothing on the real desktop changes.
static void TestOwnFolders() {
    wprintf(L"\n== desktop item frames with a folder of their own (test files, not the desktop) ==\n");
    Frame* inbox = ById(3);
    Check(inbox && inbox->KeepsFilesOnDesktop() && A().Global().desktopStore == DesktopStore::Desktop,
          L"the 1.4 test config: its desktop item frames keep their files on the desktop");
    A().Global().desktopStore = DesktopStore::Folder;   // new desktop item frames get folders of their own
    Frame* f = A().CreateFrame(RECT{300, 650, 760, 930}, L"", FrameKind::DesktopItems);
    if (!f || !f->HasOwnFolder()) { Check(false, L"a new desktop item frame with a folder of its own"); return; }
    const int id = f->Id();
    std::wstring folder = f->Settings().folder;
    Check(fileops::SamePath(folder, fileops::Root() + L"\\Desktop items") && fileops::FolderExists(folder),
          L"a new desktop item frame has its own folder: %s", folder.c_str());
    Check(PumpUntil([&] { return FrameTest::Loaded(f); }, 4000), L"it shows that (empty) folder");
    const std::wstring src = g_work + L"\\src";
    SHCreateDirectoryExW(nullptr, src.c_str(), nullptr);
    for (const wchar_t* n : {L"DFTEST-a.txt", L"DFTEST-b.txt", L"DFTEST-c.txt"}) WriteText(src + L"\\" + n, "DeskFrames round 8 test file\r\n");

    auto failed = AppTest::TakeNow(f, {src + L"\\DFTEST-a.txt", src + L"\\DFTEST-b.txt"}, -1, false);
    PumpUntil([&] { return FrameTest::ItemCount(f) == 2; }, 4000);
    Check(failed.empty() && Exists(folder + L"\\DFTEST-a.txt") && !Exists(src + L"\\DFTEST-a.txt") &&
              FrameTest::Shown(f) == L"DFTEST-a.txt | DFTEST-b.txt",
          L"taken in: the files moved into its folder, shown in that order (%s)", FrameTest::Shown(f).c_str());
    failed = AppTest::TakeNow(f, {src + L"\\DFTEST-c.txt"}, 0, false);
    PumpUntil([&] { return FrameTest::ItemCount(f) == 3; }, 4000);
    Check(failed.empty() && FrameTest::Shown(f) == L"DFTEST-c.txt | DFTEST-a.txt | DFTEST-b.txt",
          L"dropped in front of the first item: shown first (%s)", FrameTest::Shown(f).c_str());
    FrameTest::Arrange(f, {L"DFTEST-a.txt"}, 3);
    const auto& order = f->Settings().items;
    Check(FrameTest::Shown(f) == L"DFTEST-c.txt | DFTEST-b.txt | DFTEST-a.txt" && order.size() == 3 && order[2] == L"DFTEST-a.txt",
          L"its own items rearranged (manual order, saved by name): %s", FrameTest::Shown(f).c_str());

    // A name clash, silently (sorting rules): Windows names it "name - Copy", nothing is replaced.
    WriteText(src + L"\\DFTEST-b.txt", "the second b\r\n");
    failed = AppTest::TakeNow(f, {src + L"\\DFTEST-b.txt"}, -1, true);
    PumpUntil([&] { return FrameTest::ItemCount(f) == 4; }, 4000);
    std::ifstream firstB(folder + L"\\DFTEST-b.txt");
    const std::string firstText((std::istreambuf_iterator<char>(firstB)), std::istreambuf_iterator<char>());
    firstB.close();
    const std::wstring shownClash = FrameTest::Shown(f);
    Check(failed.empty() && fileops::FolderContents(folder).size() == 4 && firstText.find("round 8") != std::string::npos &&
              !Exists(src + L"\\DFTEST-b.txt"),
          L"a name clash without dialogs: renamed, the first one is kept (%s)", shownClash.c_str());

    // A file that is still open (a download being written): tried again until it is closed.
    const std::wstring busy = src + L"\\DFTEST-busy.txt";
    HANDLE h = CreateFileW(busy.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD written = 0;
    WriteFile(h, "busy", 4, &written, nullptr);
    AppTest::RuleMove(f, busy, 0);
    Pump(3000);
    const bool waited = Exists(busy) && !Exists(folder + L"\\DFTEST-busy.txt") && AppTest::PendingRuleMoves() == 1;
    CloseHandle(h);
    const bool moved = PumpUntil([&] { return Exists(folder + L"\\DFTEST-busy.txt"); }, 6000);
    Check(waited && moved, L"a file that is open is tried again, and moves once it is closed (waited %d, moved %d)", waited, moved);

    // Renamed outside DeskFrames (as in Explorer): it keeps its place.
    PumpUntil([&] { return FrameTest::ItemCount(f) == 5; }, 3000);
    // (Windows' own watch on the folder reports new files, but not renames: Explorer - and programs that use the
    // shell - announce them, as here.)
    const ULONGLONG t0 = GetTickCount64();
    const std::wstring oldC = folder + L"\\DFTEST-c.txt", newC = folder + L"\\DFTEST-c renamed.txt";
    MoveFileW(oldC.c_str(), newC.c_str());
    SHChangeNotify(SHCNE_RENAMEITEM, SHCNF_PATHW | SHCNF_FLUSH, oldC.c_str(), newC.c_str());
    const bool keptPlace = PumpUntil([&] { return FrameTest::Shown(f).rfind(L"DFTEST-c renamed.txt |", 0) == 0; }, 8000);
    const ULONGLONG tookRename = GetTickCount64() - t0;
    const std::wstring shownRename = FrameTest::Shown(f);
    Check(keptPlace, L"an item renamed in its folder keeps its place (%llu ms: %s)", tookRename, shownRename.c_str());
    // (Windows does not always report files that other programs save: the frame also checks its folder every 3 s.)
    const ULONGLONG t1 = GetTickCount64();
    WriteText(folder + L"\\DFTEST-new.txt", "saved by another program\r\n");
    const bool seen = PumpUntil([&] { return FrameTest::IndexOfKey(f, L"DFTEST-new.txt") >= 0; }, 6000);
    const ULONGLONG tookNew = GetTickCount64() - t1;
    Check(seen, L"a file another program saves in the folder shows up (%llu ms)", tookNew);
    DeleteFileW((folder + L"\\DFTEST-new.txt").c_str());
    PumpUntil([&] { return FrameTest::IndexOfKey(f, L"DFTEST-new.txt") < 0; }, 15000);

    // The frame's title names its folder - unless a file in it is open.
    A().UpdateFrames(id, [](FrameSettings& s) { s.title = L"DFTEST Work"; });
    f->RenameOwnFolder();
    const std::wstring renamed = fileops::Root() + L"\\DFTEST Work";
    const bool follows = fileops::SamePath(f->Settings().folder, renamed) && fileops::FolderExists(renamed) && !fileops::FolderExists(folder);
    PumpUntil([&] { return FrameTest::Loaded(f) && FrameTest::ItemCount(f) == 5; }, 4000);
    Check(follows && FrameTest::Shown(f).rfind(L"DFTEST-c renamed.txt |", 0) == 0, L"renaming the frame renames its folder: %s (%s)",
          f->Settings().folder.c_str(), FrameTest::Shown(f).c_str());
    folder = f->Settings().folder;
    HANDLE open = CreateFileW((folder + L"\\DFTEST-a.txt").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    A().UpdateFrames(id, [](FrameSettings& s) { s.title = L"DFTEST Office"; });
    f->RenameOwnFolder();
    const bool kept = f->Settings().folder == folder && fileops::FolderExists(folder);
    CloseHandle(open);
    Check(kept, L"with a file in it open, the folder keeps its name (the title is still changed)");

    // DeskFrames links (to a test file here - system icons are tried with the real desktop).
    const std::wstring target = src + L"\\DFTEST-target.txt";
    WriteText(target, "x");
    PidlPtr tp = shell::ParseName(target);
    const std::wstring lf = fileops::CreateLink(tp.get(), folder, L"DFTEST target");
    std::wstring original;
    const bool isLink = fileops::ReadDeskFramesLink(folder + L"\\" + lf, original);
    Check(lf == L"DFTEST target.lnk" && isLink && fileops::SamePath(original, target),
          L"a DeskFrames link is marked as one and knows what it stands for (%s)", original.c_str());
    const bool adopted = PumpUntil([&] { return f->IsLinkFile(lf); }, 5000);
    Check(adopted && A().ManagedSnapshot()->count(shell::FoldKey(target)) == 1,
          L"a DeskFrames link that turns up in a frame's folder: the frame stands for its original (hidden)");
    MakeShortcut(folder + L"\\DFTEST plain.lnk", tp.get());
    Pump(1200);
    Check(!f->IsLinkFile(L"DFTEST plain.lnk") && !fileops::IsDeskFramesLink(folder + L"\\DFTEST plain.lnk"), L"a plain shortcut is not one");
    DeleteFileW((folder + L"\\" + lf).c_str());
    const bool released = PumpUntil([&] { return !f->IsLinkFile(lf) && !A().ManagedSnapshot()->count(shell::FoldKey(target)); }, 8000);
    Check(released, L"the link deleted: a moment later its original is no longer hidden");

    // Its Folder page in the settings (a picture in the work folder).
    SettingsWindow::Show(id, SettingsWindow::PageFolder);
    Pump(500);
    HWND win = FindWindowW(L"DeskFrames.Settings", nullptr);
    Check(win && SaveWindowPng(win, g_work + L"\\settings_own_folder.png"), L"settings_own_folder.png");
    SettingsWindow::Close();
    Pump(100);
    // Removing the frame and keeping its files: the folder stays.
    AppTest::RemoveNow(id, false);
    Check(!ById(id) && fileops::FolderExists(folder) && fileops::FolderContents(folder).size() >= 6,
          L"removed, items kept: the folder stays with %zu items", fileops::FolderContents(folder).size());
    // An empty frame: its folder goes with it.
    Frame* e = A().CreateFrame(RECT{300, 650, 760, 930}, L"", FrameKind::DesktopItems);
    const int eid = e ? e->Id() : 0;
    const std::wstring ef = e ? e->Settings().folder : std::wstring();
    if (e) A().RemoveFrame(e, false);
    PumpUntil([&] { return !ById(eid); }, 3000);
    Check(e && !ef.empty() && !ById(eid) && !fileops::FolderExists(ef), L"an empty frame removed: its folder too (%s)", ef.c_str());
    // A frame whose folder is gone shows that; Retry makes the folder again.
    Frame* m = A().CreateFrame(RECT{300, 650, 760, 930}, L"", FrameKind::DesktopItems);
    const std::wstring mf = m ? m->Settings().folder : std::wstring();
    if (m) {
        PumpUntil([&] { return FrameTest::Loaded(m); }, 3000);
        RemoveDirectoryW(mf.c_str());
        m->Refresh();
        const bool missing = PumpUntil([&] { return FrameTest::Missing(m); }, 4000);
        FrameTest::Retry(m);
        const bool back = PumpUntil([&] { return FrameTest::Loaded(m); }, 4000) && fileops::FolderExists(mf);
        Check(missing && back, L"its folder deleted: the frame says so (%d), Retry makes it again (%d)", missing, back);
        AppTest::RemoveNow(m->Id(), false);
    }
    A().Global().desktopStore = DesktopStore::Desktop;   // (the test config's setting)
}

// ---- Explorer windows (opt-in) -------------------------------------------------------------------------
struct ExplorerWindow {
    HWND hwnd = nullptr;
    std::wstring location;   // FoldKey of the folder's parsing name
    ComPtr<IWebBrowser2> browser;
};

static std::vector<ExplorerWindow> ExplorerWindows() {
    std::vector<ExplorerWindow> out;
    ComPtr<IShellWindows> windows;
    if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&windows)))) return out;
    long n = 0;
    windows->get_Count(&n);
    for (long i = 0; i < n; ++i) {
        VARIANT v{};
        v.vt = VT_I4;
        v.lVal = i;
        ComPtr<IDispatch> disp;
        ComPtr<IWebBrowser2> wb;
        if (FAILED(windows->Item(v, &disp)) || !disp || FAILED(disp.As(&wb))) continue;
        ExplorerWindow w;
        SHANDLE_PTR h = 0;
        wb->get_HWND(&h);
        w.hwnd = reinterpret_cast<HWND>(h);
        w.browser = wb;
        ComPtr<IServiceProvider> sp;
        ComPtr<IShellBrowser> sb;
        ComPtr<IShellView> sv;
        ComPtr<IFolderView> fv;
        ComPtr<IPersistFolder2> pf;
        LPITEMIDLIST pidl = nullptr;
        if (SUCCEEDED(wb.As(&sp)) && SUCCEEDED(sp->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&sb))) &&
            SUCCEEDED(sb->QueryActiveShellView(&sv)) && SUCCEEDED(sv.As(&fv)) && SUCCEEDED(fv->GetFolder(IID_PPV_ARGS(&pf))) &&
            SUCCEEDED(pf->GetCurFolder(&pidl)) && pidl) {
            w.location = shell::FoldKey(shell::ParsingName(pidl));
            CoTaskMemFree(pidl);
        }
        out.push_back(std::move(w));
    }
    return out;
}

// Waits for an Explorer window on `location` that was not open before, and closes it again.
static bool AwaitNewExplorerWindow(const std::wstring& location, const std::vector<HWND>& before, DWORD timeoutMs) {
    ComPtr<IWebBrowser2> found;
    PumpUntil([&] {
        for (auto& w : ExplorerWindows())
            if (w.location == location && std::find(before.begin(), before.end(), w.hwnd) == before.end()) {
                found = w.browser;
                return true;
            }
        return false;
    }, timeoutMs);
    if (!found) return false;
    found->Quit();
    Pump(300);
    return true;
}

static void TestOpenWindows(const std::wstring& data) {
    wprintf(L"\n== double-clicks open Explorer windows (real windows, closed again) ==\n");
    const std::wstring links = data + L"\\Links";
    PidlPtr pc = shell::ParseName(L"::{20D04FE0-3AEA-1069-A2D8-08002B30309D}");
    Check(MakeShortcut(links + L"\\This PC.lnk", pc.get()), L"shortcut to This PC made");
    // Windows that are open already are never touched; a target with one open is not tried (Explorer may just
    // bring that window forward).
    std::vector<HWND> before;
    std::vector<std::wstring> openOn;
    for (const auto& w : ExplorerWindows()) {
        before.push_back(w.hwnd);
        openOn.push_back(w.location);
    }
    auto isOpen = [&](const std::wstring& key) { return std::find(openOn.begin(), openOn.end(), key) != openOn.end(); };
    Frame* f = A().CreateFrame(RECT{260, 700, 660, 940}, links);
    const bool loaded = f && PumpUntil([&] { return FrameTest::Loaded(f) && FrameTest::IndexOfKey(f, L"This PC.lnk") >= 0; }, 6000);
    Check(loaded, L"frame on the test folder loaded");
    if (!loaded) return;
    std::vector<DWORD> took;
    POINT pt{};
    const std::wstring linksKey = shell::FoldKey(links);
    if (FrameTest::FindPoint(f, -1, pt)) {
        took.push_back(FrameTest::DoubleClick(f, pt));
        Check(AwaitNewExplorerWindow(linksKey, before, 15000), L"a double-click on empty space opens the frame's folder in Explorer");
    } else {
        Check(false, L"empty space to double-click");
    }
    struct Target { const wchar_t* link; const wchar_t* key; const wchar_t* name; };
    for (const Target& t : {Target{L"Recycle Bin.lnk", L"::{645FF040-5081-101B-9F08-00AA002F954E}", L"the Recycle Bin"},
                            Target{L"This PC.lnk", L"::{20D04FE0-3AEA-1069-A2D8-08002B30309D}", L"This PC"}}) {
        const std::wstring key = shell::FoldKey(t.key);
        if (isOpen(key)) {
            wprintf(L"  skip: a window on %s is open already\n", t.name);
            continue;
        }
        const int i = FrameTest::IndexOfKey(f, t.link);
        if (i < 0 || !FrameTest::FindPoint(f, i, pt)) {
            Check(false, L"%s shown in the frame", t.link);
            continue;
        }
        took.push_back(FrameTest::DoubleClick(f, pt));
        const bool own = AwaitNewExplorerWindow(key, before, 30000) && FrameTest::Depth(f) == 0;
        Check(own, L"a double-click on the shortcut opens %s in a window of its own, not in the frame", t.name);
    }
    DWORD longest = 0;
    for (DWORD ms : took) longest = std::max(longest, ms);
    Check(!took.empty() && longest < 1000, L"the frame never waits for Explorer (longest double-click: %lu ms)", longest);
    A().RemoveFrame(f, false);
    Pump(300);
}

// ---- what DeskFrames' calls cost Explorer (opt-in, read-only) ------------------------------------------
static DWORD DesktopExplorerPid() {
    DWORD pid = 0;
    const DesktopWindows d = FindDesktopWindows();
    if (d.listView) GetWindowThreadProcessId(d.listView, &pid);
    return pid;
}

static double PrivateMB(DWORD pid) {
    double mb = 0;
    if (HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        PROCESS_MEMORY_COUNTERS_EX pmc{};
        pmc.cb = sizeof(pmc);
        if (GetProcessMemoryInfo(h, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) mb = pmc.PrivateUsage / 1048576.0;
        CloseHandle(h);
    }
    return mb;
}

// The same calls as deskicons' GetDesktopView.
static HRESULT ProbeDesktopView(ComPtr<IFolderView>& view) {
    ComPtr<IShellWindows> windows;
    HRESULT hr = CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&windows));
    if (FAILED(hr)) return hr;
    VARIANT loc{}, empty{};
    loc.vt = VT_I4;
    loc.lVal = CSIDL_DESKTOP;
    long hwnd = 0;
    ComPtr<IDispatch> disp;
    hr = windows->FindWindowSW(&loc, &empty, SWC_DESKTOP, &hwnd, SWFO_NEEDDISPATCH, &disp);
    if (hr != S_OK || !disp) return E_FAIL;
    ComPtr<IServiceProvider> sp;
    ComPtr<IShellBrowser> browser;
    ComPtr<IShellView> sv;
    if (FAILED(hr = disp.As(&sp)) || FAILED(hr = sp->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser))) ||
        FAILED(hr = browser->QueryActiveShellView(&sv)))
        return hr;
    return sv.As(&view);
}

static void TestExplorerMemory() {
    wprintf(L"\n== what DeskFrames' calls cost the desktop's explorer.exe (private memory) ==\n");
    const DWORD pid = DesktopExplorerPid();
    Check(pid != 0, L"desktop's explorer.exe: pid %lu, %.0f MB private", pid, PrivateMB(pid));
    auto measure = [&](const wchar_t* what, int n, const std::function<void()>& op) {
        Pump(2000);
        const double before = PrivateMB(pid);
        const ULONGLONG t0 = GetTickCount64();
        for (int i = 0; i < n; ++i) {
            op();
            if (i % 20 == 19) Pump(5);
        }
        const ULONGLONG took = GetTickCount64() - t0;
        Pump(3000);
        const double after = PrivateMB(pid);
        wprintf(L"  %-62s x%-4d %6llu ms   explorer %+8.1f MB  (%+7.1f KB per call)\n", what, n, took, after - before,
                (after - before) * 1024.0 / n);
        fflush(stdout);
    };
    measure(L"nothing (noise)", 1, [] {});
    measure(L"get the desktop's IFolderView (ShellWindows / FindWindowSW)", 200, [] {
        ComPtr<IFolderView> v;
        ProbeDesktopView(v);
    });
    ComPtr<IFolderView> view;
    std::vector<PidlPtr> pidls;
    if (SUCCEEDED(ProbeDesktopView(view))) {
        ComPtr<IEnumIDList> en;
        LPITEMIDLIST p = nullptr;
        if (SUCCEEDED(view->Items(SVGIO_ALLVIEW, IID_PPV_ARGS(&en))) && en)
            while (en->Next(1, &p, nullptr) == S_OK && p) pidls.emplace_back(p);
    }
    Check(!pidls.empty(), L"%zu desktop icons", pidls.size());
    measure(L"read every icon's position (one IFolderView, GetItemPosition)", 50, [&] {
        for (const auto& p : pidls) {
            POINT pt{};
            view->GetItemPosition(p.get(), &pt);
        }
    });
    measure(L"enumerate the desktop's icons (IFolderView::Items)", 50, [&] {
        ComPtr<IEnumIDList> en;
        LPITEMIDLIST p = nullptr;
        if (SUCCEEDED(view->Items(SVGIO_ALLVIEW, IID_PPV_ARGS(&en))) && en)
            while (en->Next(1, &p, nullptr) == S_OK && p) CoTaskMemFree(p);
    });
    measure(L"everything a sync reads (deskicons::ItemsInRect)", 50, [] { deskicons::ItemsInRect(RECT{-30000, -30000, 30000, 30000}); });
    measure(L"nothing again (noise)", 1, [] {});
}

// ---- with the real desktop (opt-in) --------------------------------------------------------------------
static void TestQuickHideIcons() {
    wprintf(L"\n== quick-hide with the desktop icons (real desktop, for a moment) ==\n");
    const DesktopWindows d = FindDesktopWindows();
    if (!d.listView || !IsWindowVisible(d.listView) || ExplorerHidesDesktopIcons()) { Check(false, L"desktop icons visible to start with"); return; }
    A().SetQuickHideOptions(true, true);
    A().SetQuickHidden(true);   // (Explorer's window is shown and hidden asynchronously)
    const bool hidden = PumpUntil([&] { return !IsWindowVisible(d.listView); }, 2000) && AppTest::HiddenList() == d.listView;
    A().SetQuickHidden(false);
    Check(hidden, L"the desktop icons were hidden with the frames");
    const bool back = PumpUntil([&] { return IsWindowVisible(d.listView) != FALSE; }, 2000) && !AppTest::HiddenList();
    Check(back, L"... and are back");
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

// Where a desktop icon is (screen coordinates of its cell), from a saved layout; false if it is not on the desktop.
static bool IconPos(const std::wstring& fullName, POINT& screen) {
    const std::wstring tmp = g_work + L"\\probe-layout.txt";
    if (deskicons::SaveLayout(tmp) < 0) return false;
    std::ifstream in(tmp, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const int n = MultiByteToWideChar(CP_UTF8, 0, bytes.data(), (int)bytes.size(), nullptr, 0);
    std::wstring text((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, bytes.data(), (int)bytes.size(), text.data(), n);
    const std::wstring want = fileops::FileNameOf(fullName);
    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find(L'\n', pos);
        if (eol == std::wstring::npos) eol = text.size();
        std::wstring line = text.substr(pos, eol - pos);
        pos = eol + 1;
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        const size_t t1 = line.find(L'\t'), t2 = t1 == std::wstring::npos ? std::wstring::npos : line.find(L'\t', t1 + 1);
        if (t2 == std::wstring::npos || _wcsicmp(line.substr(t2 + 1).c_str(), want.c_str()) != 0) continue;
        POINT p{_wtoi(line.substr(0, t1).c_str()), _wtoi(line.substr(t1 + 1, t2 - t1 - 1).c_str())};
        const DesktopWindows d = FindDesktopWindows();
        if (d.listView) ClientToScreen(d.listView, &p);
        screen = p;
        return true;
    }
    return false;
}

static double DistToRect(POINT p, const RECT& r) {
    const double dx = p.x < r.left ? r.left - p.x : (p.x > r.right ? p.x - r.right : 0);
    const double dy = p.y < r.top ? r.top - p.y : (p.y > r.bottom ? p.y - r.bottom : 0);
    return std::sqrt(dx * dx + dy * dy);
}

// This PC in a frame with a folder of its own: a DeskFrames link, the desktop icon hidden with Windows' own setting.
// Whatever happens, the setting and the icon's place are put back as they were.
static void TestSystemIconLink(Frame* f) {
    const std::wstring pc = L"::{20D04FE0-3AEA-1069-A2D8-08002B30309D}", clsid = L"{20D04FE0-3AEA-1069-A2D8-08002B30309D}";
    const wchar_t* key = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\HideDesktopIcons\\NewStartPanel";
    if (deskicons::CountPresent({shell::FoldKey(pc)}) != 1) {
        wprintf(L"  skip: This PC is not on the desktop\n");
        return;
    }
    auto readValue = [&](DWORD& v) { DWORD cb = sizeof(v); return RegGetValueW(HKEY_CURRENT_USER, key, clsid.c_str(), RRF_RT_REG_DWORD, nullptr, &v, &cb) == ERROR_SUCCESS; };
    DWORD before = 0;
    const bool had = readValue(before);
    const std::wstring layout = g_work + L"\\pc-before.txt";
    deskicons::SaveLayout(layout);
    POINT orig{};
    IconPos(pc, orig);
    const std::wstring folder = f->Settings().folder;
    A().TakeIntoFolder(f, {pc});
    const bool hidden = PumpUntil([&] { return Exists(folder + L"\\This PC.lnk") && deskicons::CountPresent({shell::FoldKey(pc)}) == 0; }, 5000);
    DWORD v = 0;
    const bool set = readValue(v) && v == 1;
    const auto noted = fileops::HiddenSystemIcons();
    Check(hidden && set && noted.size() == 1 && _wcsicmp(noted[0].c_str(), clsid.c_str()) == 0 && f->IsLinkFile(L"This PC.lnk"),
          L"This PC dropped in: a DeskFrames link in the frame, the desktop icon hidden by Windows' setting (noted first)");
    A().PutBackOnDesktop(f, {L"This PC.lnk"}, nullptr);
    const bool back = PumpUntil([&] { return deskicons::CountPresent({shell::FoldKey(pc)}) == 1 && !Exists(folder + L"\\This PC.lnk"); }, 5000);
    DWORD after = 0;
    const bool hasAfter = readValue(after);
    Check(back && hasAfter == had && (!had || after == before) && fileops::HiddenSystemIcons().empty() && !f->IsLinkFile(L"This PC.lnk"),
          L"put back: the link is gone, the setting is as it was (%s), the icon is back", had ? std::to_wstring(before).c_str() : L"none");
    // Cleanup, whatever happened above.
    readValue(after);
    if (!fileops::HiddenSystemIcons().empty() || (had && after != before)) {
        fileops::ShowSystemIcon(clsid);
        HKEY k = nullptr;
        if (had && RegOpenKeyExW(HKEY_CURRENT_USER, key, 0, KEY_SET_VALUE, &k) == ERROR_SUCCESS) {
            RegSetValueExW(k, clsid.c_str(), 0, REG_DWORD, reinterpret_cast<const BYTE*>(&before), sizeof(before));
            RegCloseKey(k);
        }
        fileops::NotifyDesktopIconsChanged();
        PumpUntil([&] { return deskicons::CountPresent({shell::FoldKey(pc)}) == 1; }, 3000);
    }
    // The icon was placed next to the frame, and that place is guarded for a few seconds (Explorer may move a
    // newly shown icon once more): only then can it go back to where it was.
    Pump(5000);
    std::ifstream in(layout, std::ios::binary);
    std::string line, keep = "; This PC\r\n";
    while (std::getline(in, line))
        if (line.find("20D04FE0") != std::string::npos) keep += line + "\n";
    in.close();
    WriteText(layout, keep);
    POINT was{}, now{};
    const bool hadPos = IconPos(pc, was);   // (next to the frame)
    const int restored = deskicons::RestoreLayout(layout);
    Pump(1500);
    const bool samePlace = IconPos(pc, now) && now.x == orig.x && now.y == orig.y;
    Check(restored == 1 && samePlace, L"This PC is back in its place %ld,%ld (it was put at %ld,%ld)", orig.x, orig.y,
          hadPos ? was.x : -1, hadPos ? was.y : -1);
}

static void TestOwnFoldersOnDesktop() {
    wprintf(L"\n== frames with a folder of their own, with the real desktop (DFTEST files, This PC) ==\n");
    A().Global().desktopStore = DesktopStore::Folder;
    Frame* f = A().CreateFrame(RECT{300, 650, 760, 930}, L"", FrameKind::DesktopItems);
    if (!f || !f->HasOwnFolder()) { Check(false, L"a frame with a folder of its own"); return; }
    const int id = f->Id();
    A().UpdateFrames(id, [](FrameSettings& s) { s.title = L"DFTEST Desk"; });
    f->RenameOwnFolder();
    const std::wstring folder = f->Settings().folder;
    PumpUntil([&] { return FrameTest::Loaded(f); }, 3000);
    const std::wstring desk = KnownFolderPath(FOLDERID_Desktop);
    const std::wstring one = desk + L"\\DFTEST-own 1.txt", two = desk + L"\\DFTEST-own 2.txt";
    for (const auto& p : {one, two}) {
        WriteText(p, "DeskFrames round 8 test file - safe to delete\r\n");
        g_testFiles.push_back(p);
    }
    const bool shown = PumpUntil([&] { return deskicons::CountPresent({shell::FoldKey(one), shell::FoldKey(two)}) == 2; }, 6000);
    Check(shown, L"two test files on the desktop");
    A().TakeIntoFolder(f, {one, two});
    const bool inFolder = PumpUntil([&] { return Exists(folder + L"\\DFTEST-own 1.txt") && Exists(folder + L"\\DFTEST-own 2.txt") && FrameTest::ItemCount(f) == 2; }, 6000);
    const bool offDesk = PumpUntil([&] { return deskicons::CountPresent({shell::FoldKey(one), shell::FoldKey(two)}) == 0; }, 4000);
    const std::wstring shownAfter = FrameTest::Shown(f);
    Check(inFolder && offDesk && !Exists(one) && shownAfter == L"DFTEST-own 1.txt | DFTEST-own 2.txt",
          L"dropped into the frame: the files are in its folder, their icons gone from the desktop (%s)", shownAfter.c_str());
    A().PutBackOnDesktop(f, {L"DFTEST-own 1.txt"}, nullptr);
    const bool back = PumpUntil([&] { return Exists(one) && deskicons::CountPresent({shell::FoldKey(one)}) == 1 && FrameTest::ItemCount(f) == 1; }, 6000);
    Pump(1500);   // (placed next to the frame)
    POINT at{};
    const bool found = IconPos(one, at);
    const double dist = found ? DistToRect(at, f->Settings().rect) : 1e9;
    Check(back && found && dist < 400, L"put back: on the desktop again, next to the frame (%.0f px away)", dist);

    // Sorting rules move new desktop files into the folder - an open file once it is closed.
    A().UpdateFrames(id, [](FrameSettings& s) { s.rules = L"DFTEST-ownrule*"; });
    const std::wstring r1 = desk + L"\\DFTEST-ownrule 1.txt", r2 = desk + L"\\DFTEST-ownrule 2.txt";
    WriteText(r1, "DeskFrames round 8 test file - safe to delete\r\n");
    g_testFiles.push_back(r1);
    const bool ruled = PumpUntil([&] { return Exists(folder + L"\\DFTEST-ownrule 1.txt") && !Exists(r1); }, 10000);
    Check(ruled, L"a new matching desktop file moved into the frame's folder by itself");
    HANDLE h = CreateFileW(r2.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    g_testFiles.push_back(r2);
    DWORD written = 0;
    WriteFile(h, "being written", 13, &written, nullptr);
    Pump(4000);
    const bool waited = Exists(r2) && !Exists(folder + L"\\DFTEST-ownrule 2.txt");
    CloseHandle(h);
    const bool after = PumpUntil([&] { return Exists(folder + L"\\DFTEST-ownrule 2.txt"); }, 8000);
    Check(waited && after, L"... a file still being written waits on the desktop, and moves once it is closed (%d, %d)", waited, after);
    const std::wstring s1 = desk + L"\\DFTEST-ownsort 1.txt";
    WriteText(s1, "DeskFrames round 8 test file - safe to delete\r\n");
    g_testFiles.push_back(s1);
    Pump(2500);
    const bool stayed = Exists(s1);
    A().UpdateFrames(id, [](FrameSettings& s) { s.rules = L"DFTEST-ownrule*; DFTEST-ownsort*"; });
    const int n = A().SortDesktopNow();
    const bool sorted = PumpUntil([&] { return Exists(folder + L"\\DFTEST-ownsort 1.txt"); }, 6000);
    Check(stayed && n == 1 && sorted, L"\"Sort now\" after a new rule moved exactly that one file (%d)", n);
    A().UpdateFrames(id, [](FrameSettings& s) { s.rules.clear(); });

    TestSystemIconLink(f);

    // Removed, putting everything back: the files are on the desktop, laid out where the frame was; the folder goes.
    PumpUntil([&] { return FrameTest::ItemCount(f) == 4; }, 3000);
    AppTest::RecordRemoval({f});   // (as when the user removes it: Undo is offered)
    AppTest::RemoveNow(id, true);
    const bool allBack = PumpUntil([&] { return Exists(two) && Exists(r1) && Exists(r2) && Exists(s1); }, 8000);
    Check(allBack && !ById(id) && !fileops::FolderExists(folder), L"removed with \"put back\": its 4 files are on the desktop, its folder is gone");
    Pump(2000);

    // Undo: the frame comes back, and its files go back into its folder.
    const bool undone = A().UndoRemove();
    Frame* u = ById(id);
    const bool filesBack = undone && u && PumpUntil([&] {
        return Exists(folder + L"\\DFTEST-own 2.txt") && Exists(folder + L"\\DFTEST-ownrule 1.txt") && Exists(folder + L"\\DFTEST-ownrule 2.txt") &&
               Exists(folder + L"\\DFTEST-ownsort 1.txt") && !Exists(two) && !Exists(s1);
    }, 8000) && PumpUntil([&] { return FrameTest::Loaded(u) && FrameTest::ItemCount(u) == 4; }, 5000);
    Check(filesBack, L"Undo: the frame is back with its 4 files in its folder (%s)", u ? FrameTest::Shown(u).c_str() : L"no frame");
    if (u) {   // (and out again: the files end on the desktop, where the clean-up deletes them)
        AppTest::RemoveNow(id, true);
        PumpUntil([&] { return Exists(two) && Exists(r1) && Exists(r2) && Exists(s1); }, 8000);
        Pump(2000);
    }
    A().Global().desktopStore = DesktopStore::Desktop;
}

// Switching where desktop item frames keep their files, both ways: nothing lost, the order kept.
static void TestConversion() {
    wprintf(L"\n== switching where a desktop item frame keeps its files (DFTEST files) ==\n");
    A().Global().desktopStore = DesktopStore::Desktop;
    Frame* f = A().CreateFrame(RECT{300, 650, 760, 930}, L"", FrameKind::DesktopItems);
    if (!f || !f->KeepsFilesOnDesktop()) { Check(false, L"a frame that keeps its files on the desktop"); return; }
    const int id = f->Id();
    A().UpdateFrames(id, [](FrameSettings& s) { s.title = L"DFTEST Convert"; });
    const std::wstring desk = KnownFolderPath(FOLDERID_Desktop);
    std::vector<std::wstring> paths;
    for (int i = 1; i <= 3; ++i) {
        const std::wstring p = desk + L"\\DFTEST-conv " + std::to_wstring(i) + L".txt";
        WriteText(p, "DeskFrames round 8 test file - safe to delete\r\n");
        g_testFiles.push_back(p);
        paths.push_back(p);
    }
    std::vector<std::wstring> keys;
    for (const auto& p : paths) keys.push_back(shell::FoldKey(p));
    PumpUntil([&] { return deskicons::CountPresent(keys) == 3; }, 6000);
    A().AssignDesktopItems(f, {paths[2], paths[0], paths[1]});
    PumpUntil([&] { return FrameTest::ItemCount(f) == 3; }, 4000);
    const std::wstring order = L"DFTEST-conv 3.txt | DFTEST-conv 1.txt | DFTEST-conv 2.txt";
    const std::wstring shown0 = FrameTest::Shown(f);
    Check(shown0 == order, L"it holds 3 desktop files: %s", shown0.c_str());

    AppTest::Convert(id, DesktopStore::Folder);
    const std::wstring folder = f->Settings().folder;
    const bool moved = PumpUntil([&] { return f->HasOwnFolder() && FrameTest::ItemCount(f) == 3 && fileops::FolderContents(folder).size() == 3; }, 8000);
    const std::wstring shown1 = FrameTest::Shown(f);
    Check(moved && shown1 == order && !Exists(paths[0]) && f->Settings().items.size() == 3,
          L"→ its own folder: the files moved into %s, same order (%s)", folder.c_str(), shown1.c_str());

    AppTest::Convert(id, DesktopStore::Desktop);
    const bool back = PumpUntil([&] { return f->KeepsFilesOnDesktop() && FrameTest::ItemCount(f) == 3 && Exists(paths[0]) && Exists(paths[2]); }, 8000);
    const std::wstring shown2 = FrameTest::Shown(f);
    const auto held = A().ManagedSnapshot();
    Check(back && shown2 == order && held->count(keys[0]) && held->count(keys[2]) && !fileops::FolderExists(folder),
          L"→ back on the desktop: the files are there and held (hidden), same order, the folder is gone (%s)", shown2.c_str());
    A().RemoveFrame(f, false);
    PumpUntil([&] { return !ById(id); }, 3000);
    Pump(1500);
}

// ---- the Explorer add-in (opt-in: it goes into the real explorer.exe) ------------------------------------
static ComPtr<IShellView> DesktopShellView() {
    ComPtr<IShellWindows> windows;
    ComPtr<IShellView> sv;
    if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&windows)))) return sv;
    VARIANT loc{}, empty{};
    loc.vt = VT_I4;
    loc.lVal = CSIDL_DESKTOP;
    long hwnd = 0;
    ComPtr<IDispatch> disp;
    ComPtr<IServiceProvider> sp;
    ComPtr<IShellBrowser> browser;
    if (windows->FindWindowSW(&loc, &empty, SWC_DESKTOP, &hwnd, SWFO_NEEDDISPATCH, &disp) == S_OK && disp && SUCCEEDED(disp.As(&sp)) &&
        SUCCEEDED(sp->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser))))
        browser->QueryActiveShellView(&sv);
    return sv;
}

static void RefreshDesktop() {
    if (ComPtr<IShellView> sv = DesktopShellView()) sv->Refresh();
}

// Is a desktop icon on the visible desktop (not parked)? Fast enough to ask every 10 ms (the view and the item id are
// kept, and looked up again after a refresh).
struct IconWatch {
    std::wstring full;
    ComPtr<IFolderView> view;
    PidlPtr child;
    bool Visible() {
        if (!view) {
            ComPtr<IShellView> sv = DesktopShellView();
            if (!sv || FAILED(sv.As(&view))) return false;
        }
        if (!child) {
            ComPtr<IShellFolder> desk;
            ComPtr<IEnumIDList> en;
            SHGetDesktopFolder(&desk);
            LPITEMIDLIST p = nullptr;
            if (desk && SUCCEEDED(view->Items(SVGIO_ALLVIEW, IID_PPV_ARGS(&en))) && en)
                while (!child && en->Next(1, &p, nullptr) == S_OK && p) {
                    PidlPtr pp(p);
                    if (shell::FoldKey(shell::NameOf(desk.Get(), pp.get(), SHGDN_FORPARSING)) == shell::FoldKey(full)) child = std::move(pp);
                }
            if (!child) return false;
        }
        POINT pt{};
        if (FAILED(view->GetItemPosition(child.get(), &pt))) {
            child.reset();
            view.Reset();
            return false;
        }
        RECT rc{};
        const DesktopWindows d = FindDesktopWindows();
        return d.listView && GetClientRect(d.listView, &rc) && pt.x < rc.right;
    }
};

static bool OnVisibleDesktop(const std::wstring& full) {
    IconWatch w{full};
    return w.Visible();
}

// A second DeskFrames (the built one, with a config in the work folder) holds a test icon with its own add-in, and
// is ended by force: the add-in's watchdog notices and shows every icon again.
static void TestWatchdog() {
    const std::wstring exe = fileops::ParentOf(fileops::ParentOf(ModulePath())) + L"\\bin\\DeskFrames.exe";
    const std::wstring dir = g_work + L"\\second";
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    const std::wstring desk = KnownFolderPath(FOLDERID_Desktop);
    const std::wstring w = desk + L"\\DFTEST-addin watchdog.txt";
    WriteText(w, "DeskFrames round 8 test file - safe to delete\r\n");
    g_testFiles.push_back(w);
    PumpUntil([&] { return deskicons::CountPresent({shell::FoldKey(w)}) == 1; }, 6000);
    Pump(1500);
    const std::wstring cfg = dir + L"\\config.ini";
    WriteText(cfg, Utf8(L"[General]\r\nDrawToCreate=0\r\nPushIcons=0\r\nWelcomed=1\r\nCheckForUpdates=0\r\nLastVersion=" DF_VERSION_STR
                        L"\r\nDesktopStore=desktop\r\nStoreTipShown=1\r\nMonitorLayouts=0\r\nExplorerAddinLog=1\r\nNotesHotkey=\r\n\r\n[Frame1]\r\nKind=desktop\r\n"
                        L"Store=desktop\r\nFolder=\r\nItem=" + w + L"\r\nTitle=DFTEST watchdog\r\nRect=320,660,720,900\r\n"));
    std::wstring cmd = L"\"" + exe + L"\" /config \"" + cfg + L"\" /log";
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi)) {
        Check(false, L"second DeskFrames started (%s)", exe.c_str());
        return;
    }
    const bool hidden = PumpUntil([&] { return !OnVisibleDesktop(w); }, 10000);
    Pump(1000);
    TerminateProcess(pi.hProcess, 1);
    WaitForSingleObject(pi.hProcess, 5000);
    const ULONGLONG t0 = GetTickCount64();
    const bool back = PumpUntil([&] { return OnVisibleDesktop(w); }, 8000);
    const ULONGLONG took = GetTickCount64() - t0;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    Check(hidden && back && took <= 4000, L"another DeskFrames ended by force: its add-in shows the icon it hid again (hidden %d, back after %llu ms)",
          hidden, took);
}

static void TestAddin() {
    wprintf(L"\n== the Explorer add-in (in the real explorer.exe; test icons held) ==\n");
    const std::wstring off = A().IconHidingStatus();
    Check(!A().AddinAttached() && off.find(L"turned off") != std::wstring::npos, L"ExplorerAddin=0: not attached, icons are parked (\"%s\")", off.c_str());
    A().Global().explorerAddin = true;
    A().Global().explorerAddinLog = true;
    A().UpdateAddin();
    const std::wstring on = A().IconHidingStatus();
    Check(A().AddinAttached(), L"turned on: attached (\"%s\")", on.c_str());
    Frame* inbox = ById(3);
    if (!A().AddinAttached() || !inbox) return;
    const std::wstring desk = KnownFolderPath(FOLDERID_Desktop);
    const std::wstring p = desk + L"\\DFTEST-addin held.txt";
    WriteText(p, "DeskFrames round 8 test file - safe to delete\r\n");
    g_testFiles.push_back(p);
    PumpUntil([&] { return deskicons::CountPresent({shell::FoldKey(p)}) == 1; }, 6000);
    Pump(1500);
    A().AssignDesktopItems(inbox, {p});
    const bool parked = PumpUntil([&] { return !OnVisibleDesktop(p) && explorer_addin::Probe(addin::ProbeHeldVisible) == 0; }, 4000);
    Check(parked, L"a held icon: hidden by the add-in");
    // F5: Explorer puts it back where it remembers it; the add-in never lets it be painted and parks it again.
    const LRESULT skipped0 = explorer_addin::Probe(addin::ProbeHeldSkipped);
    IconWatch watch{p};
    RefreshDesktop();
    int seen = 0, samples = 0;
    const ULONGLONG until = GetTickCount64() + 1500;
    while (GetTickCount64() < until) {
        ++samples;
        if (watch.Visible()) ++seen;
        Pump(10);
    }
    const LRESULT skipped = explorer_addin::Probe(addin::ProbeHeldSkipped) - skipped0;
    // (Explorer may put it on the desktop for a moment - the add-in parks it again in the same message cycle and it
    // is not painted there; sampled from outside every 10 ms.)
    Check(explorer_addin::Probe(addin::ProbeHeldVisible) == 0 && seen <= 3,
          L"F5: the held icon is parked again at once, never painted (at a visible spot in %d of %d samples; %ld paint(s) of it skipped)", seen,
          samples, (long)skipped);
    const LRESULT all = explorer_addin::Probe(addin::ProbeSelectAll);
    const LRESULT heldSel = explorer_addin::Probe(addin::ProbeHeldSelected);
    explorer_addin::Probe(addin::ProbeSelectNone);
    Check(all > 0 && heldSel == 0, L"Ctrl+A selects %ld icons, not the held one", (long)all);
    // Put back: the add-in lets go of it first, then it is placed next to the frame.
    A().ReleaseDesktopItems(inbox, {p}, nullptr);
    const bool shown = PumpUntil([&] { return OnVisibleDesktop(p); }, 5000);
    Check(shown, L"put back on the desktop: shown again");
    TestWatchdog();
    A().Global().explorerAddin = false;
    A().UpdateAddin();
    Check(!A().AddinAttached(), L"turned off again: the add-in lets go of the desktop");
}

int wmain(int argc, wchar_t** argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (argc < 2) {
        wprintf(L"usage: features_test <empty work folder> [safe|desktop|windows|addin|explorer|changes|names]\n");
        return 2;
    }
    g_work = argv[1];
    const std::wstring phase = argc > 2 ? argv[2] : L"safe";
    if (fileops::FolderExists(g_work) && !fileops::FolderContents(g_work).empty()) {   // a run's leftovers change the results
        wprintf(L"the work folder must be empty (or not exist yet): %s\n", g_work.c_str());
        return 2;
    }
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
    if (phase != L"changes") WriteText(marker, "12345");   // as if an earlier run had crashed

    if (phase == L"explorer") {   // measurements only: no app, no frames
        if (FAILED(OleInitialize(nullptr))) return 1;
        TestExplorerMemory();
        OleUninitialize();
        wprintf(L"\nRESULT: %d passed, %d failed\n", g_pass, g_fail);
        return g_fail ? 1 : 0;
    }

    TestShortcuts();
    TestRules();
    TestDoubleClick();
    TestLayoutFiles();
    TestFolderNames();
    TestStoreConfig();

    if (FAILED(OleInitialize(nullptr))) return 1;
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES | ICC_BAR_CLASSES | ICC_WIN95_CLASSES};
    InitCommonControlsEx(&icc);
    App& app = App::Get();
    if (!app.Init(GetModuleHandleW(nullptr))) { wprintf(L"Init failed\n"); return 1; }
    Pump(800);
    if (phase == L"changes") {   // only: files leaving a frame's folder, slow clicks
        TestFolderChanges(data);
        TestClickRename(data);
        app.Shutdown();
        OleUninitialize();
        wprintf(L"\nRESULT: %d passed, %d failed\n", g_pass, g_fail);
        return g_fail ? 1 : 0;
    }
    if (phase == L"names") {   // only: letters the label font lacks, new items named
        TestLabelFonts(data);
        TestNewItems(data);
        app.Shutdown();
        OleUninitialize();
        wprintf(L"\nRESULT: %d passed, %d failed\n", g_pass, g_fail);
        return g_fail ? 1 : 0;
    }
    TestCrashMarker(marker);
    TestQuickHide();
    TestPeek();
    TestShortcutRegistration();
    TestRuleTargets();
    TestLayouts();
    TestMonitorPlaces();
    TestSpecialFolders(data);
    TestOpenOnDoubleClick(data);
    TestTyping(data);
    TestFolderChanges(data);
    TestClickRename(data);
    TestFilters(data);
    TestLabels(data);
    TestUndoRemove(data);
    TestCleanup();
    TestSeveralFolders(data);
    TestTitleAndNote(data);
    TestGroupsAndPanel(data);
    TestEffects(data);
    TestRecycleBin(data);
    TestNewFrameChoices();
    TestDrawMenu();
    TestMoveMenu();
    TestOwnFolders();
    TestLabelFonts(data);
    TestNewItems(data);
    TestSettingsPages();
    if (phase == L"windows") TestOpenWindows(data);
    if (phase == L"addin") TestAddin();
    if (phase == L"desktop") {
        TestQuickHideIcons();
        TestRulesOnDesktop();
        TestOwnFoldersOnDesktop();
        TestConversion();
    }
    wprintf(L"\n== shutdown ==\n");
    app.Shutdown();
    for (const auto& f : g_testFiles) DeleteFileW(f.c_str());
    Check(!FileExists(marker), L"a normal exit removes the running marker");
    OleUninitialize();
    wprintf(L"\nRESULT: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
