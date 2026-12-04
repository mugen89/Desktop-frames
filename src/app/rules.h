// Sorting rules of desktop item frames (like Fences' rules): file name patterns such as "*.pdf; Invoice*",
// and "[folders]" for any folder. New desktop items that match a frame's rules go into that frame; "Sort the
// desktop now" files the icons already on the desktop the same way. The first frame whose rules match wins.
#pragma once
#include "common.h"

namespace rules {

struct Group {
    const wchar_t* name;       // shown in the settings window ("Documents")
    const wchar_t* patterns;   // "*.pdf; *.docx; ..."
};
const std::vector<Group>& Groups();

constexpr wchar_t kFolders[] = L"[folders]";

std::vector<std::wstring> Split(const std::wstring& rules);   // trimmed patterns, no empties or duplicates
std::wstring Normalize(const std::wstring& rules);             // "a; b; c"
std::wstring AddPatterns(const std::wstring& rules, const std::wstring& more);
// Does an item with this file name match? (wildcards * and ?, not case sensitive). A pattern that starts with "!"
// is an exception: "*.pdf; !draft*" takes every PDF except the drafts. It needs at least one pattern without "!".
bool Matches(const std::wstring& rules, const std::wstring& fileName, bool isFolder);
// The same for a frame's "show only" filter: there, exceptions alone mean "everything except these".
bool Shows(const std::wstring& filter, const std::wstring& fileName, bool isFolder);

struct DesktopFile {
    std::wstring path;   // full path = the item's parsing name on the desktop
    bool folder = false;
};
// Files and folders on the user's and the public desktop (hidden and system items left out).
std::vector<DesktopFile> DesktopFiles();
void SetTestDesktop(const std::wstring& dir);   // tests: DesktopFiles lists this folder instead ("" = the desktops)

} // namespace rules
