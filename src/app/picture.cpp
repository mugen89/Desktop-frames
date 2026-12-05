#include "picture.h"
#include <wincodec.h>

namespace picture {
namespace {

ComPtr<IWICImagingFactory> Factory() {
    static ComPtr<IWICImagingFactory> f;   // (UI thread only)
    if (!f) CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
    return f;
}

struct Cached {
    std::wstring path;
    FILETIME stamp{};
    int maxSide = 0;
    ImagePtr img;
};
std::vector<Cached> g_cache;   // the last few pictures read

FILETIME Stamp(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA d{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &d)) return FILETIME{};
    return d.ftLastWriteTime;
}

// Pixels of a WIC source as a premultiplied Image.
bool CopyOut(IWICBitmapSource* src, Image& out) {
    UINT w = 0, h = 0;
    if (!src || FAILED(src->GetSize(&w, &h)) || !w || !h) return false;
    out.w = (int)w;
    out.h = (int)h;
    out.px.resize((size_t)w * h);
    return SUCCEEDED(src->CopyPixels(nullptr, w * 4, (UINT)(out.px.size() * 4), reinterpret_cast<BYTE*>(out.px.data())));
}

}   // namespace

ImagePtr Load(const std::wstring& path, int maxSide) {
    if (path.empty()) return nullptr;
    const FILETIME stamp = Stamp(path);
    for (const Cached& c : g_cache)
        if (_wcsicmp(c.path.c_str(), path.c_str()) == 0 && c.maxSide == maxSide && CompareFileTime(&c.stamp, &stamp) == 0) return c.img;
    ComPtr<IWICImagingFactory> f = Factory();
    ComPtr<IWICBitmapDecoder> dec;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (!f || FAILED(f->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) ||
        FAILED(dec->GetFrame(0, &frame)))
        return nullptr;
    UINT w = 0, h = 0;
    if (FAILED(frame->GetSize(&w, &h)) || !w || !h) return nullptr;
    ComPtr<IWICBitmapSource> src = frame;
    if ((int)std::max(w, h) > maxSide) {   // scaled down while it is read (JPEG decodes smaller right away)
        const double k = (double)maxSide / std::max(w, h);
        ComPtr<IWICBitmapScaler> sc;
        if (FAILED(f->CreateBitmapScaler(&sc)) ||
            FAILED(sc->Initialize(frame.Get(), std::max(1u, (UINT)std::lround(w * k)), std::max(1u, (UINT)std::lround(h * k)),
                                  WICBitmapInterpolationModeFant)))
            return nullptr;
        src = sc;
    }
    ComPtr<IWICFormatConverter> conv;
    if (FAILED(f->CreateFormatConverter(&conv)) ||
        FAILED(conv->Initialize(src.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)))
        return nullptr;
    auto img = std::make_shared<Image>();
    if (!CopyOut(conv.Get(), *img)) return nullptr;
    if (g_cache.size() >= 4) g_cache.erase(g_cache.begin());
    g_cache.push_back(Cached{path, stamp, maxSide, img});
    return img;
}

Image Cover(const Image& src, int w, int h) {
    Image out;
    if (src.Empty() || w <= 0 || h <= 0) return out;
    // The part of the picture that covers w x h at the same aspect ratio, from its middle.
    double cw = src.w, ch = (double)src.w * h / w;
    if (ch > src.h) {
        ch = src.h;
        cw = (double)src.h * w / h;
    }
    const UINT cx = (UINT)std::max(0.0, (src.w - cw) / 2), cy = (UINT)std::max(0.0, (src.h - ch) / 2);
    const UINT cwi = std::max(1u, std::min((UINT)std::lround(cw), (UINT)src.w - cx));
    const UINT chi = std::max(1u, std::min((UINT)std::lround(ch), (UINT)src.h - cy));
    ComPtr<IWICImagingFactory> f = Factory();
    ComPtr<IWICBitmap> bmp;
    ComPtr<IWICBitmapClipper> clip;
    ComPtr<IWICBitmapScaler> sc;
    const WICRect rc{(INT)cx, (INT)cy, (INT)cwi, (INT)chi};
    if (f && SUCCEEDED(f->CreateBitmapFromMemory((UINT)src.w, (UINT)src.h, GUID_WICPixelFormat32bppPBGRA, (UINT)src.w * 4,
                                                 (UINT)(src.px.size() * 4), reinterpret_cast<BYTE*>(const_cast<uint32_t*>(src.px.data())), &bmp)) &&
        SUCCEEDED(f->CreateBitmapClipper(&clip)) && SUCCEEDED(clip->Initialize(bmp.Get(), &rc)) && SUCCEEDED(f->CreateBitmapScaler(&sc)) &&
        SUCCEEDED(sc->Initialize(clip.Get(), (UINT)w, (UINT)h, WICBitmapInterpolationModeFant)) && CopyOut(sc.Get(), out))
        return out;
    // (without WIC: the box filter)
    Image part;
    part.w = (int)cwi;
    part.h = (int)chi;
    part.px.resize((size_t)cwi * chi);
    for (UINT y = 0; y < chi; ++y) memcpy(&part.px[(size_t)y * cwi], &src.px[(size_t)(y + cy) * src.w + cx], (size_t)cwi * 4);
    return ResizeImage(part, w, h);
}

const wchar_t* FileTypes() { return L"*.jpg;*.jpeg;*.png;*.bmp;*.gif;*.tif;*.tiff;*.webp;*.heic;*.jfif"; }

bool Pick(HWND owner, const std::wstring& current, std::wstring& out) {
    ComPtr<IFileOpenDialog> dlg;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) return false;
    const COMDLG_FILTERSPEC types[] = {{L"Pictures", FileTypes()}, {L"All files", L"*.*"}};
    dlg->SetFileTypes(ARRAYSIZE(types), types);
    FILEOPENDIALOGOPTIONS opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST);
    dlg->SetTitle(L"Choose a picture for the frame's background");
    std::wstring folder = KnownFolderPath(FOLDERID_Pictures);
    if (!current.empty()) {
        const size_t slash = current.find_last_of(L"\\/");
        if (slash != std::wstring::npos) folder = current.substr(0, slash);
    }
    ComPtr<IShellItem> si;
    if (!folder.empty() && SUCCEEDED(SHCreateItemFromParsingName(folder.c_str(), nullptr, IID_PPV_ARGS(&si)))) dlg->SetFolder(si.Get());
    if (dlg->Show(owner) != S_OK) return false;
    ComPtr<IShellItem> res;
    PWSTR path = nullptr;
    if (FAILED(dlg->GetResult(&res)) || FAILED(res->GetDisplayName(SIGDN_FILESYSPATH, &path)) || !path) return false;
    out = path;
    CoTaskMemFree(path);
    return true;
}

}   // namespace picture
