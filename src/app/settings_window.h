// Modern settings window: sidebar navigation, live-applied settings cards.
#pragma once
#include "common.h"

class SettingsWindow {
public:
    enum Page : int { PageAppearance = 0, PageTitle, PageIcons, PageFolder, PageBehavior, PageLayouts, PageAbout, PageCount };

    static void Show(int frameId, int page = -1);   // frameId 0 = all frames; page -1 = keep the current page
    static void Close();
    static void OnFramesChanged();                  // frames added/removed/renamed
    static void OnUpdateChanged();                  // update check / download state (About page)
    static bool PreTranslate(MSG* msg);             // keyboard navigation (Tab, Esc)
};
