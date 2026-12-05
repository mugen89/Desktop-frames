#include "hotkeys.h"

namespace hotkeys {
namespace {

struct KeyName { const wchar_t* name; UINT vk; };
const KeyName kKeys[] = {
    {L"Space", VK_SPACE}, {L"Enter", VK_RETURN}, {L"Tab", VK_TAB}, {L"Backspace", VK_BACK}, {L"Insert", VK_INSERT},
    {L"Delete", VK_DELETE}, {L"Home", VK_HOME}, {L"End", VK_END}, {L"PageUp", VK_PRIOR}, {L"PageDown", VK_NEXT},
    {L"Up", VK_UP}, {L"Down", VK_DOWN}, {L"Left", VK_LEFT}, {L"Right", VK_RIGHT}, {L"Pause", VK_PAUSE},
    {L"`", VK_OEM_3}, {L"-", VK_OEM_MINUS}, {L"=", VK_OEM_PLUS}, {L",", VK_OEM_COMMA}, {L".", VK_OEM_PERIOD},
};

std::wstring Trim(const std::wstring& s) {
    size_t b = 0, e = s.size();
    while (b < e && iswspace(s[b])) ++b;
    while (e > b && iswspace(s[e - 1])) --e;
    return s.substr(b, e - b);
}

std::wstring KeyText(UINT vk) {
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) return std::wstring(1, (wchar_t)vk);
    if (vk >= VK_F1 && vk <= VK_F24) return L"F" + std::to_wstring(vk - VK_F1 + 1);
    for (const auto& k : kKeys)
        if (k.vk == vk) return k.name;
    return std::wstring();
}

UINT KeyFromText(const std::wstring& t) {
    if (t.size() == 1) {
        const wchar_t c = (wchar_t)towupper(t[0]);
        if ((c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9')) return c;
    }
    if (t.size() >= 2 && (t[0] == L'F' || t[0] == L'f')) {
        wchar_t* end = nullptr;
        const long n = wcstol(t.c_str() + 1, &end, 10);
        if (end && !*end && n >= 1 && n <= 24) return VK_F1 + (UINT)n - 1;
    }
    for (const auto& k : kKeys)
        if (_wcsicmp(k.name, t.c_str()) == 0) return k.vk;
    return 0;
}

std::wstring Join(const Combo& c, const wchar_t* sep) {
    if (!c.Valid()) return std::wstring();
    std::wstring s;
    auto add = [&](const wchar_t* part) {
        if (!s.empty()) s += sep;
        s += part;
    };
    if (c.mods & MOD_CONTROL) add(L"Ctrl");
    if (c.mods & MOD_ALT) add(L"Alt");
    if (c.mods & MOD_SHIFT) add(L"Shift");
    if (c.mods & MOD_WIN) add(L"Win");
    add(KeyText(c.vk).c_str());
    return s;
}

} // namespace

Combo Parse(const std::wstring& text) {
    Combo c;
    std::wstring rest = text;
    std::vector<std::wstring> parts;
    // "Ctrl+Alt++" is not supported; "+" separates parts.
    size_t start = 0;
    for (size_t i = 0; i <= rest.size(); ++i) {
        if (i == rest.size() || rest[i] == L'+') {
            parts.push_back(Trim(rest.substr(start, i - start)));
            start = i + 1;
        }
    }
    if (parts.size() < 2) return Combo{};
    for (size_t i = 0; i + 1 < parts.size(); ++i) {
        const std::wstring& m = parts[i];
        if (_wcsicmp(m.c_str(), L"Ctrl") == 0 || _wcsicmp(m.c_str(), L"Control") == 0) c.mods |= MOD_CONTROL;
        else if (_wcsicmp(m.c_str(), L"Alt") == 0) c.mods |= MOD_ALT;
        else if (_wcsicmp(m.c_str(), L"Shift") == 0) c.mods |= MOD_SHIFT;
        else if (_wcsicmp(m.c_str(), L"Win") == 0 || _wcsicmp(m.c_str(), L"Windows") == 0) c.mods |= MOD_WIN;
        else return Combo{};
    }
    c.vk = KeyFromText(parts.back());
    return c.Valid() ? c : Combo{};
}

std::wstring ToConfig(const Combo& c) { return Join(c, L"+"); }

std::wstring Display(const Combo& c) { return c.Valid() ? Join(c, L" + ") : std::wstring(L"Off"); }

const std::vector<std::wstring>& Choices() {
    // No Win+ shortcuts: Windows uses most of them (Win+Space switches the keyboard layout).
    static const std::vector<std::wstring> choices = {
        L"", L"Ctrl+Alt+Space", L"Ctrl+Alt+D", L"Ctrl+Alt+F", L"Ctrl+Alt+H", L"Ctrl+Alt+N", L"Ctrl+Shift+F12", L"Ctrl+Alt+`",
    };
    return choices;
}

} // namespace hotkeys
