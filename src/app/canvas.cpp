#include "canvas.h"

namespace {

// Divide two packed 16-bit lanes by 255 with rounding.
inline uint32_t Div255x2(uint32_t x) {
    x += 0x00800080u;
    return ((x + ((x >> 8) & 0x00FF00FFu)) >> 8) & 0x00FF00FFu;
}

// Scale all four channels of a premultiplied pixel by a/255.
inline uint32_t MulPixel(uint32_t p, uint32_t a) {
    const uint32_t rb = Div255x2((p & 0x00FF00FFu) * a);
    const uint32_t ag = Div255x2(((p >> 8) & 0x00FF00FFu) * a);
    return rb | (ag << 8);
}

// Porter-Duff "source over" for premultiplied pixels.
inline uint32_t Over(uint32_t d, uint32_t s) {
    const uint32_t sa = s >> 24;
    if (sa == 255) return s;
    if (s == 0) return d;
    return s + MulPixel(d, 255 - sa);
}

inline uint8_t MulDiv255(uint32_t a, uint32_t b) { return (uint8_t)((a * b + 127) / 255); }

// Coverage of pixel center (fx, fy) by a rounded rectangle.
inline float RRCoverage(float x0, float y0, float x1, float y1, float r, unsigned corners, float fx, float fy) {
    if (x1 <= x0 || y1 <= y0) return 0.f;
    if (fx < x0 || fx > x1 || fy < y0 || fy > y1) return 0.f;
    float dx = 0.f, dy = 0.f;
    bool left = false, top = false;
    if (fx < x0 + r) { dx = x0 + r - fx; left = true; }
    else if (fx > x1 - r) { dx = fx - (x1 - r); }
    if (fy < y0 + r) { dy = y0 + r - fy; top = true; }
    else if (fy > y1 - r) { dy = fy - (y1 - r); }
    if (dx <= 0.f || dy <= 0.f) return 1.f;
    const unsigned corner = top ? (left ? CornerTL : CornerTR) : (left ? CornerBL : CornerBR);
    if (!(corners & corner)) return 1.f;
    const float c = r - std::sqrt(dx * dx + dy * dy) + 0.5f;
    return c >= 1.f ? 1.f : (c <= 0.f ? 0.f : c);
}

// Slight contrast boost for GDI grayscale coverage so text does not look washed out
// when composited over translucent backgrounds.
struct CoverageLut {
    uint8_t v[256];
    CoverageLut() {
        for (int i = 0; i < 256; ++i)
            v[i] = (uint8_t)Clamp((int)std::lround(255.0 * std::pow(i / 255.0, 0.85)), 0, 255);
    }
};
const CoverageLut g_lut;

} // namespace

uint32_t Premul(COLORREF c, int alpha) {
    const uint32_t a = (uint32_t)Clamp(alpha, 0, 255);
    const uint32_t r = MulDiv255(GetRValue(c), a);
    const uint32_t g = MulDiv255(GetGValue(c), a);
    const uint32_t b = MulDiv255(GetBValue(c), a);
    return (a << 24) | (r << 16) | (g << 8) | b;
}

uint32_t ScalePixel(uint32_t premul, int alpha) {
    if (alpha >= 255) return premul;
    if (alpha <= 0) return 0;
    return MulPixel(premul, (uint32_t)alpha);
}

COLORREF MixColor(COLORREF a, COLORREF b, float t) {
    auto mix = [t](int x, int y) { return (BYTE)Clamp((int)std::lround(x + (y - x) * t), 0, 255); };
    return RGB(mix(GetRValue(a), GetRValue(b)), mix(GetGValue(a), GetGValue(b)), mix(GetBValue(a), GetBValue(b)));
}

// ---------------------------------------------------------------------------------------------
// Canvas
// ---------------------------------------------------------------------------------------------
Canvas::~Canvas() { Release(); }

void Canvas::Release() {
    if (m_dc) {
        if (m_old) SelectObject(m_dc, m_old);
        DeleteDC(m_dc);
    }
    if (m_bmp) DeleteObject(m_bmp);
    m_dc = nullptr; m_bmp = nullptr; m_old = nullptr; m_px = nullptr;
    m_w = m_h = m_capW = m_capH = 0;
}

