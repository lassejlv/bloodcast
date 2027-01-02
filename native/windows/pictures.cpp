#include "pictures.h"
#include <algorithm>
#include <cwctype>
#include <map>
#include <math.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <wincrypt.h>
#include <winhttp.h>

static const size_t pictureLimit = 10 << 20, cacheLimit = 64 << 20;
static const UINT maxFrames = 200;

Rgba colorOf(COLORREF rgb, float alpha) {
    return {GetRValue(rgb) / 255.0f, GetGValue(rgb) / 255.0f, GetBValue(rgb) / 255.0f, alpha};
}

bool colorFrom(const Json &value, Rgba *out) {
    if (value.kind == Json::Array && value.size() == 4) {
        *out = {(float)value.at(0).number / 255, (float)value.at(1).number / 255, (float)value.at(2).number / 255, (float)value.at(3).number / 255};
        return true;
    }
    Look look = panel_look();
    struct { const wchar_t *name; COLORREF light, dark; } names[] = {
        {L"blue", RGB(0, 103, 192), RGB(76, 160, 255)}, {L"green", RGB(16, 124, 16), RGB(78, 201, 110)},
        {L"magenta", RGB(194, 24, 111), RGB(255, 105, 175)}, {L"orange", RGB(200, 80, 0), RGB(255, 153, 64)},
        {L"purple", RGB(116, 77, 169), RGB(184, 140, 255)}, {L"red", RGB(196, 43, 28), RGB(255, 107, 97)},
        {L"yellow", RGB(157, 93, 0), RGB(252, 202, 70)}, {L"primary-text", look.ink, look.ink}, {L"secondary-text", look.muted, look.muted},
    };
    for (auto &entry : names) if (value.is(entry.name)) { *out = colorOf(look.light ? entry.light : entry.dark); return true; }
    return false;
}

Source sourceFrom(const Json &image) {
    Source out;
    if (image.kind != Json::Object) return out;
    const struct { const wchar_t *name; Source::Kind kind; } kinds[] = {
        {L"symbol", Source::Symbol}, {L"text", Source::Text}, {L"file", Source::File}, {L"url", Source::Address}, {L"icon", Source::Icon},
    };
    for (auto &entry : kinds) if (image[entry.name]) { out.kind = entry.kind; out.value = image[entry.name].text; break; }
    if (out.kind == Source::None && colorFrom(image[L"fill"], &out.fill)) out.kind = Source::Fill;
    out.tinted = colorFrom(image[L"tint"], &out.tint);
    out.mask = image[L"mask"].is(L"circle") ? Source::Circle : image[L"mask"].is(L"roundedRectangle") ? Source::Rounded : Source::Square;
    out.width = (float)image[L"width"].number;
    out.height = (float)image[L"height"].number;
    if (image[L"fallback"]) out.fallback = std::make_shared<Source>(sourceFrom(image[L"fallback"]));
    return out;
}

const Frame &Picture::now() const {
    if (!duration) return frames[0];
    UINT at = (UINT)(GetTickCount64() % duration);
    for (auto &frame : frames) {
        if (at < frame.delay) return frame;
        at -= frame.delay;
    }
    return frames[0];
}

ID2D1Factory1 *drawing() {
    static ComPtr<ID2D1Factory1> factory;
    if (!factory) D2D1CreateFactory(D2D1_FACTORY_TYPE_MULTI_THREADED, IID_PPV_ARGS(&factory));
    return factory.Get();
}

IDWriteFactory2 *writing() {
    static ComPtr<IDWriteFactory2> factory;
    if (!factory) DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory2), (IUnknown **)factory.GetAddressOf());
    return factory.Get();
}

IWICImagingFactory *imaging() {
    static ComPtr<IWICImagingFactory> factory;
    if (!factory) CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    return factory.Get();
}

