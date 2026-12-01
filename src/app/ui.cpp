#include "ui.h"

namespace ui {
namespace {

constexpr wchar_t kClass[] = L"DeskFrames.UiControl";

enum class Kind { Toggle, Slider, Segmented, Swatches, Choice, Button, Link, ColorButton };

struct State {
    Kind kind = Kind::Button;
    int value = 0, minV = 0, maxV = 100;
    SliderStyle style = SliderStyle::Accent;
    double h = 0, s = 1, v = 1;
    std::vector<std::wstring> items;
    std::vector<COLORREF> colors;
    COLORREF color = 0;
    std::wstring text;
    bool accent = false;
    PreviewPainter painter;
    COLORREF bg = RGB(251, 251, 251);
    int hot = -1;          // hovered part (segment / swatch / card index, 0 for single-part controls)
    int pressed = -1;      // part under the mouse when the button went down
    bool tracking = false;
    bool dragging = false;
    bool focused = false;
    Canvas canvas;
};

ATOM g_atom = 0;

State* Get(HWND h) {
    if (!h || !g_atom || (ATOM)GetClassLongPtrW(h, GCW_ATOM) != g_atom) return nullptr;   // not one of ours
    return reinterpret_cast<State*>(GetWindowLongPtrW(h, GWLP_USERDATA));
}
inline int P(int v, UINT dpi) { return MulDiv(v, (int)dpi, 96); }
inline uint32_t Op(COLORREF c) { return Premul(c, 255); }

void Notify(HWND h, WORD code) {
    SendMessageW(GetParent(h), WM_COMMAND, MAKEWPARAM((WORD)GetDlgCtrlID(h), code), reinterpret_cast<LPARAM>(h));
}

void Text(Canvas& c, const std::wstring& t, RECT rc, HFONT f, COLORREF col, UINT fmt) {
    HDC dc = c.DC();
    HGDIOBJ old = SelectObject(dc, f);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, col);
    DrawTextW(dc, t.c_str(), (int)t.size(), &rc, fmt | DT_NOPREFIX);
    SelectObject(dc, old);
}

void Circle(Canvas& c, int cx, int cy, int r, uint32_t col) {
    c.FillRoundRect(cx - r, cy - r, cx + r, cy + r, (float)r, col);
}

COLORREF Lerp(COLORREF a, COLORREF b, double t) { return MixColor(a, b, (float)Clamp(t, 0.0, 1.0)); }

// ---- geometry helpers --------------------------------------------------------------------
struct SliderGeo { int x0, x1, cy, r; };
SliderGeo SliderGeometry(HWND h, const RECT& rc) {
    const UINT dpi = GetDpiForWindow(h);
    const int r = P(10, dpi);
    return SliderGeo{r + 1, RcW(rc) - r - 1, RcH(rc) / 2, r};
}

int SliderValueAt(HWND h, State* st, int x) {
    RECT rc;
    GetClientRect(h, &rc);
    const SliderGeo g = SliderGeometry(h, rc);
    const double t = Clamp((double)(x - g.x0) / std::max(1, g.x1 - g.x0), 0.0, 1.0);
    return st->minV + (int)std::lround(t * (st->maxV - st->minV));
}

int SegmentAt(State* st, const RECT& rc, POINT pt) {
    if (st->items.empty() || !PtInRect(&rc, pt)) return -1;
    return Clamp((int)(pt.x * (int)st->items.size() / std::max(1, (int)RcW(rc))), 0, (int)st->items.size() - 1);
}

RECT SwatchRect(UINT dpi, int i) {
    const int sz = P(26, dpi), gap = P(8, dpi), m = P(4, dpi);
    const int x = m + i * (sz + gap);
    return RECT{x, m, x + sz, m + sz};
}

RECT CardRect(UINT dpi, int i) {
    const int cw = P(150, dpi), ch = P(126, dpi), gap = P(12, dpi);
    const int x = i * (cw + gap);
    return RECT{x, 0, x + cw, ch};
}

int PartAt(HWND h, State* st, POINT pt) {
    RECT rc;
    GetClientRect(h, &rc);
    const UINT dpi = GetDpiForWindow(h);
    switch (st->kind) {
    case Kind::Segmented: return SegmentAt(st, rc, pt);
    case Kind::Swatches:
        for (int i = 0; i < (int)st->colors.size(); ++i) {
            RECT r = SwatchRect(dpi, i);
            InflateRect(&r, P(3, dpi), P(3, dpi));
            if (PtInRect(&r, pt)) return i;
        }
        return -1;
    case Kind::Choice:
        for (int i = 0; i < (int)st->items.size(); ++i) {
            const RECT r = CardRect(dpi, i);
            if (PtInRect(&r, pt)) return i;
        }
        return -1;
    default:
        return PtInRect(&rc, pt) ? 0 : -1;
    }
}

// ---- painting ----------------------------------------------------------------------------
void PaintToggle(HWND h, State* st, Canvas& c, const RECT& rc, UINT dpi) {
    const Theme& t = T();
    const bool en = IsWindowEnabled(h) != FALSE;
    const bool on = st->value != 0;
    const int sw = P(40, dpi), sh = P(20, dpi);
    const RECT s{RcW(rc) - sw - 1, (RcH(rc) - sh) / 2, RcW(rc) - 1, (RcH(rc) - sh) / 2 + sh};
    const int cy = (s.top + s.bottom) / 2, kr = P(st->pressed == 0 ? 7 : 6, dpi);
    if (on) {
        const COLORREF fill = !en ? t.textDisabled : (st->hot == 0 ? t.accentHover : t.accent);
        c.FillRoundRect(s.left, s.top, s.right, s.bottom, sh / 2.f, Op(fill));
        Circle(c, s.right - sh / 2, cy, kr, Op(RGB(255, 255, 255)));
    } else {
        const COLORREF line = en ? t.controlStrong : t.textDisabled;
        c.FillRoundRect(s.left, s.top, s.right, s.bottom, sh / 2.f, Op(st->hot == 0 && en ? RGB(233, 233, 233) : st->bg));
        c.StrokeRoundRect(s.left, s.top, s.right, s.bottom, sh / 2.f, Op(line));
        Circle(c, s.left + sh / 2, cy, kr, Op(line));
    }
    if (st->focused) c.StrokeRoundRect(s.left - 3, s.top - 3, s.right + 3, s.bottom + 3, sh / 2.f + 3, Op(t.text));
    Text(c, on ? L"On" : L"Off", RECT{0, 0, s.left - P(12, dpi), RcH(rc)}, Font(FontKind::Body, dpi),
         en ? t.text : t.textDisabled, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
}

COLORREF SliderColorAt(State* st, double t) {
    switch (st->style) {
    case SliderStyle::Hue: return HsvToRgb(t * 360.0, 1.0, 1.0);
    case SliderStyle::Saturation: return HsvToRgb(st->h, t, std::max(st->v, 0.25));
    case SliderStyle::Brightness: return HsvToRgb(st->h, st->s, t);
    case SliderStyle::Alpha: return HsvToRgb(st->h, st->s, st->v);
    default: return T().accent;
    }
}

void PaintSlider(HWND h, State* st, Canvas& c, const RECT& rc, UINT dpi) {
    const Theme& th = T();
    const bool en = IsWindowEnabled(h) != FALSE;
    const SliderGeo g = SliderGeometry(h, rc);
    const double t = (double)(st->value - st->minV) / std::max(1, st->maxV - st->minV);
    const int tx = g.x0 + (int)std::lround(t * (g.x1 - g.x0));
    if (st->style == SliderStyle::Accent) {
        const int hh = P(2, dpi);
        c.FillRoundRect(g.x0, g.cy - hh, g.x1, g.cy + hh, (float)hh, Op(en ? RGB(138, 138, 138) : th.textDisabled));
        if (en) c.FillRoundRect(g.x0, g.cy - hh, std::max(g.x0 + 2 * hh, tx), g.cy + hh, (float)hh, Op(th.accent));
    } else {
        const int hh = P(4, dpi);
        const int span = std::max(1, g.x1 - g.x0);
        const int checker = P(4, dpi);
        c.FillRoundRectFn(g.x0, g.cy - hh, g.x1, g.cy + hh, (float)hh, [&](int x, int y) {
            const double u = Clamp((double)(x - g.x0) / span, 0.0, 1.0);
            COLORREF col = SliderColorAt(st, u);
            if (st->style == SliderStyle::Alpha) {
                const COLORREF base = (((x / checker) + (y / checker)) & 1) ? RGB(204, 204, 204) : RGB(255, 255, 255);
                col = Lerp(base, col, u);
            }
            if (!en) col = Lerp(col, RGB(220, 220, 220), 0.7);
            return Op(col);
        });
        c.StrokeRoundRect(g.x0, g.cy - hh, g.x1, g.cy + hh, (float)hh, Premul(RGB(0, 0, 0), 40));
    }
    // thumb
    Circle(c, tx, g.cy, g.r, Op(RGB(255, 255, 255)));
    c.StrokeRoundRect(tx - g.r, g.cy - g.r, tx + g.r, g.cy + g.r, (float)g.r, Op(RGB(206, 206, 206)));
    const int ir = P(st->dragging ? 5 : (st->hot == 0 ? 7 : 6), dpi);
    const COLORREF inner = !en ? th.textDisabled
                         : (st->style == SliderStyle::Accent ? th.accent
                         : (st->style == SliderStyle::Alpha ? SliderColorAt(st, 1.0) : SliderColorAt(st, t)));
    Circle(c, tx, g.cy, ir, Op(inner));
    if (st->focused) c.StrokeRoundRect(tx - g.r - 2, g.cy - g.r - 2, tx + g.r + 2, g.cy + g.r + 2, (float)g.r + 2, Op(th.text));
}

void PaintSegmented(HWND h, State* st, Canvas& c, const RECT& rc, UINT dpi) {
    const Theme& t = T();
    const bool en = IsWindowEnabled(h) != FALSE;
    const float r = (float)P(5, dpi);
    c.FillRoundRect(0, 0, RcW(rc), RcH(rc), r, Op(t.control));
    c.StrokeRoundRect(0, 0, RcW(rc), RcH(rc), r, Op(t.controlBorder));
    const int n = std::max(1, (int)st->items.size());
    const int in = P(3, dpi);
    for (int i = 0; i < n; ++i) {
        const int x0 = RcW(rc) * i / n, x1 = RcW(rc) * (i + 1) / n;
        if (i == st->value) c.FillRoundRect(x0 + in, in, x1 - in, RcH(rc) - in, r - 1, Op(en ? t.accent : t.textDisabled));
        else if (i == st->hot && en) c.FillRoundRect(x0 + in, in, x1 - in, RcH(rc) - in, r - 1, Op(t.controlHover));
    }
    if (st->focused) c.StrokeRoundRect(1, 1, RcW(rc) - 1, RcH(rc) - 1, r, Op(t.text));
    for (int i = 0; i < n && i < (int)st->items.size(); ++i) {
        const int x0 = RcW(rc) * i / n, x1 = RcW(rc) * (i + 1) / n;
        const COLORREF col = i == st->value ? RGB(255, 255, 255) : (en ? t.text : t.textDisabled);
        Text(c, st->items[i], RECT{x0, 0, x1, RcH(rc)}, Font(FontKind::Body, dpi), col, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
}

void PaintSwatches(HWND h, State* st, Canvas& c, UINT dpi) {
    const Theme& t = T();
    const bool en = IsWindowEnabled(h) != FALSE;
    for (int i = 0; i < (int)st->colors.size(); ++i) {
        const RECT r = SwatchRect(dpi, i);
        const float rad = (float)P(5, dpi);
        if (i == st->value) {
            const int g = P(3, dpi);
            c.StrokeRoundRect(r.left - g, r.top - g, r.right + g, r.bottom + g, rad + g, Op(t.accent));
            c.StrokeRoundRect(r.left - g + 1, r.top - g + 1, r.right + g - 1, r.bottom + g - 1, rad + g - 1, Op(t.accent));
        }
        COLORREF col = st->colors[i];
        if (!en) col = Lerp(col, st->bg, 0.6);
        c.FillRoundRect(r.left, r.top, r.right, r.bottom, rad, Op(col));
        c.StrokeRoundRect(r.left, r.top, r.right, r.bottom, rad, Premul(RGB(0, 0, 0), i == st->hot ? 110 : 45));
    }
}

void PaintChoice(HWND h, State* st, Canvas& c, UINT dpi) {
    const Theme& t = T();
    const bool en = IsWindowEnabled(h) != FALSE;
    std::vector<std::pair<RECT, std::wstring>> labels;
    for (int i = 0; i < (int)st->items.size(); ++i) {
        const RECT r = CardRect(dpi, i);
        const float rad = (float)P(6, dpi);
        c.FillRoundRect(r.left, r.top, r.right, r.bottom, rad, Op(RGB(255, 255, 255)));
        if (i == st->value) {
            c.StrokeRoundRect(r.left, r.top, r.right, r.bottom, rad, Op(en ? t.accent : t.textDisabled));
            c.StrokeRoundRect(r.left + 1, r.top + 1, r.right - 1, r.bottom - 1, rad - 1, Op(en ? t.accent : t.textDisabled));
        } else {
            c.StrokeRoundRect(r.left, r.top, r.right, r.bottom, rad, Op(i == st->hot && en ? RGB(150, 150, 150) : t.controlBorder));
        }
        const RECT area{r.left + P(10, dpi), r.top + P(10, dpi), r.right - P(10, dpi), r.top + P(84, dpi)};
        if (st->painter) {
            c.SetClip(area);
            st->painter(c, i, area, dpi);
            c.ResetClip();
        }
        const int cx = r.left + P(20, dpi), cy = r.bottom - P(21, dpi), rr = P(8, dpi);
        if (i == st->value) {
            Circle(c, cx, cy, rr, Op(en ? t.accent : t.textDisabled));
            Circle(c, cx, cy, P(3, dpi), Op(RGB(255, 255, 255)));
        } else {
            Circle(c, cx, cy, rr, Op(t.controlStrong));
            Circle(c, cx, cy, rr - 1, Op(RGB(255, 255, 255)));
        }
        labels.emplace_back(RECT{cx + rr + P(8, dpi), cy - P(12, dpi), r.right - P(6, dpi), cy + P(12, dpi)}, st->items[i]);
    }
    for (auto& l : labels)
        Text(c, l.second, l.first, Font(FontKind::Body, dpi), en ? t.text : t.textDisabled, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
}

void PaintButton(HWND h, State* st, Canvas& c, const RECT& rc, UINT dpi) {
    const Theme& t = T();
    const bool en = IsWindowEnabled(h) != FALSE;
    const float r = (float)P(5, dpi);
    COLORREF fill, txt;
    if (st->accent) {
        fill = !en ? t.textDisabled : (st->pressed == 0 && st->hot == 0 ? t.accentPressed : (st->hot == 0 ? t.accentHover : t.accent));
        txt = RGB(255, 255, 255);
    } else {
        fill = st->pressed == 0 && st->hot == 0 ? t.controlPressed : (st->hot == 0 && en ? t.controlHover : t.control);
        txt = en ? t.text : t.textDisabled;
    }
    c.FillRoundRect(0, 0, RcW(rc), RcH(rc), r, Op(fill));
    if (!st->accent) c.StrokeRoundRect(0, 0, RcW(rc), RcH(rc), r, Op(t.controlBorder));
    if (st->focused) c.StrokeRoundRect(1, 1, RcW(rc) - 1, RcH(rc) - 1, r, Op(t.text));
    Text(c, st->text, rc, Font(FontKind::Body, dpi), txt, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

void PaintLink(HWND h, State* st, Canvas& c, const RECT& rc, UINT dpi) {
    const Theme& t = T();
    const bool en = IsWindowEnabled(h) != FALSE;
    const COLORREF col = !en ? t.textDisabled : (st->hot == 0 ? t.accentHover : t.accent);
    HFONT f = Font(FontKind::Body, dpi);
    if (st->hot == 0 && en) {
        const int w = TextWidth(f, st->text);
        const int y = RcH(rc) / 2 + P(9, dpi);
        c.FillRect(0, y, std::min(w, (int)RcW(rc)), y + 1, Op(col));
    }
    if (st->focused) c.StrokeRoundRect(0, 0, RcW(rc), RcH(rc), 2.f, Op(t.text));
    Text(c, st->text, rc, f, col, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
}

void PaintColorButton(HWND h, State* st, Canvas& c, const RECT& rc, UINT dpi) {
    const Theme& t = T();
    const bool en = IsWindowEnabled(h) != FALSE;
    const float r = (float)P(5, dpi);
    c.FillRoundRect(0, 0, RcW(rc), RcH(rc), r, Op(st->hot == 0 && en ? t.controlHover : t.control));
    c.StrokeRoundRect(0, 0, RcW(rc), RcH(rc), r, Op(t.controlBorder));
    const int in = P(4, dpi);
    COLORREF col = st->color;
    if (!en) col = Lerp(col, st->bg, 0.65);
    c.FillRoundRect(in, in, RcW(rc) - in, RcH(rc) - in, r - 1, Op(col));
    c.StrokeRoundRect(in, in, RcW(rc) - in, RcH(rc) - in, r - 1, Premul(RGB(0, 0, 0), 50));
    if (st->focused) c.StrokeRoundRect(1, 1, RcW(rc) - 1, RcH(rc) - 1, r, Op(t.text));
}

void Paint(HWND h, State* st) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(h, &ps);
    RECT rc;
    GetClientRect(h, &rc);
    const UINT dpi = GetDpiForWindow(h);
    Canvas& c = st->canvas;
    if (RcW(rc) > 0 && RcH(rc) > 0 && c.Resize(RcW(rc), RcH(rc))) {
        c.Clear(Op(st->bg));
        switch (st->kind) {
        case Kind::Toggle: PaintToggle(h, st, c, rc, dpi); break;
        case Kind::Slider: PaintSlider(h, st, c, rc, dpi); break;
        case Kind::Segmented: PaintSegmented(h, st, c, rc, dpi); break;
        case Kind::Swatches: PaintSwatches(h, st, c, dpi); break;
        case Kind::Choice: PaintChoice(h, st, c, dpi); break;
        case Kind::Button: PaintButton(h, st, c, rc, dpi); break;
        case Kind::Link: PaintLink(h, st, c, rc, dpi); break;
        case Kind::ColorButton: PaintColorButton(h, st, c, rc, dpi); break;
        }
        BitBlt(dc, 0, 0, RcW(rc), RcH(rc), c.DC(), 0, 0, SRCCOPY);
    }
    EndPaint(h, &ps);
}

// ---- behavior ----------------------------------------------------------------------------
void SetValueAndNotify(HWND h, State* st, int v, WORD code = CN_CHANGED) {
    v = Clamp(v, st->minV, st->maxV);
    if (v == st->value) return;
    st->value = v;
    InvalidateRect(h, nullptr, FALSE);
    Notify(h, code);
}

void Activate(HWND h, State* st, int part) {
    switch (st->kind) {
    case Kind::Toggle: SetValueAndNotify(h, st, st->value ? 0 : 1); break;
    case Kind::Segmented:
    case Kind::Swatches:
    case Kind::Choice:
        if (part >= 0) SetValueAndNotify(h, st, part);
        break;
    case Kind::Button:
    case Kind::Link:
    case Kind::ColorButton:
        Notify(h, BN_CLICKED);
        break;
    default: break;
    }
}

LRESULT CALLBACK Proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    State* st = Get(h);
    if (!st) return DefWindowProcW(h, msg, wp, lp);
    switch (msg) {
    case WM_PAINT: Paint(h, st); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_ENABLE: InvalidateRect(h, nullptr, FALSE); return 0;
    case WM_SETFOCUS:
        st->focused = GetKeyState(VK_LBUTTON) >= 0;   // focus ring for keyboard navigation only
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_KILLFOCUS: st->focused = false; InvalidateRect(h, nullptr, FALSE); return 0;
    case WM_GETDLGCODE: return DLGC_WANTARROWS | DLGC_WANTCHARS;
    case WM_SETCURSOR:
        if (st->kind == Kind::Link && LOWORD(lp) == HTCLIENT) { SetCursor(LoadCursorW(nullptr, IDC_HAND)); return TRUE; }
        break;
    case WM_MOUSEMOVE: {
        if (!st->tracking) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, h, 0};
            st->tracking = TrackMouseEvent(&tme) != FALSE;
        }
        const POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        if (st->dragging) {
            SetValueAndNotify(h, st, SliderValueAt(h, st, pt.x));
            return 0;
        }
        const int part = PartAt(h, st, pt);
        if (part != st->hot) { st->hot = part; InvalidateRect(h, nullptr, FALSE); }
        return 0;
    }
    case WM_MOUSELEAVE:
        st->tracking = false;
        if (st->hot != -1) { st->hot = -1; InvalidateRect(h, nullptr, FALSE); }
        return 0;
    case WM_LBUTTONDOWN: {
        if (!IsWindowEnabled(h)) return 0;
        SetFocus(h);
        st->focused = false;
        SetCapture(h);
        const POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        st->pressed = PartAt(h, st, pt);
        if (st->kind == Kind::Slider) {
            st->dragging = true;
            SetValueAndNotify(h, st, SliderValueAt(h, st, pt.x));
        }
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    case WM_LBUTTONUP: {
        const POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        const int part = PartAt(h, st, pt);
        const int pressed = st->pressed;
        const bool wasDragging = st->dragging;
        st->pressed = -1;
        st->dragging = false;
        if (GetCapture() == h) ReleaseCapture();
        if (wasDragging) Notify(h, CN_COMMIT);
        else if (pressed >= 0 && part == pressed) Activate(h, st, part);
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    case WM_CAPTURECHANGED:
        if (st->dragging) { st->dragging = false; Notify(h, CN_COMMIT); }
        st->pressed = -1;
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_MOUSEWHEEL:
        if (st->kind == Kind::Slider && GetFocus() == h) {
            const int step = std::max(1, (st->maxV - st->minV) / 50);
            SetValueAndNotify(h, st, st->value + (GET_WHEEL_DELTA_WPARAM(wp) > 0 ? step : -step), CN_COMMIT);
            return 0;
        }
        return SendMessageW(GetParent(h), msg, wp, lp);   // let the page scroll
    case WM_KEYDOWN: {
        const int range = st->maxV - st->minV;
        switch (st->kind) {
        case Kind::Slider: {
            int v = st->value;
            if (wp == VK_LEFT || wp == VK_DOWN) v -= std::max(1, range / 100);
            else if (wp == VK_RIGHT || wp == VK_UP) v += std::max(1, range / 100);
            else if (wp == VK_PRIOR) v += std::max(1, range / 10);
            else if (wp == VK_NEXT) v -= std::max(1, range / 10);
            else if (wp == VK_HOME) v = st->minV;
            else if (wp == VK_END) v = st->maxV;
            else break;
            SetValueAndNotify(h, st, v, CN_COMMIT);
            return 0;
        }
        case Kind::Segmented:
        case Kind::Swatches:
        case Kind::Choice: {
            const int n = (int)(st->kind == Kind::Swatches ? st->colors.size() : st->items.size());
            if (wp == VK_LEFT || wp == VK_UP) { SetValueAndNotify(h, st, std::max(0, st->value - 1)); return 0; }
            if (wp == VK_RIGHT || wp == VK_DOWN) { SetValueAndNotify(h, st, std::min(n - 1, st->value + 1)); return 0; }
            break;
        }
        default:
            if (wp == VK_SPACE || wp == VK_RETURN) { Activate(h, st, 0); return 0; }
            break;
        }
        break;
    }
    case WM_NCDESTROY:
        SetWindowLongPtrW(h, GWLP_USERDATA, 0);
        delete st;
        return 0;
    default: break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

HWND Make(HWND parent, int id, State* st) {
    HINSTANCE inst = GetModuleHandleW(nullptr);
    if (!g_atom) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = &Proc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kClass;
        g_atom = RegisterClassExW(&wc);
    }
    st->bg = T().card;
    HWND h = CreateWindowExW(0, kClass, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 0, 10, 10, parent,
                             reinterpret_cast<HMENU>((INT_PTR)id), inst, nullptr);
    if (!h) { delete st; return nullptr; }
    SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
    if (!st->text.empty()) SetWindowTextW(h, st->text.c_str());   // accessible name
    return h;
}

COLORREF ReadAccent() {
    DWORD v = 0, cb = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\DWM", L"AccentColor", RRF_RT_REG_DWORD, nullptr, &v, &cb) == ERROR_SUCCESS) {
        const COLORREF c = RGB(v & 255, (v >> 8) & 255, (v >> 16) & 255);   // stored as 0xAABBGGRR
        const double lum = (0.2126 * GetRValue(c) + 0.7152 * GetGValue(c) + 0.0722 * GetBValue(c)) / 255.0;
        if (lum > 0.08 && lum < 0.75) return c;   // ignore unreadable extremes
    }
    return RGB(0, 103, 192);
}

} // namespace

const Theme& T() {
    static Theme theme = [] {
        Theme t;
        t.accent = ReadAccent();
        t.accentHover = MixColor(t.accent, RGB(255, 255, 255), 0.12f);
        t.accentPressed = MixColor(t.accent, RGB(255, 255, 255), 0.24f);
        return t;
    }();
    return theme;
}

HFONT Font(FontKind kind, UINT dpi) {
    static std::unordered_map<uint64_t, HFONT> cache;
    const uint64_t key = ((uint64_t)dpi << 8) | (uint64_t)kind;
    auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    LOGFONTW lf{};
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    lf.lfWeight = FW_NORMAL;
    const wchar_t* face = L"Segoe UI";
    int px = 14;
    switch (kind) {
    case FontKind::Body: px = 14; break;
    case FontKind::BodyStrong: px = 14; lf.lfWeight = FW_SEMIBOLD; break;
    case FontKind::Small: px = 12; break;
    case FontKind::Header: px = 16; lf.lfWeight = FW_SEMIBOLD; break;
    case FontKind::Title: px = 28; face = L"Segoe UI Semibold"; lf.lfWeight = FW_SEMIBOLD; break;
    case FontKind::Glyph: px = 16; face = L"Segoe MDL2 Assets"; break;
    case FontKind::GlyphLarge: px = 22; face = L"Segoe MDL2 Assets"; break;
    case FontKind::GlyphSmall: px = 11; face = L"Segoe MDL2 Assets"; break;
    }
    lf.lfHeight = -MulDiv(px, (int)dpi, 96);
    wcscpy_s(lf.lfFaceName, face);
    HFONT f = CreateFontIndirectW(&lf);
    cache[key] = f;
    return f;
}

int TextWidth(HFONT font, const std::wstring& text) {
    HDC dc = GetDC(nullptr);
    HGDIOBJ old = SelectObject(dc, font);
    SIZE sz{};
    GetTextExtentPoint32W(dc, text.c_str(), (int)text.size(), &sz);
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
    return sz.cx;
}

HWND CreateToggle(HWND parent, int id, bool on) {
    auto* st = new State;
    st->kind = Kind::Toggle;
    st->minV = 0;
    st->maxV = 1;
    st->value = on ? 1 : 0;
    return Make(parent, id, st);
}

HWND CreateSlider(HWND parent, int id, int minV, int maxV, int value, SliderStyle style) {
    auto* st = new State;
    st->kind = Kind::Slider;
    st->minV = minV;
    st->maxV = std::max(minV + 1, maxV);
    st->value = Clamp(value, st->minV, st->maxV);
    st->style = style;
    return Make(parent, id, st);
}

HWND CreateSegmented(HWND parent, int id, const std::vector<std::wstring>& options, int selected) {
    auto* st = new State;
    st->kind = Kind::Segmented;
    st->items = options;
    st->minV = 0;
    st->maxV = std::max(0, (int)options.size() - 1);
    st->value = selected;
    return Make(parent, id, st);
}

HWND CreateSwatches(HWND parent, int id, const std::vector<COLORREF>& colors, int selected) {
    auto* st = new State;
    st->kind = Kind::Swatches;
    st->colors = colors;
    st->minV = -1;
    st->maxV = std::max(0, (int)colors.size() - 1);
    st->value = selected;
    return Make(parent, id, st);
}

HWND CreateChoiceCards(HWND parent, int id, const std::vector<std::wstring>& labels, int selected, PreviewPainter painter) {
    auto* st = new State;
    st->kind = Kind::Choice;
    st->items = labels;
    st->minV = 0;
    st->maxV = std::max(0, (int)labels.size() - 1);
    st->value = selected;
    st->painter = std::move(painter);
    return Make(parent, id, st);
}

HWND CreateButton(HWND parent, int id, const std::wstring& text, bool accent) {
    auto* st = new State;
    st->kind = Kind::Button;
    st->text = text;
    st->accent = accent;
    return Make(parent, id, st);
}

HWND CreateLink(HWND parent, int id, const std::wstring& text) {
    auto* st = new State;
    st->kind = Kind::Link;
    st->text = text;
    return Make(parent, id, st);
}

HWND CreateColorButton(HWND parent, int id, COLORREF color) {
    auto* st = new State;
    st->kind = Kind::ColorButton;
    st->color = color;
    st->text = L"Choose color";
    return Make(parent, id, st);
}

// ---- flat combo box ----------------------------------------------------------------------
// The closed box is painted here (WM_PAINT is taken over through a subclass); the drop-down list
// is the standard one with owner-drawn items.
namespace {
constexpr UINT_PTR kComboSubclass = 0xDF0C;

struct ComboState {
    COLORREF bg;
    bool tracking = false;
    bool focusRing = false;
    Canvas canvas;
};

std::wstring ComboText(HWND h, int index) {
    if (index < 0) return {};
    const int len = (int)SendMessageW(h, CB_GETLBTEXTLEN, (WPARAM)index, 0);
    if (len <= 0) return {};
    std::wstring s((size_t)len + 1, L'\0');
    SendMessageW(h, CB_GETLBTEXT, (WPARAM)index, reinterpret_cast<LPARAM>(s.data()));
    s.resize(wcslen(s.c_str()));
    return s;
}

void PaintCombo(HWND h, ComboState* cs, HDC dc) {
    RECT rc;
    GetClientRect(h, &rc);
    Canvas& c = cs->canvas;
    if (RcW(rc) <= 0 || RcH(rc) <= 0 || !c.Resize(RcW(rc), RcH(rc))) return;
    const UINT dpi = GetDpiForWindow(h);
    const Theme& t = T();
    const bool en = IsWindowEnabled(h) != FALSE;
    const bool dropped = SendMessageW(h, CB_GETDROPPEDSTATE, 0, 0) != 0;
    POINT cur{};
    GetCursorPos(&cur);
    const bool hot = en && WindowFromPoint(cur) == h;
    const int w = RcW(rc), hh = RcH(rc);
    const float r = (float)P(5, dpi);
    c.Clear(Op(cs->bg));
    c.FillRoundRect(0, 0, w, hh, r, Op(dropped ? t.controlPressed : (hot ? t.controlHover : t.control)));
    c.StrokeRoundRect(0, 0, w, hh, r, Op(t.controlBorder));
    c.FillRect((int)r, hh - 1, w - (int)r, hh, Premul(RGB(0, 0, 0), en ? 38 : 16));   // WinUI-style darker bottom edge
    if (cs->focusRing && GetFocus() == h && !dropped) c.StrokeRoundRect(1, 1, w - 1, hh - 1, r, Op(t.text));
    HFONT font = reinterpret_cast<HFONT>(SendMessageW(h, WM_GETFONT, 0, 0));
    if (!font) font = Font(FontKind::Body, dpi);
    const std::wstring text = ComboText(h, (int)SendMessageW(h, CB_GETCURSEL, 0, 0));
    Text(c, text, RECT{P(11, dpi), 0, w - P(34, dpi), hh}, font, en ? t.text : t.textDisabled,
         DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    const int dy = dropped ? P(1, dpi) : 0;
    Text(c, L"\xE70D", RECT{w - P(34, dpi), dy, w - P(10, dpi), hh + dy}, Font(FontKind::GlyphSmall, dpi),
         en ? t.textDim : t.textDisabled, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    BitBlt(dc, 0, 0, w, hh, c.DC(), 0, 0, SRCCOPY);
}

LRESULT CALLBACK ComboProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR ref) {
    auto* cs = reinterpret_cast<ComboState*>(ref);
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        PaintCombo(h, cs, dc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_PRINTCLIENT:
        PaintCombo(h, cs, reinterpret_cast<HDC>(wp));
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_MOUSEMOVE:
        if (!cs->tracking) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, h, 0};
            cs->tracking = TrackMouseEvent(&tme) != FALSE;
            InvalidateRect(h, nullptr, FALSE);
        }
        break;
    case WM_MOUSELEAVE:
        cs->tracking = false;
        InvalidateRect(h, nullptr, FALSE);
        break;
    case WM_SETFOCUS:
        cs->focusRing = GetKeyState(VK_LBUTTON) >= 0;   // focus ring for keyboard navigation only
        break;
    case WM_NCDESTROY: {
        RemoveWindowSubclass(h, ComboProc, kComboSubclass);
        delete cs;
        return DefSubclassProc(h, msg, wp, lp);
    }
    default:
        break;
    }
    const LRESULT res = DefSubclassProc(h, msg, wp, lp);
    switch (msg) {   // state changes the default control may paint on its own
    case WM_SETFOCUS: case WM_KILLFOCUS: case WM_ENABLE: case WM_KEYDOWN: case WM_CHAR:
    case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_MOUSEWHEEL: case WM_CAPTURECHANGED:
    case CB_SETCURSEL: case CB_SHOWDROPDOWN: case CB_RESETCONTENT: case WM_UPDATEUISTATE:
        RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
        break;
    default:
        break;
    }
    return res;
}
} // namespace

HWND CreateCombo(HWND parent, int id, int widthPx, int dropHeightPx, COLORREF bg) {
    HWND h = CreateWindowExW(0, WC_COMBOBOXW, L"",
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS,
                             0, 0, widthPx, dropHeightPx, parent, reinterpret_cast<HMENU>((INT_PTR)id), GetModuleHandleW(nullptr), nullptr);
    if (!h) return nullptr;
    const UINT dpi = GetDpiForWindow(parent);
    SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(Font(FontKind::Body, dpi)), FALSE);
    SendMessageW(h, CB_SETITEMHEIGHT, (WPARAM)-1, P(26, dpi));
    SendMessageW(h, CB_SETITEMHEIGHT, 0, P(30, dpi));
    SendMessageW(h, CB_SETMINVISIBLE, 14, 0);
    StyleCombo(h, bg);
    return h;
}

void StyleCombo(HWND combo, COLORREF bg) {
    if (!combo) return;
    DWORD_PTR ref = 0;
    if (GetWindowSubclass(combo, ComboProc, kComboSubclass, &ref) && ref) {
        reinterpret_cast<ComboState*>(ref)->bg = bg;
    } else {
        auto* cs = new ComboState{bg};
        if (!SetWindowSubclass(combo, ComboProc, kComboSubclass, reinterpret_cast<DWORD_PTR>(cs))) delete cs;
    }
    InvalidateRect(combo, nullptr, FALSE);
}

void MeasureComboItem(MEASUREITEMSTRUCT* mis, UINT dpi) {
    if (!mis || mis->CtlType != ODT_COMBOBOX) return;
    mis->itemHeight = (UINT)P(mis->itemID == (UINT)-1 ? 26 : 30, dpi);
}

void DrawComboItem(const DRAWITEMSTRUCT* dis) {
    if (!dis || dis->CtlType != ODT_COMBOBOX || dis->itemAction == ODA_FOCUS) return;
    if (dis->itemState & ODS_COMBOBOXEDIT) {   // the closed box is painted by the subclass
        InvalidateRect(dis->hwndItem, nullptr, FALSE);
        return;
    }
    const RECT rc = dis->rcItem;
    const int w = RcW(rc), h = RcH(rc);
    static Canvas c;   // UI thread only
    if (w <= 0 || h <= 0 || !c.Resize(w, h)) return;
    const UINT dpi = GetDpiForWindow(dis->hwndItem);
    const Theme& t = T();
    c.Clear(Op(GetSysColor(COLOR_WINDOW)));
    if (dis->itemID != (UINT)-1) {
        if (dis->itemState & ODS_SELECTED) {
            c.FillRoundRect(P(4, dpi), P(2, dpi), w - P(4, dpi), h - P(2, dpi), (float)P(4, dpi), Op(t.navSelected));
            const int ph = P(16, dpi);
            c.FillRoundRect(P(4, dpi), (h - ph) / 2, P(4, dpi) + P(3, dpi), (h + ph) / 2, (float)P(3, dpi) / 2.f, Op(t.accent));
        }
        HFONT font = reinterpret_cast<HFONT>(SendMessageW(dis->hwndItem, WM_GETFONT, 0, 0));
        if (!font) font = Font(FontKind::Body, dpi);
        Text(c, ComboText(dis->hwndItem, (int)dis->itemID), RECT{P(14, dpi), 0, w - P(8, dpi), h}, font,
             (dis->itemState & ODS_DISABLED) ? t.textDisabled : t.text, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    BitBlt(dis->hDC, rc.left, rc.top, w, h, c.DC(), 0, 0, SRCCOPY);
}

int GetValue(HWND ctl) {
    State* st = ctl ? Get(ctl) : nullptr;
    return st ? st->value : 0;
}

void SetValue(HWND ctl, int value) {
    State* st = ctl ? Get(ctl) : nullptr;
    if (!st) return;
    value = Clamp(value, st->minV, st->maxV);
    if (st->value != value) {
        st->value = value;
        InvalidateRect(ctl, nullptr, FALSE);
    }
}

void SetColor(HWND ctl, COLORREF color) {
    State* st = ctl ? Get(ctl) : nullptr;
    if (!st || st->color == color) return;
    st->color = color;
    InvalidateRect(ctl, nullptr, FALSE);
}

COLORREF GetColor(HWND ctl) {
    State* st = ctl ? Get(ctl) : nullptr;
    return st ? st->color : 0;
}

void SetSliderContext(HWND ctl, double h, double s, double v) {
    State* st = ctl ? Get(ctl) : nullptr;
    if (!st) return;
    st->h = h;
    st->s = s;
    st->v = v;
    InvalidateRect(ctl, nullptr, FALSE);
}

void SetBackground(HWND ctl, COLORREF bg) {
    State* st = ctl ? Get(ctl) : nullptr;
    if (!st) return;
    st->bg = bg;
    InvalidateRect(ctl, nullptr, FALSE);
}

SIZE IdealSize(HWND ctl) {
    State* st = ctl ? Get(ctl) : nullptr;
    const UINT dpi = GetDpiForWindow(ctl);
    if (!st) return SIZE{P(100, dpi), P(32, dpi)};
    switch (st->kind) {
    case Kind::Toggle: return SIZE{P(96, dpi), P(28, dpi)};
    case Kind::Slider: return SIZE{P(260, dpi), P(28, dpi)};
    case Kind::Segmented: {
        int w = 0;
        for (const auto& s : st->items) w = std::max(w, TextWidth(Font(FontKind::Body, dpi), s));
        return SIZE{(w + P(28, dpi)) * std::max(1, (int)st->items.size()), P(32, dpi)};
    }
    case Kind::Swatches: {
        const int n = std::max(1, (int)st->colors.size());
        const RECT last = SwatchRect(dpi, n - 1);
        return SIZE{last.right + P(4, dpi), last.bottom + P(4, dpi)};
    }
    case Kind::Choice: {
        const RECT last = CardRect(dpi, std::max(0, (int)st->items.size() - 1));
        return SIZE{last.right + 1, last.bottom + 1};
    }
    case Kind::Button:
        return SIZE{std::max(P(96, dpi), TextWidth(Font(FontKind::Body, dpi), st->text) + P(32, dpi)), P(32, dpi)};
    case Kind::Link:
        return SIZE{TextWidth(Font(FontKind::Body, dpi), st->text) + P(6, dpi), P(24, dpi)};
    case Kind::ColorButton: return SIZE{P(56, dpi), P(32, dpi)};
    }
    return SIZE{P(100, dpi), P(32, dpi)};
}

void RgbToHsv(COLORREF c, double& h, double& s, double& v) {
    const double r = GetRValue(c) / 255.0, g = GetGValue(c) / 255.0, b = GetBValue(c) / 255.0;
    const double mx = std::max({r, g, b}), mn = std::min({r, g, b}), d = mx - mn;
    v = mx;
    s = mx > 0 ? d / mx : 0;
    if (d <= 1e-9) h = 0;
    else if (mx == r) h = 60.0 * std::fmod((g - b) / d, 6.0);
    else if (mx == g) h = 60.0 * ((b - r) / d + 2.0);
    else h = 60.0 * ((r - g) / d + 4.0);
    if (h < 0) h += 360.0;
}

COLORREF HsvToRgb(double h, double s, double v) {
    h = std::fmod(h, 360.0);
    if (h < 0) h += 360.0;
    s = Clamp(s, 0.0, 1.0);
    v = Clamp(v, 0.0, 1.0);
    const double c = v * s, x = c * (1 - std::fabs(std::fmod(h / 60.0, 2.0) - 1)), m = v - c;
    double r = 0, g = 0, b = 0;
    switch ((int)(h / 60.0)) {
    case 0: r = c; g = x; break;
    case 1: r = x; g = c; break;
    case 2: g = c; b = x; break;
    case 3: g = x; b = c; break;
    case 4: r = x; b = c; break;
    default: r = c; b = x; break;
    }
    auto ch = [m](double u) { return (BYTE)Clamp((int)std::lround((u + m) * 255.0), 0, 255); };
    return RGB(ch(r), ch(g), ch(b));
}

} // namespace ui