bool Canvas::Resize(int w, int h) {
    if (w <= 0 || h <= 0) return false;
    const bool fits = m_bmp && w <= m_capW && h <= m_capH;
    const bool wasteful = fits && (int64_t)m_capW * m_capH > 4LL * w * h && (int64_t)m_capW * m_capH > 512LL * 512;
    if (!fits || wasteful) {
        Release();
        const int cw = w + w / 8 + 16, ch = h + h / 8 + 16;   // slack absorbs live resizing
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = cw;
        bi.bmiHeader.biHeight = -ch;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        m_bmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!m_bmp) return false;
        m_dc = CreateCompatibleDC(nullptr);
        if (!m_dc) { DeleteObject(m_bmp); m_bmp = nullptr; return false; }
        m_old = SelectObject(m_dc, m_bmp);
        m_px = static_cast<uint32_t*>(bits);
        m_capW = cw; m_capH = ch;
    }
    m_w = w; m_h = h;
    ResetClip();
    return true;
}

void Canvas::Clear(uint32_t value) {
    for (int y = 0; y < m_h; ++y) {
        uint32_t* row = m_px + (size_t)y * m_capW;
        if (!value) memset(row, 0, (size_t)m_w * 4);
        else std::fill(row, row + m_w, value);
    }
}

void Canvas::SetClip(const RECT& r) {
    m_clip.left = Clamp((int)r.left, 0, m_w);
    m_clip.top = Clamp((int)r.top, 0, m_h);
    m_clip.right = Clamp((int)r.right, (int)m_clip.left, m_w);
    m_clip.bottom = Clamp((int)r.bottom, (int)m_clip.top, m_h);
}

void Canvas::ResetClip() { m_clip = RECT{0, 0, m_w, m_h}; }

void Canvas::FillRect(int x0, int y0, int x1, int y1, uint32_t c) {
    if (!c) return;
    x0 = std::max(x0, (int)m_clip.left); y0 = std::max(y0, (int)m_clip.top);
    x1 = std::min(x1, (int)m_clip.right); y1 = std::min(y1, (int)m_clip.bottom);
    for (int y = y0; y < y1; ++y) {
        uint32_t* row = m_px + (size_t)y * m_capW;
        if ((c >> 24) == 255) { for (int x = x0; x < x1; ++x) row[x] = c; }
        else { for (int x = x0; x < x1; ++x) row[x] = Over(row[x], c); }
    }
}

void Canvas::FillRoundRect(int x0, int y0, int x1, int y1, float r, uint32_t c, unsigned corners) {
    if (!c || x1 <= x0 || y1 <= y0) return;
    const int cx0 = std::max(x0, (int)m_clip.left), cy0 = std::max(y0, (int)m_clip.top);
    const int cx1 = std::min(x1, (int)m_clip.right), cy1 = std::min(y1, (int)m_clip.bottom);
    if (cx0 >= cx1 || cy0 >= cy1) return;
    r = std::min(r, std::min(x1 - x0, y1 - y0) * 0.5f);
    if (r < 0.5f) corners = 0;
    const int ri = corners ? (int)std::ceil(r) : 0;
    for (int y = cy0; y < cy1; ++y) {
        uint32_t* row = m_px + (size_t)y * m_capW;
        const bool top = y < y0 + ri, bottom = y >= y1 - ri;
        if (!top && !bottom) {
            for (int x = cx0; x < cx1; ++x) row[x] = Over(row[x], c);
            continue;
        }
        const float fy = y + 0.5f;
        const float dy = top ? (y0 + r) - fy : fy - (y1 - r);
        for (int x = cx0; x < cx1; ++x) {
            const bool left = x < x0 + ri, right = x >= x1 - ri;
            unsigned which = 0;
            if (left) which = top ? CornerTL : CornerBL;
            else if (right) which = top ? CornerTR : CornerBR;
            if (!(which & corners) || dy <= 0.f) { row[x] = Over(row[x], c); continue; }
            const float fx = x + 0.5f;
            const float dx = left ? (x0 + r) - fx : fx - (x1 - r);
            if (dx <= 0.f) { row[x] = Over(row[x], c); continue; }
            const float cov = r - std::sqrt(dx * dx + dy * dy) + 0.5f;
            if (cov >= 1.f) row[x] = Over(row[x], c);
            else if (cov > 0.f) row[x] = Over(row[x], MulPixel(c, (uint32_t)(cov * 255.f + 0.5f)));
        }
    }
}

