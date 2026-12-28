#pragma once
#include "json.h"
#include "launcher.h"
#include <d2d1_3.h>
#include <dwrite_3.h>
#include <memory>
#include <wincodec.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;
typedef D2D1_COLOR_F Rgba;
typedef D2D1_RECT_F Box;

inline Box box(float x, float y, float w, float h) { return {x, y, x + w, y + h}; }
Rgba colorOf(COLORREF rgb, float alpha = 1);
// Reads a color the bridge sent, either a theme name or four numbers.
bool colorFrom(const Json &value, Rgba *out);

// A picture as an extension describes it. See `image` in bridge/src/markup.cjs.
struct Source {
    enum Kind { None, Symbol, Text, File, Address, Icon, Fill } kind = None;
    enum Mask { Square, Circle, Rounded } mask = Square;
    std::wstring value;
    bool tinted = false;
    Rgba tint = {}, fill = {};
    float width = 0, height = 0;
    std::shared_ptr<Source> fallback;

    explicit operator bool() const { return kind != None; }
};
Source sourceFrom(const Json &image);

struct Frame {
    std::vector<BYTE> pixels;
    UINT width = 0, height = 0, delay = 0;
};
struct Picture {
    std::vector<Frame> frames;
    // The size of the file itself. The frames can be smaller.
    float width = 0, height = 0;
    UINT duration = 0;

    const Frame &now() const;
};

ID2D1Factory1 *drawing();
IDWriteFactory2 *writing();
IWICImagingFactory *imaging();

ComPtr<IDWriteTextLayout> textLayout(const std::wstring &text, float size, int weight, float width, float height = 10000,
                                     bool wraps = false, const wchar_t *family = L"Segoe UI");
float textWidth(IDWriteTextLayout *layout);
float textHeight(IDWriteTextLayout *layout);
void drawLayout(ID2D1RenderTarget *target, IDWriteTextLayout *layout, float x, float y, Rgba color);

// Finished pictures arrive as this message at the canvas, which redraws.
enum { WM_PICTURE = WM_APP + 1 };
// Loads in the background when it has to. `pending` tells a slow picture from a broken one.
std::shared_ptr<Picture> findPicture(const Source &source, int side, bool *pending);
void receivePicture(LPARAM result);
void forgetPictures();
// Draws a picture inside `area`, and returns whether it moves.
bool drawSource(ID2D1RenderTarget *target, const Source &source, Box area, Rgba plain, float scale, bool cover = false);
// One picture as premultiplied BGRA, for menus and the notification area.
bool rasterize(const Source &source, int side, Rgba plain, std::vector<BYTE> *pixels);
HBITMAP bitmapOf(const Source &source, int side, Rgba plain);
HICON iconOf(const Source &source, int side, Rgba plain);
