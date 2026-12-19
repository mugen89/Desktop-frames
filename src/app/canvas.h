// Minimal software compositor: premultiplied 32-bit BGRA surfaces, anti-aliased rounded
// rectangles, image blits and text coverage masks (rendered with GDI grayscale AA).
#pragma once
#include "common.h"

struct Image {
    int w = 0, h = 0;
    std::vector<uint32_t> px;          // premultiplied 0xAARRGGBB, top-down, stride = w
    bool Empty() const { return w <= 0 || h <= 0; }
};
using ImagePtr = std::shared_ptr<const Image>;

struct Mask {
    int w = 0, h = 0;
    std::vector<uint8_t> a;            // 8-bit coverage, stride = w
    bool Empty() const { return w <= 0 || h <= 0; }
};

enum Corner : unsigned {
    CornerTL = 1, CornerTR = 2, CornerBR = 4, CornerBL = 8,
    CornerTop = CornerTL | CornerTR, CornerBottom = CornerBL | CornerBR, CornerAll = 15
};

// Premultiplied color from a COLORREF and an alpha 0..255
uint32_t Premul(COLORREF c, int alpha);
uint32_t ScalePixel(uint32_t premul, int alpha);       // a premultiplied pixel at alpha/255 of its strength
COLORREF MixColor(COLORREF a, COLORREF b, float t);   // t=0 -> a, t=1 -> b

class Canvas {
public:
    Canvas() = default;
    ~Canvas();
    Canvas(const Canvas&) = delete;
    Canvas& operator=(const Canvas&) = delete;

    bool Resize(int w, int h);          // keeps capacity when shrinking moderately
    int Width() const { return m_w; }
    int Height() const { return m_h; }
    HDC DC() const { return m_dc; }

    void Clear(uint32_t value = 0);
    void SetClip(const RECT& r);
    void ResetClip();
    RECT Clip() const { return m_clip; }

    void FillRect(int x0, int y0, int x1, int y1, uint32_t c);
    void FillRoundRect(int x0, int y0, int x1, int y1, float r, uint32_t c, unsigned corners = CornerAll);
    void StrokeRoundRect(int x0, int y0, int x1, int y1, float r, uint32_t c, unsigned corners = CornerAll);
    void DrawImage(const Image& img, int x, int y, int alpha = 255);
    void DrawMask(const Mask& m, int x, int y, uint32_t c);
    // Rounded rectangle whose (premultiplied) color is computed per pixel - for gradients and pictures.
    void FillRoundRectFn(int x0, int y0, int x1, int y1, float r, const std::function<uint32_t(int x, int y)>& color,
                         unsigned corners = CornerAll);
    // A fine, fixed grain (glass): every pixel of the area a little lighter or darker (by up to `amount`/255);
    // the alpha stays as it is, so nothing shows where nothing was drawn.
    void Grain(const RECT& area, int amount);
    // The pixels of `area` replaced by `c` (not drawn over them) - except where keep(x, y) (0..255) keeps what is
    // there, in part at the edges: a shape cut out of a band (the tab you see in the strip of tabs).
    void ReplaceFill(const RECT& area, uint32_t c, const std::function<int(int x, int y)>& keep);
    Image Snapshot() const;             // copy of the current pixels

private:
    void Release();
    HDC m_dc = nullptr;
    HBITMAP m_bmp = nullptr;
    HGDIOBJ m_old = nullptr;
    uint32_t* m_px = nullptr;
    int m_w = 0, m_h = 0;               // logical size
    int m_capW = 0, m_capH = 0;         // allocated size (stride = m_capW)
    RECT m_clip{};
};

// Renders text into coverage masks using a shared scratch DIB.
// A text with letters its font does not have (a Cyrillic name in a font with Latin letters only) is drawn - all of it,
// so a name never mixes two fonts - in a similar font that has them, as heavy and as large as the font looks, on its
// baseline. (Left to GDI, just those letters came in a thin, smaller font.) What no such font has is left to Windows.
class TextRenderer {
public:
    ~TextRenderer();
    // layoutW: available width. maxH: max height (0 = unlimited). fmt: DrawText flags.
    // Centered/right aligned text produces a mask of width layoutW, left aligned text is trimmed
    // to the text extent. The mask includes a 1px transparent border (draw at x-1, y-1).
    // charExtra: extra pixels between letters (letter spacing).
    void Render(HFONT font, const std::wstring& text, int layoutW, int maxH, UINT fmt, Mask& out, int charExtra = 0);
    int TextWidth(HFONT font, const std::wstring& text, int charExtra = 0);
    int LineHeight(HFONT font);
    // The font `text` is drawn in: `font` - or, when `font` lacks some of its letters, the font standing in for it.
    // (Owned by the renderer, like the stand-ins.)
    HFONT FontFor(HFONT font, const std::wstring& text);
private:
    struct StandIn {
        std::wstring face;
        HFONT font = nullptr;
        int ascent = 0, lineH = 0;
    };
    struct Look {                        // a font (by its LOGFONT) and the fonts that can stand in for it
        int ascent = 0, lineH = 0;
        bool standInsMade = false;
        std::vector<StandIn> standIns;   // the most similar first
        int lastResort = -1;             // the desktop's icon font: for letters none of them has (Windows' font linking)
    };
    Look& LookOf(HFONT font);
    void MakeStandIns(HFONT font, Look& look);
    bool Ensure(int w, int h);
    HDC m_dc = nullptr;
    HBITMAP m_bmp = nullptr;
    HGDIOBJ m_oldBmp = nullptr;
    uint32_t* m_px = nullptr;
    int m_w = 0, m_h = 0;
    std::unordered_map<std::wstring, Look> m_looks;
};

// Conversions / processing
bool ImageFromHBITMAP(HBITMAP hbm, Image& out, bool* hadAlpha = nullptr);
bool ImageFromHICON(HICON hicon, Image& out);
Image ResizeImage(const Image& src, int dw, int dh);
Image FitImageSquare(const Image& src, int size);     // downscale to fit, center in size x size
// Icon tint: the image's shades in one color (dark -> color -> light), mixed with the original by `strength` (0..100).
Image TintImage(const Image& src, COLORREF color, int strength);
void  CompositeOver(Image& dst, const Image& src, int x, int y);
void  MakeShadowMask(const Mask& src, Mask& dst);     // blurred copy grown by 1px on every side
HBITMAP CreateHBITMAP(const Image& img);              // 32bpp top-down DIB section (premultiplied)