void Canvas::StrokeRoundRect(int x0, int y0, int x1, int y1, float r, uint32_t c, unsigned corners) {
    if (!c || x1 - x0 < 2 || y1 - y0 < 2) return;
    r = std::min(r, std::min(x1 - x0, y1 - y0) * 0.5f);
    const float ir = std::max(0.f, r - 1.f);
    const int band = (int)std::ceil(r) + 1;
    const int cy0 = std::max(y0, (int)m_clip.top), cy1 = std::min(y1, (int)m_clip.bottom);
    for (int y = cy0; y < cy1; ++y) {
        uint32_t* row = m_px + (size_t)y * m_capW;
        const float fy = y + 0.5f;
        auto plot = [&](int x) {
            if (x < m_clip.left || x >= m_clip.right) return;
            const float fx = x + 0.5f;
            const float cov = RRCoverage((float)x0, (float)y0, (float)x1, (float)y1, r, corners, fx, fy) -
                              RRCoverage((float)x0 + 1, (float)y0 + 1, (float)x1 - 1, (float)y1 - 1, ir, corners, fx, fy);
            if (cov <= 0.f) return;
            row[x] = Over(row[x], cov >= 1.f ? c : MulPixel(c, (uint32_t)(cov * 255.f + 0.5f)));
        };
        if (y < y0 + band || y >= y1 - band) {
            for (int x = std::max(x0, (int)m_clip.left); x < std::min(x1, (int)m_clip.right); ++x) plot(x);
        } else {
            for (int x = x0; x < std::min(x0 + band, x1); ++x) plot(x);
            for (int x = std::max(x1 - band, x0 + band); x < x1; ++x) plot(x);
        }
    }
}

void Canvas::DrawImage(const Image& img, int x, int y, int alpha) {
    if (img.Empty() || alpha <= 0) return;
    const int x0 = std::max(x, (int)m_clip.left), y0 = std::max(y, (int)m_clip.top);
    const int x1 = std::min(x + img.w, (int)m_clip.right), y1 = std::min(y + img.h, (int)m_clip.bottom);
    if (x0 >= x1 || y0 >= y1) return;
    const uint32_t a = (uint32_t)std::min(alpha, 255);
    for (int yy = y0; yy < y1; ++yy) {
        const uint32_t* s = &img.px[(size_t)(yy - y) * img.w + (x0 - x)];
        uint32_t* d = m_px + (size_t)yy * m_capW + x0;
        for (int xx = x0; xx < x1; ++xx, ++s, ++d) {
            uint32_t sp = *s;
            if (!sp) continue;
            if (a < 255) sp = MulPixel(sp, a);
            *d = Over(*d, sp);
        }
    }
}

void Canvas::DrawMask(const Mask& m, int x, int y, uint32_t c) {
    if (m.Empty() || !c) return;
    const int x0 = std::max(x, (int)m_clip.left), y0 = std::max(y, (int)m_clip.top);
    const int x1 = std::min(x + m.w, (int)m_clip.right), y1 = std::min(y + m.h, (int)m_clip.bottom);
    if (x0 >= x1 || y0 >= y1) return;
    for (int yy = y0; yy < y1; ++yy) {
        const uint8_t* s = &m.a[(size_t)(yy - y) * m.w + (x0 - x)];
        uint32_t* d = m_px + (size_t)yy * m_capW + x0;
        for (int xx = x0; xx < x1; ++xx, ++s, ++d) {
            const uint32_t cov = *s;
            if (!cov) continue;
            *d = Over(*d, cov == 255 ? c : MulPixel(c, cov));
        }
    }
}

void Canvas::FillRoundRectFn(int x0, int y0, int x1, int y1, float r, const std::function<uint32_t(int, int)>& color,
                             unsigned corners) {
    if (x1 <= x0 || y1 <= y0) return;
    r = std::min(r, std::min(x1 - x0, y1 - y0) * 0.5f);
    const int cx0 = std::max(x0, (int)m_clip.left), cy0 = std::max(y0, (int)m_clip.top);
    const int cx1 = std::min(x1, (int)m_clip.right), cy1 = std::min(y1, (int)m_clip.bottom);
    const int ri = (int)std::ceil(r);
    for (int y = cy0; y < cy1; ++y) {
        uint32_t* row = m_px + (size_t)y * m_capW;
        const bool band = y < y0 + ri || y >= y1 - ri;   // (rows with corners: coverage per pixel)
        for (int x = cx0; x < cx1; ++x) {
            float cov = 1.f;
            if (band && (x < x0 + ri || x >= x1 - ri)) {
                cov = RRCoverage((float)x0, (float)y0, (float)x1, (float)y1, r, corners, x + 0.5f, y + 0.5f);
                if (cov <= 0.f) continue;
            }
            const uint32_t c = color(x, y);
            if (!c) continue;
            row[x] = Over(row[x], cov >= 1.f ? c : MulPixel(c, (uint32_t)(cov * 255.f + 0.5f)));
        }
    }
}

