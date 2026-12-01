// Saved layouts (like Fences' snapshots) and frame positions remembered per monitor setup.
//
// A saved layout is a copy of the frames (config format, "<name>.layout.ini") plus the desktop icon
// positions ("<name>.icons.txt") in <settings folder>\layouts. Restoring replaces the frames and moves the
// icons back. Per monitor setup only the place, size and roll-up state of each frame are kept
// ("monitors-<hash>.ini"): when a monitor is plugged in or out, frames go back to where they were the last
// time that set of monitors was used.
#pragma once
#include "common.h"

namespace layouts {

std::wstring Dir();                                   // <settings folder>\layouts
// A name the user may give a layout (it becomes part of a file name). Sets *error when not.
bool ValidName(const std::wstring& name, std::wstring* error);
std::wstring ConfigFile(const std::wstring& name);   // <dir>\<name>.layout.ini
std::wstring IconsFile(const std::wstring& name);    // <dir>\<name>.icons.txt
std::vector<std::wstring> Names();                    // saved layouts, alphabetical
bool Remove(const std::wstring& name);
// Restoring a layout first saves the current one under this name, so a restore can be undone.
constexpr wchar_t kBeforeRestore[] = L"Before the last restore";

// The monitors that are connected now: "3440x1440+0+0@96|1920x1080-1920+127@96" (sorted).
std::wstring MonitorSetup();
struct FramePlace {
    int id = 0;
    RECT rect{};
    bool collapsed = false;
};
bool SavePlaces(const std::wstring& setup, const std::vector<FramePlace>& places);
bool LoadPlaces(const std::wstring& setup, std::vector<FramePlace>& places);   // false: nothing stored

} // namespace layouts