ComPtr<IDWriteTextLayout> textLayout(const std::wstring &text, float size, int weight, float width, float height, bool wraps, const wchar_t *family) {
    ComPtr<IDWriteTextFormat> format;
    ComPtr<IDWriteTextLayout> layout;
    if (!writing() || FAILED(writing()->CreateTextFormat(family, nullptr, (DWRITE_FONT_WEIGHT)weight, DWRITE_FONT_STYLE_NORMAL,
                                                         DWRITE_FONT_STRETCH_NORMAL, size, L"", &format))) return layout;
    format->SetWordWrapping(wraps ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    writing()->CreateTextLayout(text.data(), (UINT32)text.size(), format.Get(), std::max(0.0f, width), height, &layout);
    if (layout && !wraps) {
        DWRITE_TRIMMING trimming = {DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        ComPtr<IDWriteInlineObject> ellipsis;
        writing()->CreateEllipsisTrimmingSign(format.Get(), &ellipsis);
        layout->SetTrimming(&trimming, ellipsis.Get());
    }
    return layout;
}

float textWidth(IDWriteTextLayout *layout) {
    DWRITE_TEXT_METRICS metrics = {};
    if (layout) layout->GetMetrics(&metrics);
    return ceilf(metrics.widthIncludingTrailingWhitespace);
}

float textHeight(IDWriteTextLayout *layout) {
    DWRITE_TEXT_METRICS metrics = {};
    if (layout) layout->GetMetrics(&metrics);
    return ceilf(metrics.height);
}

void drawLayout(ID2D1RenderTarget *target, IDWriteTextLayout *layout, float x, float y, Rgba color) {
    ComPtr<ID2D1SolidColorBrush> brush;
    if (layout && SUCCEEDED(target->CreateSolidColorBrush(color, &brush)))
        target->DrawTextLayout({x, y}, layout, brush.Get(), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
}

// The code point each Raycast icon has in the fonts that come with Windows.
static UINT32 symbolCode(const std::wstring &name) {
    static std::map<std::wstring, UINT32> codes;
    if (codes.empty()) {
        codes[L""] = 0;
        wchar_t *path = panel_asset(L"data\\raycast-icons-windows.txt");
        FILE *file = path ? _wfopen(path, L"rb") : nullptr;
        char line[128], *tab;
        while (file && fgets(line, sizeof line, file))
            if ((tab = strchr(line, '\t'))) codes[widen(line, tab - line)] = strtoul(tab + 1, nullptr, 16);
        if (file) fclose(file);
        free(path);
    }
    auto found = codes.find(name);
    return found == codes.end() ? 0xE9CE : found->second;
}

static std::wstring glyph(UINT32 code) {
    if (code < 0x10000) return std::wstring(1, (wchar_t)code);
    code -= 0x10000;
    return {(wchar_t)(0xD800 + (code >> 10)), (wchar_t)(0xDC00 + (code & 0x3FF))};
}

static bool keepPixels(IWICBitmapSource *source, UINT width, UINT height, Frame *out) {
    ComPtr<IWICBitmapSource> pixels;
    if (FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppPBGRA, source, &pixels))) return false;
    out->width = width;
    out->height = height;
    out->pixels.resize((size_t)width * height * 4);
    return SUCCEEDED(pixels->CopyPixels(nullptr, width * 4, (UINT)out->pixels.size(), out->pixels.data()));
}

static UINT setting(IWICMetadataQueryReader *reader, const wchar_t *name) {
    PROPVARIANT value;
    PropVariantInit(&value);
    UINT out = 0;
    if (reader && SUCCEEDED(reader->GetMetadataByName(name, &value)))
        out = value.vt == VT_UI2 ? value.uiVal : value.vt == VT_UI1 ? value.bVal : 0;
    PropVariantClear(&value);
    return out;
}

static void fit(UINT width, UINT height, int side, UINT *w, UINT *h) {
    double ratio = std::min(1.0, (double)side / std::max(width, height));
    *w = std::max(1u, (UINT)lround(width * ratio));
    *h = std::max(1u, (UINT)lround(height * ratio));
}

// Each GIF frame only holds what changed, so they are drawn on top of each other.
static bool decodeMoving(IWICImagingFactory *wic, IWICBitmapDecoder *decoder, UINT count, int side, Picture *out) {
    ComPtr<IWICMetadataQueryReader> reader;
    decoder->GetMetadataQueryReader(&reader);
    UINT width = setting(reader.Get(), L"/logscrdesc/Width"), height = setting(reader.Get(), L"/logscrdesc/Height");
    if (!width || !height || (UINT64)width * height > 4096 * 4096) return false;
    std::vector<BYTE> canvas((size_t)width * height * 4), before;
    out->width = (float)width;
    out->height = (float)height;
    UINT w, h;
    fit(width, height, side, &w, &h);
    if ((UINT64)w * h * 4 * std::min(count, maxFrames) > cacheLimit / 2) return false;
    for (UINT i = 0; i < std::min(count, maxFrames); i++) {
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICMetadataQueryReader> about;
        UINT fw, fh;
        Frame part;
        if (FAILED(decoder->GetFrame(i, &frame)) || FAILED(frame->GetSize(&fw, &fh)) || !keepPixels(frame.Get(), fw, fh, &part)) return false;
        frame->GetMetadataQueryReader(&about);
        UINT left = setting(about.Get(), L"/imgdesc/Left"), top = setting(about.Get(), L"/imgdesc/Top");
        UINT disposal = setting(about.Get(), L"/grctlext/Disposal"), delay = setting(about.Get(), L"/grctlext/Delay") * 10;
        if (disposal == 3) before = canvas;
        for (UINT y = 0; y < fh && top + y < height; y++)
            for (UINT x = 0; x < fw && left + x < width; x++) {
                const BYTE *from = &part.pixels[((size_t)y * fw + x) * 4];
                if (from[3]) memcpy(&canvas[((size_t)(top + y) * width + left + x) * 4], from, 4);
            }
        ComPtr<IWICBitmap> whole;
        ComPtr<IWICBitmapScaler> scaled;
        Frame shown;
        if (FAILED(wic->CreateBitmapFromMemory(width, height, GUID_WICPixelFormat32bppPBGRA, width * 4, (UINT)canvas.size(), canvas.data(), &whole)) ||
            FAILED(wic->CreateBitmapScaler(&scaled)) || FAILED(scaled->Initialize(whole.Get(), w, h, WICBitmapInterpolationModeFant)) ||
            !keepPixels(scaled.Get(), w, h, &shown)) return false;
        shown.delay = delay < 20 ? 100 : delay;
        out->duration += shown.delay;
        out->frames.push_back(std::move(shown));
        if (disposal == 3) canvas = before;
        if (disposal == 2)
            for (UINT y = 0; y < fh && top + y < height; y++)
                if (left < width) memset(&canvas[((size_t)(top + y) * width + left) * 4], 0, (size_t)std::min(fw, width - left) * 4);
    }
    return !out->frames.empty();
}

static std::string attribute(const std::string &tag, const char *name) {
    std::string key = std::string(" ") + name + "=";
    size_t at = tag.find(key);
    if (at == std::string::npos || at + key.size() >= tag.size()) return "";
    char quote = tag[at + key.size()];
    size_t from = at + key.size() + 1, to = tag.find(quote, from);
    return to == std::string::npos ? "" : tag.substr(from, to - from);
}

static void removeAttribute(std::string *tag, const char *name) {
    std::string value = attribute(*tag, name), key = std::string(" ") + name + "=";
    size_t at = tag->find(key);
    if (at != std::string::npos) tag->erase(at, key.size() + value.size() + 2);
}

static bool decodeVector(IWICImagingFactory *wic, std::string text, int side, Picture *out) {
    size_t from = text.find("<svg"), to = text.find('>', from);
    if (to == std::string::npos) return false;
    // The picture scales to any size once only its view box describes it.
    std::string tag = text.substr(from, to - from), area = attribute(tag, "viewBox");
    std::replace(area.begin(), area.end(), '\n', ' ');
    std::replace(area.begin(), area.end(), ',', ' ');
    float x = 0, y = 0, w = 0, h = 0;
    float wide = (float)atof(attribute(tag, "width").c_str()), tall = (float)atof(attribute(tag, "height").c_str());
    if (sscanf(area.c_str(), "%f %f %f %f", &x, &y, &w, &h) != 4 || w <= 0 || h <= 0) {
        w = wide > 0 ? wide : 100;
        h = tall > 0 ? tall : w;
        tag += " viewBox=\"0 0 " + std::to_string(w) + " " + std::to_string(h) + "\"";
    }
    bool sized = wide > 0 && tall > 0 && attribute(tag, "width").find('%') == std::string::npos;
    out->width = sized ? wide : w;
    out->height = sized ? tall : h;
    removeAttribute(&tag, "width");
    removeAttribute(&tag, "height");
    if (attribute(tag, "xmlns").empty()) tag += " xmlns=\"http://www.w3.org/2000/svg\"";
    text = tag + text.substr(to);
    float ratio = side / std::max(w, h);
    UINT pw = std::max(1u, (UINT)lround(w * ratio)), ph = std::max(1u, (UINT)lround(h * ratio));
    ComPtr<IWICBitmap> bitmap;
    ComPtr<ID2D1RenderTarget> target;
    ComPtr<ID2D1DeviceContext5> context;
    ComPtr<ID2D1SvgDocument> document;
    ComPtr<IStream> stream;
    stream.Attach(SHCreateMemStream((const BYTE *)text.data(), (UINT)text.size()));
    auto options = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
    if (!stream || FAILED(wic->CreateBitmap(pw, ph, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bitmap)) ||
        FAILED(drawing()->CreateWicBitmapRenderTarget(bitmap.Get(), options, &target)) || FAILED(target.As(&context)) ||
        FAILED(context->CreateSvgDocument(stream.Get(), {(float)pw, (float)ph}, &document))) return false;
    context->BeginDraw();
    context->Clear();
    context->DrawSvgDocument(document.Get());
    Frame frame;
    if (FAILED(context->EndDraw()) || !keepPixels(bitmap.Get(), pw, ph, &frame)) return false;
    out->frames.push_back(std::move(frame));
    return true;
}

static std::shared_ptr<Picture> decode(const std::vector<BYTE> &data, int side) {
    auto out = std::make_shared<Picture>();
    ComPtr<IWICImagingFactory> wic;
    if (data.empty() || FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) return nullptr;
    std::string head((const char *)data.data(), std::min<size_t>(data.size(), 2048));
    if (head.find("<svg") != std::string::npos)
        return decodeVector(wic.Get(), std::string((const char *)data.data(), data.size()), side, out.get()) ? out : nullptr;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    UINT width, height, count = 0, w, h;
    GUID format;
    if (FAILED(wic->CreateStream(&stream)) || FAILED(stream->InitializeFromMemory((BYTE *)data.data(), (DWORD)data.size())) ||
        FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder))) return nullptr;
    decoder->GetFrameCount(&count);
    if (count > 1 && SUCCEEDED(decoder->GetContainerFormat(&format)) && format == GUID_ContainerFormatGif) {
        if (decodeMoving(wic.Get(), decoder.Get(), count, side, out.get())) return out;
        out = std::make_shared<Picture>();
    }
    // An .ico file holds the same picture in several sizes.
    UINT best = 0, bestWidth = 0;
    for (UINT i = 0; i < count && i < 32; i++) {
        ComPtr<IWICBitmapFrameDecode> other;
        if (FAILED(decoder->GetFrame(i, &other)) || FAILED(other->GetSize(&width, &height))) continue;
        if (width > bestWidth) { best = i; bestWidth = width; }
    }
    if (FAILED(decoder->GetFrame(best, &frame)) || FAILED(frame->GetSize(&width, &height)) || !width || !height ||
        (UINT64)width * height > 100000000) return nullptr;
    fit(width, height, side, &w, &h);
    out->width = (float)width;
    out->height = (float)height;
    ComPtr<IWICBitmapScaler> scaled;
    Frame shown;
    if (FAILED(wic->CreateBitmapScaler(&scaled)) || FAILED(scaled->Initialize(frame.Get(), w, h, WICBitmapInterpolationModeFant)) ||
        !keepPixels(scaled.Get(), w, h, &shown)) return nullptr;
    out->frames.push_back(std::move(shown));
    return out;
}

