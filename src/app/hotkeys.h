// Global keyboard shortcuts (Peek, quick-hide): parsing, display text and the choices offered in settings.
// Shortcuts are stored as text ("Ctrl+Alt+Space"); an empty text means "off".
#pragma once
#include "common.h"

namespace hotkeys {

struct Combo {
    UINT mods = 0;   // MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_WIN
    UINT vk = 0;     // 0 = no shortcut
    bool Valid() const { return vk != 0 && mods != 0; }
};

// "Ctrl+Alt+Space", "ctrl + shift + F12", "Win+Alt+D" ... Unknown keys, or no modifier: invalid.
Combo Parse(const std::wstring& text);
std::wstring ToConfig(const Combo& c);    // "Ctrl+Alt+Space" ("" when invalid)
std::wstring Display(const Combo& c);     // "Ctrl + Alt + Space" ("Off" when invalid)
// Choices for the settings window, in config form; the first one ("") is "Off".
const std::vector<std::wstring>& Choices();

} // namespace hotkeys
