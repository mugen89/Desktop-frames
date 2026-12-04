#include "rules.h"

namespace rules {

const std::vector<Group>& Groups() {
    static const std::vector<Group> groups = {
        {L"Documents", L"*.pdf; *.doc; *.docx; *.odt; *.rtf; *.txt; *.md; *.xls; *.xlsx; *.ods; *.csv; *.ppt; *.pptx; *.odp"},
        {L"Images", L"*.png; *.jpg; *.jpeg; *.gif; *.bmp; *.webp; *.heic; *.svg; *.tif; *.tiff"},
        {L"Videos", L"*.mp4; *.mkv; *.avi; *.mov; *.wmv; *.webm; *.m4v"},
        {L"Music", L"*.mp3; *.wav; *.flac; *.m4a; *.aac; *.ogg; *.wma"},
        {L"Archives", L"*.zip; *.rar; *.7z; *.tar; *.gz; *.iso"},
        {L"Installers", L"*.exe; *.msi; *.msix; *.msixbundle; *.appx"},
        {L"Shortcuts", L"*.lnk; *.url"},
        {L"Screenshots", L"Screenshot*"},
        {L"Folders", kFolders},
    };
    return groups;
}

std::vector<std::wstring> Split(const std::wstring& text) {
    std::vector<std::wstring> out;
    size_t start = 0;
    for (size_t i = 0; i <= text.size(); ++i) {
        if (i < text.size() && text[i] != L';' && text[i] != L',' && text[i] != L'\r' && text[i] != L'\n') continue;
        std::wstring p = text.substr(start, i - start);
        start = i + 1;
        size_t b = 0, e = p.size();
        while (b < e && iswspace(p[b])) ++b;
        while (e > b && iswspace(p[e - 1])) --e;
        p = p.substr(b, e - b);
        if (p.empty()) continue;
        const bool dup = std::any_of(out.begin(), out.end(), [&](const std::wstring& x) { return _wcsicmp(x.c_str(), p.c_str()) == 0; });
        if (!dup) out.push_back(p);
    }
    return out;
}

std::wstring Normalize(const std::wstring& text) {
    std::wstring s;
    for (const auto& p : Split(text)) {
        if (!s.empty()) s += L"; ";
        s += p;
    }
    return s;
}

std::wstring AddPatterns(const std::wstring& text, const std::wstring& more) { return Normalize(text + L";" + more); }

static bool MatchesOne(const std::wstring& pattern, const std::wstring& fileName, bool isFolder) {
    if (_wcsicmp(pattern.c_str(), kFolders) == 0) return isFolder;
    return PathMatchSpecW(fileName.c_str(), pattern.c_str()) != FALSE;
}

// Any of the plain patterns matches (`any`), any of the exceptions matches (`except`); whether there are plain ones.
static bool Check(const std::wstring& text, const std::wstring& fileName, bool isFolder, bool& any, bool& except) {
    any = except = false;
    bool plain = false;
    for (const auto& p : Split(text)) {
        if (p[0] == L'!') {
            if (p.size() > 1 && MatchesOne(p.substr(1), fileName, isFolder)) except = true;
        } else {
            plain = true;
            if (MatchesOne(p, fileName, isFolder)) any = true;
        }
    }
    return plain;
}

bool Matches(const std::wstring& text, const std::wstring& fileName, bool isFolder) {
    if (fileName.empty()) return false;
    bool any = false, except = false;
    Check(text, fileName, isFolder, any, except);
    return any && !except;
}

bool Shows(const std::wstring& filter, const std::wstring& fileName, bool isFolder) {
    if (fileName.empty()) return false;
    bool any = false, except = false;
    const bool plain = Check(filter, fileName, isFolder, any, except);
    return (!plain || any) && !except;
}

static std::wstring g_testDesktop;

void SetTestDesktop(const std::wstring& dir) { g_testDesktop = dir; }

std::vector<DesktopFile> DesktopFiles() {
    std::vector<DesktopFile> out;
    for (REFKNOWNFOLDERID id : {FOLDERID_Desktop, FOLDERID_PublicDesktop}) {
        if (!g_testDesktop.empty() && id != FOLDERID_Desktop) continue;
        const std::wstring dir = g_testDesktop.empty() ? KnownFolderPath(id) : g_testDesktop;
        if (dir.empty()) continue;
        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            const std::wstring name = fd.cFileName;
            if (name == L"." || name == L"..") continue;
            if (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;
            out.push_back(DesktopFile{dir + L"\\" + name, (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0});
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    return out;
}

} // namespace rules
