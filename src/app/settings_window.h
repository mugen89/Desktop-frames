// Modern settings window: sidebar navigation, live-applied settings cards.
#pragma once
#include "common.h"

class SettingsWindow {
public:
    // The frame pages (a frame - or all frames - picked at the top), then the pages for all of DeskFrames.
    enum Page : int { PageAppearance = 0, PageTitle, PageTabs, PageIcons, PageEffects, PageFolder,
                      PageBehavior, PageDesktop, PageHide, PageLayouts, PageAbout, PageCount };

    static void Show(int frameId, int page = -1);   // frameId 0 = all frames; page -1 = keep the current page
    // One frame's quick settings in a small panel (the title bar's gear): its folders, layout and sort, and buttons to
    // its settings. Its top right corner at `anchor` (screen); closes when it loses the focus, with Esc, or when the
    // gear is clicked again.
    static void ShowPanel(int frameId, POINT anchor);
    static bool PanelShown(int frameId);
    static void Close();
    static void OnFramesChanged();                  // frames added/removed/renamed
    static void OnUpdateChanged();                  // update check / download state (About page)
    static bool PreTranslate(MSG* msg);             // keyboard navigation (Tab, Esc)
};
