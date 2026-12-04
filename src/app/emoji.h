// Emoji and symbols for frame titles: drawn with DirectWrite into an image - color emoji (Segoe UI Emoji) in color,
// other symbols in the given color. GDI text (the rest of DeskFrames) can only draw them in one color.
#pragma once
#include "common.h"
#include "canvas.h"

namespace emoji {

// `text` centered in a size x size image; nullptr when nothing could be drawn.
ImagePtr Render(const std::wstring& text, int size, COLORREF color);

}   // namespace emoji
