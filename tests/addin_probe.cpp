// DeskFrames - the Explorer add-in in the real explorer.exe (plan-round8.md 6.8: the experiment before the add-in
// does anything; then its checks). Links the app sources (replaces main.cpp); does not start the app.
//
// Usage: addin_probe.exe <empty work folder> [log|hold|baseline]
//   log       attaches with nothing held: only logs what Explorer does with the desktop icons - F5, a new file, a file
//             moved into a folder, Ctrl+A, arrow keys, typing a name - to %TEMP%\DeskFramesExplorer.log (printed).
//   hold      also holds a test file on the desktop ("DFTEST-probe hidden.txt") and checks that it is never painted
//             during those, never selected by Ctrl+A, never focused by arrow keys or typing.
//   baseline  no add-in: the test file is parked from outside, as DeskFrames 1.4 does - how long it is shown.
// A copy of the add-in (in the work folder) stays loaded in Explorer, idle, until Explorer restarts. Test files on
// the desktop are deleted at the end. Back up the icon layout first: DeskFrames.exe /icons-save <file>
#include "common.h"
#include "explorer_addin.h"
#include "addin_protocol.h"
#include "desktop.h"
#include "desktopicons.h"
#include "shell.h"
#include "fileops.h"
#include <cstdio>
#include <cstdarg>
#include <fstream>

static int g_pass = 0, g_fail = 0;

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
    while (GetTickCount64() < end) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        Sleep(5);
    }
}

static void WriteText(const std::wstring& path, const std::string& text) {
    std::ofstream o(path, std::ios::binary);
    o << text;
}

// The desktop's own view (cross-process), as deskicons uses it.
static HRESULT DesktopView(ComPtr<IFolderView>& view, ComPtr<IShellView>* sv = nullptr) {
    ComPtr<IShellWindows> windows;
    HRESULT hr = CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&windows));
    if (FAILED(hr)) return hr;
    VARIANT loc{}, empty{};
    loc.vt = VT_I4;
    loc.lVal = CSIDL_DESKTOP;
    long hwnd = 0;
    ComPtr<IDispatch> disp;
    if (windows->FindWindowSW(&loc, &empty, SWC_DESKTOP, &hwnd, SWFO_NEEDDISPATCH, &disp) != S_OK || !disp) return E_FAIL;
    ComPtr<IServiceProvider> sp;
    ComPtr<IShellBrowser> browser;
    ComPtr<IShellView> view0;
    if (FAILED(hr = disp.As(&sp)) || FAILED(hr = sp->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser))) ||
        FAILED(hr = browser->QueryActiveShellView(&view0)))
        return hr;
    if (sv) *sv = view0;
    return view0.As(&view);
}

// The item id the desktop's view knows a file by.
static PidlPtr DesktopChild(IFolderView* view, const std::wstring& full) {
    ComPtr<IShellFolder> desk;
    SHGetDesktopFolder(&desk);
    ComPtr<IEnumIDList> en;
    if (!desk || FAILED(view->Items(SVGIO_ALLVIEW, IID_PPV_ARGS(&en))) || !en) return nullptr;
    LPITEMIDLIST p = nullptr;
    while (en->Next(1, &p, nullptr) == S_OK && p) {
        PidlPtr pp(p);
        if (shell::FoldKey(shell::NameOf(desk.Get(), pp.get(), SHGDN_FORPARSING)) == shell::FoldKey(full)) return pp;
    }
    return nullptr;
}

// Samples where an icon is while `ms` pass: how often it was on the visible desktop, and how often it was there at all.
struct Samples { int visible = 0, present = 0, total = 0; };
static Samples Watch(const std::wstring& full, DWORD ms, HWND listView) {
    Samples s;
    ComPtr<IFolderView> view;
    PidlPtr child;
    const ULONGLONG end = GetTickCount64() + ms;
    while (GetTickCount64() < end) {
        ++s.total;
        if (!view && FAILED(DesktopView(view))) { Sleep(10); continue; }
        if (!child) child = DesktopChild(view.Get(), full);
        POINT pt{};
        if (child && SUCCEEDED(view->GetItemPosition(child.get(), &pt))) {
            ++s.present;
            RECT rc{};
            GetClientRect(listView, &rc);
            if (pt.x < rc.right) ++s.visible;
        } else {
            child.reset();   // (re-added by a refresh: look it up again)
            view.Reset();
        }
        Sleep(10);
    }
    return s;
}

