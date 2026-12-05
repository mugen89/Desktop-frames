@echo off
rem ===========================================================================
rem  DeskFrames build script (MSVC, x64, static CRT - no redistributables needed)
rem    build.bat           -> Release build
rem    build.bat debug     -> Debug build
rem  Output:
rem    build\bin\DeskFrames.exe     the application
rem    build\DeskFramesSetup.exe    installer wizard (also acts as the uninstaller)
rem ===========================================================================
setlocal EnableExtensions
cd /d "%~dp0"

set "CONFIG=Release"
if /i "%~1"=="debug" set "CONFIG=Debug"

rem ---- Locate Visual Studio with the C++ x64 toolset --------------------------
if defined VCToolsInstallDir goto :haveenv
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
  echo [error] vswhere.exe not found. Install Visual Studio 2019/2022 with "Desktop development with C++".
  exit /b 1
)
set "VSINSTALL="
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSINSTALL=%%i"
if not defined VSINSTALL (
  echo [error] No Visual Studio installation with the C++ x64 toolset was found.
  exit /b 1
)
rem (vcvars looks for vswhere.exe on the PATH)
set "PATH=%PATH%;%ProgramFiles(x86)%\Microsoft Visual Studio\Installer"
call "%VSINSTALL%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 ( echo [error] vcvars64.bat failed & exit /b 1 )
:haveenv

set "OUT=%~dp0build"
set "OBJ=%OUT%\obj\%CONFIG%"
set "BIN=%OUT%\bin"
if not exist "%OBJ%\app"   mkdir "%OBJ%\app"
if not exist "%OBJ%\setup" mkdir "%OBJ%\setup"
if not exist "%BIN%"       mkdir "%BIN%"

set "CFLAGS=/nologo /std:c++20 /utf-8 /W4 /permissive- /EHsc /MP /DUNICODE /D_UNICODE /DNOMINMAX /D_WIN32_WINNT=0x0A00 /DWINVER=0x0A00 /I src\common"
set "LFLAGS=/nologo /SUBSYSTEM:WINDOWS /DYNAMICBASE /NXCOMPAT /MANIFEST:EMBED"
if /i "%CONFIG%"=="Release" (
  set "CFLAGS=%CFLAGS% /O2 /Oi /Gy /GL /GS /MT /DNDEBUG"
  set "LFLAGS=%LFLAGS% /LTCG /OPT:REF /OPT:ICF /INCREMENTAL:NO"
) else (
  set "CFLAGS=%CFLAGS% /Od /Zi /MTd /D_DEBUG /Fd%OBJ%\"
  set "LFLAGS=%LFLAGS% /DEBUG /INCREMENTAL:NO"
)
set "LIBS=user32.lib gdi32.lib shell32.lib ole32.lib oleaut32.lib comctl32.lib comdlg32.lib shlwapi.lib advapi32.lib uuid.lib propsys.lib shcore.lib dwmapi.lib windowscodecs.lib winhttp.lib bcrypt.lib version.lib d2d1.lib dwrite.lib"

rem ---- 0. Explorer add-in (runs inside explorer.exe; DeskFrames.exe carries it) --
echo.
echo === [0/2] DeskFramesExplorer.dll (%CONFIG%) ===
if not exist "%OBJ%\addin" mkdir "%OBJ%\addin"
del /q "%OBJ%\addin\*.obj" 2>nul
set "ACFLAGS=/nologo /std:c++20 /utf-8 /W4 /permissive- /EHsc /GS /guard:cf /DUNICODE /D_UNICODE /DNOMINMAX /D_WIN32_WINNT=0x0A00 /DWINVER=0x0A00 /I src\common"
if /i "%CONFIG%"=="Release" (set "ACFLAGS=%ACFLAGS% /O2 /MT /DNDEBUG") else (set "ACFLAGS=%ACFLAGS% /Od /Zi /MTd /D_DEBUG /Fd%OBJ%\addin\")
cl %ACFLAGS% /Fo"%OBJ%\addin\\" /c src\addin\addin.cpp src\addin\menu.cpp
if errorlevel 1 goto :fail
link /nologo /DLL /DYNAMICBASE /NXCOMPAT /GUARD:CF /OUT:"%BIN%\DeskFramesExplorer.dll" /IMPLIB:"%OBJ%\addin\DeskFramesExplorer.lib" "%OBJ%\addin\addin.obj" "%OBJ%\addin\menu.obj" user32.lib shell32.lib ole32.lib oleaut32.lib shlwapi.lib uuid.lib
if errorlevel 1 goto :fail

rem ---- 1. Application --------------------------------------------------------
echo.
echo === [1/2] DeskFrames.exe (%CONFIG%) ===
del /q "%OBJ%\app\*.obj" 2>nul
rc /nologo /I src\common /I res /I "%BIN%" /fo "%OBJ%\app\app.res" src\app\app.rc
if errorlevel 1 goto :fail
cl %CFLAGS% /Fo"%OBJ%\app\\" /c src\app\*.cpp
if errorlevel 1 goto :fail
link %LFLAGS% /OUT:"%BIN%\DeskFrames.exe" /MANIFESTINPUT:src\app\app.manifest "%OBJ%\app\*.obj" "%OBJ%\app\app.res" %LIBS%
if errorlevel 1 goto :fail

rem ---- 2. Setup (installer + uninstaller in one exe, embeds DeskFrames.exe) --
echo.
echo === [2/2] DeskFramesSetup.exe (%CONFIG%) ===
del /q "%OBJ%\setup\*.obj" 2>nul
rc /nologo /I src\common /I src\setup /I res /I "%BIN%" /fo "%OBJ%\setup\setup.res" src\setup\setup.rc
if errorlevel 1 goto :fail
cl %CFLAGS% /Fo"%OBJ%\setup\\" /c src\setup\*.cpp
if errorlevel 1 goto :fail
link %LFLAGS% /OUT:"%OUT%\DeskFramesSetup.exe" /MANIFESTINPUT:src\setup\setup.manifest "%OBJ%\setup\*.obj" "%OBJ%\setup\setup.res" %LIBS%
if errorlevel 1 goto :fail

echo.
echo Build succeeded:
echo   %BIN%\DeskFrames.exe  (carries %BIN%\DeskFramesExplorer.dll)
echo   %OUT%\DeskFramesSetup.exe
exit /b 0

:fail
echo.
echo *** BUILD FAILED ***
exit /b 1