static std::vector<BYTE> readFile(const std::wstring &path) {
    std::vector<BYTE> data;
    std::wstring filePath = native_file(path);
    HANDLE file = CreateFileW(filePath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    LARGE_INTEGER size;
    if (file == INVALID_HANDLE_VALUE) return data;
    DWORD read = 0;
    if (GetFileSizeEx(file, &size) && size.QuadPart > 0 && size.QuadPart <= (LONGLONG)(4 * pictureLimit)) {
        data.resize((size_t)size.QuadPart);
        if (!ReadFile(file, data.data(), (DWORD)data.size(), &read, nullptr) || read != data.size()) data.clear();
    }
    CloseHandle(file);
    return data;
}

static std::vector<BYTE> readEmbedded(const std::wstring &address) {
    std::vector<BYTE> data;
    size_t comma = address.find(L',');
    if (comma == std::wstring::npos) return data;
    std::wstring body = address.substr(comma + 1);
    if (address.substr(0, comma).find(L";base64") == std::wstring::npos) {
        DWORD n = (DWORD)body.size() + 1;
        std::wstring plain(n, 0);
        if (FAILED(UrlUnescapeW(&body[0], &plain[0], &n, URL_UNESCAPE_AS_UTF8))) return data;
        plain.resize(n);
        std::string text = narrow(plain);
        data.assign(text.begin(), text.end());
        return data;
    }
    DWORD n = 0;
    if (!CryptStringToBinaryW(body.data(), (DWORD)body.size(), CRYPT_STRING_BASE64, nullptr, &n, nullptr, nullptr)) return data;
    data.resize(n);
    if (!CryptStringToBinaryW(body.data(), (DWORD)body.size(), CRYPT_STRING_BASE64, data.data(), &n, nullptr, nullptr)) data.clear();
    return data;
}

// Only https, also after redirects, and without cookies.
static std::vector<BYTE> download(const std::wstring &address) {
    std::vector<BYTE> data;
    wchar_t host[256], path[4096];
    URL_COMPONENTS parts = {sizeof parts};
    parts.lpszHostName = host;
    parts.dwHostNameLength = ARRAYSIZE(host);
    parts.lpszUrlPath = path;
    parts.dwUrlPathLength = ARRAYSIZE(path);
    if (!WinHttpCrackUrl(address.c_str(), (DWORD)address.size(), 0, &parts) || parts.nScheme != INTERNET_SCHEME_HTTPS) return data;
    static HINTERNET session = WinHttpOpen(L"Cuebar", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
    HINTERNET server = session ? WinHttpConnect(session, host, parts.nPort, 0) : nullptr;
    HINTERNET request = server ? WinHttpOpenRequest(server, L"GET", path, nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE) : nullptr;
    DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP, off = WINHTTP_DISABLE_COOKIES;
    DWORD packed = WINHTTP_DECOMPRESSION_FLAG_ALL, status = 0, size = sizeof status, more = 0;
    if (request) {
        WinHttpSetTimeouts(request, 15000, 15000, 15000, 15000);
        WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof policy);
        WinHttpSetOption(request, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof off);
        WinHttpSetOption(request, WINHTTP_OPTION_DECOMPRESSION, &packed, sizeof packed);
    }
    if (request && WinHttpSendRequest(request, nullptr, 0, nullptr, 0, 0, 0) && WinHttpReceiveResponse(request, nullptr) &&
        WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &size, nullptr) && status == 200) {
        while (WinHttpQueryDataAvailable(request, &more) && more) {
            size_t at = data.size();
            DWORD read = 0;
            data.resize(at + more);
            if (!WinHttpReadData(request, &data[at], more, &read) || at + read > pictureLimit) { data.clear(); break; }
            data.resize(at + read);
            if (!read) break;
        }
    }
    if (request) WinHttpCloseHandle(request);
    if (server) WinHttpCloseHandle(server);
    return data;
}

