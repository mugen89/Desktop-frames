// Shared product constants for DeskFrames (app, installer, uninstaller).
// This header is included from C++ and from .rc files - keep it RC-compatible.
#pragma once

#define DF_VER_MAJOR 1
#define DF_VER_MINOR 10
#define DF_VER_PATCH 1
#define DF_VER_BUILD 0
#define DF_VERSION_RC      1,10,1,0
#define DF_VERSION_STR_A   "1.10.1"
#define DF_PRODUCT_NAME_A  "DeskFrames"
#define DF_PUBLISHER_A     "DeskFrames"
#define DF_COPYRIGHT_A     "Copyright (C) 2026"

#ifndef RC_INVOKED
#define DF_WIDEN2(x) L##x
#define DF_WIDEN(x) DF_WIDEN2(x)

#define DF_VERSION_STR        DF_WIDEN(DF_VERSION_STR_A)
#define DF_PRODUCT_NAME       DF_WIDEN(DF_PRODUCT_NAME_A)
#define DF_PUBLISHER          DF_WIDEN(DF_PUBLISHER_A)

#define DF_APP_EXE            L"DeskFrames.exe"
#define DF_UNINSTALL_EXE      L"Uninstall.exe"
#define DF_SETUP_EXE          L"DeskFramesSetup.exe"

// Hidden top-level window of the running app. Post WM_CLOSE to it to make the app save and exit.
#define DF_CONTROLLER_CLASS   L"DeskFrames.Controller"
#define DF_MUTEX_NAME         L"Local\\DeskFrames.SingleInstance"

// Registry (all under HKEY_CURRENT_USER)
#define DF_REG_APP_KEY        L"Software\\DeskFrames"
#define DF_REG_UNINSTALL_KEY  L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\DeskFrames"
#define DF_REG_RUN_KEY        L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define DF_REG_RUN_VALUE      L"DeskFrames"

// User data folder: %LOCALAPPDATA%\DeskFrames (config.ini lives here)
#define DF_APPDATA_DIR        L"DeskFrames"
#define DF_CONFIG_FILE        L"config.ini"

// Project page and update source. Updates are GitHub releases: tag "v<version>" with
// DeskFramesSetup.exe attached (see README, "Publishing a release").
#define DF_HOMEPAGE_URL       L"https://github.com/mugen89/Desktop-frames"
#define DF_RELEASES_URL       DF_HOMEPAGE_URL L"/releases"
#define DF_UPDATE_API_URL     L"https://api.github.com/repos/mugen89/Desktop-frames/releases/latest"
// Where downloaded updates are kept until the next start: %TEMP%\DeskFrames-update
#define DF_UPDATE_CACHE_DIR   L"DeskFrames-update"
#endif
