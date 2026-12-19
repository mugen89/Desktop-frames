@echo off
rem ===========================================================================
rem  Builds the scripted test drivers: the DeskFrames app sources (without main.cpp) + one driver each.
rem
rem  build\test\tabs_test.exe <empty work folder> [tabs|icons|all]
rem    tabs  (default) tab groups, merging, switching, reordering, tear-off, persistence - frames only,
rem          in an isolated config; nothing on the desktop changes.
rem    icons / all  also manual order and "draw a frame around icons": creates test files on the real
rem          desktop and hides/shows their icons (deleted and put back at the end). Back up the icon
rem          layout first:  build\bin\DeskFrames.exe /icons-save <file>
rem    Mouse input is sent to the frame windows as messages; the real mouse pointer never moves.
rem
rem  build\test\update_test.exe <empty work folder> [local|online|all]
rem    local (default) update check, download and verification against a test server on 127.0.0.1
rem          (reads build\DeskFramesSetup.exe and build\bin\DeskFrames.exe: run build.bat first).
rem    online / all  also asks the real GitHub API. No setup is ever started.
rem
rem  build\test\features_test.exe <empty work folder> [safe|desktop|windows|addin|explorer|changes|names]
rem    safe (default) quick-hide, Peek, shortcuts, sorting rules, saved layouts, frame places per monitor setup,
rem          the crash marker, double-click to open a frame's folder, frames with folders of their own (test files),
rem          files leaving a frame's folder (also with its change notifications lost), click to rename
rem          - in an isolated config (Peek darkens the screen for a moment; ExplorerAddin=0).
rem    changes  only the last two (test folders; nothing on the desktop).
rem    names  only: names with letters the label font lacks, new items (New, Ctrl+Shift+N) selected and named.
rem    desktop  also hides the real desktop icons for a moment, sorts test files created on the real desktop, takes
rem          test files and This PC into a frame's folder and back, converts a frame both ways (all put back at
rem          the end) - back up the icon layout first.
rem    windows  also opens real Explorer windows (closed again). addin  also the Explorer add-in in the real
rem          explorer.exe and a second DeskFrames (build\bin) ended by force. explorer  only measures.
rem
rem  build\test\addin_probe.exe <empty work folder> [log|hold]
rem    The Explorer add-in in the real explorer.exe (a copy of build\bin\DeskFramesExplorer.dll stays loaded there,
rem    idle, until Explorer restarts). log: attaches with nothing held and logs what Explorer does with the desktop
rem    icons (F5, a new file, Ctrl+A, keys) to %TEMP%\DeskFramesExplorer.log. hold: also holds a test file on the
rem    desktop and checks that it is never shown, selected or focused. Back up the icon layout first.
rem ===========================================================================
setlocal EnableExtensions
cd /d "%~dp0.."
set "ROOT=%CD%"
if defined VCToolsInstallDir goto :haveenv
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "VSINSTALL="
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSINSTALL=%%i"
if not defined VSINSTALL ( echo [error] No Visual Studio with the C++ x64 toolset was found. & exit /b 1 )
set "PATH=%PATH%;%ProgramFiles(x86)%\Microsoft Visual Studio\Installer"
call "%VSINSTALL%\VC\Auxiliary\Build\vcvars64.bat" >nul
:haveenv
set "OUT=%ROOT%\build\test"
set "OBJ=%OUT%\obj"
if not exist "%OBJ%\app" mkdir "%OBJ%\app"
if not exist "%OBJ%\tests" mkdir "%OBJ%\tests"
del /q "%OBJ%\*.obj" "%OBJ%\app\*.obj" "%OBJ%\tests\*.obj" 2>nul
set "CFLAGS=/nologo /std:c++20 /utf-8 /W4 /permissive- /EHsc /MP /DUNICODE /D_UNICODE /DNOMINMAX /D_WIN32_WINNT=0x0A00 /DWINVER=0x0A00 /I src\common /I src\app /O2 /MT /DNDEBUG"
set "LIBS=user32.lib gdi32.lib shell32.lib ole32.lib oleaut32.lib comctl32.lib comdlg32.lib shlwapi.lib advapi32.lib uuid.lib propsys.lib shcore.lib dwmapi.lib windowscodecs.lib winhttp.lib bcrypt.lib version.lib ws2_32.lib d2d1.lib dwrite.lib"
set "SRCS="
for %%f in (src\app\*.cpp) do if /i not "%%~nxf"=="main.cpp" call set "SRCS=%%SRCS%% "%%f""
if not exist "%ROOT%\build\bin\DeskFramesExplorer.dll" ( echo [error] run build.bat first: the tests carry build\bin\DeskFramesExplorer.dll & exit /b 1 )
rc /nologo /I src\common /I res /I "%ROOT%\build\bin" /fo "%OBJ%\app.res" src\app\app.rc || exit /b 1
cl %CFLAGS% /Fo"%OBJ%\app\\" /c %SRCS% || exit /b 1
cl %CFLAGS% /Fo"%OBJ%\tests\\" /c tests\tabs_test.cpp tests\update_test.cpp tests\features_test.cpp tests\addin_probe.cpp || exit /b 1
set "LFLAGS=/nologo /SUBSYSTEM:CONSOLE /MANIFEST:EMBED /MANIFESTINPUT:src\app\app.manifest"
link %LFLAGS% /OUT:"%OUT%\tabs_test.exe" "%OBJ%\app\*.obj" "%OBJ%\tests\tabs_test.obj" "%OBJ%\app.res" %LIBS% || exit /b 1
link %LFLAGS% /OUT:"%OUT%\update_test.exe" "%OBJ%\app\*.obj" "%OBJ%\tests\update_test.obj" "%OBJ%\app.res" %LIBS% || exit /b 1
link %LFLAGS% /OUT:"%OUT%\features_test.exe" "%OBJ%\app\*.obj" "%OBJ%\tests\features_test.obj" "%OBJ%\app.res" %LIBS% || exit /b 1
link %LFLAGS% /OUT:"%OUT%\addin_probe.exe" "%OBJ%\app\*.obj" "%OBJ%\tests\addin_probe.obj" "%OBJ%\app.res" %LIBS% || exit /b 1
echo.
echo Built %OUT%\tabs_test.exe
echo Built %OUT%\update_test.exe
echo Built %OUT%\features_test.exe
echo Built %OUT%\addin_probe.exe
