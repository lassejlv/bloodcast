#include "panel.h"

static HBITMAP scaledBitmap(IWICBitmapSource *source, int width, int height) {
    IWICBitmapScaler *scaler = NULL;
    IWICBitmapSource *pixels = NULL;
    HBITMAP image = NULL;
    if (SUCCEEDED(IWICImagingFactory_CreateBitmapScaler(ui.wic, &scaler)) &&
        SUCCEEDED(IWICBitmapScaler_Initialize(scaler, source, width, height, WICBitmapInterpolationModeFant)) &&
        SUCCEEDED(WICConvertBitmapSource(&GUID_WICPixelFormat32bppPBGRA, (IWICBitmapSource *)scaler, &pixels))) {
        BITMAPINFO info = {.bmiHeader = {.biSize = sizeof(BITMAPINFOHEADER), .biWidth = width, .biHeight = -height,
                                        .biPlanes = 1, .biBitCount = 32, .biCompression = BI_RGB}};
        void *bits;
        image = CreateDIBSection(NULL, &info, DIB_RGB_COLORS, &bits, NULL, 0);
        if (image && FAILED(IWICBitmapSource_CopyPixels(pixels, NULL, width * 4, width * height * 4, bits))) {
            DeleteObject(image);
            image = NULL;
        }
    }
    if (pixels) IWICBitmapSource_Release(pixels);
    if (scaler) IWICBitmapScaler_Release(scaler);
    return image;
}

// White template icons vanish on a light launcher, so paint them with the text color.
static void tintLightIcon(HBITMAP image) {
    BITMAP bitmap;
    if (ui.bg != RGB(255, 255, 255) || !image || !GetObjectW(image, sizeof bitmap, &bitmap) || !bitmap.bmBits) return;
    RGBQUAD *pixel = bitmap.bmBits;
    unsigned lit = 0, pale = 0;
    for (int i = 0; i < bitmap.bmWidth * bitmap.bmHeight; ++i, ++pixel) {
        if (pixel->rgbReserved < 32) continue;
        lit++;
        if (pixel->rgbRed + 24 >= pixel->rgbReserved && pixel->rgbGreen + 24 >= pixel->rgbReserved &&
            pixel->rgbBlue + 24 >= pixel->rgbReserved) pale++;
    }
    if (!lit || pale * 100 < lit * 85) return;
    pixel = bitmap.bmBits;
    BYTE inkR = GetRValue(ui.ink), inkG = GetGValue(ui.ink), inkB = GetBValue(ui.ink);
    for (int i = 0; i < bitmap.bmWidth * bitmap.bmHeight; ++i, ++pixel) {
        pixel->rgbRed = (BYTE)(inkR * pixel->rgbReserved / 255);
        pixel->rgbGreen = (BYTE)(inkG * pixel->rgbReserved / 255);
        pixel->rgbBlue = (BYTE)(inkB * pixel->rgbReserved / 255);
    }
}

BOOL validSize(UINT w, UINT h) {
    return w && h && w <= 16384 && h <= 16384 && w <= MaxPixels / h;
}

HBITMAP loadImage(const wchar_t *path, int n) {
    IWICBitmapDecoder *decoder = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    HBITMAP image = NULL;
    UINT width, height;
    wchar_t *file = path ? _wcsdup(path) : NULL;
    native_slashes(file);
    if (ui.wic && file &&
        SUCCEEDED(IWICImagingFactory_CreateDecoderFromFilename(ui.wic, file, NULL, GENERIC_READ,
                                                              WICDecodeMetadataCacheOnDemand, &decoder)) &&
        SUCCEEDED(IWICBitmapDecoder_GetFrame(decoder, 0, &frame)) &&
        SUCCEEDED(IWICBitmapFrameDecode_GetSize(frame, &width, &height)) && validSize(width, height))
        image = scaledBitmap((IWICBitmapSource *)frame, n, n);
    if (image) tintLightIcon(image);
    if (frame) IWICBitmapFrameDecode_Release(frame);
    if (decoder) IWICBitmapDecoder_Release(decoder);
    free(file);
    return image;
}

HBITMAP asset(const wchar_t *file, int size) {
    wchar_t name[64] = L"icons\\";
    wcscat_s(name, ARRAYSIZE(name), file);
    wchar_t *path = panel_asset(name);
    HBITMAP image = path ? loadImage(path, px(size)) : NULL;
    free(path);
    return image;
}

static void roundAvatar(HBITMAP image) {
    BITMAP bitmap;
    if (!GetObjectW(image, sizeof bitmap, &bitmap) || !bitmap.bmBits) return;
    int n = bitmap.bmWidth;
    BYTE *pixel = bitmap.bmBits;
    for (int y = 0; y < n; ++y) {
        for (int x = 0; x < n; ++x, pixel += 4) {
            int dx = 2 * x + 1 - n, dy = 2 * y + 1 - n;
            int coverage = (n + 1) * (n + 1) - dx * dx - dy * dy;
            if (coverage >= 4 * n) continue;
            for (int c = 0; c < 4; ++c) pixel[c] = (BYTE)(pixel[c] * max(0, coverage) / (4 * n));
        }
    }
}

