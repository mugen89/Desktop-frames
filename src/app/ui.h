// Modern (Windows 11 style) custom controls and theme used by the settings window.
// Every control notifies its parent with WM_COMMAND(MAKEWPARAM(id, code), hwnd).
#pragma once
#include "common.h"
#include "canvas.h"

namespace ui {

struct Theme {
    COLORREF bg = RGB(243, 243, 243);           // window / sidebar background
    COLORREF card = RGB(251, 251, 251);         // settings card
    COLORREF cardBorder = RGB(229, 229, 229);
    COLORREF separator = RGB(234, 234, 234);
    COLORREF text = RGB(26, 26, 26);
    COLORREF textDim = RGB(96, 96, 96);
    COLORREF textDisabled = RGB(160, 160, 160);
    COLORREF accent = RGB(0, 103, 192);
    COLORREF accentHover = RGB(25, 117, 197);
    COLORREF accentPressed = RGB(49, 131, 202);
    COLORREF navSelected = RGB(234, 234, 234);
    COLORREF navHover = RGB(238, 238, 238);
    COLORREF control = RGB(254, 254, 254);
    COLORREF controlHover = RGB(246, 246, 246);
    COLORREF controlPressed = RGB(240, 240, 240);
    COLORREF controlBorder = RGB(213, 213, 213);
    COLORREF controlStrong = RGB(110, 110, 110);   // toggle outline / unfilled slider
};
const Theme& T();   // theme with the system accent color

enum class FontKind { Body, BodyStrong, Small, Header, Title, Glyph, GlyphLarge, GlyphSmall };
HFONT Font(FontKind kind, UINT dpi);   // ClearType UI fonts, cached per DPI
int TextWidth(HFONT font, const std::wstring& text);

enum : WORD { CN_CHANGED = 0x4001, CN_COMMIT = 0x4002 };   // BN_CLICKED (0) for buttons/links/color buttons
enum class SliderStyle { Accent, Hue, Saturation, Brightness, Alpha };
using PreviewPainter = std::function<void(Canvas& c, int index, const RECT& area, UINT dpi)>;

HWND CreateToggle(HWND parent, int id, bool on);
HWND CreateSlider(HWND parent, int id, int minV, int maxV, int value, SliderStyle style = SliderStyle::Accent);
HWND CreateSegmented(HWND parent, int id, const std::vector<std::wstring>& options, int selected);
HWND CreateSwatches(HWND parent, int id, const std::vector<COLORREF>& colors, int selected);
HWND CreateChoiceCards(HWND parent, int id, const std::vector<std::wstring>& labels, int selected, PreviewPainter painter);
HWND CreateButton(HWND parent, int id, const std::wstring& text, bool accent = false);
HWND CreateLink(HWND parent, int id, const std::wstring& text);
HWND CreateColorButton(HWND parent, int id, COLORREF color);

// Flat combo boxes. Create them with CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS, call
// StyleCombo() once, and forward the parent's WM_MEASUREITEM / WM_DRAWITEM for ODT_COMBOBOX.
HWND CreateCombo(HWND parent, int id, int widthPx, int dropHeightPx, COLORREF bg);
void StyleCombo(HWND combo, COLORREF bg);
void MeasureComboItem(MEASUREITEMSTRUCT* mis, UINT dpi);
void DrawComboItem(const DRAWITEMSTRUCT* dis);

int GetValue(HWND ctl);
void SetValue(HWND ctl, int value);                         // never notifies
void SetColor(HWND ctl, COLORREF color);                    // color button
COLORREF GetColor(HWND ctl);
void SetSliderContext(HWND ctl, double h, double s, double v);   // gradient for HSV/alpha sliders
void SetBackground(HWND ctl, COLORREF bg);
SIZE IdealSize(HWND ctl);                                   // pixels at the control's DPI

// Color helpers (h: 0..360, s and v: 0..1)
void RgbToHsv(COLORREF c, double& h, double& s, double& v);
COLORREF HsvToRgb(double h, double s, double v);

} // namespace ui