void Canvas::Grain(const RECT& area, int amount) {
    if (amount <= 0) return;
    const int x0 = std::max((int)area.left, (int)m_clip.left), y0 = std::max((int)area.top, (int)m_clip.top);
    const int x1 = std::min((int)area.right, (int)m_clip.right), y1 = std::min((int)area.bottom, (int)m_clip.bottom);
    for (int y = y0; y < y1; ++y) {
        uint32_t* row = m_px + (size_t)y * m_capW;
        for (int x = x0; x < x1; ++x) {
            const uint32_t p = row[x];
            const int a = (int)(p >> 24);
            if (a < 2) continue;
            uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u;   // the same grain at every redraw
            h = (h ^ (h >> 13)) * 1274126177u;
            h ^= h >> 16;
            const int d = ((int)(h & 255) - 128) * amount / 128;   // -amount .. amount
            auto ch = [&](int c) { return d > 0 ? c + (a - c) * d / 255 : c + c * d / 255; };
            row[x] = ((uint32_t)a << 24) | ((uint32_t)ch((p >> 16) & 255) << 16) | ((uint32_t)ch((p >> 8) & 255) << 8) | (uint32_t)ch(p & 255);
        }
    }
}

void Canvas::ReplaceFill(const RECT& area, uint32_t c, const std::function<int(int x, int y)>& keep) {
    const int x0 = std::max((int)area.left, (int)m_clip.left), y0 = std::max((int)area.top, (int)m_clip.top);
    const int x1 = std::min((int)area.right, (int)m_clip.right), y1 = std::min((int)area.bottom, (int)m_clip.bottom);
    for (int y = y0; y < y1; ++y) {
        uint32_t* row = m_px + (size_t)y * m_capW;
        for (int x = x0; x < x1; ++x) {
            const int k = keep ? std::min(255, std::max(0, keep(x, y))) : 0;
            if (k >= 255) continue;
            if (k <= 0) { row[x] = c; continue; }
            const uint32_t p = row[x];   // (premultiplied: the channels mix like the coverage)
            auto mix = [&](int s) { return (uint32_t)((((c >> s) & 255) * (255 - k) + ((p >> s) & 255) * k + 127) / 255); };
            row[x] = (mix(24) << 24) | (mix(16) << 16) | (mix(8) << 8) | mix(0);
        }
    }
}

Image Canvas::Snapshot() const {
    Image img;
    if (!m_px || m_w <= 0 || m_h <= 0) return img;
    img.w = m_w; img.h = m_h;
    img.px.resize((size_t)m_w * m_h);
    for (int y = 0; y < m_h; ++y) memcpy(&img.px[(size_t)y * m_w], m_px + (size_t)y * m_capW, (size_t)m_w * 4);
    return img;
}

// ---------------------------------------------------------------------------------------------
// TextRenderer
// ---------------------------------------------------------------------------------------------
TextRenderer::~TextRenderer() {
    if (m_dc) {
        if (m_oldBmp) SelectObject(m_dc, m_oldBmp);
        DeleteDC(m_dc);
    }
    if (m_bmp) DeleteObject(m_bmp);
}

bool TextRenderer::Ensure(int w, int h) {
    if (!m_dc) {
        m_dc = CreateCompatibleDC(nullptr);
        if (!m_dc) return false;
        SetBkMode(m_dc, TRANSPARENT);
        SetTextColor(m_dc, RGB(255, 255, 255));
    }
    if (m_bmp && w <= m_w && h <= m_h) return true;
    const int nw = ((std::max(w, m_w) + 63) / 64) * 64;
    const int nh = ((std::max(h, m_h) + 31) / 32) * 32;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = nw;
    bi.bmiHeader.biHeight = -nh;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp) return false;
    HGDIOBJ prev = SelectObject(m_dc, bmp);
    if (!m_oldBmp) m_oldBmp = prev;
    if (m_bmp) DeleteObject(m_bmp);
    m_bmp = bmp;
    m_px = static_cast<uint32_t*>(bits);
    m_w = nw; m_h = nh;
    return true;
}