static std::shared_ptr<Picture> fileIcon(const std::wstring &path) {
    SHFILEINFOW file = {};
    std::wstring filePath = native_file(path);
    if (!SHGetFileInfoW(filePath.c_str(), 0, &file, sizeof file, SHGFI_ICON | SHGFI_LARGEICON) || !file.hIcon) return nullptr;
    auto out = std::make_shared<Picture>();
    ComPtr<IWICBitmap> bitmap;
    Frame frame;
    UINT w = 0, h = 0;
    bool ok = imaging() && SUCCEEDED(imaging()->CreateBitmapFromHICON(file.hIcon, &bitmap)) && SUCCEEDED(bitmap->GetSize(&w, &h)) &&
              keepPixels(bitmap.Get(), w, h, &frame);
    DestroyIcon(file.hIcon);
    if (!ok) return nullptr;
    out->width = (float)w;
    out->height = (float)h;
    out->frames.push_back(std::move(frame));
    return out;
}

struct Entry {
    bool pending = false;
    std::shared_ptr<Picture> picture;
    ULONGLONG used = 0;
};
static std::map<std::wstring, Entry> cache;

struct Work {
    std::wstring key, address;
    int side;
    HWND window;
    std::shared_ptr<Picture> picture;
};

static void CALLBACK load(PTP_CALLBACK_INSTANCE instance, void *context) {
    (void)instance;
    Work *work = (Work *)context;
    HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    work->picture = decode(work->address.compare(0, 5, L"data:") ? download(work->address) : readEmbedded(work->address), work->side);
    if (SUCCEEDED(com)) CoUninitialize();
    if (!PostMessageW(work->window, WM_PICTURE, 0, (LPARAM)work)) delete work;
}

