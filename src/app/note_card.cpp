#include "note_card.h"
#include "app.h"
#include "frame.h"
#include "canvas.h"

namespace notecard {
namespace {

constexpr wchar_t kClass[] = L"DeskFrames.NoteCard";
constexpr UINT WM_APP_CLOSE = WM_APP + 70;      // close the card (posted: never inside its own focus changes)
constexpr UINT WM_APP_READ = WM_APP + 71;       // back from writing to reading (a sticky card that lost the keyboard)
constexpr UINT_PTR TmrFade = 1, TmrHover = 2, TmrSave = 3;
constexpr int kPartNone = -1;
constexpr int kParts = 12;
constexpr ULONGLONG kHoverGraceMs = 300;        // the mouse may be away from button and card this long

struct Card {
    int frameId = 0;
    HWND hwnd = nullptr, edit = nullptr, tip = nullptr;
    UINT dpi = 96;
    bool editing = false, sticky = false, closing = false, dirty = false, tracking = false;
    int alpha = 0, alphaFrom = 0, alphaTo = 0, fadeMs = 0;
    ULONGLONG fadeStart = 0, outsideSince = 0;
    HBRUSH brush = nullptr;
    COLORREF brushColor = CLR_INVALID;
    int hot = kPartNone;
    RECT parts[kParts]{};   // the footer (client coordinates); empty = not there
};

std::vector<Card*> g_cards;

int P(const Card* c, int v) { return MulDiv(v, (int)c->dpi, 96); }

Card* Find(int id) {
    for (Card* c : g_cards)
        if (c->frameId == id) return c;
    return nullptr;
}

Frame* FrameOf(const Card* c) { return App::Get().FindFrame(c->frameId); }

const NoteColor& Colors(const Card* c) {
    const Frame* f = FrameOf(c);
    return kNoteColors[f ? Clamp(f->Settings().noteColor, 0, kNoteColorCount - 1) : 0];
}

HFONT TextFont(UINT dpi) {   // the note's text: Segoe UI, a little larger than the settings' text
    static std::unordered_map<UINT, HFONT> fonts;
    auto it = fonts.find(dpi);
    if (it != fonts.end()) return it->second;
    LOGFONTW lf{};
    lf.lfHeight = -MulDiv(15, (int)dpi, 96);
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(lf.lfFaceName, L"Segoe UI");
    return fonts[dpi] = CreateFontIndirectW(&lf);
}

HFONT SmallFont(UINT dpi) {
    static std::unordered_map<UINT, HFONT> fonts;
    auto it = fonts.find(dpi);
    if (it != fonts.end()) return it->second;
    LOGFONTW lf{};
    lf.lfHeight = -MulDiv(12, (int)dpi, 96);
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(lf.lfFaceName, L"Segoe UI");
    return fonts[dpi] = CreateFontIndirectW(&lf);
}

HFONT GlyphFont(UINT dpi) {
    static std::unordered_map<UINT, HFONT> fonts;
    auto it = fonts.find(dpi);
    if (it != fonts.end()) return it->second;
    LOGFONTW lf{};
    lf.lfHeight = -MulDiv(14, (int)dpi, 96);
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(lf.lfFaceName, App::Get().HasGlyphFont() ? L"Segoe MDL2 Assets" : L"Segoe UI Symbol");
    return fonts[dpi] = CreateFontIndirectW(&lf);
}

// How long a fade takes (Settings → Effects); 0 = no fading.
int FadeMs() {
    const GlobalSettings& g = App::Get().Global();
    if (!g.animFade) return 0;
    return g.animSpeed == 0 ? 90 : g.animSpeed == 2 ? 230 : 140;
}

std::wstring EditText(HWND e) {
    const int len = GetWindowTextLengthW(e);
    std::wstring raw((size_t)len + 1, L'\0');
    GetWindowTextW(e, raw.data(), len + 1);
    raw.resize((size_t)len);
    std::wstring out;
    for (wchar_t ch : raw)
        if (ch != L'\r') out += ch;
    return out;
}

void SetText(Card* c, const std::wstring& note) {
    std::wstring text;   // (the edit wants CR LF)
    for (wchar_t ch : note) {
        if (ch == L'\n') text += L'\r';
        text += ch;
    }
    SetWindowTextW(c->edit, text.c_str());
    c->dirty = false;
}

void Save(Card* c) {
    KillTimer(c->hwnd, TmrSave);
    if (!c->dirty) return;
    c->dirty = false;
    Frame* f = FrameOf(c);
    if (!f) return;
    std::wstring t = EditText(c->edit);
    while (!t.empty() && iswspace(t.back())) t.pop_back();   // (trailing lines and spaces)
    f->SetNoteText(t);
}

void ApplyAlpha(Card* c) { SetLayeredWindowAttributes(c->hwnd, 0, (BYTE)Clamp(c->alpha, 0, 255), LWA_ALPHA); }

void Destroy(Card* c) {
    g_cards.erase(std::remove(g_cards.begin(), g_cards.end(), c), g_cards.end());
    const int id = c->frameId;
    HWND h = c->hwnd;
    c->hwnd = nullptr;
    if (h) {
        SetWindowLongPtrW(h, GWLP_USERDATA, 0);
        const bool hadFocus = GetFocus() == c->edit;
        DestroyWindow(h);   // (the edit and the tip go with it)
        if (hadFocus)
            if (Frame* f = App::Get().FindFrame(id)) SetFocus(f->Hwnd());
    }
    if (c->brush) DeleteObject(c->brush);
    delete c;
    if (Frame* f = App::Get().FindFrame(id)) f->Redraw();   // (its note button)
}

void FadeTo(Card* c, int to) {
    const int ms = FadeMs();
    if (ms <= 0 || !IsWindowVisible(c->hwnd)) {
        c->alpha = to;
        ApplyAlpha(c);
        KillTimer(c->hwnd, TmrFade);
        return;
    }
    c->alphaFrom = c->alpha;
    c->alphaTo = to;
    c->fadeStart = GetTickCount64();
    c->fadeMs = ms;
    SetTimer(c->hwnd, TmrFade, 15, nullptr);
}

// The card's size for its text, its place under the note button, and the footer's parts.
void Layout(Card* c) {
    Frame* f = FrameOf(c);
    if (!f) return;
    const RECT b = f->NoteButtonScreenRect();
    const RECT wa = WorkAreaFromRect(b);
    const int W = std::min(P(c, 300), (int)RcW(wa) - P(c, 16));
    const int padX = P(c, 14), band = P(c, 6), padTop = P(c, 10), padBottom = P(c, 8);
    const int footer = c->editing ? P(c, 36) : P(c, 24);
    const int textW = std::max(P(c, 60), W - 2 * padX);
    RECT er{};
    GetWindowRect(c->edit, &er);
    if (RcW(er) != textW)   // (the width first: the lines follow it)
        SetWindowPos(c->edit, nullptr, padX, band + padTop, textW, std::max((int)RcH(er), P(c, 40)), SWP_NOZORDER | SWP_NOACTIVATE);
    TEXTMETRICW tm{};
    HDC dc = GetDC(c->edit);
    HGDIOBJ old = SelectObject(dc, TextFont(c->dpi));
    GetTextMetricsW(dc, &tm);
    SelectObject(dc, old);
    ReleaseDC(c->edit, dc);
    const int lineH = std::max(1, (int)tm.tmHeight);
    const int lines = std::max(c->editing ? 3 : 1, (int)SendMessageW(c->edit, EM_GETLINECOUNT, 0, 0));
    const int maxLines = std::max(4, (int)(RcH(wa) * 6 / 10) / lineH);
    const int textH = std::min(lines, maxLines) * lineH + P(c, 2);
    const int H = band + padTop + textH + padBottom + footer;
    // Under the button - or above the title bar when there is no room below.
    int x = Clamp((int)b.left - P(c, 4), (int)wa.left + P(c, 8), std::max((int)wa.left + P(c, 8), (int)wa.right - W - P(c, 8)));
    int y = b.bottom + P(c, 6);
    if (y + H > wa.bottom - P(c, 8)) y = std::max((int)wa.top + P(c, 8), (int)b.top - P(c, 6) - H);
    RECT wr{};
    GetWindowRect(c->hwnd, &wr);
    if (wr.left != x || wr.top != y || RcW(wr) != W || RcH(wr) != H) SetWindowPos(c->hwnd, nullptr, x, y, W, H, SWP_NOZORDER | SWP_NOACTIVATE);
    GetWindowRect(c->edit, &er);
    if (RcW(er) != textW || RcH(er) != textH) SetWindowPos(c->edit, nullptr, padX, band + padTop, textW, textH, SWP_NOZORDER | SWP_NOACTIVATE);
    for (RECT& r : c->parts) r = RECT{};
    if (c->editing) {
        const int fy = H - footer, d = P(c, 16), gap = P(c, 7);
        int px = padX;
        for (int i = 0; i < kNoteColorCount; ++i) {
            c->parts[PartColorFirst + i] = RECT{px, fy + (footer - d) / 2, px + d, fy + (footer - d) / 2 + d};
            px += d + gap;
        }
        const int bs = P(c, 28);
        c->parts[PartDelete] = RECT{W - P(c, 8) - bs, fy + (footer - bs) / 2, W - P(c, 8), fy + (footer - bs) / 2 + bs};
        c->parts[PartPin] = RECT{c->parts[PartDelete].left - P(c, 2) - bs, c->parts[PartDelete].top, c->parts[PartDelete].left - P(c, 2),
                                 c->parts[PartDelete].bottom};
    }
    if (c->tip)
        for (int i = 0; i < kParts; ++i) {
            TTTOOLINFOW ti{};
            ti.cbSize = sizeof(ti);
            ti.hwnd = c->hwnd;
            ti.uId = (UINT_PTR)i + 1;
            ti.rect = c->parts[i];
            SendMessageW(c->tip, TTM_NEWTOOLRECTW, 0, reinterpret_cast<LPARAM>(&ti));
        }
    InvalidateRect(c->hwnd, nullptr, FALSE);
}

int PartAt(const Card* c, POINT pt) {
    for (int i = 0; i < kParts; ++i)
        if (!IsRectEmpty(&c->parts[i]) && PtInRect(&c->parts[i], pt)) return i;
    return kPartNone;
}

void Paint(Card* c, HDC target) {
    RECT rc{};
    GetClientRect(c->hwnd, &rc);
    const int W = RcW(rc), H = RcH(rc);
    if (W <= 0 || H <= 0) return;
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bmp = CreateCompatibleBitmap(target, W, H);
    HGDIOBJ oldBmp = SelectObject(dc, bmp);
    const NoteColor& nc = Colors(c);
    auto fill = [&](RECT r, COLORREF col) {
        HBRUSH br = CreateSolidBrush(col);
        FillRect(dc, &r, br);
        DeleteObject(br);
    };
    fill(rc, nc.body);
    fill(RECT{0, 0, W, P(c, 6)}, nc.band);
    SetBkMode(dc, TRANSPARENT);
    const COLORREF dim = MixColor(nc.text, nc.body, 0.45f);
    const Frame* f = FrameOf(c);
    if (c->editing) {
        HGDIOBJ oldPen = SelectObject(dc, GetStockObject(DC_PEN));
        HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(DC_BRUSH));
        const int sel = f ? Clamp(f->Settings().noteColor, 0, kNoteColorCount - 1) : 0;
        for (int i = 0; i < kNoteColorCount; ++i) {
            const RECT& r = c->parts[PartColorFirst + i];
            const bool on = i == sel, hot = c->hot == PartColorFirst + i;
            SetDCBrushColor(dc, kNoteColors[i].band);
            SetDCPenColor(dc, on ? nc.text : (hot ? dim : MixColor(kNoteColors[i].band, RGB(0, 0, 0), 0.18f)));
            const int g = on ? 0 : P(c, 2);
            Ellipse(dc, r.left + g, r.top + g, r.right - g, r.bottom - g);
            if (on) {   // a ring around the chosen one
                SetDCBrushColor(dc, kNoteColors[i].band);
                SetDCPenColor(dc, nc.body);
                Ellipse(dc, r.left + P(c, 2), r.top + P(c, 2), r.right - P(c, 2), r.bottom - P(c, 2));
            }
        }
        const bool pinned = f && f->Settings().notePinned;
        for (int part : {(int)PartPin, (int)PartDelete}) {
            const RECT& r = c->parts[part];
            const bool hot = c->hot == part;
            if (hot || (part == PartPin && pinned)) {
                SetDCBrushColor(dc, hot ? MixColor(nc.band, RGB(0, 0, 0), 0.10f) : nc.band);
                SetDCPenColor(dc, hot ? MixColor(nc.band, RGB(0, 0, 0), 0.10f) : nc.band);
                RoundRect(dc, r.left, r.top, r.right, r.bottom, P(c, 6), P(c, 6));
            }
            const bool mdl2 = App::Get().HasGlyphFont();
            const wchar_t* glyph = part == PartPin ? (mdl2 ? (pinned ? L"\xE841" : L"\xE718") : L"\x25B2")
                                                   : (mdl2 ? L"\xE74D" : L"\x2715");
            HGDIOBJ of = SelectObject(dc, GlyphFont(c->dpi));
            SetTextColor(dc, (part == PartPin && pinned) || hot ? nc.text : dim);
            RECT tr = r;
            DrawTextW(dc, glyph, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            SelectObject(dc, of);
        }
        SelectObject(dc, oldPen);
        SelectObject(dc, oldBrush);
    } else {
        HGDIOBJ of = SelectObject(dc, SmallFont(c->dpi));
        SetTextColor(dc, dim);
        const bool empty = !f || f->Settings().note.empty();
        RECT tr{P(c, 14), H - P(c, 24), W - P(c, 12), H - P(c, 4)};
        DrawTextW(dc, empty ? L"Click to write a note" : L"Click to edit", -1, &tr, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(dc, of);
    }
    BitBlt(target, 0, 0, W, H, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(dc);
}

void EnterEdit(Card* c) {
    if (c->editing) return;
    c->editing = true;
    c->outsideSince = 0;
    KillTimer(c->hwnd, TmrHover);
    Layout(c);
}

void LeaveEdit(Card* c) {   // a card of the notes shortcut: back to reading
    if (!c->editing) return;
    Save(c);
    c->editing = false;
    Layout(c);
}

void DoPart(Card* c, int part) {
    Frame* f = FrameOf(c);
    if (!f) return;
    if (part >= PartColorFirst && part < PartColorFirst + kNoteColorCount) {
        f->SetNoteLook(part - PartColorFirst, f->Settings().notePinned);
        InvalidateRect(c->hwnd, nullptr, FALSE);
        InvalidateRect(c->edit, nullptr, TRUE);
    } else if (part == PartPin) {
        f->SetNoteLook(f->Settings().noteColor, !f->Settings().notePinned);
        Layout(c);
    } else if (part == PartDelete) {   // the text goes (Ctrl+Z brings it back while the card is open)
        SendMessageW(c->edit, EM_SETSEL, 0, -1);
        SendMessageW(c->edit, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(L""));
        c->dirty = true;
        Save(c);
        Layout(c);
        SetFocus(c->edit);
    }
}

LRESULT CALLBACK EditProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR ref) {
    Card* c = reinterpret_cast<Card*>(ref);
    switch (msg) {
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE || (wp == VK_RETURN && GetKeyState(VK_CONTROL) < 0)) {   // done
            PostMessageW(c->hwnd, c->sticky ? WM_APP_READ : WM_APP_CLOSE, 0, 0);
            return 0;
        }
        if (wp == 'A' && GetKeyState(VK_CONTROL) < 0) {   // (a several-line edit has no Ctrl+A of its own)
            SendMessageW(h, EM_SETSEL, 0, -1);
            return 0;
        }
        break;
    case WM_CHAR:
        if (wp == 27 || wp == 1 || (wp == L'\n' && GetKeyState(VK_CONTROL) < 0)) return 0;   // (Esc, Ctrl+A, Ctrl+Enter: no beep)
        break;
    case WM_PAINT: {
        const LRESULT r = DefSubclassProc(h, msg, wp, lp);
        if (GetWindowTextLengthW(h) == 0) {   // what to do, where the text goes
            RECT fr{};
            SendMessageW(h, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&fr));
            HDC dc = GetDC(h);
            HGDIOBJ of = SelectObject(dc, TextFont(c->dpi));
            SetBkMode(dc, TRANSPARENT);
            const NoteColor& nc = Colors(c);
            SetTextColor(dc, MixColor(nc.text, nc.body, 0.5f));
            DrawTextW(dc, c->editing ? L"Write a note…" : L"No note yet", -1, &fr, DT_LEFT | DT_TOP | DT_NOPREFIX);
            SelectObject(dc, of);
            ReleaseDC(h, dc);
        }
        return r;
    }
    case WM_NCDESTROY:
        RemoveWindowSubclass(h, &EditProc, 1);
        break;
    default:
        break;
    }
    return DefSubclassProc(h, msg, wp, lp);
}

LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
    Card* c = reinterpret_cast<Card*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (!c) return DefWindowProcW(h, msg, wp, lp);
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        Paint(c, dc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC: {
        const NoteColor& nc = Colors(c);
        if (c->brushColor != nc.body) {
            if (c->brush) DeleteObject(c->brush);
            c->brush = CreateSolidBrush(nc.body);
            c->brushColor = nc.body;
        }
        HDC dc = reinterpret_cast<HDC>(wp);
        SetBkColor(dc, nc.body);
        SetTextColor(dc, nc.text);
        return reinterpret_cast<LRESULT>(c->brush);
    }
    case WM_COMMAND:
        if (reinterpret_cast<HWND>(lp) == c->edit) {
            if (HIWORD(wp) == EN_CHANGE) {
                c->dirty = true;
                SetTimer(h, TmrSave, 400, nullptr);   // saved as you type (when typing pauses)
                Layout(c);                             // (the card grows with the text)
            } else if (HIWORD(wp) == EN_SETFOCUS) {
                EnterEdit(c);
            }
        }
        return 0;
    case WM_MOUSEACTIVATE:
        return MA_ACTIVATE;
    case WM_MOUSEMOVE: {
        if (!c->tracking) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, h, 0};
            c->tracking = TrackMouseEvent(&tme) != FALSE;
        }
        const int part = PartAt(c, POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
        if (part != c->hot) {
            c->hot = part;
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        c->tracking = false;
        if (c->hot != kPartNone) {
            c->hot = kPartNone;
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(h, &pt);
            SetCursor(LoadCursorW(nullptr, PartAt(c, pt) != kPartNone ? IDC_HAND : (c->editing ? IDC_ARROW : IDC_IBEAM)));
            return TRUE;
        }
        break;
    case WM_LBUTTONDOWN: {
        const int part = PartAt(c, POINT{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
        if (part != kPartNone) {
            DoPart(c, part);
        } else {   // around the text: write
            SetFocus(c->edit);
            EnterEdit(c);
        }
        return 0;
    }
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE && c->editing && !c->closing) {
            // Something else was clicked: done (not for windows the card opened itself).
            bool ours = false;
            for (HWND o = reinterpret_cast<HWND>(lp); o && !ours; o = GetWindow(o, GW_OWNER)) ours = o == h;
            if (!ours) PostMessageW(h, c->sticky ? WM_APP_READ : WM_APP_CLOSE, 0, 0);
        }
        return 0;
    case WM_TIMER:
        if (wp == TmrFade) {
            const ULONGLONG now = GetTickCount64();
            const float t = c->fadeMs > 0 ? std::min(1.f, (float)(now - c->fadeStart) / c->fadeMs) : 1.f;
            const float e = 1.f - (1.f - t) * (1.f - t) * (1.f - t);
            c->alpha = (int)std::lround(c->alphaFrom + (c->alphaTo - c->alphaFrom) * e);
            ApplyAlpha(c);
            if (t >= 1.f) {
                KillTimer(h, TmrFade);
                if (c->closing && c->alphaTo == 0) {
                    Destroy(c);   // (c is gone)
                    return 0;
                }
            }
        } else if (wp == TmrHover) {   // reading: shown while the mouse is on the note button or on the card
            Frame* f = FrameOf(c);
            if (!f || !f->IsShown() || c->editing || c->sticky) {
                if (!f || !f->IsShown()) PostMessageW(h, WM_APP_CLOSE, 0, 0);
                KillTimer(h, TmrHover);
                return 0;
            }
            POINT pt;
            GetCursorPos(&pt);
            RECT wr{};
            GetWindowRect(h, &wr);
            const RECT b = f->NoteButtonScreenRect();
            const ULONGLONG now = GetTickCount64();
            if (PtInRect(&wr, pt) || PtInRect(&b, pt)) c->outsideSince = 0;
            else if (!c->outsideSince) c->outsideSince = now;
            else if (now - c->outsideSince >= kHoverGraceMs) PostMessageW(h, WM_APP_CLOSE, 0, 0);
        } else if (wp == TmrSave) {
            Save(c);
        }
        return 0;
    case WM_APP_READ:
        LeaveEdit(c);
        return 0;
    case WM_APP_CLOSE:
        Hide(c->frameId, true);
        return 0;
    case WM_CLOSE:
        Hide(c->frameId, true);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

Card* Create(Frame* f) {
    HINSTANCE inst = App::Get().Inst();
    WNDCLASSEXW wc{sizeof(wc)};
    if (!GetClassInfoExW(inst, kClass, &wc)) {
        wc = WNDCLASSEXW{sizeof(wc)};
        wc.style = CS_DROPSHADOW;
        wc.lpfnWndProc = &WndProc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kClass;
        if (!RegisterClassExW(&wc)) return nullptr;
    }
    auto* c = new Card;
    c->frameId = f->Id();
    const RECT b = f->NoteButtonScreenRect();
    c->hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_LAYERED, kClass, L"Note", WS_POPUP | WS_CLIPCHILDREN, b.left, b.bottom, 100, 100,
                              f->Hwnd(), nullptr, inst, c);
    if (!c->hwnd) {
        delete c;
        return nullptr;
    }
    c->dpi = GetDpiForWindow(c->hwnd);
    ApplyAlpha(c);   // (0: it fades in)
    c->edit = CreateWindowExW(0, WC_EDITW, L"", WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | ES_NOHIDESEL, 0, 0, 10,
                              10, c->hwnd, reinterpret_cast<HMENU>((INT_PTR)1), inst, nullptr);
    SendMessageW(c->edit, WM_SETFONT, reinterpret_cast<WPARAM>(TextFont(c->dpi)), FALSE);
    SendMessageW(c->edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
    SendMessageW(c->edit, EM_LIMITTEXT, 8000, 0);
    SetWindowSubclass(c->edit, &EditProc, 1, reinterpret_cast<DWORD_PTR>(c));
    c->tip = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP, 0, 0, 0, 0,
                             c->hwnd, nullptr, inst, nullptr);
    if (c->tip)
        for (int i = 0; i < kParts; ++i) {
            const wchar_t* text = i == PartPin      ? L"Pin: also show the note under the title bar"
                                : i == PartDelete   ? L"Delete the note (Ctrl+Z brings it back)"
                                : i < kNoteColorCount ? kNoteColors[i].name
                                                      : nullptr;
            if (!text) continue;
            TTTOOLINFOW ti{};
            ti.cbSize = sizeof(ti);
            ti.uFlags = TTF_SUBCLASS;
            ti.hwnd = c->hwnd;
            ti.uId = (UINT_PTR)i + 1;
            ti.lpszText = const_cast<LPWSTR>(text);
            SendMessageW(c->tip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
        }
    g_cards.push_back(c);
    return c;
}

}   // namespace

void Show(Frame* f, bool edit, bool sticky) {
    if (!f || !f->Hwnd() || !f->IsShown()) return;
    Card* c = Find(f->Id());
    if (!c) {
        c = Create(f);
        if (!c) return;
        SetText(c, f->Settings().note);
    }
    c->closing = false;
    c->sticky = c->sticky || sticky;
    const bool wasEditing = c->editing;
    if (edit) c->editing = true;
    Layout(c);
    if (App::Get().Peeking())   // (Peek: the frames are above the windows - the card goes with them)
        SetWindowPos(c->hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    if (!IsWindowVisible(c->hwnd)) ShowWindow(c->hwnd, SW_SHOWNOACTIVATE);
    FadeTo(c, 255);
    if (edit) {
        ForceForeground(c->hwnd);
        SetFocus(c->edit);
        if (!wasEditing) {
            const int len = GetWindowTextLengthW(c->edit);
            SendMessageW(c->edit, EM_SETSEL, (WPARAM)len, (LPARAM)len);
            SendMessageW(c->edit, EM_SCROLLCARET, 0, 0);
        }
    } else if (!c->sticky && !c->editing) {
        c->outsideSince = 0;
        SetTimer(c->hwnd, TmrHover, 100, nullptr);
    }
    f->Redraw();
}

void Hide(int frameId, bool animate) {
    Card* c = Find(frameId);
    if (!c) return;
    Save(c);
    KillTimer(c->hwnd, TmrHover);
    if (animate && FadeMs() > 0 && IsWindowVisible(c->hwnd) && c->alpha > 0) {
        if (!c->closing) {
            c->closing = true;
            c->editing = false;   // (it no longer takes clicks for writing)
            FadeTo(c, 0);
        }
        return;
    }
    Destroy(c);
}

void HideAll(bool stickyOnly) {
    std::vector<int> ids;
    for (Card* c : g_cards)
        if (!stickyOnly || c->sticky) ids.push_back(c->frameId);
    for (int id : ids) Hide(id, true);
}

bool Shown(int frameId) {
    const Card* c = Find(frameId);
    return c && !c->closing;
}

bool Editing(int frameId) {
    const Card* c = Find(frameId);
    return c && !c->closing && c->editing;
}

bool AnySticky() {
    return std::any_of(g_cards.begin(), g_cards.end(), [](const Card* c) { return c->sticky && !c->closing; });
}

void Follow(int frameId) {
    Card* c = Find(frameId);
    if (!c || c->closing) return;
    Frame* f = FrameOf(c);
    if (!f || !f->IsShown()) {
        Hide(frameId, false);
        return;
    }
    Layout(c);
}

void Refresh(int frameId) {
    Card* c = Find(frameId);
    if (!c || c->closing) return;
    const Frame* f = FrameOf(c);
    if (!f) return;
    if (GetFocus() != c->edit && EditText(c->edit) != f->Settings().note) SetText(c, f->Settings().note);
    Layout(c);
}

HWND Window(int frameId) {
    const Card* c = Find(frameId);
    return c ? c->hwnd : nullptr;
}

HWND Edit(int frameId) {
    const Card* c = Find(frameId);
    return c ? c->edit : nullptr;
}

void Click(int frameId, int part) {
    if (Card* c = Find(frameId)) DoPart(c, part);
}

}   // namespace notecard