int TextRenderer::LineHeight(HFONT font) {
    if (!Ensure(1, 1)) return 16;
    HGDIOBJ o = SelectObject(m_dc, font);
    TEXTMETRICW tm{};
    GetTextMetricsW(m_dc, &tm);
    SelectObject(m_dc, o);
    return tm.tmHeight;
}

int TextRenderer::TextWidth(HFONT font, const std::wstring& text, int charExtra) {
    if (text.empty() || !Ensure(1, 1)) return 0;
    HGDIOBJ o = SelectObject(m_dc, font);
    SetTextCharacterExtra(m_dc, charExtra);
    SIZE sz{};
    GetTextExtentPoint32W(m_dc, text.c_str(), (int)text.size(), &sz);
    SetTextCharacterExtra(m_dc, 0);
    SelectObject(m_dc, o);
    return sz.cx;
}

void TextRenderer::Render(HFONT font, const std::wstring& text, int layoutW, int maxH, UINT fmt, Mask& out, int charExtra) {
    out.w = out.h = 0;
    out.a.clear();
    if (text.empty() || layoutW <= 0 || !Ensure(1, 1)) return;
    HGDIOBJ oldFont = SelectObject(m_dc, font);
    SetTextCharacterExtra(m_dc, charExtra);   // (reset below: the DC is shared)
    struct ResetExtra {
        HDC dc;
        ~ResetExtra() { SetTextCharacterExtra(dc, 0); }
    } resetExtra{m_dc};
    RECT rc{0, 0, layoutW, maxH > 0 ? maxH : 0x3FFF};
    DrawTextW(m_dc, text.c_str(), (int)text.size(), &rc, fmt | DT_CALCRECT);
    int textW = rc.right;
    if (charExtra && (fmt & DT_SINGLELINE)) {   // (DT_CALCRECT leaves the letter spacing out)
        SIZE sz{};
        GetTextExtentPoint32W(m_dc, text.c_str(), (int)text.size(), &sz);
        textW = std::max(textW, (int)sz.cx);
    }
    TEXTMETRICW tm{};
    if (GetTextMetricsW(m_dc, &tm) && tm.tmItalic) textW += tm.tmHeight / 5;   // (a slanted last letter reaches past its width)
    const int w = (fmt & (DT_CENTER | DT_RIGHT)) ? layoutW : std::min<int>(textW, layoutW);
    int h = rc.bottom;
    if (maxH > 0) h = std::min(h, maxH);
    if (w <= 0 || h <= 0) { SelectObject(m_dc, oldFont); return; }
    const int bw = w + 2, bh = h + 2;
    if (!Ensure(bw, bh)) { SelectObject(m_dc, oldFont); return; }
    for (int y = 0; y < bh; ++y) memset(m_px + (size_t)y * m_w, 0, (size_t)bw * 4);
    RECT dr{1, 1, 1 + w, 1 + h};
    DrawTextW(m_dc, text.c_str(), (int)text.size(), &dr, fmt & ~DT_CALCRECT);
    GdiFlush();
    out.w = bw; out.h = bh;
    out.a.resize((size_t)bw * bh);
    for (int y = 0; y < bh; ++y) {
        const uint32_t* s = m_px + (size_t)y * m_w;
        uint8_t* d = &out.a[(size_t)y * bw];
        for (int x = 0; x < bw; ++x) d[x] = g_lut.v[(s[x] >> 8) & 0xFF];
    }
    SelectObject(m_dc, oldFont);
}