uint32_t pngUint(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

IWICBitmapFrameDecode *pngFrame(const uint8_t *data, size_t len, UINT *w, UINT *h) {
    if (!ui.wic || !data || len < 33 || len > RichLimit || memcmp(data, "\x89PNG\r\n\x1a\n", 8) ||
        pngUint(data + 8) != 13 || memcmp(data + 12, "IHDR", 4) ||
        !validSize(pngUint(data + 16), pngUint(data + 20))) return NULL;
    IWICStream *stream = NULL;
    IWICBitmapDecoder *decoder = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    if (FAILED(IWICImagingFactory_CreateStream(ui.wic, &stream)) ||
        FAILED(IWICStream_InitializeFromMemory(stream, (BYTE *)data, (DWORD)len)) ||
        FAILED(IWICImagingFactory_CreateDecoderFromStream(ui.wic, (IStream *)stream, NULL,
                                                         WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(IWICBitmapDecoder_GetFrame(decoder, 0, &frame)) ||
        FAILED(IWICBitmapFrameDecode_GetSize(frame, w, h)) || !validSize(*w, *h)) {
        if (frame) IWICBitmapFrameDecode_Release(frame);
        frame = NULL;
    }
    if (decoder) IWICBitmapDecoder_Release(decoder);
    if (stream) IWICStream_Release(stream);
    return frame;
}

void clearThumbnail(void) {
    if (!ui.thumbnail) return;
    ShowWindow(ui.picture, SW_HIDE);
    HBITMAP old = (HBITMAP)SendMessageW(ui.picture, STM_SETIMAGE, IMAGE_BITMAP, 0);
    if (old) DeleteObject(old);
    ui.thumbnail = FALSE;
}

void bc_thumbnail(const uint8_t *data, size_t len) {
    clearThumbnail();
    if (ui.mode != 2) return;
    UINT w, h;
    IWICBitmapFrameDecode *frame = pngFrame(data, len, &w, &h);
    if (!frame) return;
    int width = px(Width - Split - 36), height = px(Height - Header - Footer - 98);
    int x = min(width, MulDiv(height, w, h));
    int y = min(height, MulDiv(width, h, w));
    HBITMAP image = scaledBitmap((IWICBitmapSource *)frame, max(1, x), max(1, y));
    IWICBitmapFrameDecode_Release(frame);
    if (!image) return;
    SendMessageW(ui.picture, STM_SETIMAGE, IMAGE_BITMAP, (LPARAM)image);
    HBITMAP displayed = (HBITMAP)SendMessageW(ui.picture, STM_GETIMAGE, IMAGE_BITMAP, 0);
    if (displayed != image) DeleteObject(image);
    if (displayed) ui.split = ui.thumbnail = TRUE;
}

void releaseIcon(Icon *icon) {
    free(icon->path);
    if (icon->png) DeleteObject(icon->png);
    if (icon->shell) DestroyIcon(icon->shell);
    *icon = (Icon){0};
}

void clearIcons(void) {
    for (unsigned i = 0; i < ARRAYSIZE(ui.icons); ++i) releaseIcon(&ui.icons[i]);
    ui.slot = 0;
}

// Store apps have no file to take an icon from, and links would get an arrow.
static HICON appIcon(const wchar_t *path) {
    IShellItemImageFactory *item = NULL;
    SIZE size = {px(24), px(24)};
    HBITMAP image = NULL;
    HICON icon = NULL;
    wchar_t *file = path ? _wcsdup(path) : NULL;
    native_slashes(file);
    if (file && SUCCEEDED(SHCreateItemFromParsingName(file, NULL, &IID_IShellItemImageFactory, (void **)&item)) &&
        SUCCEEDED(IShellItemImageFactory_GetImage(item, size, SIIGBF_ICONONLY, &image))) {
        HBITMAP mask = CreateBitmap(px(24), px(24), 1, 1, NULL);
        icon = CreateIconIndirect(&(ICONINFO){.fIcon = TRUE, .hbmMask = mask, .hbmColor = image});
        DeleteObject(mask);
        DeleteObject(image);
    }
    if (item) IShellItemImageFactory_Release(item);
    free(file);
    return icon;
}

Icon *iconFor(const wchar_t *path, int size, BOOL avatar) {
    for (unsigned i = 0; i < ARRAYSIZE(ui.icons); ++i) {
        Icon *icon = &ui.icons[i];
        if (icon->path && icon->size == size && icon->avatar == avatar && !wcscmp(icon->path, path)) return icon;
    }
    Icon *icon = &ui.icons[ui.slot++ % ARRAYSIZE(ui.icons)];
    releaseIcon(icon);
    icon->path = _wcsdup(path);
    icon->size = size;
    icon->avatar = avatar;
    wchar_t *filePath = path ? _wcsdup(path) : NULL;
    native_slashes(filePath);
    const wchar_t *fileName = filePath ? filePath : L"";
    if (size && *fileName) icon->png = loadImage(fileName, size);
    if (avatar) {
        if (icon->png) roundAvatar(icon->png);
    } else if (!icon->png && (!_wcsnicmp(fileName, L"shell:", 6) || (wcslen(fileName) > 4 && !_wcsicmp(fileName + wcslen(fileName) - 4, L".lnk")))) {
        icon->shell = appIcon(fileName);
    }
    if (!avatar && !icon->png && !icon->shell) {
        SHFILEINFOW file = {0};
        BOOL site = wcsstr(path, L"://") != NULL;
        if (site || !*fileName || !SHGetFileInfoW(fileName, 0, &file, sizeof file, SHGFI_ICON))
            SHGetFileInfoW(site ? L"site.url" : L"file", FILE_ATTRIBUTE_NORMAL, &file, sizeof file,
                           SHGFI_ICON | SHGFI_USEFILEATTRIBUTES);
        icon->shell = file.hIcon;
    }
    free(filePath);
    return icon;
}