int wmain(int argc, wchar_t** argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (argc < 2) {
        wprintf(L"usage: addin_probe <empty work folder> [log|hold|baseline]\n");
        return 2;
    }
    const std::wstring work = argv[1];
    const std::wstring mode = argc > 2 ? argv[2] : L"log";
    const bool hold = mode == L"hold", baseline = mode == L"baseline";
    const bool watch = hold || baseline;   // a held test icon is watched
    if (fileops::FolderExists(work) && !fileops::FolderContents(work).empty()) {
        wprintf(L"the work folder must be empty (or not exist yet): %s\n", work.c_str());
        return 2;
    }
    SHCreateDirectoryExW(nullptr, work.c_str(), nullptr);
    EnableLog(true);
    if (FAILED(OleInitialize(nullptr))) return 1;

    // A copy of the add-in for Explorer: the copy stays loaded there (pinned), so the build output is never locked.
    const std::wstring src = fileops::ParentOf(fileops::ParentOf(ModulePath())) + L"\\bin\\DeskFramesExplorer.dll";
    const std::wstring dll = work + L"\\DeskFramesExplorer-probe-" + std::to_wstring(GetTickCount64()) + L".dll";
    Check(CopyFileW(src.c_str(), dll.c_str(), TRUE) != FALSE, L"add-in copied for Explorer: %s", dll.c_str());
    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    const std::wstring logFile = std::wstring(temp) + L"DeskFramesExplorer.log";
    DeleteFileW(logFile.c_str());

    const DesktopWindows d = FindDesktopWindows();
    Check(d.listView != nullptr, L"desktop list view %p (style 0x%08lx)", (void*)d.listView, (unsigned long)GetWindowLongPtrW(d.listView, GWL_STYLE));
    if (!d.listView) return 1;
    const std::wstring desk = KnownFolderPath(FOLDERID_Desktop);
    const std::wstring probe = desk + L"\\DFTEST-probe.txt", hidden = desk + L"\\DFTEST-probe hidden.txt", fresh = desk + L"\\DFTEST-probe new.txt";
    std::vector<std::wstring> files{probe};
    if (watch) files.push_back(hidden);
    for (const auto& f : files) WriteText(f, "DeskFrames round 8 add-in test file - safe to delete\r\n");
    std::vector<std::wstring> keys;
    for (const auto& f : files) keys.push_back(shell::FoldKey(f));
    const ULONGLONG t0 = GetTickCount64();
    while (deskicons::CountPresent(keys) < (int)keys.size() && GetTickCount64() - t0 < 6000) Pump(100);
    Pump(1500);   // (Explorer places new icons)

    if (baseline) {   // no add-in: the test icon parked from outside, as DeskFrames 1.4 does
        wprintf(L"\n== baseline: parked from outside (no add-in) ==\n");
        const int n = deskicons::Sync({}, {}, false, [&]() { return std::make_shared<const deskicons::KeySet>(deskicons::KeySet{keys[1]}); },
                                      std::wstring());
        Check(n == 1, L"the test icon is parked (%d)", n);
    } else {
        wprintf(L"\n== attach (%s) ==\n", hold ? L"holding a test file" : L"logging only, nothing held");
        const ULONGLONG ta = GetTickCount64();
        const bool attached = explorer_addin::Start(d.listView, dll, true);
        Check(attached, L"attached in %llu ms (%s)", GetTickCount64() - ta, explorer_addin::Note().c_str());
        if (!attached) {
            for (const auto& f : files) DeleteFileW(f.c_str());
            OleUninitialize();
            return 1;
        }
        explorer_addin::Probe(addin::ProbeListItems);
        if (hold) {
            const bool updated = explorer_addin::Update({shell::FoldKey(hidden)});
            const LRESULT visible = explorer_addin::Probe(addin::ProbeHeldVisible);
            Check(updated && visible == 0, L"the held test icon is parked by the add-in (update %d, visible %ld)", updated, (long)visible);
        }
    }

    // The desktop changing: what used to show held icons for a moment. Each step reports how long the held icon was at
    // a visible spot (sampled from outside every 10 ms) - and, with the add-in, that it was never painted there.
    const std::wstring folder = desk + L"\\DFTEST-probe folder";
    auto step = [&](const wchar_t* what, const std::function<void()>& act, DWORD watchMs) {
        wprintf(L"\n== %s ==\n", what);
        const LRESULT skipped0 = hold ? explorer_addin::Probe(addin::ProbeHeldSkipped) : 0;
        const LRESULT reparked0 = hold ? explorer_addin::Probe(addin::ProbeReparked) : 0;
        act();
        const Samples s = watch ? Watch(hidden, watchMs, d.listView) : Samples{};
        if (!watch) Pump(watchMs);
        if (!watch) { Check(true, L"done"); return; }
        if (hold) {
            const LRESULT skipped = explorer_addin::Probe(addin::ProbeHeldSkipped) - skipped0, reparked = explorer_addin::Probe(addin::ProbeReparked) - reparked0;
            const LRESULT visibleNow = explorer_addin::Probe(addin::ProbeHeldVisible);
            Note(L"held icon at a visible spot in %d of %d samples - not painted there (%ld paint(s) skipped), parked again %ld time(s)", s.visible, s.total,
                 (long)skipped, (long)reparked);
            Check(visibleNow == 0 && s.present > 0, L"the held icon is parked, it was never painted");
        } else {   // baseline: parked from outside, as DeskFrames 1.4 does
            Note(L"held icon at a visible spot in %d of %d samples (it is painted there: what flashes)", s.visible, s.total);
            deskicons::Sync({}, {}, false, [&]() { return std::make_shared<const deskicons::KeySet>(deskicons::KeySet{shell::FoldKey(hidden)}); },
                            std::wstring());   // (parked again for the next step)
            Check(true, L"measured");
        }
    };
    step(L"F5 through the desktop's view (IShellView::Refresh)", [&] {
        ComPtr<IFolderView> view;
        ComPtr<IShellView> sv;
        if (SUCCEEDED(DesktopView(view, &sv)) && sv) sv->Refresh();
    }, 2500);
    step(L"F5 key on the desktop", [&] {
        PostMessageW(d.listView, WM_KEYDOWN, VK_F5, 1);
        PostMessageW(d.listView, WM_KEYUP, VK_F5, 0xC0000001);
    }, 2500);
    step(L"a new file on the desktop", [&] { WriteText(fresh, "DeskFrames round 8 add-in test file - safe to delete\r\n"); }, 2500);
    step(L"that file moved into a desktop folder (Explorer's way: the shell's copy engine)", [&] {
        SHCreateDirectoryExW(nullptr, folder.c_str(), nullptr);
        Pump(800);
        ComPtr<IFileOperation> op;
        ComPtr<IShellItem> from, to;
        if (SUCCEEDED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&op))) &&
            SUCCEEDED(SHCreateItemFromParsingName(fresh.c_str(), nullptr, IID_PPV_ARGS(&from))) &&
            SUCCEEDED(SHCreateItemFromParsingName(folder.c_str(), nullptr, IID_PPV_ARGS(&to)))) {
            op->SetOperationFlags(FOF_NO_UI);
            op->MoveItem(from.Get(), to.Get(), nullptr, nullptr);
            op->PerformOperations();
        }
    }, 2500);
    step(L"the folder deleted", [&] {
        DeleteFileW((folder + L"\\DFTEST-probe new.txt").c_str());
        RemoveDirectoryW(folder.c_str());
        SHChangeNotify(SHCNE_RMDIR, SHCNF_PATHW, folder.c_str(), nullptr);
    }, 2500);

    if (baseline) {   // (no add-in: keys and Ctrl+A would reach the parked icon - known; nothing more to measure)
        DeleteFileW(fresh.c_str());
        for (const auto& f : files) DeleteFileW(f.c_str());
        Pump(1000);
        OleUninitialize();
        wprintf(L"\nRESULT: %d passed, %d failed\n", g_pass, g_fail);
        return g_fail ? 1 : 0;
    }

    wprintf(L"\n== Ctrl+A, arrow keys, typing a name ==\n");
    {
        const LRESULT all = explorer_addin::Probe(addin::ProbeSelectAll);
        const LRESULT heldSel = explorer_addin::Probe(addin::ProbeHeldSelected);
        explorer_addin::Probe(addin::ProbeSelectNone);
        Check(all > 0 && (!hold || heldSel == 0), L"Ctrl+A selected %ld icons, %ld of them held", (long)all, (long)heldSel);
        int focusHeld = 0;
        for (WPARAM vk : {(WPARAM)VK_HOME, (WPARAM)VK_DOWN, (WPARAM)VK_DOWN, (WPARAM)VK_RIGHT, (WPARAM)VK_RIGHT, (WPARAM)VK_END, (WPARAM)VK_UP,
                          (WPARAM)VK_LEFT, (WPARAM)VK_RIGHT, (WPARAM)VK_RIGHT, (WPARAM)VK_RIGHT}) {
            PostMessageW(d.listView, WM_KEYDOWN, vk, 1);
            PostMessageW(d.listView, WM_KEYUP, vk, 0xC0000001);
            Pump(120);
            focusHeld += (int)(explorer_addin::Probe(addin::ProbeFocusIsHeld) == 1);
        }
        Check(!hold || focusHeld == 0, L"arrow keys: the focus was on a held icon %d time(s)", focusHeld);
        int typedHeld = 0;
        for (const wchar_t* text : {L"DFTEST-probe h", L"DFTEST-probe"}) {
            Pump(1200);   // (a pause ends the previous incremental search)
            for (const wchar_t* c = text; *c; ++c) {
                PostMessageW(d.listView, WM_CHAR, (WPARAM)*c, 1);
                Pump(30);
            }
            Pump(300);
            typedHeld += (int)(explorer_addin::Probe(addin::ProbeFocusIsHeld) == 1);
        }
        explorer_addin::Probe(addin::ProbeSelectNone);
        Check(!hold || typedHeld == 0, L"typing names: the focus landed on a held icon %d time(s)", typedHeld);
    }

    wprintf(L"\n== bonus: IFolderView::SelectAndPositionItems from inside Explorer ==\n");
    {
        const LRESULT moved = explorer_addin::Probe(addin::ProbePositionTest);
        Note(L"SelectAndPositionItems on DFTEST-probe.txt: %s", moved == 1 ? L"moved it" : moved == 0 ? L"did not move it" : L"not tried");
        explorer_addin::Probe(addin::ProbeSelectNone);
    }

    wprintf(L"\n== detach ==\n");
    if (hold) explorer_addin::Update({});
    explorer_addin::Stop();
    Check(!explorer_addin::Attached(), L"detached");
    DeleteFileW(fresh.c_str());
    for (const auto& f : files) DeleteFileW(f.c_str());
    Pump(1000);

    wprintf(L"\n== the add-in's log (%s) ==\n", logFile.c_str());
    std::ifstream in(logFile, std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const int n = MultiByteToWideChar(CP_UTF8, 0, line.data(), (int)line.size(), nullptr, 0);
        std::wstring w((size_t)n, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, line.data(), (int)line.size(), w.data(), n);
        wprintf(L"  | %s\n", w.c_str());
    }
    OleUninitialize();
    wprintf(L"\nRESULT: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