// ---------------------------------------------------------------------------------------------
// Image helpers
// ---------------------------------------------------------------------------------------------
bool ImageFromHBITMAP(HBITMAP hbm, Image& out, bool* hadAlpha) {
    BITMAP bm{};
    if (!hbm || !GetObjectW(hbm, sizeof(bm), &bm)) return false;
    const int w = bm.bmWidth, h = std::abs(bm.bmHeight);
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096) return false;
    out.w = w; out.h = h;
    out.px.assign((size_t)w * h, 0);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    HDC dc = GetDC(nullptr);
    const int lines = GetDIBits(dc, hbm, 0, (UINT)h, out.px.data(), &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc);
    if (lines != h) return false;

    bool anyAlpha = false, anyColor = false, premultiplied = true;
    for (uint32_t p : out.px) {
        const uint32_t a = p >> 24;
        if (a) anyAlpha = true;
        if (p & 0x00FFFFFFu) anyColor = true;
        if (((p >> 16) & 255) > a || ((p >> 8) & 255) > a || (p & 255) > a) premultiplied = false;
    }
    if (hadAlpha) *hadAlpha = anyAlpha;
    if (!anyAlpha) {
        if (anyColor) for (auto& p : out.px) p |= 0xFF000000u;   // no alpha channel -> opaque
    } else if (!premultiplied) {
        for (auto& p : out.px) {
            const uint32_t a = p >> 24;
            p = (a << 24) | ((uint32_t)MulDiv255((p >> 16) & 255, a) << 16) |
                ((uint32_t)MulDiv255((p >> 8) & 255, a) << 8) | MulDiv255(p & 255, a);
        }
    }
    return true;
}

bool ImageFromHICON(HICON hicon, Image& out) {
    ICONINFO ii{};
    if (!hicon || !GetIconInfo(hicon, &ii)) return false;
    bool ok = false;
    if (ii.hbmColor) {
        bool hadAlpha = false;
        ok = ImageFromHBITMAP(ii.hbmColor, out, &hadAlpha);
        if (ok && !hadAlpha && ii.hbmMask) {
            // Old-style icon: derive transparency from the AND mask (1 = transparent).
            Image mask;
            if (ImageFromHBITMAP(ii.hbmMask, mask) && mask.w == out.w && mask.h >= out.h) {
                for (size_t i = 0; i < out.px.size(); ++i)
                    if (mask.px[i] & 0x00FFFFFFu) out.px[i] = 0;
                    else out.px[i] |= 0xFF000000u;
            }
        }
    } else if (ii.hbmMask) {
        // Monochrome icon: top half AND mask, bottom half XOR mask.
        Image m;
        if (ImageFromHBITMAP(ii.hbmMask, m) && m.h >= 2) {
            const int h = m.h / 2;
            out.w = m.w; out.h = h;
            out.px.assign((size_t)m.w * h, 0);
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < m.w; ++x) {
                    const bool andBit = (m.px[(size_t)y * m.w + x] & 0xFFFFFF) != 0;
                    const bool xorBit = (m.px[(size_t)(y + h) * m.w + x] & 0xFFFFFF) != 0;
                    if (!andBit) out.px[(size_t)y * m.w + x] = xorBit ? 0xFFFFFFFFu : 0xFF000000u;
                }
            ok = true;
        }
    }
    if (ii.hbmColor) DeleteObject(ii.hbmColor);
    if (ii.hbmMask) DeleteObject(ii.hbmMask);
    return ok;
}

Image ResizeImage(const Image& src, int dw, int dh) {
    Image dst;
    if (src.Empty() || dw <= 0 || dh <= 0) return dst;
    dst.w = dw; dst.h = dh;
    dst.px.resize((size_t)dw * dh);
    const double sx = (double)src.w / dw, sy = (double)src.h / dh;
    for (int y = 0; y < dh; ++y) {
        const double fy0 = y * sy, fy1 = fy0 + sy;
        for (int x = 0; x < dw; ++x) {
            const double fx0 = x * sx, fx1 = fx0 + sx;
            double acc[4] = {0, 0, 0, 0}, wsum = 0;
            for (int yy = (int)fy0; yy < src.h && yy < (int)std::ceil(fy1); ++yy) {
                const double wy = std::min(fy1, yy + 1.0) - std::max(fy0, (double)yy);
                if (wy <= 0) continue;
                for (int xx = (int)fx0; xx < src.w && xx < (int)std::ceil(fx1); ++xx) {
                    const double wx = std::min(fx1, xx + 1.0) - std::max(fx0, (double)xx);
                    if (wx <= 0) continue;
                    const double wgt = wx * wy;
                    const uint32_t p = src.px[(size_t)yy * src.w + xx];
                    acc[0] += (p & 255) * wgt;
                    acc[1] += ((p >> 8) & 255) * wgt;
                    acc[2] += ((p >> 16) & 255) * wgt;
                    acc[3] += (p >> 24) * wgt;
                    wsum += wgt;
                }
            }
            if (wsum <= 0) { dst.px[(size_t)y * dw + x] = 0; continue; }
            auto ch = [&](int i) { return (uint32_t)Clamp((int)std::lround(acc[i] / wsum), 0, 255); };
            const uint32_t a = ch(3);
            dst.px[(size_t)y * dw + x] = (a << 24) | (std::min(ch(2), a) << 16) | (std::min(ch(1), a) << 8) | std::min(ch(0), a);
        }
    }
    return dst;
}

