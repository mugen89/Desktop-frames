// Pictures as frame backgrounds (Settings → Effects → Background → Picture): image files read with WIC.
#pragma once
#include "common.h"
#include "canvas.h"

namespace picture {

// The picture in an image file (JPEG, PNG, BMP, GIF, TIFF, WebP / HEIC where Windows can read them), scaled down to
// at most `maxSide` pixels on its longer side; nullptr when it cannot be read. Pictures already read are shared
// (by path and file time).
ImagePtr Load(const std::wstring& path, int maxSide = 1920);
// `src` scaled to cover w x h exactly (cut evenly at the sides that stick out), premultiplied.
Image Cover(const Image& src, int w, int h);
// The file types offered when choosing a picture ("*.jpg;*.jpeg;...").
const wchar_t* FileTypes();
// Asks for a picture (the Pictures folder, or where `current` is); false when cancelled.
bool Pick(HWND owner, const std::wstring& current, std::wstring& out);

}   // namespace picture
