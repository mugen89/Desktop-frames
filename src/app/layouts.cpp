#include "layouts.h"
#include "config.h"

namespace layouts {
namespace {

constexpr wchar_t kLayoutSuffix[] = L".layout.ini";
constexpr wchar_t kIconsSuffix[] = L".icons.txt";

std::wstring Trim(const std::wstring& s) {
    size_t b = 0, e = s.size();
    while (b < e && iswspace(s[b])) ++b;
    while (e > b && iswspace(s[e - 1])) --e;
    return s.substr(b, e - b);
}

bool WriteAtomically(const std::wstring& path, const std::string& bytes) {
    const std::wstring tmp = path + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const BOOL ok = WriteFile(h, bytes.data(), (DWORD)bytes.size(), &written, nullptr) && written == bytes.size();
    FlushFileBuffers(h);
    CloseHandle(h);
    if (!ok) { DeleteFileW(tmp.c_str()); return false; }
    return MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

std::string ReadAll(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return std::string();
    LARGE_INTEGER size{};
    GetFileSizeEx(h, &size);
    std::string bytes;
    if (size.QuadPart > 0 && size.QuadPart < (4 << 20)) {
        bytes.resize((size_t)size.QuadPart);
        DWORD read = 0;
        if (!ReadFile(h, bytes.data(), (DWORD)bytes.size(), &read, nullptr)) read = 0;
        bytes.resize(read);
    }
    CloseHandle(h);
    return bytes;
}

std::wstring PlacesFile(const std::wstring& setup) {
    uint64_t hash = 1469598103934665603ull;   // FNV-1a
    for (wchar_t c : setup) {
        hash ^= (uint64_t)c;
        hash *= 1099511628211ull;
    }
    wchar_t name[48];
    swprintf_s(name, L"\\monitors-%016llx.ini", (unsigned long long)hash);
    return Dir() + name;
}

BOOL CALLBACK MonitorProc(HMONITOR mon, HDC, LPRECT, LPARAM lp) {
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(mon, &mi)) return TRUE;
    UINT dx = 96, dy = 96;
    if (FAILED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy))) dx = 96;
    wchar_t s[96];
    swprintf_s(s, L"%ldx%ld%+ld%+ld@%u", RcW(mi.rcMonitor), RcH(mi.rcMonitor), mi.rcMonitor.left, mi.rcMonitor.top, dx);
    reinterpret_cast<std::vector<std::wstring>*>(lp)->push_back(s);
    return TRUE;
}

} // namespace

std::wstring Dir() { return Config::Directory() + L"\\layouts"; }

bool ValidName(const std::wstring& raw, std::wstring* error) {
    auto fail = [&](const wchar_t* msg) {
        if (error) *error = msg;
        return false;
    };
    const std::wstring name = Trim(raw);
    if (name.empty()) return fail(L"Please type a name for the layout.");
    if (name.size() > 60) return fail(L"Please use a shorter name (up to 60 characters).");
    for (wchar_t c : name)
        if (c < 32 || wcschr(L"<>:\"/\\|?*", c)) return fail(L"A layout name cannot contain < > : \" / \\ | ? *");
    if (name.back() == L'.') return fail(L"A layout name cannot end with a period.");
    static const wchar_t* reserved[] = {L"CON", L"PRN", L"AUX", L"NUL", L"COM1", L"COM2", L"COM3", L"COM4", L"LPT1", L"LPT2", L"LPT3"};
    for (const wchar_t* r : reserved)
        if (_wcsicmp(name.c_str(), r) == 0) return fail(L"Windows reserves this name. Please choose another one.");
    return true;
}

std::wstring ConfigFile(const std::wstring& name) { return Dir() + L"\\" + Trim(name) + kLayoutSuffix; }
std::wstring IconsFile(const std::wstring& name) { return Dir() + L"\\" + Trim(name) + kIconsSuffix; }

std::vector<std::wstring> Names() {
    std::vector<std::wstring> names;
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileExW((Dir() + L"\\*" + kLayoutSuffix).c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
    if (h == INVALID_HANDLE_VALUE) return names;
    const size_t suffix = wcslen(kLayoutSuffix);
    do {
        const std::wstring file = fd.cFileName;
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && file.size() > suffix) names.push_back(file.substr(0, file.size() - suffix));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(names.begin(), names.end(), [](const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
    return names;
}

bool Remove(const std::wstring& name) {
    DeleteFileW(IconsFile(name).c_str());
    return DeleteFileW(ConfigFile(name).c_str()) != 0;
}

std::wstring MonitorSetup() {
    std::vector<std::wstring> monitors;
    EnumDisplayMonitors(nullptr, nullptr, &MonitorProc, reinterpret_cast<LPARAM>(&monitors));
    std::sort(monitors.begin(), monitors.end());
    std::wstring s;
    for (const auto& m : monitors) {
        if (!s.empty()) s += L"|";
        s += m;
    }
    return s;
}

bool SavePlaces(const std::wstring& setup, const std::vector<FramePlace>& places) {
    if (setup.empty()) return false;
    std::string out = "; DeskFrames - frame places for one monitor setup (written automatically)\r\n[Monitors]\r\nSetup=";
    for (wchar_t c : setup) out += (char)(c < 128 ? c : '?');
    out += "\r\n[Frames]\r\n";
    char line[96];
    for (const auto& p : places) {
        sprintf_s(line, "%d=%ld,%ld,%ld,%ld,%d\r\n", p.id, p.rect.left, p.rect.top, RcW(p.rect), RcH(p.rect), p.collapsed ? 1 : 0);
        out += line;
    }
    SHCreateDirectoryExW(nullptr, Dir().c_str(), nullptr);
    return WriteAtomically(PlacesFile(setup), out);
}

bool LoadPlaces(const std::wstring& setup, std::vector<FramePlace>& places) {
    places.clear();
    if (setup.empty()) return false;
    const std::string text = ReadAll(PlacesFile(setup));
    if (text.empty()) return false;
    bool rightSetup = false, inFrames = false;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        std::string line = text.substr(pos, eol - pos);
        pos = eol + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.empty() || line[0] == ';') continue;
        if (line[0] == '[') { inFrames = line == "[Frames]"; continue; }
        if (line.rfind("Setup=", 0) == 0) {
            std::wstring stored(line.begin() + 6, line.end());
            rightSetup = stored == setup;   // (a hash collision would show here)
            continue;
        }
        if (!inFrames) continue;
        FramePlace p;
        long x = 0, y = 0, w = 0, h = 0;
        int c = 0;
        if (sscanf_s(line.c_str(), "%d=%ld,%ld,%ld,%ld,%d", &p.id, &x, &y, &w, &h, &c) == 6 && p.id > 0 && w > 0 && h > 0) {
            p.rect = RECT{x, y, x + w, y + h};
            p.collapsed = c != 0;
            places.push_back(p);
        }
    }
    if (!rightSetup) places.clear();
    return !places.empty();
}

} // namespace layouts