static size_t weight(const Entry &entry) {
    size_t total = 0;
    if (entry.picture) for (auto &frame : entry.picture->frames) total += frame.pixels.size();
    return total;
}

static void trim() {
    size_t total = 0;
    for (auto &pair : cache) total += weight(pair.second);
    while (total > cacheLimit) {
        auto oldest = cache.end();
        for (auto at = cache.begin(); at != cache.end(); ++at)
            if (at->second.picture && (oldest == cache.end() || at->second.used < oldest->second.used)) oldest = at;
        if (oldest == cache.end()) return;
        total -= weight(oldest->second);
        cache.erase(oldest);
    }
}

void forgetPictures() {
    for (auto at = cache.begin(); at != cache.end();) at = at->second.pending ? std::next(at) : cache.erase(at);
}

void receivePicture(LPARAM result) {
    std::unique_ptr<Work> work((Work *)result);
    Entry &entry = cache[work->key];
    entry.pending = false;
    entry.picture = work->picture;
    entry.used = GetTickCount64();
    trim();
}

std::shared_ptr<Picture> findPicture(const Source &source, int side, bool *pending) {
    if (pending) *pending = false;
    if (source.kind != Source::File && source.kind != Source::Address && source.kind != Source::Icon) return nullptr;
    std::wstring key = std::to_wstring(source.kind) + L":" + std::to_wstring(side) + L":" + source.value;
    auto found = cache.find(key);
    if (found != cache.end()) {
        found->second.used = GetTickCount64();
        if (pending) *pending = found->second.pending;
        return found->second.picture;
    }
    Entry &entry = cache[key];
    entry.used = GetTickCount64();
    if (source.kind == Source::Icon) entry.picture = fileIcon(source.value);
    else if (source.kind == Source::File) entry.picture = decode(readFile(source.value), side);
    // Decoded in place, so a page that redraws its own picture never shows a blank frame.
    else if (!source.value.compare(0, 5, L"data:") && source.value.size() <= 262144) entry.picture = decode(readEmbedded(source.value), side);
    else {
        Work *work = new Work{key, source.value, side, canvas_window(), nullptr};
        entry.pending = work->window && TrySubmitThreadpoolCallback(load, work, nullptr);
        if (!entry.pending) delete work;
        if (pending) *pending = entry.pending;
        return nullptr;
    }
    auto picture = entry.picture;
    trim();
    return picture;
}

