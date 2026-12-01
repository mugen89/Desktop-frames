// DeskFrames - folder frames for the Windows desktop.
//   DeskFrames.exe                 start (or, if already running, show the frames)
//   DeskFrames.exe /exit           ask a running instance to save and exit
//   DeskFrames.exe /settings       open the settings window (also: launching it again while it runs)
//   DeskFrames.exe /config <file>  use a different settings file (testing / portable use)
//   DeskFrames.exe /icons-save <file> | /icons-restore <file>   back up / restore desktop icon positions
#include "app.h"
#include "frame.h"
#include "desktopicons.h"

int WINAPI wWinMain(_In_ HINSTANCE inst, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);   // normally set by the manifest

    bool exitRequest = false, settingsRequest = false;
    std::wstring iconsSave, iconsRestore;
    int argc = 0;
    if (LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
        for (int i = 1; i < argc; ++i) {
            if (_wcsicmp(argv[i], L"/icons-save") == 0 && i + 1 < argc) iconsSave = argv[++i];
            else if (_wcsicmp(argv[i], L"/icons-restore") == 0 && i + 1 < argc) iconsRestore = argv[++i];
            else if (_wcsicmp(argv[i], L"/exit") == 0 || _wcsicmp(argv[i], L"-exit") == 0) exitRequest = true;
            else if (_wcsicmp(argv[i], L"/settings") == 0 || _wcsicmp(argv[i], L"-settings") == 0) settingsRequest = true;
            else if (_wcsicmp(argv[i], L"/log") == 0 || _wcsicmp(argv[i], L"-log") == 0) EnableLog(true);
            else if ((_wcsicmp(argv[i], L"/config") == 0 || _wcsicmp(argv[i], L"-config") == 0) && i + 1 < argc) {
                Config::SetFilePathOverride(argv[++i]);
                // Isolate this instance from the installed one (and from other config files).
                std::wstring path = Config::FilePath();
                CharLowerBuffW(path.data(), (DWORD)path.size());
                wchar_t suffix[24];
                swprintf_s(suffix, L".%08X", (unsigned)std::hash<std::wstring>{}(path));
                SetInstanceSuffix(suffix);
            }
        }
        LocalFree(argv);
    }
    // Desktop icon layout backup / restore - runs and exits without starting the app.
    if (!iconsSave.empty() || !iconsRestore.empty()) {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        const int n = !iconsSave.empty() ? deskicons::SaveLayout(iconsSave) : deskicons::RestoreLayout(iconsRestore);
        if (SUCCEEDED(hr)) CoUninitialize();
        return n < 0 ? 1 : 0;
    }

    HANDLE mutex = CreateMutexW(nullptr, FALSE, MutexName().c_str());
    const bool alreadyRunning = mutex && GetLastError() == ERROR_ALREADY_EXISTS;
    if (alreadyRunning || exitRequest) {
        if (HWND other = FindWindowW(ControllerClassName().c_str(), nullptr)) {
            if (exitRequest) {
                PostMessageW(other, WM_CLOSE, 0, 0);
            } else {
                DWORD pid = 0;
                GetWindowThreadProcessId(other, &pid);
                AllowSetForegroundWindow(pid);
                PostMessageW(other, WM_DF_ACTIVATEINSTANCE, settingsRequest ? 1 : 0, 0);
            }
        }
        if (mutex) CloseHandle(mutex);
        return 0;
    }

    if (FAILED(OleInitialize(nullptr))) {
        if (mutex) CloseHandle(mutex);
        return 1;
    }
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES | ICC_BAR_CLASSES | ICC_WIN95_CLASSES};
    InitCommonControlsEx(&icc);

    App& app = App::Get();
    int rc = 1;
    if (app.Init(inst)) {
        if (settingsRequest) app.OpenSettings(app.Frames().empty() ? 0 : app.Frames().front()->Id());
        rc = app.Run();
    }
    app.Shutdown();

    OleUninitialize();
    if (mutex) CloseHandle(mutex);
    return rc;
}