void CompositeOver(Image& dst, const Image& src, int x, int y) {
    for (int sy = 0; sy < src.h; ++sy) {
        const int dy = y + sy;
        if (dy < 0 || dy >= dst.h) continue;
        for (int sx = 0; sx < src.w; ++sx) {
            const int dx = x + sx;
            if (dx < 0 || dx >= dst.w) continue;
            uint32_t& d = dst.px[(size_t)dy * dst.w + dx];
            d = Over(d, src.px[(size_t)sy * src.w + sx]);
        }
    }
}

Image FitImageSquare(const Image& src, int size) {
    Image out;
    if (src.Empty() || size <= 0) return out;
    const Image* s = &src;
    Image scaled;
    if (src.w > size || src.h > size) {
        const double k = std::min((double)size / src.w, (double)size / src.h);
        scaled = ResizeImage(src, std::max(1, (int)std::lround(src.w * k)), std::max(1, (int)std::lround(src.h * k)));
        s = &scaled;
    }
    if (s->w == size && s->h == size) return *s;
    out.w = out.h = size;
    out.px.assign((size_t)size * size, 0);
    const int ox = (size - s->w) / 2, oy = (size - s->h) / 2;
    for (int y = 0; y < s->h; ++y)
        memcpy(&out.px[(size_t)(y + oy) * size + ox], &s->px[(size_t)y * s->w], (size_t)s->w * 4);
    return out;
}

Image TintImage(const Image& src, COLORREF color, int strength) {
    Image out = src;
    const int k = Clamp(strength, 0, 100) * 256 / 100;
    const int tc[3] = {GetRValue(color), GetGValue(color), GetBValue(color)};
    for (uint32_t& p : out.px) {
        const int a = (int)(p >> 24);
        if (!a) continue;
        int c[3] = {(int)((p >> 16) & 255), (int)((p >> 8) & 255), (int)(p & 255)};
        for (int& v : c) v = std::min(255, v * 255 / a);   // (straight color)
        const int l = (c[0] * 77 + c[1] * 151 + c[2] * 28) >> 8;
        for (int i = 0; i < 3; ++i) {
            // a duotone: black -> a deep shade of the tint color, white -> a light one (so white icons get the color too)
            const int dark = tc[i] * 35 / 100, light = tc[i] + (255 - tc[i]) * 55 / 100;
            const int t = dark + (light - dark) * l / 255;
            const int v = c[i] + (((t - c[i]) * k) >> 8);
            c[i] = Clamp(v, 0, 255) * a / 255;
        }
        p = ((uint32_t)a << 24) | ((uint32_t)c[0] << 16) | ((uint32_t)c[1] << 8) | (uint32_t)c[2];
    }
    return out;
}

void MakeShadowMask(const Mask& src, Mask& dst) {
    dst.w = src.w + 2; dst.h = src.h + 2;
    dst.a.assign((size_t)dst.w * dst.h, 0);
    if (src.Empty()) return;
    for (int y = 0; y < dst.h; ++y) {
        for (int x = 0; x < dst.w; ++x) {
            int sum = 0;
            for (int ky = -1; ky <= 1; ++ky) {
                const int sy = y - 1 + ky;
                if (sy < 0 || sy >= src.h) continue;
                for (int kx = -1; kx <= 1; ++kx) {
                    const int sx = x - 1 + kx;
                    if (sx < 0 || sx >= src.w) continue;
                    sum += src.a[(size_t)sy * src.w + sx] * ((kx == 0 && ky == 0) ? 4 : (kx == 0 || ky == 0) ? 2 : 1);
                }
            }
            dst.a[(size_t)y * dst.w + x] = (uint8_t)std::min(255, sum * 2 / 16);
        }
    }
}

HBITMAP CreateHBITMAP(const Image& img) {
    if (img.Empty()) return nullptr;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = img.w;
    bi.bmiHeader.biHeight = -img.h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP hbm = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (hbm && bits) memcpy(bits, img.px.data(), img.px.size() * 4);
    return hbm;
}