static void drawGlyph(ID2D1RenderTarget *target, const std::wstring &text, Box area, float size, Rgba color, const wchar_t *family, bool colorful) {
    auto layout = textLayout(text, size, DWRITE_FONT_WEIGHT_NORMAL, 1000, 1000, false, family);
    ComPtr<ID2D1SolidColorBrush> brush;
    if (!layout || FAILED(target->CreateSolidColorBrush(color, &brush))) return;
    float x = (area.left + area.right - textWidth(layout.Get())) / 2, y = (area.top + area.bottom - textHeight(layout.Get())) / 2;
    target->DrawTextLayout({x, y}, layout.Get(), brush.Get(), colorful ? D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT : D2D1_DRAW_TEXT_OPTIONS_NONE);
}

bool drawSource(ID2D1RenderTarget *target, const Source &source, Box area, Rgba plain, float scale, bool cover) {
    float side = std::min(area.right - area.left, area.bottom - area.top);
    Rgba color = source.tinted ? source.tint : plain;
    if (source.kind == Source::Symbol) {
        // Raycast names a badge with a number after the number.
        if (source.value.size() == 8 && !source.value.compare(0, 6, L"Number")) {
            drawGlyph(target, source.value.substr(6), area, side * 0.62f, color, L"Segoe UI", false);
            return false;
        }
        UINT32 code = symbolCode(source.value);
        bool icon = code >= 0xE000 && code < 0xF900;
        drawGlyph(target, glyph(code), area, side * (icon ? 0.82f : 0.72f), color, icon ? L"Segoe MDL2 Assets" : L"Segoe UI Emoji", false);
        return false;
    }
    if (source.kind == Source::Text) {
        drawGlyph(target, source.value, area, side * 0.74f, color, L"Segoe UI", true);
        return false;
    }
    ComPtr<ID2D1SolidColorBrush> solid;
    if (source.kind == Source::Fill) {
        float radius = source.mask == Source::Circle ? side / 2 : source.mask == Source::Rounded ? 8.0f : 0;
        if (SUCCEEDED(target->CreateSolidColorBrush(source.fill, &solid))) target->FillRoundedRectangle({area, radius, radius}, solid.Get());
        return false;
    }
    bool pending = false;
    int pixels = (int)ceilf(std::max(area.right - area.left, area.bottom - area.top) * scale);
    auto picture = findPicture(source, std::max(1, pixels), &pending);
    if (!picture) return !pending && source.fallback ? drawSource(target, *source.fallback, area, plain, scale, cover) : false;
    const Frame &frame = picture->now();
    ComPtr<ID2D1Bitmap> bitmap;
    ComPtr<ID2D1BitmapBrush> brush;
    auto options = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    std::vector<BYTE> tinted;
    const BYTE *data = frame.pixels.data();
    if (source.tinted) {
        tinted.resize(frame.pixels.size());
        for (size_t i = 0; i < tinted.size(); i += 4) {
            float alpha = data[i + 3] / 255.0f * color.a;
            const float parts[] = {color.b, color.g, color.r, 1};
            for (int c = 0; c < 4; c++) tinted[i + c] = (BYTE)lround(parts[c] * alpha * 255);
        }
        data = tinted.data();
    }
    if (FAILED(target->CreateBitmap({frame.width, frame.height}, data, frame.width * 4, options, &bitmap)) ||
        FAILED(target->CreateBitmapBrush(bitmap.Get(), &brush))) return false;
    float wide = area.right - area.left, tall = area.bottom - area.top;
    float ratio = cover ? std::max(wide / frame.width, tall / frame.height) : std::min(wide / frame.width, tall / frame.height);
    float w = frame.width * ratio, h = frame.height * ratio;
    Box shown = box(area.left + (wide - w) / 2, area.top + (tall - h) / 2, w, h), clip = cover ? area : shown;
    brush->SetInterpolationMode(D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    brush->SetTransform(D2D1::Matrix3x2F::Scale(ratio, ratio) * D2D1::Matrix3x2F::Translation(shown.left, shown.top));
    float radius = source.mask == Source::Circle ? std::min(clip.right - clip.left, clip.bottom - clip.top) / 2 : source.mask == Source::Rounded ? side * 0.22f : 0;
    target->FillRoundedRectangle({clip, radius, radius}, brush.Get());
    return picture->duration != 0;
}

bool rasterize(const Source &source, int side, Rgba plain, std::vector<BYTE> *pixels) {
    ComPtr<IWICBitmap> bitmap;
    ComPtr<ID2D1RenderTarget> target;
    auto options = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
    if (!source || !imaging() || !drawing() ||
        FAILED(imaging()->CreateBitmap(side, side, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bitmap)) ||
        FAILED(drawing()->CreateWicBitmapRenderTarget(bitmap.Get(), options, &target))) return false;
    target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    target->BeginDraw();
    target->Clear();
    drawSource(target.Get(), source, box(0, 0, (float)side, (float)side), plain, 1);
    Frame frame;
    if (FAILED(target->EndDraw()) || !keepPixels(bitmap.Get(), side, side, &frame)) return false;
    *pixels = std::move(frame.pixels);
    return true;
}

HBITMAP bitmapOf(const Source &source, int side, Rgba plain) {
    std::vector<BYTE> pixels;
    if (!rasterize(source, side, plain, &pixels)) return nullptr;
    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof info.bmiHeader;
    info.bmiHeader.biWidth = side;
    info.bmiHeader.biHeight = -side;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void *bits = nullptr;
    HBITMAP image = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (image) memcpy(bits, pixels.data(), pixels.size());
    return image;
}

HICON iconOf(const Source &source, int side, Rgba plain) {
    HBITMAP image = bitmapOf(source, side, plain);
    if (!image) return nullptr;
    HBITMAP mask = CreateBitmap(side, side, 1, 1, nullptr);
    ICONINFO info = {TRUE, 0, 0, mask, image};
    HICON icon = CreateIconIndirect(&info);
    DeleteObject(mask);
    DeleteObject(image);
    return icon;
}

HICON picture_icon(const uint8_t *json, size_t len, int side) {
    Source source = sourceFrom(JsonReader(json, len).read());
    return source ? iconOf(source, side, colorOf(GetSysColor(COLOR_WINDOWTEXT))) : nullptr;
}
