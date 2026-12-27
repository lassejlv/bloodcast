#define COBJMACROS
#include "launcher.h"
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <richedit.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <uxtheme.h>
#include <wincodec.h>
#include <winreg.h>

typedef struct Event {
    struct Event *next;
    uint32_t code;
    wchar_t text[];
} Event;

typedef struct Row {
    uint32_t index, rgb;
    wchar_t *title, *sub, *meta, *icon, *avatar;
    // A calculator answer: the question, its note, the answer and its note.
    wchar_t *card[4];
    struct Row *next;
} Row;

typedef struct {
    wchar_t *path;
    HBITMAP png;
    HICON shell;
    int size;
    BOOL avatar;
} Icon;

typedef struct {
    HWND window, owner;
    DWORD pid, thread;
} Target;

enum { Width = PanelWidth, Height = PanelHeight, Header = PanelHeader, Footer = PanelFooter, Split = 296, NoteLimit = 1048576 };
enum { CardHeight = 107, CardInset = 16, CardGap = 6 };
enum { MaxBindings = 256, RichLimit = 4 * 1024 * 1024, MaxPixels = 16 * 1024 * 1024 };
enum { DarkMode = 20, CornerPreference = 33, BackdropType = 38, NoBackdrop = 1, Acrylic = 3 };
enum { ToastGap = 12, ToastText = 420, ToastFailure = 2, ToastWorking = 3 };
enum { ShowMs = 190, HideMs = 100, ToastInMs = 190, ToastOutMs = 120, CompactMs = 170, MotionTick = 16 };
enum { MotionShow = 1, MotionHide = 2, MotionCompact = 3, ToastIn = 1, ToastOut = 2 };
enum { TimerMotion = 3, TimerToastMotion = 4 };
static const wchar_t panelClass[] = L"BloodcastLauncher", toastClass[] = L"BloodcastToast";
static struct {
    HWND window, query, back, filter, list, detail, status, primary, actions, heading, metadata, previous;
    HWND dialog, note, hintLabel, picture, grid, brand, toast, page;
    wchar_t *toastText;
    uint32_t toastTone;
    int toastStep;
    HIMAGELIST gridImages;
    UINT editorKind;
    int columns, cellWidth;
    struct { UINT id, mods, key; } bindings[MaxBindings];
    struct { HWND window; DWORD pid; RECT frame; BOOL zoomed; } frames[32];
    HWINEVENTHOOK foregroundHook;
    HWND recent[512];
    Target targets[512];
    unsigned targetCount;
    unsigned nextFrame;
    DWORD sequence;
    UINT png, mimePng;
    BOOL thumbnail, hasAvatars;
    HMODULE richEdit;
    HBITMAP logo, mark, arrow, store;
    uint32_t cancel, mode;
    BOOL confirming, doubleClick, split, loading;
    ViewKind view;
    HFONT search, title, body, fine, key, answer, smallAnswer;
    HBRUSH paper;
    COLORREF bg, ink, muted, hint, selection, quiet;
    int dpi, top, hover;
    BOOL visible, compact, changing, hotkey, supportsGlass, requestedGlass, glass, com;
    wchar_t *cue;
    Event *first, *last;
    Row *rows;
    IWICImagingFactory *wic;
    Icon icons[48];
    unsigned slot;
} ui;

static struct {
    int kind, x, fromY, toY, fromH, toH, ms;
    BYTE fromA, toA;
    ULONGLONG start;
} motion;
static struct {
    int kind, fromY, toY, ms;
    BYTE fromA, toA;
    ULONGLONG start;
} toastMotion;

static int px(int value) {
    return MulDiv(value, ui.dpi, 96);
}

static int panelHeight(void) {
    return ui.compact ? Header : Height;
}

static wchar_t *wide(const uint8_t *s, size_t len) {
    if (len > INT_MAX) return NULL;
    wchar_t *w = calloc(len + 1, sizeof *w);
    if (w && len) MultiByteToWideChar(CP_UTF8, 0, (LPCCH)s, (int)len, w, (int)len);
    return w;
}

static uint32_t utf8(const wchar_t *s, int len, uint8_t *dest, size_t capacity) {
    if (!len || !capacity || !dest) return 0;
    return WideCharToMultiByte(CP_UTF8, 0, s, len, (char *)dest, (int)min(capacity, INT_MAX), NULL, NULL);
}

static void enqueue(Event *event) {
    if (ui.last) ui.last->next = event;
    else ui.first = event;
    ui.last = event;
}

static void emit(uint32_t code) {
    int n = code == 1 ? GetWindowTextLengthW(ui.query) : 0;
    Event *event = calloc(1, sizeof *event + (n + 1) * sizeof(wchar_t));
    if (!event) return;
    event->code = code;
    if (n) {
        GetWindowTextW(ui.query, event->text, n + 1);
        if (IS_HIGH_SURROGATE(event->text[n - 1])) {
            free(event);
            return;
        }
    }
    enqueue(event);
}

static void rememberForeground(HWND window);
static void moveToast(void);
static BOOL backdrop(BOOL enable);
static BOOL composition(HWND window, BOOL enable);
static void stepMotion(void);
static void stepToastMotion(void);
static void showToastMotion(BOOL replacing);
static void hideToastMotion(void);

Look panel_look(void) {
    return (Look){ui.window, ui.query, ui.bg, ui.ink, ui.muted, ui.selection, ui.bg == RGB(255,255,255), ui.glass, ui.dpi, ui.body, ui.fine};
}

void panel_emit(uint32_t code) { emit(code); }

void panel_emit_text(uint32_t code, const wchar_t *text) {
    size_t len = wcslen(text);
    Event *event = calloc(1, sizeof *event + (len + 1) * sizeof(wchar_t));
    if (!event) return;
    event->code = code;
    memcpy(event->text, text, len * sizeof(wchar_t));
    enqueue(event);
}

HWND panel_target(void) { return ui.visible ? ui.previous : GetForegroundWindow(); }

// Keeps the launcher open while something else takes the keyboard for a moment.
void panel_hold(BOOL on) { ui.confirming = on; }

// Another program can hold the clipboard for a moment.
BOOL panel_clipboard(void) {
    for (int i = 0; i < 20; ++i) {
        if (OpenClipboard(ui.window)) return TRUE;
        Sleep(10);
    }
    return FALSE;
}

void panel_clipboard_seen(void) { ui.sequence = GetClipboardSequenceNumber(); }

uint32_t bc_bind(uint32_t slot, uint32_t mods, uint32_t key) {
    if (!ui.window || !slot || slot > MaxBindings) return 0;
    unsigned i = slot - 1;
    UINT old = ui.bindings[i].id;
    if (!key) {
        if (old && !UnregisterHotKey(ui.window, old)) return 0;
        ui.bindings[i].id = 0;
        return 1;
    }
    if (!mods || mods > 15 || !((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9'))) return 0;
    if (old && ui.bindings[i].mods == mods && ui.bindings[i].key == key) return 1;
    UINT flags = MOD_NOREPEAT | (mods & 1 ? MOD_CONTROL : 0) | (mods & 2 ? MOD_ALT : 0) |
                 (mods & 4 ? MOD_SHIFT : 0) | (mods & 8 ? MOD_WIN : 0);
    UINT id = slot + 1;
    if (old == id) id += MaxBindings;
    if (!RegisterHotKey(ui.window, id, flags, key)) return 0;
    if (old && !UnregisterHotKey(ui.window, old)) {
        UnregisterHotKey(ui.window, id);
        return 0;
    }
    ui.bindings[i].id = id;
    ui.bindings[i].mods = mods;
    ui.bindings[i].key = key;
    return 1;
}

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

static BOOL validSize(UINT w, UINT h) {
    return w && h && w <= 16384 && h <= 16384 && w <= MaxPixels / h;
}

static HBITMAP loadImage(const wchar_t *path, int n) {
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

wchar_t *panel_asset(const wchar_t *file) {
    enum { Limit = 1024 };
    wchar_t *path = calloc(Limit, sizeof *path);
    if (!path) return NULL;
    DWORD len = GetEnvironmentVariableW(L"BLOODCAST_ASSETS", path, Limit);
    if (!len) {
        len = GetModuleFileNameW(NULL, path, Limit);
        wchar_t *slash = len && len < Limit ? wcsrchr(path, L'\\') : NULL;
        len = slash ? (DWORD)(slash - path) : Limit;
    }
    if (len + wcslen(file) + 2 > Limit) {
        free(path);
        return NULL;
    }
    path[len] = L'\\';
    memcpy(path + len + 1, file, (wcslen(file) + 1) * sizeof(wchar_t));
    return path;
}

static HBITMAP asset(const wchar_t *file, int size) {
    wchar_t name[64] = L"icons\\";
    wcscat_s(name, ARRAYSIZE(name), file);
    wchar_t *path = panel_asset(name);
    HBITMAP image = path ? loadImage(path, px(size)) : NULL;
    free(path);
    return image;
}

static void drawBitmap(HDC dc, HBITMAP image, int x, int y, int size) {
    HDC src = CreateCompatibleDC(dc);
    HGDIOBJ old = SelectObject(src, image);
    AlphaBlend(dc, x, y, size, size, src, 0, 0, size, size, (BLENDFUNCTION){AC_SRC_OVER, 0, 255, AC_SRC_ALPHA});
    SelectObject(src, old);
    DeleteDC(src);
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

static uint32_t pngUint(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

static IWICBitmapFrameDecode *pngFrame(const uint8_t *data, size_t len, UINT *w, UINT *h) {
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

static void clearThumbnail(void) {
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

static void releaseIcon(Icon *icon) {
    free(icon->path);
    if (icon->png) DeleteObject(icon->png);
    if (icon->shell) DestroyIcon(icon->shell);
    *icon = (Icon){0};
}

static void clearIcons(void) {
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

static Icon *iconFor(const wchar_t *path, int size, BOOL avatar) {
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

static void rounded(HDC dc, RECT r, COLORREF color, int radius) {
    SelectObject(dc, GetStockObject(NULL_PEN));
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SetDCBrushColor(dc, color);
    RoundRect(dc, r.left, r.top, r.right + 1, r.bottom + 1, px(radius * 2), px(radius * 2));
}

void panel_round(HWND window, int radius) {
    RECT r;
    if (!window || !GetClientRect(window, &r)) return;
    int corner = radius * 2;
    SetWindowRgn(window, CreateRoundRectRgn(0, 0, r.right + 1, r.bottom + 1, corner, corner), TRUE);
}

void panel_frost(HWND child) {
    if (!child) return;
    LONG style = GetWindowLongW(child, GWL_EXSTYLE);
    if (ui.glass) {
        if (!(style & WS_EX_LAYERED)) SetWindowLongW(child, GWL_EXSTYLE, style | WS_EX_LAYERED);
        SetLayeredWindowAttributes(child, ui.bg, 0, LWA_COLORKEY);
    } else if (style & WS_EX_LAYERED) {
        SetLayeredWindowAttributes(child, 0, 255, LWA_ALPHA);
    }
}

static void strokeRound(HDC dc, RECT r, COLORREF color, int radius) {
    HPEN pen = CreatePen(PS_SOLID, 1, color);
    HGDIOBJ oldPen = SelectObject(dc, pen);
    HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
    RoundRect(dc, r.left, r.top, r.right, r.bottom, radius * 2, radius * 2);
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(pen);
}

// Extensions bring pictures of their own. Everything else shows the icon Windows has for it.
static BOOL isPicture(const wchar_t *path) {
    const wchar_t *dot = wcsrchr(path, L'.');
    static const wchar_t *kinds[] = {L".png", L".jpg", L".jpeg", L".webp", L".ico", L".gif"};
    for (size_t i = 0; dot && i < ARRAYSIZE(kinds); ++i) if (!_wcsicmp(dot, kinds[i])) return TRUE;
    return FALSE;
}

static void drawIcon(HDC dc, const Row *row, int x, int y, int tile) {
    int n = row->rgb ? MulDiv(tile, 17, 24) : ui.mode == 1 || ui.mode == 3 || isPicture(row->icon) ? tile : 0;
    Icon *icon = iconFor(row->icon, n, FALSE);
    if (icon->png) {
        uint32_t rgb = row->rgb;
        if (rgb) rounded(dc, (RECT){x, y, x + tile, y + tile}, RGB(rgb >> 16, rgb >> 8, rgb), 6);
        int inset = (tile - n) / 2;
        drawBitmap(dc, icon->png, x + inset, y + inset, n);
    } else if (icon->shell) {
        DrawIconEx(dc, x, y, icon->shell, tile, tile, 0, NULL, DI_NORMAL);
    }
}

static int measure(HDC dc, HFONT font, const wchar_t *text) {
    SIZE size = {0};
    SelectObject(dc, font);
    GetTextExtentPoint32W(dc, text, lstrlenW(text), &size);
    return size.cx;
}

static void label(HDC dc, RECT r, HFONT font, COLORREF color, const wchar_t *text, UINT align) {
    if (r.left >= r.right) return;
    SelectObject(dc, font);
    SetTextColor(dc, color);
    DrawTextW(dc, text, -1, &r, DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | align);
}

// The largest size that fits, on two lines when none does.
static void drawAnswer(HDC dc, RECT r, const wchar_t *text) {
    HFONT font = measure(dc, ui.answer, text) <= r.right - r.left ? ui.answer : ui.smallAnswer;
    BOOL wraps = measure(dc, font, text) > r.right - r.left;
    if (!wraps) {
        label(dc, r, font, ui.ink, text, DT_CENTER);
        return;
    }
    InflateRect(&r, 0, px(8));
    SelectObject(dc, font);
    SetTextColor(dc, ui.ink);
    DrawTextW(dc, text, -1, &r, DT_NOPREFIX | DT_CENTER | DT_WORDBREAK | DT_END_ELLIPSIS | DT_EDITCONTROL);
}

static void drawCard(HDC dc, RECT r, const Row *row, BOOL selected) {
    r.left += px(CardInset - 8);
    r.right -= px(CardInset - 8);
    r.bottom -= px(CardGap);
    rounded(dc, r, selected ? ui.selection : ui.quiet, 10);
    int middle = (r.left + r.right) / 2;
    for (int side = 0; side < 2; ++side) {
        RECT half = {side ? middle : r.left, r.top + px(26), side ? r.right : middle, r.top + px(62)};
        InflateRect(&half, -px(20), 0);
        drawAnswer(dc, half, row->card[side * 2]);
        half.top = r.top + px(68);
        half.bottom = half.top + px(18);
        label(dc, half, ui.body, ui.muted, row->card[side * 2 + 1], DT_CENTER);
    }
    label(dc, (RECT){middle - px(14), r.top, middle + px(14), r.bottom - px(6)}, ui.search, ui.muted, L"\u2192", DT_CENTER);
}

static void drawRow(HDC dc, RECT r, const Row *row, BOOL selected, BOOL hover) {
    if (!row) return;
    if (row->card[0]) {
        drawCard(dc, r, row, selected);
        return;
    }
    if (!row->icon) {
        r.left += px(7);
        label(dc, r, ui.fine, ui.muted, row->title, DT_LEFT);
        return;
    }
    if (selected) rounded(dc, r, ui.selection, 8);
    else if (hover) rounded(dc, r, ui.quiet, 8);
    drawIcon(dc, row, r.left + px(6), (r.top + r.bottom - px(24)) / 2, px(24));
    r.left += px(39);
    r.right -= px(8);
    if (ui.hasAvatars) {
        int n = px(16);
        HBITMAP avatar = row->avatar ? iconFor(row->avatar, n, TRUE)->png : NULL;
        if (avatar) drawBitmap(dc, avatar, r.right - n, (r.top + r.bottom - n) / 2, n);
        r.right -= n + px(11);
    }
    if (*row->meta) {
        RECT meta = r;
        int limit = ui.split ? px(70) : px(200);
        meta.left = r.right - min(limit, measure(dc, ui.fine, row->meta) + px(3));
        label(dc, meta, ui.fine, ui.muted, row->meta, DT_LEFT);
        r.right = meta.left - px(14);
    }
    if (ui.mode == 1 && *row->sub) {
        RECT top = r;
        top.top += px(7);
        top.bottom = r.top + px(27);
        label(dc, top, ui.title, ui.ink, row->title, DT_LEFT);
        r.top = top.bottom;
        r.bottom -= px(7);
        label(dc, r, ui.fine, ui.muted, row->sub, DT_LEFT);
        return;
    }
    int width = measure(dc, ui.title, row->title);
    label(dc, r, ui.title, ui.ink, row->title, DT_LEFT);
    r.left += width + px(9);
    if (r.right - r.left >= px(32)) label(dc, r, ui.fine, ui.muted, row->sub, DT_LEFT);
}

// A plain Enter belongs to the fields of a form.
static BOOL needsControl(HWND control) {
    return control == ui.actions || (control == ui.primary && ui.view == ViewForm);
}

static const wchar_t *shortcut(HWND control) {
    if (control == ui.filter) return L"Tab";
    if (control == ui.actions) return L"K";
    if (control == ui.primary) return L"Enter";
    return L"";
}

static int keycap(HDC dc, RECT r, const wchar_t *key) {
    r.left = r.right - max(px(18), measure(dc, ui.key, key) + px(10));
    InflateRect(&r, 0, -px(3));
    rounded(dc, r, ui.selection, 5);
    label(dc, r, ui.key, ui.muted, key, DT_CENTER);
    return r.left;
}

static void drawControl(HDC dc, RECT r, HWND control, UINT state) {
    wchar_t text[512];
    GetWindowTextW(control, text, ARRAYSIZE(text));
    if (control == ui.status) {
        if (ui.mode == 1 && ui.store) {
            int y = (r.top + r.bottom - px(18)) / 2;
            rounded(dc, (RECT){r.left, y, r.left + px(18), y + px(18)}, RGB(237, 70, 86), 5);
            drawBitmap(dc, ui.store, r.left + px(2), y + px(2), px(14));
            r.left += px(26);
        }
        label(dc, r, ui.fine, ui.muted, text, DT_LEFT);
        return;
    }
    BOOL pill = control == ui.filter || control == ui.primary || control == ui.actions;
    if (pill || state & (ODS_SELECTED | ODS_HOTLIGHT))
        rounded(dc, r, state & ODS_SELECTED ? ui.selection : ui.quiet, pill ? 12 : 6);
    if (pill) strokeRound(dc, r, ui.muted, px(12));
    if (control == ui.brand || (control == ui.back && ui.arrow)) {
        int n = px(20);
        drawBitmap(dc, control == ui.brand ? ui.mark : ui.arrow,
                   (r.left + r.right - n) / 2, (r.top + r.bottom - n) / 2, n);
        return;
    }
    r.left += px(7);
    r.right -= px(7);
    const wchar_t *key = shortcut(control);
    if (*key) {
        r.right = keycap(dc, r, key);
        if (needsControl(control)) {
            r.right -= px(3);
            r.right = keycap(dc, r, L"Ctrl");
        }
        r.right -= px(7);
    }
    label(dc, r, control == ui.filter ? ui.body : ui.fine,
          control == ui.primary ? ui.ink : ui.muted, text, DT_CENTER);
}

static void drawItem(const DRAWITEMSTRUCT *item) {
    RECT r = item->rcItem;
    HDC dc = item->hDC;
    int saved = SaveDC(dc);
    FillRect(dc, &r, ui.paper);
    SetBkMode(dc, TRANSPARENT);
    if (item->CtlType == ODT_LISTBOX) {
        if (item->itemID != (UINT)-1)
            drawRow(dc, r, (Row *)item->itemData, item->itemState & ODS_SELECTED, (int)item->itemID == ui.hover);
    } else {
        drawControl(dc, r, item->hwndItem, item->itemState);
    }
    RestoreDC(dc, saved);
}

static void freeRow(Row *row) {
    free(row->title);
    free(row->sub);
    free(row->meta);
    free(row->icon);
    free(row->avatar);
    for (int i = 0; i < 4; ++i) free(row->card[i]);
    free(row);
}

static void clearRows(void) {
    while (ui.rows) {
        Row *next = ui.rows->next;
        freeRow(ui.rows);
        ui.rows = next;
    }
}

static LRESULT CALLBACK editProc(HWND edit, UINT msg, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
    (void)id;
    (void)data;
    LRESULT result = DefSubclassProc(edit, msg, w, l);
    BOOL note = edit == ui.note;
    if (msg == WM_PAINT && (note || ui.cue) && !GetWindowTextLengthW(edit)) {
        HDC dc = GetDC(edit);
        RECT r;
        GetClientRect(edit, &r);
        SetBkMode(dc, TRANSPARENT);
        if (note) {
            SendMessageW(edit, EM_GETRECT, 0, (LPARAM)&r);
            r.bottom = r.top + px(17);
            const wchar_t *cue = ui.editorKind >= 2 ? L"Name: " : L"The first line is the note title.";
            label(dc, r, ui.body, GetSysColor(COLOR_GRAYTEXT), cue, DT_LEFT);
        } else {
            label(dc, r, ui.search, ui.hint, ui.cue, DT_LEFT);
        }
        ReleaseDC(edit, dc);
    }
    return result;
}

static LRESULT CALLBACK listProc(HWND list, UINT msg, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
    (void)id;
    (void)data;
    if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK || msg == WM_RBUTTONDOWN) {
        ui.doubleClick = msg == WM_LBUTTONDBLCLK;
        SetFocus(ui.query);
        SetCapture(list);
        return 0;
    }
    if (msg == WM_MOUSEMOVE) {
        DWORD hit = (DWORD)SendMessageW(list, LB_ITEMFROMPOINT, 0, l);
        int hover = HIWORD(hit) ? -1 : (int)LOWORD(hit);
        if (hover != ui.hover) {
            ui.hover = hover;
            InvalidateRect(list, NULL, FALSE);
        }
        TRACKMOUSEEVENT track = {sizeof track, TME_LEAVE, list, 0};
        TrackMouseEvent(&track);
    }
    if (msg == WM_MOUSELEAVE && ui.hover != -1) {
        ui.hover = -1;
        InvalidateRect(list, NULL, FALSE);
    }
    if ((msg == WM_LBUTTONUP || msg == WM_RBUTTONUP) && GetCapture() == list) {
        ReleaseCapture();
        DWORD hit = (DWORD)SendMessageW(list, LB_ITEMFROMPOINT, 0, l);
        RECT rect;
        POINT point = {(short)LOWORD(l), (short)HIWORD(l)};
        if (!HIWORD(hit) && SendMessageW(list, LB_GETITEMRECT, LOWORD(hit), (LPARAM)&rect) != LB_ERR &&
            PtInRect(&rect, point)) {
            Row *row = (Row *)SendMessageW(list, LB_GETITEMDATA, LOWORD(hit), 0);
            UINT code = msg == WM_RBUTTONUP ? 15 : ui.mode == 2 && !ui.doubleClick ? 14 : 12;
            if (row && row->icon) emit((row->index << 8) | code);
        }
        return 0;
    }
    return DefSubclassProc(list, msg, w, l);
}

static LRESULT gridNotify(NMHDR *notify) {
    if (notify->code == NM_CUSTOMDRAW) {
        NMCUSTOMDRAW *paint = (NMCUSTOMDRAW *)notify;
        if (paint->dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
        if (paint->dwDrawStage != CDDS_ITEMPREPAINT || !paint->lItemlParam) return CDRF_DODEFAULT;
        Row *row = (Row *)paint->lItemlParam;
        HDC dc = paint->hdc;
        int saved = SaveDC(dc);
        POINT pos;
        ListView_GetItemPosition(ui.grid, (int)paint->dwItemSpec, &pos);
        int size = px(48), center = pos.x + size / 2;
        RECT r = {center - ui.cellWidth / 2 + px(3), pos.y - px(2),
                  center + ui.cellWidth / 2 - px(3), pos.y + px(80)};
        if (ListView_GetItemState(ui.grid, paint->dwItemSpec, LVIS_SELECTED))
            rounded(dc, r, ui.selection, 8);
        drawIcon(dc, row, pos.x, pos.y + px(4), size);
        SetBkMode(dc, TRANSPARENT);
        r.top = pos.y + px(54);
        InflateRect(&r, -px(4), 0);
        label(dc, r, ui.fine, ui.ink, row->title, DT_CENTER);
        RestoreDC(dc, saved);
        return CDRF_SKIPDEFAULT;
    }
    if (notify->code == NM_CLICK || notify->code == NM_DBLCLK || notify->code == NM_RCLICK) {
        NMITEMACTIVATE *click = (NMITEMACTIVATE *)notify;
        LVITEMW item = {.mask = LVIF_PARAM, .iItem = click->iItem};
        if (click->iItem >= 0 && SendMessageW(ui.grid, LVM_GETITEMW, 0, (LPARAM)&item) && item.lParam) {
            UINT code = notify->code == NM_RCLICK ? 15 : notify->code == NM_DBLCLK ? 12 : 14;
            emit((((Row *)item.lParam)->index << 8) | code);
        }
        SetFocus(ui.query);
    }
    return 0;
}

static void placeholder(HDC dc, int x, int y, int w, int h, int radius) {
    RECT rect = {px(x), px(y), px(x + w), px(y + h)};
    rounded(dc, rect, ui.selection, radius);
}

static void drawSkeleton(HDC dc) {
    int pitch = ui.mode == 1 ? 54 : 40;
    placeholder(dc, 18, Header + 10, 84, 9, 4);
    for (int i = 0; Header + 27 + (i + 1) * pitch <= Height - Footer; i++) {
        int y = Header + 27 + i * pitch + pitch / 2;
        placeholder(dc, 17, y - 12, 24, 24, 6);
        placeholder(dc, 53, y - (ui.mode == 1 ? 14 : 5), 88 + (i * 47) % 105, 10, 5);
        if (ui.mode == 1) {
            placeholder(dc, 53, y + 6, 300 + (i * 113) % 200, 8, 4);
            placeholder(dc, Width - 36, y - 8, 16, 16, 8);
        }
        placeholder(dc, Width - 112, y - 4, 55, 8, 4);
    }
}

static LRESULT CALLBACK toastProc(HWND window, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_TIMER && w == 1) {
        KillTimer(window, 1);
        hideToastMotion();
        return 0;
    }
    if (msg == WM_TIMER && w == TimerToastMotion) {
        stepToastMotion();
        return 0;
    }
    if (msg == WM_TIMER) {
        ui.toastStep = (ui.toastStep + 1) % 12;
        InvalidateRect(window, NULL, FALSE);
        return 0;
    }
    if (msg == WM_ERASEBKGND) return TRUE;
    if (msg != WM_PAINT) return DefWindowProcW(window, msg, w, l);
    PAINTSTRUCT paint;
    RECT r;
    GetClientRect(window, &r);
    HDC target = BeginPaint(window, &paint), dc;
    HPAINTBUFFER buffer = BeginBufferedPaint(target, &r, BPBF_COMPATIBLEBITMAP, NULL, &dc);
    if (!buffer) dc = target;
    int saved = SaveDC(dc);
    FillRect(dc, &r, ui.paper);
    strokeRound(dc, r, ui.selection, (r.bottom - r.top) / 2);
    SetBkMode(dc, TRANSPARENT);
    r.left += px(16);
    if (ui.toastTone) {
        int n = px(16), y = (r.bottom - n) / 2;
        RECT mark = {px(13), y, px(13) + n, y + n};
        if (ui.toastTone == ToastWorking) {
            for (int i = 0; i < 3; ++i) {
                int x = mark.left + i * px(6), top = r.bottom / 2 - px(2);
                rounded(dc, (RECT){x, top, x + px(4), top + px(4)}, ui.toastStep / 4 == i ? ui.ink : ui.selection, 2);
            }
        } else {
            BOOL failed = ui.toastTone == ToastFailure;
            rounded(dc, mark, failed ? RGB(217, 66, 60) : RGB(47, 158, 85), 8);
            label(dc, mark, ui.key, RGB(255, 255, 255), failed ? L"✕" : L"✓", DT_CENTER);
        }
        r.left = px(36);
    }
    r.right -= px(16);
    SelectObject(dc, ui.title);
    SetTextColor(dc, ui.ink);
    RECT text = r;
    DrawTextW(dc, ui.toastText, -1, &text, DT_CALCRECT | DT_NOPREFIX | DT_WORDBREAK);
    int inset = max(px(9), (r.bottom - (text.bottom - text.top)) / 2);
    InflateRect(&r, 0, -inset);
    DrawTextW(dc, ui.toastText, -1, &r, DT_NOPREFIX | DT_WORDBREAK | DT_END_ELLIPSIS | DT_EDITCONTROL);
    RestoreDC(dc, saved);
    if (buffer) EndBufferedPaint(buffer, TRUE);
    EndPaint(window, &paint);
    return 0;
}

static void placeToast(int width, int height) {
    RECT panel;
    POINT point;
    GetWindowRect(ui.window, &panel);
    GetCursorPos(&point);
    MONITORINFO monitor = {.cbSize = sizeof monitor};
    GetMonitorInfoW(ui.visible ? MonitorFromWindow(ui.window, MONITOR_DEFAULTTOPRIMARY) :
                                 MonitorFromPoint(point, MONITOR_DEFAULTTOPRIMARY), &monitor);
    RECT area = monitor.rcWork;
    int x = (area.left + area.right - width) / 2, y = area.bottom - height - px(48);
    if (ui.visible) {
        x = (panel.left + panel.right - width) / 2;
        y = min(panel.bottom + px(ToastGap), area.bottom - height - px(ToastGap));
    }
    SetWindowPos(ui.toast, HWND_TOPMOST, x, y, width, height, SWP_NOACTIVATE);
    panel_round(ui.toast, height / 2);
}

static void moveToast(void) {
    RECT r;
    if (ui.toast && IsWindowVisible(ui.toast) && GetWindowRect(ui.toast, &r)) placeToast(r.right - r.left, r.bottom - r.top);
}

void bc_toast(uint32_t tone, const uint8_t *text, size_t len) {
    if (!ui.toast) return;
    KillTimer(ui.toast, 1);
    KillTimer(ui.toast, 2);
    wchar_t *message = len ? wide(text, len) : NULL;
    if (!message) {
        hideToastMotion();
        return;
    }
    for (wchar_t *c = message; *c; ++c) if (*c == L'\n' || *c == L'\r') *c = L' ';
    free(ui.toastText);
    ui.toastText = message;
    ui.toastTone = tone;
    HDC dc = GetDC(ui.toast);
    int width = measure(dc, ui.title, message) + px(2);
    ReleaseDC(ui.toast, dc);
    BOOL wraps = width > px(ToastText);
    placeToast(min(width, px(ToastText)) + px(tone ? 52 : 32), px(wraps ? 52 : 36));
    BOOL replacing = IsWindowVisible(ui.toast) && toastMotion.kind != ToastOut;
    SetWindowTextW(ui.toast, message);
    ShowWindow(ui.toast, SW_SHOWNOACTIVATE);
    InvalidateRect(ui.toast, NULL, FALSE);
    showToastMotion(replacing);
    if (tone == ToastWorking) SetTimer(ui.toast, 2, 80, NULL);
    else SetTimer(ui.toast, 1, tone == ToastFailure ? 5000 : 2500, NULL);
}

static void panelFocus(void) {
    if (ui.view == ViewForm) form_focus();
    else SetFocus(ui.view == ViewDetail ? canvas_window() : ui.query);
}

static void homeMenu(void) {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, 26, L"New Note\tCtrl+N");
    AppendMenuW(menu, MF_STRING, 8, L"Settings…\tCtrl+,");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, 11, L"Quit Bloodcast\tCtrl+Q");
    RECT rect;
    GetWindowRect(ui.brand, &rect);
    UINT choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, rect.left, rect.bottom + px(6), 0, ui.window, NULL);
    DestroyMenu(menu);
    if (choice) emit(choice);
}

static LRESULT CALLBACK panelProc(HWND window, UINT msg, WPARAM w, LPARAM l) {
    switch (msg) {
    case WM_NOTIFY:
        if (ui.grid && ((NMHDR *)l)->hwndFrom == ui.grid) return gridNotify((NMHDR *)l);
        break;
    case WM_CLOSE:
        emit(11);
        return 0;
    case WM_HOTKEY:
        if (w == 1) emit(9);
        else if (w >= 2 && w < 2 + 2 * MaxBindings) {
            UINT i = ((UINT)w - 2) % MaxBindings;
            if (ui.bindings[i].id == w) emit(34 | ((i + 1) << 8));
        }
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(w) == WA_INACTIVE && ui.visible && !ui.confirming) emit(10);
        break;
    case WM_COMMAND:
        if (ui.changing || !l) return 0;
        if ((HWND)l == ui.query && HIWORD(w) == EN_CHANGE) emit(1);
        if (HIWORD(w) == BN_CLICKED) {
            if ((HWND)l == ui.back) emit(5);
            if ((HWND)l == ui.filter) {
                wchar_t name[16];
                emit(GetWindowTextW(ui.filter, name, ARRAYSIZE(name)) && !wcscmp(name, L"Ask AI") ? 7 : 33);
            }
            if ((HWND)l == ui.primary) emit(4);
            if ((HWND)l == ui.actions) emit(6);
            if ((HWND)l == ui.brand) homeMenu();
            panelFocus();
        }
        return 0;
    case WM_MEASUREITEM:
        ((MEASUREITEMSTRUCT *)l)->itemHeight = px(ui.mode == 1 ? 54 : 40);
        return TRUE;
    case WM_DRAWITEM:
        drawItem((DRAWITEMSTRUCT *)l);
        return TRUE;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORLISTBOX:
        SetTextColor((HDC)w, (HWND)l == ui.metadata ? ui.muted : ui.ink);
        SetBkColor((HDC)w, ui.bg);
        return (LRESULT)ui.paper;
    case WM_TIMER:
        if (w == TimerMotion) stepMotion();
        return 0;
    case WM_ERASEBKGND: {
        RECT r;
        GetClientRect(window, &r);
        FillRect((HDC)w, &r, ui.paper);
        strokeRound((HDC)w, r, ui.muted, px(PanelRadius));
        if (ui.loading) drawSkeleton((HDC)w);
        if (ui.split) {
            RECT divider = {px(Split), px(Header), px(Split) + 1, px(Height - Footer)};
            SetDCBrushColor((HDC)w, ui.selection);
            FillRect((HDC)w, &divider, GetStockObject(DC_BRUSH));
        }
        return TRUE;
    }
    }
    return DefWindowProcW(window, msg, w, l);
}

static HWND child(const wchar_t *name, const wchar_t *text, DWORD style, HFONT font) {
    HWND h = CreateWindowExW(0, name, text, WS_CHILD | style, 0, 0, 0, 0, ui.window, NULL, GetModuleHandleW(NULL), NULL);
    if (h) SendMessageW(h, WM_SETFONT, (WPARAM)font, FALSE);
    return h;
}

static HFONT font(int size, int weight) {
    return CreateFontW(-px(size), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
}

static COLORREF tone(int light, int dark) {
    int a = ui.bg == RGB(255,255,255) ? light : dark;
    int n = (GetRValue(ui.bg) * (100 - a) + GetRValue(ui.ink) * a) / 100;
    return RGB(n, n, n);
}

static void theme(BOOL light) {
    ui.bg = light ? RGB(255,255,255) : RGB(20,20,20);
    ui.ink = light ? RGB(23,23,23) : RGB(250,250,250);
    ui.muted = tone(64, 68);
    ui.hint = tone(56, 48);
    ui.selection = tone(8, 10);
    ui.quiet = tone(4, 5);
    if (ui.paper) DeleteObject(ui.paper);
    ui.paper = CreateSolidBrush(ui.bg);
    BITMAP bitmap;
    if (ui.arrow && GetObjectW(ui.arrow, sizeof bitmap, &bitmap) && bitmap.bmBits) {
        RGBQUAD *p = bitmap.bmBits;
        for (int i = 0; i < bitmap.bmWidth * bitmap.bmHeight; ++i, ++p)
            p->rgbRed = p->rgbGreen = p->rgbBlue = (BYTE)(p->rgbReserved * GetRValue(ui.muted) / 255);
    }
    BOOL dark = !light;
    DwmSetWindowAttribute(ui.window, DarkMode, &dark, sizeof dark);
    HWND scrolling[] = {ui.list, ui.detail, ui.grid};
    for (size_t i = 0; i < ARRAYSIZE(scrolling); ++i) if (scrolling[i]) darken(scrolling[i], L"DarkMode_Explorer");
    if (ui.glass) backdrop(TRUE);
    clearIcons();
}

typedef struct {
    DWORD state, flags, color, animation;
} AccentPolicy;
typedef struct {
    DWORD attribute;
    void *data;
    SIZE_T size;
} CompositionData;
typedef BOOL (WINAPI *SetCompositionFn)(HWND, CompositionData *);

static BOOL animationsOn(void) {
    BOOL animate = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
    return animate;
}

static BYTE restAlpha(void) {
    return 255;
}

static void layered(HWND window, BYTE alpha) {
    if (!window) return;
    LONG style = GetWindowLongW(window, GWL_EXSTYLE);
    if (!(style & WS_EX_LAYERED)) SetWindowLongW(window, GWL_EXSTYLE, style | WS_EX_LAYERED);
    SetLayeredWindowAttributes(window, 0, alpha, LWA_ALPHA);
}

static int ease(int from, int to, int elapsed, int duration) {
    if (duration <= 0 || elapsed >= duration) return to;
    int t = elapsed * 1000 / duration, u = 1000 - t;
    int curved = 1000 - (u * u / 1000) * u / 1000;
    return from + (to - from) * curved / 1000;
}

static BOOL composition(HWND window, BOOL enable) {
    static SetCompositionFn set;
    if (!set) set = (SetCompositionFn)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetWindowCompositionAttribute");
    if (!set || !window) return FALSE;
    AccentPolicy policy = {0};
    if (enable) {
        BOOL light = ui.bg == RGB(255, 255, 255);
        policy.state = 4;
        policy.flags = 2;
        policy.color = light ? 0xD0F2F2F2 : 0xD0141414;
    }
    CompositionData data = {19, &policy, sizeof policy};
    return set(window, &data);
}

static BOOL backdrop(BOOL enable) {
    int type = enable ? Acrylic : NoBackdrop;
    DwmSetWindowAttribute(ui.window, BackdropType, &type, sizeof type);
    MARGINS margins = enable ? (MARGINS){-1, -1, -1, -1} : (MARGINS){0};
    DwmExtendFrameIntoClientArea(ui.window, &margins);
    composition(ui.window, enable);
    composition(ui.toast, enable);
    layered(ui.window, restAlpha());
    if (ui.toast) layered(ui.toast, restAlpha());
    return TRUE;
}

static void stopMotion(void) {
    if (ui.window) KillTimer(ui.window, TimerMotion);
    motion.kind = 0;
}

static void finishHide(void) {
    stopMotion();
    ShowWindow(ui.window, SW_HIDE);
    layered(ui.window, restAlpha());
}

static void startMotion(int kind, int ms, BYTE fromA, BYTE toA, int fromY, int toY, int fromH, int toH) {
    RECT r;
    GetWindowRect(ui.window, &r);
    motion.kind = kind;
    motion.x = r.left;
    motion.fromY = fromY;
    motion.toY = toY;
    motion.fromH = fromH;
    motion.toH = toH;
    motion.fromA = fromA;
    motion.toA = toA;
    motion.ms = ms;
    motion.start = GetTickCount64();
    SetTimer(ui.window, TimerMotion, MotionTick, NULL);
}

static void stepMotion(void) {
    if (!motion.kind) return;
    int elapsed = (int)(GetTickCount64() - motion.start);
    BYTE alpha = (BYTE)ease(motion.fromA, motion.toA, elapsed, motion.ms);
    int y = ease(motion.fromY, motion.toY, elapsed, motion.ms);
    int h = ease(motion.fromH, motion.toH, elapsed, motion.ms);
    layered(ui.window, alpha);
    SetWindowPos(ui.window, NULL, motion.x, y, px(Width), h, SWP_NOZORDER | SWP_NOACTIVATE);
    panel_round(ui.window, px(PanelRadius));
    moveToast();
    if (elapsed < motion.ms) return;
    int kind = motion.kind;
    stopMotion();
    if (kind == MotionHide && !ui.visible) finishHide();
    else {
        layered(ui.window, restAlpha());
        panel_round(ui.window, px(PanelRadius));
    }
}

static void stepToastMotion(void) {
    if (!toastMotion.kind || !ui.toast) return;
    int elapsed = (int)(GetTickCount64() - toastMotion.start);
    BYTE alpha = (BYTE)ease(toastMotion.fromA, toastMotion.toA, elapsed, toastMotion.ms);
    int y = ease(toastMotion.fromY, toastMotion.toY, elapsed, toastMotion.ms);
    RECT r;
    GetWindowRect(ui.toast, &r);
    layered(ui.toast, alpha);
    SetWindowPos(ui.toast, HWND_TOPMOST, r.left, y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
    if (elapsed < toastMotion.ms) return;
    int kind = toastMotion.kind;
    toastMotion.kind = 0;
    KillTimer(ui.toast, TimerToastMotion);
    if (kind == ToastOut) {
        ShowWindow(ui.toast, SW_HIDE);
        layered(ui.toast, restAlpha());
    } else layered(ui.toast, restAlpha());
}

static void showToastMotion(BOOL replacing) {
    RECT r;
    GetWindowRect(ui.toast, &r);
    if (!animationsOn() || replacing) {
        toastMotion.kind = 0;
        KillTimer(ui.toast, TimerToastMotion);
        layered(ui.toast, restAlpha());
        return;
    }
    int rise = ui.visible ? px(8) : -px(8);
    layered(ui.toast, 0);
    SetWindowPos(ui.toast, HWND_TOPMOST, r.left, r.top + rise, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
    toastMotion.kind = ToastIn;
    toastMotion.fromA = 0;
    toastMotion.toA = restAlpha();
    toastMotion.fromY = r.top + rise;
    toastMotion.toY = r.top;
    toastMotion.ms = ToastInMs;
    toastMotion.start = GetTickCount64();
    SetTimer(ui.toast, TimerToastMotion, MotionTick, NULL);
}

static void hideToastMotion(void) {
    if (!ui.toast || !IsWindowVisible(ui.toast)) return;
    KillTimer(ui.toast, 1);
    KillTimer(ui.toast, 2);
    if (!animationsOn()) {
        toastMotion.kind = 0;
        ShowWindow(ui.toast, SW_HIDE);
        return;
    }
    RECT r;
    GetWindowRect(ui.toast, &r);
    toastMotion.kind = ToastOut;
    toastMotion.fromA = restAlpha();
    toastMotion.toA = 0;
    toastMotion.fromY = r.top;
    toastMotion.toY = r.top;
    toastMotion.ms = ToastOutMs;
    toastMotion.start = GetTickCount64();
    SetTimer(ui.toast, TimerToastMotion, MotionTick, NULL);
}

static void rememberForeground(HWND window) {
    DWORD pid = 0;
    if (!window || !GetWindowThreadProcessId(window, &pid) || pid == GetCurrentProcessId()) return;
    size_t i = 0;
    while (i + 1 < ARRAYSIZE(ui.recent) && ui.recent[i] && ui.recent[i] != window) ++i;
    memmove(ui.recent + 1, ui.recent, i * sizeof(HWND));
    ui.recent[0] = window;
}

static void CALLBACK foregroundChanged(HWINEVENTHOOK hook, DWORD event, HWND window, LONG object, LONG child,
                                       DWORD thread, DWORD time) {
    (void)event;
    (void)object;
    (void)child;
    (void)thread;
    (void)time;
    if (hook == ui.foregroundHook) rememberForeground(window);
}

void bc_close(void) {
    tray_close();
    shell_close();
    canvas_close();
    if (ui.foregroundHook) UnhookWinEvent(ui.foregroundHook);
    if (ui.hotkey) UnregisterHotKey(ui.window, 1);
    for (UINT i = 0; i < MaxBindings; ++i)
        if (ui.bindings[i].id) UnregisterHotKey(ui.window, ui.bindings[i].id);
    ui.visible = FALSE;
    clearThumbnail();
    if (ui.dialog) DestroyWindow(ui.dialog);
    if (ui.toast) DestroyWindow(ui.toast);
    free(ui.toastText);
    if (ui.richEdit) FreeLibrary(ui.richEdit);
    if (ui.window) DestroyWindow(ui.window);
    if (ui.gridImages) ImageList_Destroy(ui.gridImages);
    clearRows();
    UnregisterClassW(panelClass, GetModuleHandleW(NULL));
    UnregisterClassW(toastClass, GetModuleHandleW(NULL));
    free(ui.cue);
    while (ui.first) {
        Event *next = ui.first->next;
        free(ui.first);
        ui.first = next;
    }
    for (unsigned i = 0; i < ARRAYSIZE(ui.icons); ++i) releaseIcon(&ui.icons[i]);
    DeleteObject(ui.paper);
    DeleteObject(ui.mark);
    DeleteObject(ui.arrow);
    DeleteObject(ui.store);
    DeleteObject(ui.search);
    DeleteObject(ui.title);
    DeleteObject(ui.body);
    DeleteObject(ui.fine);
    DeleteObject(ui.key);
    DeleteObject(ui.answer);
    DeleteObject(ui.smallAnswer);
    if (ui.wic) IWICImagingFactory_Release(ui.wic);
    if (ui.com) CoUninitialize();
    BufferedPaintUnInit();
    ZeroMemory(&ui, sizeof ui);
}

uint32_t bc_open(void) {
    if (shell_running()) return 0;
    shell_style();
    // Sizes are worked out once, for the main display. Windows scales the launcher on others.
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);
    ui.png = RegisterClipboardFormatW(L"PNG");
    ui.mimePng = RegisterClipboardFormatW(L"image/png");
    HDC screen = GetDC(NULL);
    ui.dpi = GetDeviceCaps(screen, LOGPIXELSX);
    ReleaseDC(NULL, screen);
    ui.com = SUCCEEDED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED));
    CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory, (void **)&ui.wic);
    BufferedPaintInit();
    WNDCLASSW wc = {.lpfnWndProc = panelProc, .hInstance = GetModuleHandleW(NULL),
                    .hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512)), .lpszClassName = panelClass};
    if (!RegisterClassW(&wc)) goto fail;
    ui.window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED, panelClass, L"Bloodcast",
                                WS_POPUP | WS_CLIPCHILDREN, 0, 0, px(Width), px(Height), NULL, NULL, wc.hInstance, NULL);
    if (!ui.window) goto fail;
    layered(ui.window, 255);
    wc.lpfnWndProc = toastProc;
    wc.lpszClassName = toastClass;
    if (!RegisterClassW(&wc)) goto fail;
    ui.toast = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED,
                               toastClass, L"", WS_POPUP, 0, 0, 0, 0, NULL, NULL, wc.hInstance, NULL);
    if (!ui.toast) goto fail;
    layered(ui.toast, 255);
    ui.mark = asset(L"bloodcast.png", 20);
    ui.arrow = asset(L"arrow-left.png", 20);
    ui.store = asset(L"store.png", 14);
    theme(FALSE);
    int round = 2;
    BOOL noMotion = FALSE;
    DWORD transparency = 1, transparencySize = sizeof transparency;
    BOOL compositionOn = FALSE;
    DwmSetWindowAttribute(ui.window, CornerPreference, &round, sizeof round);
    DwmSetWindowAttribute(ui.toast, CornerPreference, &round, sizeof round);
    int noShadow = 1;
    DwmSetWindowAttribute(ui.window, 2, &noShadow, sizeof noShadow);
    DwmSetWindowAttribute(ui.toast, 2, &noShadow, sizeof noShadow);
    panel_round(ui.window, px(PanelRadius));
    DwmSetWindowAttribute(ui.window, DWMWA_TRANSITIONS_FORCEDISABLED, &noMotion, sizeof noMotion);
    DwmIsCompositionEnabled(&compositionOn);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"EnableTransparency", RRF_RT_REG_DWORD, NULL, &transparency, &transparencySize);
    ui.supportsGlass = compositionOn && transparency;
    ui.hover = -1;
    ui.search = font(17, FW_NORMAL);
    ui.title = font(13, FW_MEDIUM);
    ui.body = font(13, FW_NORMAL);
    ui.fine = font(12, FW_NORMAL);
    ui.key = font(11, FW_NORMAL);
    ui.answer = font(26, FW_MEDIUM);
    ui.smallAnswer = font(18, FW_MEDIUM);
    ui.query = child(L"EDIT", L"", ES_AUTOHSCROLL | WS_VISIBLE, ui.search);
    INITCOMMONCONTROLSEX controls = {.dwSize = sizeof controls, .dwICC = ICC_LISTVIEW_CLASSES};
    InitCommonControlsEx(&controls);
    ui.grid = child(WC_LISTVIEWW, L"", LVS_ICON | LVS_AUTOARRANGE | LVS_SINGLESEL | LVS_SHOWSELALWAYS |
                    LVS_SHAREIMAGELISTS | LVS_NOLABELWRAP, ui.body);
    ui.gridImages = ImageList_Create(px(48), px(48), ILC_COLOR32, 1, 1);
    ListView_SetImageList(ui.grid, ui.gridImages, LVSIL_NORMAL);
    ListView_SetExtendedListViewStyle(ui.grid, LVS_EX_DOUBLEBUFFER);
    MoveWindow(ui.grid, px(8), px(Header + 4), px(Width - 16), px(Height - Header - Footer - 8), FALSE);
    ui.list = child(L"LISTBOX", L"", LBS_OWNERDRAWVARIABLE | LBS_HASSTRINGS | LBS_NOINTEGRALHEIGHT | WS_VSCROLL, ui.body);
    ui.detail = child(L"EDIT", L"", ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY | WS_VSCROLL, ui.body);
    ui.picture = child(L"STATIC", L"", SS_BITMAP | SS_CENTERIMAGE, ui.body);
    ui.heading = child(L"STATIC", L"", SS_NOPREFIX | SS_ENDELLIPSIS | SS_CENTERIMAGE, ui.search);
    ui.metadata = child(L"STATIC", L"", SS_NOPREFIX | SS_ENDELLIPSIS | SS_CENTERIMAGE, ui.fine);
    ui.status = child(L"STATIC", L"", SS_OWNERDRAW | WS_VISIBLE, ui.fine);
    ui.page = child(L"STATIC", L"", SS_NOPREFIX | SS_ENDELLIPSIS | SS_CENTERIMAGE, ui.search);
    ui.brand = child(L"BUTTON", L"Bloodcast", BS_OWNERDRAW, ui.fine);
    ui.back = child(L"BUTTON", L"Back", BS_OWNERDRAW, ui.fine);
    ui.filter = child(L"BUTTON", L"", BS_OWNERDRAW, ui.fine);
    ui.primary = child(L"BUTTON", L"", BS_OWNERDRAW, ui.fine);
    ui.actions = child(L"BUTTON", L"Actions", BS_OWNERDRAW, ui.fine);
    if (!ui.query || !ui.grid || !ui.gridImages || !ui.list || !ui.detail || !ui.picture || !ui.heading ||
        !ui.metadata || !ui.status ||
        !ui.back || !ui.filter || !ui.primary || !ui.actions || !ui.page || !canvas_open() ||
        !SetWindowSubclass(ui.list, listProc, 1, 0) || !SetWindowSubclass(ui.query, editProc, 1, 0)) goto fail;
    theme(FALSE);
    SendMessageW(ui.query, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
    MoveWindow(ui.heading, px(Split + 18), px(Header + 14), px(Width - Split - 36), px(26), FALSE);
    MoveWindow(ui.picture, px(Split + 18), px(Header + 52), px(Width - Split - 36),
               px(Height - Header - Footer - 98), FALSE);
    MoveWindow(ui.metadata, px(Split + 18), px(Height - Footer - 36), px(Width - Split - 36), px(24), FALSE);
    MoveWindow(ui.brand, px(10), px(13), px(30), px(24), FALSE);
    MoveWindow(ui.back, px(10), px(13), px(ui.arrow ? 30 : 46), px(24), FALSE);
    UINT alt = MOD_ALT | MOD_NOREPEAT;
    uint32_t flags = 17 | (ui.supportsGlass ? 4 : 0);
    if (RegisterHotKey(ui.window, 1, alt, VK_SPACE)) flags |= 2;
    else if (RegisterHotKey(ui.window, 1, alt | MOD_CONTROL, VK_SPACE)) flags |= 10;
    ui.hotkey = flags & 2;
    shell_open();
    ui.foregroundHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, NULL, foregroundChanged,
                                        0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    return flags;
fail:
    bc_close();
    return 0;
}

#define MAX_MANAGED 256
static struct { wchar_t id[128], title[160]; BOOL on; } managed[MAX_MANAGED];
static unsigned managedCount;

void panel_clear_managed(void) { managedCount = 0; }

void panel_add_managed(const wchar_t *id, const wchar_t *title, BOOL on) {
    if (managedCount >= MAX_MANAGED || !id || !title) return;
    wcsncpy_s(managed[managedCount].id, ARRAYSIZE(managed[managedCount].id), id, _TRUNCATE);
    wcsncpy_s(managed[managedCount].title, ARRAYSIZE(managed[managedCount].title), title, _TRUNCATE);
    managed[managedCount].on = on;
    managedCount++;
}

void panel_extensions(void) {
    HWND list = ui.dialog ? GetDlgItem(ui.dialog, 60) : NULL;
    if (!list) return;
    int selected = (int)SendMessageW(list, LB_GETCURSEL, 0, 0);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    if (!managedCount) SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)L"No extensions yet");
    for (unsigned i = 0; i < managedCount; ++i) {
        wchar_t line[200];
        swprintf(line, ARRAYSIZE(line), L"%s%s", managed[i].title, managed[i].on ? L"" : L"  ·  Off");
        SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)line);
    }
    if (selected >= 0 && (unsigned)selected < managedCount) SendMessageW(list, LB_SETCURSEL, selected, 0);
}

static void manageSelected(UINT action) {
    HWND list = GetDlgItem(ui.dialog, 60);
    int selected = list ? (int)SendMessageW(list, LB_GETCURSEL, 0, 0) : -1;
    if (selected < 0 || (unsigned)selected >= managedCount) return;
    const wchar_t *verb = action == 61 ? (managed[selected].on ? L"disable" : L"enable") :
                          action == 62 ? L"configure" : action == 63 ? L"reveal" : L"uninstall";
    wchar_t text[160];
    swprintf(text, ARRAYSIZE(text), L"%s\t%s", verb, managed[selected].id);
    panel_emit_text(51, text);
}

void bc_front(void) {
    if (!ui.dialog) return;
    ShowWindow(ui.dialog, SW_RESTORE);
    SetForegroundWindow(ui.dialog);
}

void bc_masked(uint32_t on) {
    WPARAM mark = on ? 0x25CF : 0;
    if ((WPARAM)SendMessageW(ui.query, EM_GETPASSWORDCHAR, 0, 0) == mark) return;
    SendMessageW(ui.query, EM_SETPASSWORDCHAR, mark, 0);
    InvalidateRect(ui.query, NULL, TRUE);
}

void bc_compact(uint32_t on) {
    if (ui.compact == !!on) return;
    RECT r;
    GetWindowRect(ui.window, &r);
    int from = r.bottom - r.top;
    ui.compact = !!on;
    if (ui.glass) backdrop(TRUE);
    int to = px(panelHeight());
    if (!animationsOn() || !ui.visible || !IsWindowVisible(ui.window) || from == to) {
        stopMotion();
        SetWindowPos(ui.window, NULL, 0, 0, px(Width), to, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        panel_round(ui.window, px(PanelRadius));
        moveToast();
        return;
    }
    startMotion(MotionCompact, CompactMs, restAlpha(), restAlpha(), r.top, r.top, from, to);
}

void bc_show(uint32_t visible) {
    ui.visible = visible != 0;
    if (!visible) {
        if (!IsWindowVisible(ui.window) || !animationsOn()) {
            finishHide();
            return;
        }
        RECT r;
        GetWindowRect(ui.window, &r);
        startMotion(MotionHide, HideMs, restAlpha(), 0, r.top, r.top, r.bottom - r.top, r.bottom - r.top);
        return;
    }
    stopMotion();
    HWND previous = GetForegroundWindow();
    rememberForeground(previous);
    if (previous != ui.window && previous != ui.dialog) ui.previous = previous;
    POINT point;
    GetCursorPos(&point);
    MONITORINFO monitor = {.cbSize = sizeof monitor};
    GetMonitorInfoW(MonitorFromPoint(point, MONITOR_DEFAULTTOPRIMARY), &monitor);
    RECT r = monitor.rcWork;
    int x = r.left + (r.right - r.left - px(Width)) / 2;
    int y = r.top + max(0, MulDiv(r.bottom - r.top, 38, 100) - px(Height) / 2);
    int rise = animationsOn() ? px(7) : 0;
    layered(ui.window, rise ? 0 : restAlpha());
    SetWindowPos(ui.window, HWND_TOPMOST, x, y + rise, px(Width), px(panelHeight()), SWP_SHOWWINDOW);
    panel_round(ui.window, px(PanelRadius));
    moveToast();
    if (rise) startMotion(MotionShow, ShowMs, 0, restAlpha(), y + rise, y, px(panelHeight()), px(panelHeight()));
    if (!SetForegroundWindow(ui.window) || GetForegroundWindow() != ui.window) {
        // Windows keeps programs that didn't get the last input in the background. An empty one counts, too.
        INPUT nothing = {.type = INPUT_MOUSE};
        SendInput(1, &nothing, sizeof nothing);
        SetForegroundWindow(ui.window);
    }
    panelFocus();
}

typedef struct {
    HMONITOR monitors[32];
    int count;
} Displays;

static BOOL CALLBACK collectDisplay(HMONITOR monitor, HDC dc, LPRECT area, LPARAM data) {
    (void)dc;
    (void)area;
    Displays *displays = (Displays *)data;
    if (displays->count == ARRAYSIZE(displays->monitors)) return FALSE;
    displays->monitors[displays->count++] = monitor;
    return TRUE;
}

static BOOL adjacentDisplay(HMONITOR current, int step, MONITORINFO *info) {
    Displays displays = {0};
    EnumDisplayMonitors(NULL, NULL, collectDisplay, (LPARAM)&displays);
    if (displays.count < 2) return FALSE;
    for (int i = 0; i < displays.count; ++i) {
        if (displays.monitors[i] == current) {
            int index = (i + step + displays.count) % displays.count;
            return GetMonitorInfoW(displays.monitors[index], info);
        }
    }
    return FALSE;
}

static BOOL shellWindow(HWND target) {
    if (target == GetShellWindow() || target == GetDesktopWindow()) return TRUE;
    wchar_t name[64] = {0};
    GetClassNameW(target, name, ARRAYSIZE(name));
    return !wcscmp(name, L"Shell_TrayWnd") || !wcscmp(name, L"Shell_SecondaryTrayWnd") ||
           !wcscmp(name, L"WorkerW") || !wcscmp(name, L"Progman");
}

static BOOL switchable(HWND window, Target *target) {
    DWORD pid = 0, thread = GetWindowThreadProcessId(window, &pid);
    if (!thread || pid == GetCurrentProcessId() || !IsWindowVisible(window) || !IsWindowEnabled(window) ||
        shellWindow(window) || (GetWindowLongPtrW(window, GWL_STYLE) & WS_CHILD)) return FALSE;
    LONG_PTR style = GetWindowLongPtrW(window, GWL_EXSTYLE);
    HWND owner = GetWindow(window, GW_OWNER);
    if ((style & (WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW)) ||
        (owner && !(style & WS_EX_APPWINDOW) && IsWindowEnabled(owner))) return FALSE;
    RECT bounds;
    if (!IsIconic(window) && (!GetWindowRect(window, &bounds) || IsRectEmpty(&bounds))) return FALSE;
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked) return FALSE;
    *target = (Target){window, owner, pid, thread};
    return TRUE;
}

static BOOL CALLBACK collectTarget(HWND window, LPARAM data) {
    unsigned *ranks = (unsigned *)data;
    Target target;
    if (!switchable(window, &target)) return TRUE;
    unsigned rank = 0;
    while (rank < ARRAYSIZE(ui.recent) && ui.recent[rank] && ui.recent[rank] != window) ++rank;
    unsigned i = ui.targetCount++;
    while (i && ranks[i - 1] > rank) {
        ui.targets[i] = ui.targets[i - 1];
        ranks[i] = ranks[i - 1];
        --i;
    }
    ui.targets[i] = target;
    ranks[i] = rank;
    return ui.targetCount < ARRAYSIZE(ui.targets);
}

static void cleanField(wchar_t *field) {
    for (; *field; ++field) {
        if (*field < 32 || (*field >= 127 && *field < 160) || *field == 0x2028 || *field == 0x2029 ||
            *field == 0xfeff) *field = L' ';
    }
}

uint32_t bc_targets(uint8_t *out, size_t cap) {
    ui.targetCount = 0;
    if (!out || !cap) return 0;
    rememberForeground(GetForegroundWindow());
    unsigned ranks[ARRAYSIZE(ui.targets)];
    EnumWindows(collectTarget, (LPARAM)ranks);
    unsigned count = ui.targetCount;
    ui.targetCount = 0;
    if (!count) return 0;
    enum { FieldSize = 32768 };
    wchar_t *title = malloc(2 * FieldSize * sizeof *title);
    if (!title) return 0;
    wchar_t *path = title + FieldSize;
    uint32_t used = 0;
    for (unsigned i = 0; i < count; ++i) {
        Target target = ui.targets[i];
        wchar_t app[MAX_PATH];
        if (!GetWindowTextW(target.window, title, FieldSize)) *title = 0;
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, target.pid);
        DWORD size = FieldSize;
        if (!process || !QueryFullProcessImageNameW(process, 0, path, &size)) *path = 0;
        if (process) CloseHandle(process);
        cleanField(title);
        cleanField(path);
        if (!title[wcsspn(title, L" ")]) *title = 0;
        const wchar_t *name = wcsrchr(path, L'\\');
        lstrcpynW(app, name ? name + 1 : path, ARRAYSIZE(app));
        wchar_t *suffix = wcsrchr(app, L'.');
        if (suffix && !_wcsicmp(suffix, L".exe")) *suffix = 0;
        if (!*title && !*app) continue;
        const wchar_t *fields[] = {*title ? title : app, *title && wcscmp(title, app) ? app : L"", path,
                                   IsIconic(target.window) ? L"Minimized" : L"Window"};
        int lengths[4], bytes = 0;
        for (int f = 0; f < 4; ++f) {
            lengths[f] = WideCharToMultiByte(CP_UTF8, 0, fields[f], -1, NULL, 0, NULL, NULL);
            if (!lengths[f]) {
                bytes = 0;
                break;
            }
            bytes += lengths[f];
        }
        if (!bytes) continue;
        if ((size_t)bytes > cap - used) break;
        for (int f = 0; f < 4; ++f) {
            utf8(fields[f], -1, out + used, lengths[f]);
            used += lengths[f];
            out[used - 1] = f == 3 ? '\n' : '\t';
        }
        ui.targets[ui.targetCount++] = target;
    }
    free(title);
    return used;
}

uint32_t bc_focus(uint32_t index) {
    if (index >= ui.targetCount) return 0;
    Target saved = ui.targets[index], now;
    if (!switchable(saved.window, &now) || now.pid != saved.pid || now.thread != saved.thread ||
        now.owner != saved.owner || IsHungAppWindow(saved.window)) return 0;
    if (IsIconic(saved.window)) ShowWindow(saved.window, SW_RESTORE);
    return !IsIconic(saved.window) && (GetForegroundWindow() == saved.window || SetForegroundWindow(saved.window));
}

static uint32_t moveWindow(uint32_t action);

uint32_t bc_window(uint32_t action) {
    // Other apps' windows are measured in real pixels.
    DPI_AWARENESS_CONTEXT before = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    uint32_t result = moveWindow(action);
    SetThreadDpiAwarenessContext(before);
    return result;
}

static uint32_t moveWindow(uint32_t action) {
    if (!action || action > 16) return 2;
    HWND target = ui.visible ? ui.previous : GetForegroundWindow();
    DWORD pid = 0;
    if (!target || !GetWindowThreadProcessId(target, &pid) || pid == GetCurrentProcessId() ||
        !IsWindowVisible(target) || IsIconic(target) || shellWindow(target)) return 0;
    if (IsHungAppWindow(target)) return 3;
    unsigned slot = 0;
    while (slot < ARRAYSIZE(ui.frames) && (ui.frames[slot].window != target || ui.frames[slot].pid != pid)) ++slot;
    if (action == 11) {
        if (slot == ARRAYSIZE(ui.frames)) return 2;
        RECT r = ui.frames[slot].frame;
        if (IsZoomed(target)) ShowWindow(target, SW_RESTORE);
        if (!SetWindowPos(target, NULL, r.left, r.top, r.right - r.left, r.bottom - r.top,
                          SWP_NOZORDER | SWP_NOACTIVATE)) return 3;
        if (ui.frames[slot].zoomed) ShowWindow(target, SW_MAXIMIZE);
        ui.frames[slot].window = NULL;
        return 1;
    }
    BOOL maximized = IsZoomed(target);
    HMONITOR monitor = MonitorFromWindow(target, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info = {.cbSize = sizeof info};
    if (!GetMonitorInfoW(monitor, &info)) return 3;
    RECT work = info.rcWork;
    BOOL transfer = action == 12 || action == 13;
    if (transfer && !adjacentDisplay(monitor, action == 12 ? 1 : -1, &info)) return 2;
    if (action == 9 && maximized) return 1;
    if (maximized) ShowWindow(target, SW_RESTORE);
    RECT frame, visible;
    if (!GetWindowRect(target, &frame)) return 3;
    if (action == 9) {
        if (!(GetWindowLongPtrW(target, GWL_STYLE) & WS_MAXIMIZEBOX)) return 2;
        ShowWindow(target, SW_MAXIMIZE);
        if (!IsZoomed(target)) return 3;
    } else {
        if (DwmGetWindowAttribute(target, DWMWA_EXTENDED_FRAME_BOUNDS, &visible, sizeof visible) != S_OK ||
            IsRectEmpty(&visible)) visible = frame;
        RECT r = info.rcWork;
        int width = r.right - r.left, height = r.bottom - r.top;
        int midX = r.left + width / 2, midY = r.top + height / 2;
        if (action <= 8) {
            if (action == 1 || action == 5 || action == 7) r.right = midX;
            if (action == 2 || action == 6 || action == 8) r.left = midX;
            if (action == 3 || action == 5 || action == 6) r.bottom = midY;
            if (action == 4 || action == 7 || action == 8) r.top = midY;
        } else if (action >= 14) {
            r.right = r.left + width * (int)(action - 13) / 3;
            r.left += width * (int)(action - 14) / 3;
        } else {
            int w = visible.right - visible.left, h = visible.bottom - visible.top;
            if (transfer) {
                w = min(w, width);
                h = min(h, height);
                r.left += max(0, min(width - w, visible.left - work.left));
                r.top += max(0, min(height - h, visible.top - work.top));
            } else {
                r.left += (width - w) / 2;
                r.top += max(0, (height - h) / 2);
            }
            r.right = r.left + w;
            r.bottom = r.top + h;
        }
        r.left += frame.left - visible.left;
        r.top += frame.top - visible.top;
        r.right += frame.right - visible.right;
        r.bottom += frame.bottom - visible.bottom;
        if (!SetWindowPos(target, NULL, r.left, r.top, r.right - r.left, r.bottom - r.top,
                          SWP_NOZORDER | SWP_NOACTIVATE)) {
            if (maximized) ShowWindow(target, SW_MAXIMIZE);
            return 3;
        }
        if (maximized && transfer) ShowWindow(target, SW_MAXIMIZE);
    }
    if (slot == ARRAYSIZE(ui.frames)) slot = ui.nextFrame++ % ARRAYSIZE(ui.frames);
    ui.frames[slot].window = target;
    ui.frames[slot].pid = pid;
    ui.frames[slot].frame = frame;
    ui.frames[slot].zoomed = maximized;
    return 1;
}

uint32_t bc_confirm(const uint8_t *title, size_t tl, const uint8_t *message, size_t ml,
                    const uint8_t *verb, size_t vl, uint32_t destructive) {
    wchar_t *heading = wide(title, tl), *body = wide(message, ml), *action = wide(verb, vl);
    TASKDIALOG_BUTTON button = {100, action};
    TASKDIALOGCONFIG config = {.cbSize = sizeof config, .hwndParent = ui.window,
        .dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW,
        .dwCommonButtons = TDCBF_CANCEL_BUTTON, .pszWindowTitle = L"Bloodcast",
        .pszMainInstruction = heading, .pszContent = body, .pButtons = &button, .cButtons = 1,
        .nDefaultButton = destructive ? IDCANCEL : 100};
    if (destructive) config.pszMainIcon = TD_WARNING_ICON;
    typedef HRESULT (WINAPI *TaskDialogFn)(const TASKDIALOGCONFIG *, int *, int *, BOOL *);
    TaskDialogFn show = (TaskDialogFn)GetProcAddress(GetModuleHandleW(L"comctl32.dll"), "TaskDialogIndirect");
    int choice = IDCANCEL;
    ui.confirming = TRUE;
    if (heading && body && action && (!show || FAILED(show(&config, &choice, NULL, NULL)))) {
        UINT style = MB_OKCANCEL | (destructive ? MB_ICONWARNING | MB_DEFBUTTON2 : 0);
        choice = MessageBoxW(ui.window, body, heading, style) == IDOK ? 100 : IDCANCEL;
    }
    if (ui.visible) panelFocus();
    ui.confirming = FALSE;
    free(heading);
    free(body);
    free(action);
    return choice == 100;
}

static void saveNote(void) {
    GETTEXTEX request = {.cb = (NoteLimit + 2) * sizeof(wchar_t), .codepage = 1200};
    Event *event = calloc(1, sizeof *event + request.cb);
    if (!event) return;
    SendMessageW(ui.note, EM_GETTEXTEX, (WPARAM)&request, (LPARAM)event->text);
    int n = 0;
    BOOL blank = TRUE;
    for (int i = 0; event->text[i]; ++i) {
        wchar_t ch = event->text[i];
        if (ch == L'\r') {
            if (event->text[i + 1] == L'\n') ++i;
            ch = L'\n';
        }
        if (!iswspace(ch)) blank = FALSE;
        event->text[n++] = ch;
    }
    event->text[n] = 0;
    int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, event->text, n, NULL, 0, NULL, NULL);
    if (blank || !bytes || bytes > NoteLimit) {
        SetWindowTextW(ui.hintLabel, blank ? L"Enter some text before saving." : L"Shorten the note to 1 MB or less.");
        SetFocus(ui.note);
        free(event);
        return;
    }
    event->code = 22;
    enqueue(event);
    DestroyWindow(ui.dialog);
}

static INT_PTR CALLBACK dialogProc(HWND dialog, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_CLOSE || (msg == WM_COMMAND && LOWORD(w) == IDCANCEL)) {
        if (ui.cancel == 21) {
            for (int id = 42; id <= 43; ++id) {
                HWND combo = GetDlgItem(dialog, id);
                if (!combo) continue;
                Event *event = calloc(1, sizeof *event + 257 * sizeof(wchar_t));
                if (!event) continue;
                event->code = id;
                GetWindowTextW(combo, event->text, 257);
                enqueue(event);
            }
        }
        emit(ui.cancel);
        DestroyWindow(dialog);
        return TRUE;
    }
    if (msg == WM_DESTROY) {
        if (ui.logo) DeleteObject(ui.logo);
        ui.logo = NULL;
        ui.dialog = ui.note = ui.hintLabel = NULL;
    }
    if (msg == WM_CTLCOLORDLG || msg == WM_CTLCOLORSTATIC || msg == WM_CTLCOLOREDIT || msg == WM_CTLCOLORBTN || msg == WM_CTLCOLORLISTBOX) {
        SetTextColor((HDC)w, ui.ink);
        SetBkColor((HDC)w, ui.bg);
        return (INT_PTR)ui.paper;
    }
    // Themed checkboxes keep dark text, so paint their labels ourselves in the dark theme.
    if (msg == WM_NOTIFY && ui.bg != RGB(255, 255, 255)) {
        NMHDR *note = (NMHDR *)l;
        UINT id = (UINT)note->idFrom;
        if (note->code == NM_CUSTOMDRAW && (id == 17 || id == 18 || id == 39 || id == 46)) {
            NMCUSTOMDRAW *draw = (NMCUSTOMDRAW *)l;
            if (draw->dwDrawStage != CDDS_PREPAINT) return CDRF_DODEFAULT;
            RECT r = draw->rc, mark = draw->rc;
            wchar_t text[80];
            GetWindowTextW(note->hwndFrom, text, ARRAYSIZE(text));
            FillRect(draw->hdc, &r, ui.paper);
            mark.right = mark.left + px(15);
            InflateRect(&mark, 0, -(int)((mark.bottom - mark.top - px(13)) / 2));
            HTHEME theme = OpenThemeData(note->hwndFrom, L"Button");
            BOOL on = IsDlgButtonChecked(dialog, id) == BST_CHECKED, hot = (draw->uItemState & CDIS_HOT) != 0;
            if (theme) DrawThemeBackground(theme, draw->hdc, 3, (on ? 5 : 1) + (hot ? 1 : 0), &mark, NULL);
            if (theme) CloseThemeData(theme);
            r.left += px(19);
            SetTextColor(draw->hdc, ui.ink);
            SetBkMode(draw->hdc, TRANSPARENT);
            HGDIOBJ old = SelectObject(draw->hdc, ui.body);
            DrawTextW(draw->hdc, text, -1, &r, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
            SelectObject(draw->hdc, old);
            return CDRF_SKIPDEFAULT;
        }
    }
    if (msg != WM_COMMAND) return FALSE;
    UINT id = LOWORD(w);
    if (ui.cancel == 23 && id == IDOK) {
        saveNote();
    } else if (ui.cancel == 25 && (id == IDOK || id == 24)) {
        BOOL light = SendDlgItemMessageW(dialog, 16, CB_GETCURSEL, 0, 0) == 1;
        BOOL history = IsDlgButtonChecked(dialog, 17) == BST_CHECKED;
        emit(39 | ((IsDlgButtonChecked(dialog, 39) == BST_CHECKED) << 8));
        emit(24 | (light << 8) | (history << 9) | ((id == 24) << 10));
        DestroyWindow(dialog);
    } else if (ui.cancel != 21 || !l) return FALSE;
    else if (id == 16 && HIWORD(w) == CBN_SELCHANGE) {
        emit(16 | ((SendMessageW((HWND)l, CB_GETCURSEL, 0, 0) == 1) << 8));
    } else if (id == 41 && HIWORD(w) == CBN_SELCHANGE) {
        int index = (int)SendMessageW((HWND)l, CB_GETCURSEL, 0, 0);
        if (index >= 0) emit(41 | ((index + 1) << 8));
    } else if ((id == 44 || id == 45) && HIWORD(w) == CBN_SELCHANGE) {
        int index = (int)SendMessageW((HWND)l, CB_GETCURSEL, 0, 0);
        if (index >= 0) emit(id | (index << 8));
    } else if (HIWORD(w) == BN_CLICKED) {
        if (id == 17 || id == 18 || id == 39 || id == 46) emit(id | ((IsDlgButtonChecked(dialog, id) == BST_CHECKED) << 8));
        if (id == 19 || id == 20) emit(id);
        if (id >= 61 && id <= 64) manageSelected(id);
    }
    return TRUE;
}

static HWND setting(int id, const wchar_t *text, DWORD style, int x, int y, int width, int height) {
    const wchar_t *type = !id ? L"STATIC" : id == 60 ? L"LISTBOX" : (id == 16 || (id >= 41 && id <= 45)) ? L"COMBOBOX" : L"BUTTON";
    HWND control = CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | (id ? WS_TABSTOP : 0) | style,
                                    px(x), px(y), px(width), px(height), ui.dialog, (HMENU)(INT_PTR)id,
                                    GetModuleHandleW(NULL), NULL);
    SendMessageW(control, WM_SETFONT, (WPARAM)ui.body, FALSE);
    if (id) darken(control, type[0] == L'C' ? L"DarkMode_CFD" : L"DarkMode_Explorer");
    return control;
}

static BOOL newDialog(const wchar_t *title, int cx, int cy, uint32_t cancel) {
    if (ui.dialog) {
        ShowWindow(ui.dialog, SW_RESTORE);
        SetForegroundWindow(ui.dialog);
        return FALSE;
    }
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME;
    _Alignas(DWORD) struct {
        DLGTEMPLATE dialog;
        WORD menu, windowClass, title;
    } layout = {.dialog = {.style = style}};
    ui.cancel = cancel;
    ui.dialog = CreateDialogIndirectParamW(GetModuleHandleW(NULL), &layout.dialog, NULL, dialogProc, 0);
    if (!ui.dialog) {
        emit(cancel);
        return FALSE;
    }
    RECT area = {0, 0, px(cx), px(cy)};
    AdjustWindowRectEx(&area, style, FALSE, WS_EX_DLGMODALFRAME);
    int width = area.right - area.left, height = area.bottom - area.top;
    MONITORINFO m = {.cbSize = sizeof m};
    GetMonitorInfoW(MonitorFromWindow(ui.window, MONITOR_DEFAULTTONEAREST), &m);
    SetWindowPos(ui.dialog, NULL, (m.rcWork.left + m.rcWork.right - width) / 2,
                 (m.rcWork.top + m.rcWork.bottom - height) / 2, width, height, SWP_NOZORDER);
    SetWindowTextW(ui.dialog, title);
    BOOL dark = ui.bg != RGB(255, 255, 255);
    DwmSetWindowAttribute(ui.dialog, DarkMode, &dark, sizeof dark);
    return TRUE;
}

static void present(HWND focus) {
    ShowWindow(ui.dialog, SW_SHOWNORMAL);
    SetForegroundWindow(ui.dialog);
    SetFocus(focus);
}

static void preferences(int y, uint32_t light, uint32_t history, uint32_t flags, BOOL hasGlass) {
    setting(0, L"Launcher appearance", SS_CENTERIMAGE, 22, y, 185, 24);
    HWND combo = setting(16, L"", CBS_DROPDOWNLIST, 214, y + 1, 164, 88);
    SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)L"Dark");
    SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)L"Light");
    SendMessageW(combo, CB_SETCURSEL, !!light, 0);
    if (hasGlass) {
        setting(18, L"Transparency", BS_AUTOCHECKBOX, 22, y + 36, 356, 22);
        y += 32;
    }
    setting(17, L"Clipboard history", BS_AUTOCHECKBOX, 22, y + 36, 356, 22);
    setting(0, L"Text, images and files. In memory by default.", 0, 42, y + 59, 336, 20);
    CheckDlgButton(ui.dialog, 17, history ? BST_CHECKED : BST_UNCHECKED);
    setting(39, L"Raycast extensions", BS_AUTOCHECKBOX, 22, y + 84, 356, 22);
    setting(0, L"Adds the Raycast Store. Needs Bun 1.5 or newer.", 0, 42, y + 107, 336, 20);
    CheckDlgButton(ui.dialog, 39, (flags & 256) ? BST_CHECKED : BST_UNCHECKED);
}

static void modelControl(int id, const wchar_t *title, int y, const uint8_t *menu, size_t len) {
    wchar_t *value = wide(menu, len);
    if (!value) return;
    setting(0, title, SS_CENTERIMAGE, 22, y, 150, 24);
    HWND combo = setting(id, L"", CBS_DROPDOWN | CBS_AUTOHSCROLL, 176, y + 1, 202, 180);
    SendMessageW(combo, CB_LIMITTEXT, 256, 0);
    SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)L"Automatic");
    wchar_t *line = value;
    for (;;) {
        wchar_t *end = wcschr(line, L'\n');
        if (end) *end = 0;
        if (line != value && *line) SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)line);
        if (!end) break;
        line = end + 1;
    }
    SetWindowTextW(combo, *value ? value : L"Automatic");
    free(value);
}

static void effortControl(int id, const wchar_t *title, int y, uint32_t index) {
    const wchar_t *names[] = {L"Automatic", L"Low", L"Medium", L"High", L"Extra High", L"Max"};
    setting(0, title, SS_CENTERIMAGE, 22, y, 150, 24);
    HWND combo = setting(id, L"", CBS_DROPDOWNLIST, 176, y + 1, 202, 180);
    for (size_t i = 0; i < ARRAYSIZE(names); ++i) SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)names[i]);
    SendMessageW(combo, CB_SETCURSEL, index, 0);
}

void bc_settings(uint32_t light, uint32_t glass, uint32_t history, uint32_t flags,
                 const uint8_t *codex, size_t clen, const uint8_t *claude, size_t alen) {
    int glassRow = (flags & 4) ? 32 : 0, offset = glassRow + 48;
    if (!newDialog(L"Bloodcast Settings", 400, 620 + offset, 21)) return;
    preferences(18, light, history, flags, glassRow != 0);
    if (glassRow) CheckDlgButton(ui.dialog, 18, glass ? BST_CHECKED : BST_UNCHECKED);
    setting(46, L"Compact mode", BS_AUTOCHECKBOX, 22, 109 + offset, 356, 22);
    CheckDlgButton(ui.dialog, 46, (flags >> 20) & 1 ? BST_CHECKED : BST_UNCHECKED);
    offset += 32;
    setting(0, L"Ask AI provider", SS_CENTERIMAGE, 22, 109 + offset, 185, 24);
    HWND provider = setting(41, L"", CBS_DROPDOWNLIST, 214, 110 + offset, 164, 170);
    const wchar_t *names[] = {L"Ollama", L"Codex CLI", L"Claude Code", L"OpenAI", L"Anthropic"};
    for (size_t i = 0; i < ARRAYSIZE(names); ++i) SendMessageW(provider, CB_ADDSTRING, 0, (LPARAM)names[i]);
    SendMessageW(provider, CB_SETCURSEL, ((flags >> 9) & 7) - 1, 0);
    modelControl(42, L"Codex CLI model", 145 + offset, codex, clen);
    effortControl(44, L"Codex CLI effort", 181 + offset, (flags >> 14) & 7);
    modelControl(43, L"Claude Code model", 217 + offset, claude, alen);
    effortControl(45, L"Claude Code effort", 253 + offset, (flags >> 17) & 7);
    offset += 180;
    setting(0, L"Keyboard shortcut", 0, 22, 113 + offset, 185, 22);
    setting(0, flags & 8 ? L"Ctrl + Alt + Space" : flags & 2 ? L"Alt + Space" : L"Not registered",
            SS_RIGHT, 214, 113 + offset, 164, 22);
    setting(19, L"Open extensions folder", BS_PUSHBUTTON, 22, 148 + offset, 175, 30);
    setting(20, L"Refresh commands", BS_PUSHBUTTON, 205, 148 + offset, 173, 30);
    setting(0, L"Installed extensions", 0, 22, 190 + offset, 356, 20);
    HWND list = setting(60, L"", LBS_NOTIFY | WS_VSCROLL | WS_BORDER, 22, 212 + offset, 356, 110);
    darken(list, L"DarkMode_Explorer");
    setting(61, L"Enable or Disable", BS_PUSHBUTTON, 22, 330 + offset, 175, 28);
    setting(62, L"Configure", BS_PUSHBUTTON, 205, 330 + offset, 173, 28);
    setting(63, L"Show Folder", BS_PUSHBUTTON, 22, 364 + offset, 175, 28);
    setting(64, L"Uninstall", BS_PUSHBUTTON, 205, 364 + offset, 173, 28);
    panel_extensions();
    present(GetDlgItem(ui.dialog, 16));
}

void bc_editor(const uint8_t *content, size_t len, uint32_t fresh) {
    const wchar_t *titles[] = {L"Edit Note", L"New Note", L"Edit Snippet", L"New Snippet", L"Edit Quicklink", L"New Quicklink"};
    if (fresh >= ARRAYSIZE(titles)) fresh = 0;
    if (!newDialog(titles[fresh], 540, 396, 23)) return;
    ui.editorKind = fresh;
    if (!ui.richEdit) ui.richEdit = LoadLibraryExW(L"msftedit.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    wchar_t *text = wide(content, len);
    ui.note = CreateWindowExW(WS_EX_CLIENTEDGE, MSFTEDIT_CLASS, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP |
        ES_MULTILINE | ES_WANTRETURN | ES_AUTOVSCROLL | WS_VSCROLL, px(16), px(16), px(508), px(318),
        ui.dialog, (HMENU)(INT_PTR)22, GetModuleHandleW(NULL), NULL);
    if (!ui.note || !text) {
        free(text);
        SendMessageW(ui.dialog, WM_CLOSE, 0, 0);
        return;
    }
    SendMessageW(ui.note, EM_SETTEXTMODE, TM_PLAINTEXT | TM_MULTILEVELUNDO, 0);
    SendMessageW(ui.note, EM_EXLIMITTEXT, 0, NoteLimit + 1);
    SendMessageW(ui.note, WM_SETFONT, (WPARAM)ui.body, FALSE);
    darken(ui.note, L"DarkMode_Explorer");
    RECT inset;
    GetClientRect(ui.note, &inset);
    InflateRect(&inset, -px(10), -px(10));
    SendMessageW(ui.note, EM_SETRECT, 0, (LPARAM)&inset);
    SetWindowSubclass(ui.note, editProc, 1, 0);
    BOOL blankTemplate = !len && fresh >= 2;
    SendMessageW(ui.note, EM_REPLACESEL, FALSE, (LPARAM)(blankTemplate ? L"Name: \r\nKeyword: \r\n" : text));
    free(text);
    SendMessageW(ui.note, EM_EMPTYUNDOBUFFER, 0, 0);
    const wchar_t *hint = fresh >= 4 ? L"Name, keyword, then the URL on line 3." :
                          fresh >= 2 ? L"Name, keyword, then the snippet text." : L"Ctrl + S to save";
    ui.hintLabel = setting(0, hint, SS_CENTERIMAGE, 16, 350, 300, 30);
    setting(IDCANCEL, L"Cancel", BS_PUSHBUTTON, 336, 350, 90, 30);
    setting(IDOK, L"Save", BS_DEFPUSHBUTTON, 434, 350, 90, 30);
    present(ui.note);
    if (blankTemplate) SendMessageW(ui.note, EM_SETSEL, 6, 6);
    else SendMessageW(ui.note, EM_SETSEL, -1, -1);
    SendMessageW(ui.note, EM_SCROLLCARET, 0, 0);
}

void bc_welcome(uint32_t flags, uint32_t light, uint32_t history, const uint8_t *logo, size_t logo_len) {
    if (!newDialog(L"Welcome to Bloodcast", 400, 334, 25)) return;
    wchar_t *path = wide(logo, logo_len);
    HBITMAP image = path ? loadImage(path, px(48)) : NULL;
    free(path);
    if (image) {
        HWND icon = setting(0, L"", SS_BITMAP, 22, 20, 48, 48);
        SendMessageW(icon, STM_SETIMAGE, IMAGE_BITMAP, (LPARAM)image);
        ui.logo = (HBITMAP)SendMessageW(icon, STM_GETIMAGE, IMAGE_BITMAP, 0);
        if (image != ui.logo) DeleteObject(image);
    }
    HWND headline = setting(0, L"Search apps and commands", 0, 84, 20, 294, 24);
    SendMessageW(headline, WM_SETFONT, (WPARAM)ui.search, FALSE);
    setting(0, flags & 8 ? L"Press Ctrl + Alt + Space to open Bloodcast." :
               flags & 2 ? L"Press Alt + Space to open Bloodcast." : L"Launch Bloodcast manually to search.",
               0, 84, 48, 294, 22);
    setting(0, L"Press Enter to open a result or Ctrl + K for actions.", 0, 22, 88, 356, 22);
    preferences(127, light, history, flags, FALSE);
    setting(24, L"Open Store", BS_PUSHBUTTON, 22, 282, 175, 30);
    HWND start = setting(IDOK, L"Start Searching", BS_DEFPUSHBUTTON, 205, 282, 173, 30);
    present(start);
}

static int button(HWND h, const wchar_t *text, int right, int y) {
    if (!text || !*text) {
        ShowWindow(h, SW_HIDE);
        return right;
    }
    SetWindowTextW(h, text);
    HDC dc = GetDC(h);
    int width = measure(dc, h == ui.filter ? ui.body : ui.fine, text) + px(24);
    width += max(px(18), measure(dc, ui.key, shortcut(h)) + px(10));
    if (needsControl(h)) width += measure(dc, ui.key, L"Ctrl") + px(13);
    width = min(px(230), width);
    ReleaseDC(h, dc);
    MoveWindow(h, right - width, px(y), width, px(24), FALSE);
    ShowWindow(h, SW_SHOWNA);
    return right - width - px(5);
}

void bc_begin(uint32_t light, uint32_t glass, uint32_t back, const uint8_t *query, size_t qlen,
              const uint8_t *placeholder, size_t plen, const uint8_t *filter, size_t flen) {
    ui.changing = TRUE;
    ui.mode = 0;
    ui.hasAvatars = FALSE;
    ui.split = FALSE;
    ui.hover = -1;
    ui.top = (int)SendMessageW(ui.list, LB_GETTOPINDEX, 0, 0);
    SendMessageW(ui.grid, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(ui.grid);
    SendMessageW(ui.list, WM_SETREDRAW, FALSE, 0);
    SendMessageW(ui.list, LB_RESETCONTENT, 0, 0);
    clearRows();
    if (!!light != (ui.bg == RGB(255,255,255))) theme(light);
    ui.requestedGlass = glass && ui.supportsGlass;
    wchar_t *value = wide(query, qlen), *cue = wide(placeholder, plen), *scope = wide(filter, flen);
    int n = GetWindowTextLengthW(ui.query);
    wchar_t *old = calloc(n + 1, sizeof *old);
    if (old) GetWindowTextW(ui.query, old, n + 1);
    if (value && (!old || wcscmp(value, old))) {
        SetWindowTextW(ui.query, value);
        SendMessageW(ui.query, EM_SETSEL, lstrlenW(value), lstrlenW(value));
    }
    free(ui.cue);
    ui.cue = NULL;
    if (cue && !SendMessageW(ui.query, EM_SETCUEBANNER, TRUE, (LPARAM)cue)) ui.cue = cue;
    else free(cue);
    ShowWindow(ui.back, back ? SW_SHOWNA : SW_HIDE);
    ShowWindow(ui.brand, !back && ui.mark ? SW_SHOWNA : SW_HIDE);
    int right = button(ui.filter, scope, px(Width - 10), 13);
    int left = px(back ? (ui.arrow ? 47 : 63) : (ui.mark ? 47 : 16));
    MoveWindow(ui.query, left, px(14), right - left - px(4), px(23), FALSE);
    MoveWindow(ui.page, left, px(12), right - left - px(4), px(26), FALSE);
    free(old);
    free(value);
    free(scope);
}

static void append(Row *row) {
    if (ui.mode == 3) {
        LVITEMW item = {.mask = LVIF_PARAM | LVIF_TEXT, .iItem = ListView_GetItemCount(ui.grid),
                        .pszText = row->title, .lParam = (LPARAM)row};
        if (SendMessageW(ui.grid, LVM_INSERTITEMW, 0, (LPARAM)&item) < 0) {
            freeRow(row);
            return;
        }
        row->next = ui.rows;
        ui.rows = row;
        return;
    }
    LRESULT slot = SendMessageW(ui.list, LB_ADDSTRING, 0, (LPARAM)row->title);
    if (slot < 0) {
        freeRow(row);
        return;
    }
    SendMessageW(ui.list, LB_SETITEMDATA, slot, (LPARAM)row);
    row->next = ui.rows;
    ui.rows = row;
    if (!row->icon) SendMessageW(ui.list, LB_SETITEMHEIGHT, slot, px(26));
}

void bc_card(uint32_t index, const uint8_t *left, size_t ll, const uint8_t *note, size_t nl, const uint8_t *right, size_t rl, const uint8_t *detail, size_t dl) {
    Row *row = ui.rows;
    if (!row || !row->icon || row->index != index || row->card[0]) return;
    wchar_t *card[] = {wide(left, ll), wide(note, nl), wide(right, rl), wide(detail, dl)};
    if (!card[0] || !card[1] || !card[2] || !card[3]) {
        for (int i = 0; i < 4; ++i) free(card[i]);
        return;
    }
    memcpy(row->card, card, sizeof card);
    SendMessageW(ui.list, LB_SETITEMHEIGHT, SendMessageW(ui.list, LB_GETCOUNT, 0, 0) - 1, px(CardHeight + CardGap));
}

void bc_row(uint32_t index, const uint8_t *group, size_t glen, const uint8_t *title, size_t tlen,
            const uint8_t *sub, size_t slen, const uint8_t *meta, size_t mlen,
            const uint8_t *icon, size_t ilen, uint32_t rgb) {
    if (glen && ui.mode != 3) {
        Row *header = calloc(1, sizeof *header);
        if (header) {
            header->title = wide(group, glen);
            if (header->title) append(header);
            else freeRow(header);
        }
    }
    Row *row = malloc(sizeof *row);
    if (!row) return;
    *row = (Row){.index = index, .rgb = rgb, .title = wide(title, tlen), .sub = wide(sub, slen), .meta = wide(meta, mlen), .icon = wide(icon, ilen)};
    if (row->title && row->sub && row->meta && row->icon) append(row);
    else freeRow(row);
}

void bc_accessory(uint32_t index, const uint8_t *avatar, size_t alen) {
    Row *row = ui.rows;
    if (ui.mode != 1 || !row || !row->icon || row->index != index) return;
    free(row->avatar);
    row->avatar = alen ? wide(avatar, alen) : NULL;
    if (row->avatar) ui.hasAvatars = TRUE;
}

static void setDetail(const uint8_t *detail, size_t len) {
    wchar_t *raw = wide(detail, len);
    if (!raw) return;
    wchar_t *text = calloc(2 * len + 1, sizeof *text);
    if (text) {
        size_t j = 0;
        for (size_t i = 0; raw[i]; ++i) {
            if (raw[i] == L'\n' && (!i || raw[i - 1] != L'\r')) text[j++] = L'\r';
            text[j++] = raw[i];
        }
        SetWindowTextW(ui.detail, text);
    }
    free(text);
    free(raw);
}

void bc_layout(uint32_t mode, const uint8_t *title, size_t tl, const uint8_t *preview, size_t pl,
               const uint8_t *meta, size_t ml) {
    clearThumbnail();
    ui.mode = mode;
    if (mode == 3) {
        ui.columns = ml == 1 && meta[0] >= '2' && meta[0] <= '8' ? meta[0] - '0' : 4;
        ui.cellWidth = (px(Width - 16) - GetSystemMetrics(SM_CXVSCROLL)) / ui.columns;
        ListView_SetBkColor(ui.grid, ui.bg);
        ListView_SetTextBkColor(ui.grid, ui.bg);
        ListView_SetTextColor(ui.grid, ui.ink);
        ListView_SetIconSpacing(ui.grid, ui.cellWidth, px(92));
    }
    ui.split = mode == 2 && (tl || pl || ml);
    if (mode != 2) return;
    wchar_t *heading = wide(title, tl), *metadata = wide(meta, ml);
    SetWindowTextW(ui.heading, heading);
    SetWindowTextW(ui.metadata, metadata);
    free(heading);
    free(metadata);
    setDetail(preview, pl);
}

static void layoutFooter(const uint8_t *status, size_t slen, const uint8_t *action, size_t alen) {
    wchar_t *label = wide(action, alen), *note = wide(status, slen);
    int y = Height - Footer + 5;
    int right = button(ui.actions, alen ? L"Actions" : L"", px(Width - 10), y);
    right = button(ui.primary, label, right, y);
    MoveWindow(ui.status, px(16), px(y), right - px(24), px(24), TRUE);
    SetWindowTextW(ui.status, note);
    if (ui.view == ViewDetail || ui.view == ViewForm) SetWindowTextW(ui.page, note);
    free(label);
    free(note);
}

void bc_end(uint32_t selected, const uint8_t *status, size_t slen, const uint8_t *action, size_t alen,
            const uint8_t *detail, size_t dlen, uint32_t loading) {
    BOOL enable = ui.requestedGlass;
    if (ui.glass != enable) ui.glass = backdrop(enable) && enable;
    BOOL typing = ui.view != ViewDetail && ui.view != ViewForm;
    ui.view = canvas_show(ui.mode, selected, loading || ui.compact);
    panel_frost(canvas_window());
    panel_frost(ui.list);
    panel_frost(ui.grid);
    panel_frost(ui.detail);
    BOOL drawn = ui.view != ViewNone, titled = ui.view == ViewDetail || ui.view == ViewForm;
    // The page shows its own text, and the plain version of it is only for other platforms.
    if (drawn) dlen = 0;
    ui.loading = loading != 0;
    ui.split = ui.split && ui.rows && !dlen;
    BOOL grid = ui.mode == 3 && !dlen && !ui.loading && !drawn;
    int rightEdge = ui.split ? Split : Width;
    MoveWindow(ui.list, px(8), px(Header + 4), px(rightEdge - 16), px(Height - Header - Footer - 8), FALSE);
    if (ui.split) {
        MoveWindow(ui.detail, px(Split + 18), px(Header + 52), px(Width - Split - 36),
                   px(Height - Header - Footer - 98), FALSE);
    } else if (dlen) {
        MoveWindow(ui.detail, px(18), px(Header + 8), px(Width - 36), px(Height - Header - Footer - 16), FALSE);
    }
    if (dlen) {
        setDetail(detail, dlen);
    } else {
        if (GetFocus() == ui.detail) SetFocus(ui.query);
        int count = (int)SendMessageW(ui.list, LB_GETCOUNT, 0, 0);
        if (ui.top > 0 && ui.top < count) SendMessageW(ui.list, LB_SETTOPINDEX, ui.top, 0);
        for (int i = 0; i < count; ++i) {
            Row *row = (Row *)SendMessageW(ui.list, LB_GETITEMDATA, i, 0);
            if (row && row->icon && row->index == selected) {
                SendMessageW(ui.list, LB_SETCURSEL, i, 0);
                if (i <= 1) SendMessageW(ui.list, LB_SETTOPINDEX, 0, 0);
                break;
            }
        }
    }
    SendMessageW(ui.list, WM_SETREDRAW, TRUE, 0);
    SendMessageW(ui.grid, WM_SETREDRAW, TRUE, 0);
    ShowWindow(ui.list, ui.compact || dlen || grid || ui.loading || drawn ? SW_HIDE : SW_SHOWNA);
    ShowWindow(ui.query, titled ? SW_HIDE : SW_SHOWNA);
    ShowWindow(ui.page, titled ? SW_SHOWNA : SW_HIDE);
    ShowWindow(ui.grid, grid ? SW_SHOWNA : SW_HIDE);
    if (grid) {
        ListView_Arrange(ui.grid, LVA_DEFAULT);
        int i = ListView_GetItemCount(ui.grid);
        for (Row *row = ui.rows; row && i; row = row->next) {
            --i;
            if (row->index != selected) continue;
            ListView_SetItemState(ui.grid, i, LVIS_SELECTED, LVIS_SELECTED);
            ListView_EnsureVisible(ui.grid, i, FALSE);
            break;
        }
    }
    ShowWindow(ui.detail, dlen || (ui.split && !ui.thumbnail) ? SW_SHOWNA : SW_HIDE);
    ShowWindow(ui.picture, ui.split && ui.thumbnail ? SW_SHOWNA : SW_HIDE);
    ShowWindow(ui.heading, ui.split ? SW_SHOWNA : SW_HIDE);
    ShowWindow(ui.metadata, ui.split ? SW_SHOWNA : SW_HIDE);
    layoutFooter(status, slen, action, alen);
    if (ui.visible && typing == titled) panelFocus();
    ui.changing = FALSE;
    RedrawWindow(ui.window, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_FRAME);
}

void bc_select(uint32_t selected, const uint8_t *status, size_t slen, const uint8_t *action, size_t alen) {
    if (ui.view != ViewNone) {
        canvas_select(selected);
        ui.changing = TRUE;
        layoutFooter(status, slen, action, alen);
        ui.changing = FALSE;
        return;
    }
    ui.changing = TRUE;
    ui.top = (int)SendMessageW(ui.list, LB_GETTOPINDEX, 0, 0);
    bc_end(selected, status, slen, action, alen, NULL, 0, 0);
}

void bc_action(uint32_t index, const uint8_t *label, size_t len, uint32_t filter) {
    wchar_t *text = wide(label, len);
    if (text) menu_add(index, text, filter != 0);
    free(text);
}

void bc_menu(uint32_t filter) {
    wchar_t current[256];
    GetWindowTextW(ui.filter, current, ARRAYSIZE(current));
    menu_show(filter ? ui.filter : ui.actions, filter != 0, current);
}

static BOOL keyDown(MSG *msg) {
    BOOL ctrl = GetKeyState(VK_CONTROL) < 0;
    if (canvas_shortcut(msg)) return TRUE;
    if (msg->message == WM_SYSKEYDOWN) return FALSE;
    if (form_visible() && form_key(msg)) return TRUE;
    if (form_visible() && !(ctrl && (msg->wParam == 'K' || msg->wParam == 'W' || msg->wParam == 'Q' || msg->wParam == VK_OEM_COMMA))) return FALSE;
    // AltGr types characters, and reads as Ctrl with Alt.
    if (ctrl && GetKeyState(VK_MENU) < 0) return FALSE;
    if (!ctrl && canvas_scroll(msg->wParam)) return TRUE;
    if (ctrl && msg->wParam == 'K') emit(6);
    else if (ctrl && msg->wParam == 'N') emit(26);
    else if (ctrl && msg->wParam == VK_OEM_PERIOD) emit(27);
    else if (ctrl && msg->wParam == 'P') emit(33);
    else if (ctrl && msg->wParam == 'F') emit(28);
    else if (ctrl && msg->wParam == VK_RETURN) emit(29);
    else if (ctrl && msg->wParam == VK_BACK) emit(30);
    else if (ctrl && msg->wParam == 'W') emit(31);
    else if (ctrl && msg->wParam == 'Q') emit(11);
    else if (ctrl && msg->wParam == VK_OEM_COMMA) emit(8);
    else if (ctrl && msg->wParam == 'A') SendMessageW(msg->hwnd, EM_SETSEL, 0, -1);
    else if (msg->wParam == VK_ESCAPE) emit(5);
    else if (msg->wParam == VK_TAB) emit(7);
    else if (msg->wParam == VK_RETURN) emit(4);
    else if (msg->hwnd == ui.detail) return FALSE;
    else if (ui.mode >= 3 && msg->wParam == VK_LEFT) emit(35);
    else if (ui.mode >= 3 && msg->wParam == VK_RIGHT) emit(36);
    else if (msg->wParam == VK_DOWN) emit(2);
    else if (msg->wParam == VK_UP) emit(3);
    else return FALSE;
    return TRUE;
}

uint32_t bc_poll(uint32_t wait_ms, uint8_t *text, size_t capacity) {
    ULONGLONG deadline = GetTickCount64() + wait_ms;
    while (!ui.first) {
        MSG msg;
        if (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) return 11;
            if (ui.dialog && (msg.hwnd == ui.dialog || IsChild(ui.dialog, msg.hwnd))) {
                if (ui.note && msg.message == WM_KEYDOWN) {
                    if (msg.wParam == 'S' && GetKeyState(VK_CONTROL) < 0) {
                        saveNote();
                        continue;
                    }
                    if (msg.wParam == VK_ESCAPE) {
                        SendMessageW(ui.dialog, WM_CLOSE, 0, 0);
                        continue;
                    }
                }
                if (IsDialogMessageW(ui.dialog, &msg)) continue;
            } else if ((msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN) && (msg.hwnd == ui.window || IsChild(ui.window, msg.hwnd))
                       && keyDown(&msg)) continue;
            else if (msg.message == WM_MOUSEWHEEL && canvas_wheel(&msg)) continue;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        } else {
            ULONGLONG now = GetTickCount64();
            if (ui.first || now >= deadline) break;
            MsgWaitForMultipleObjectsEx(0, NULL, (DWORD)(deadline - now), QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        }
    }
    Event *event = ui.first;
    if (!event) return 0;
    ui.first = event->next;
    if (!ui.first) ui.last = NULL;
    uint32_t result = event->code;
    if (result == 1 || result == 22 || result == 42 || result == 43 || result == 47 || result == 49 || result == 50 || result == 51) result |= utf8(event->text, lstrlenW(event->text), text, capacity) << 8;
    free(event);
    return result;
}

uint32_t bc_copy(const uint8_t *text, size_t len) {
    wchar_t *value = wide(text, len);
    if (!value) return 0;
    size_t bytes = (wcslen(value) + 1) * sizeof(wchar_t);
    HGLOBAL data = GlobalAlloc(GMEM_MOVEABLE, bytes);
    void *dest = data ? GlobalLock(data) : NULL;
    if (dest) {
        memcpy(dest, value, bytes);
        GlobalUnlock(data);
    }
    free(value);
    if (dest && panel_clipboard()) {
        BOOL ok = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, data);
        CloseClipboard();
        if (ok) return 1;
    }
    if (data) GlobalFree(data);
    return 0;
}

uint32_t bc_copy_rich(uint32_t kind, const uint8_t *data, size_t len);

uint32_t bc_paste(uint32_t kind, const uint8_t *data, size_t len) {
    HWND target = ui.visible ? ui.previous : GetForegroundWindow();
    if (!IsWindow(target) || target == ui.window || !(kind ? bc_copy_rich(kind, data, len) : bc_copy(data, len))) return 0;
    ShowWindow(ui.window, SW_HIDE);
    SetForegroundWindow(target);
    if (GetForegroundWindow() == target) {
        INPUT keys[4] = {
            {.type = INPUT_KEYBOARD, .ki = {.wVk = VK_CONTROL}},
            {.type = INPUT_KEYBOARD, .ki = {.wVk = 'V'}},
            {.type = INPUT_KEYBOARD, .ki = {.wVk = 'V', .dwFlags = KEYEVENTF_KEYUP}},
            {.type = INPUT_KEYBOARD, .ki = {.wVk = VK_CONTROL, .dwFlags = KEYEVENTF_KEYUP}},
        };
        if (SendInput(4, keys, sizeof(INPUT)) == 4) return 1;
    }
    bc_show(1);
    return 0;
}

static BOOL privateClipboard(void) {
    if (IsClipboardFormatAvailable(RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing")) ||
        IsClipboardFormatAvailable(RegisterClipboardFormatW(L"Clipboard Viewer Ignore"))) return TRUE;
    UINT history = RegisterClipboardFormatW(L"CanIncludeInClipboardHistory");
    if (!IsClipboardFormatAvailable(history)) return FALSE;
    HGLOBAL data = GetClipboardData(history);
    DWORD *value = data && GlobalSize(data) >= sizeof(DWORD) ? GlobalLock(data) : NULL;
    BOOL skip = !value || *value != 1;
    if (value) GlobalUnlock(data);
    return skip;
}

static uint32_t readFiles(uint8_t *out, size_t cap) {
    HDROP drop = GetClipboardData(CF_HDROP);
    if (!drop || GlobalSize(drop) > 2 * RichLimit + sizeof(DROPFILES) + 4) return 2;
    UINT count = DragQueryFileW(drop, UINT_MAX, NULL, 0);
    if (!count || count > 4096) return 2;
    wchar_t *file = malloc(32768 * sizeof *file);
    if (!file) return 2;
    uint32_t total = 0;
    for (UINT i = 0; i < count; ++i) {
        UINT n = DragQueryFileW(drop, i, file, 32768);
        if (!n || n >= 32767 || wcspbrk(file, L"\r\n") || total >= cap) {
            total = 0;
            break;
        }
        if (i) out[total++] = '\n';
        uint32_t bytes = utf8(file, n, out + total, cap - total);
        if (!bytes) {
            total = 0;
            break;
        }
        total += bytes;
    }
    free(file);
    return total ? (total << 8) | 4 : 2;
}

static uint32_t readPng(UINT format, uint8_t *out, size_t cap) {
    HGLOBAL data = GetClipboardData(format);
    if (!data) return 2;
    size_t len = min(cap, GlobalSize(data));
    const uint8_t *src = GlobalLock(data);
    if (!src) return 2;
    uint32_t result = 2;
    for (size_t at = 8; at + 12 <= len;) {
        uint32_t size = pngUint(src + at);
        if (size > len - at - 12) break;
        at += size + 12;
        if (!size && !memcmp(src + at - 8, "IEND", 4)) {
            UINT w, h;
            IWICBitmapFrameDecode *frame = pngFrame(src, at, &w, &h);
            if (frame) {
                IWICBitmapFrameDecode_Release(frame);
                memcpy(out, src, at);
                result = ((uint32_t)at << 8) | 3;
            }
            break;
        }
    }
    GlobalUnlock(data);
    return result;
}

static uint32_t encodeBitmap(HBITMAP image, uint8_t *out, size_t cap) {
    BITMAP info;
    if (!ui.wic || !GetObjectW(image, sizeof info, &info) || !validSize(info.bmWidth, info.bmHeight)) return 2;
    IWICBitmap *bitmap = NULL;
    IWICStream *stream = NULL;
    IWICBitmapEncoder *encoder = NULL;
    IWICBitmapFrameEncode *frame = NULL;
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    ULARGE_INTEGER end = {0};
    if (SUCCEEDED(IWICImagingFactory_CreateBitmapFromHBITMAP(ui.wic, image, NULL, WICBitmapIgnoreAlpha, &bitmap)) &&
        SUCCEEDED(IWICImagingFactory_CreateStream(ui.wic, &stream)) &&
        SUCCEEDED(IWICStream_InitializeFromMemory(stream, out, (DWORD)cap)) &&
        SUCCEEDED(IWICImagingFactory_CreateEncoder(ui.wic, &GUID_ContainerFormatPng, NULL, &encoder)) &&
        SUCCEEDED(IWICBitmapEncoder_Initialize(encoder, (IStream *)stream, WICBitmapEncoderNoCache)) &&
        SUCCEEDED(IWICBitmapEncoder_CreateNewFrame(encoder, &frame, NULL)) &&
        SUCCEEDED(IWICBitmapFrameEncode_Initialize(frame, NULL)) &&
        SUCCEEDED(IWICBitmapFrameEncode_SetSize(frame, info.bmWidth, info.bmHeight)) &&
        SUCCEEDED(IWICBitmapFrameEncode_SetPixelFormat(frame, &format)) &&
        SUCCEEDED(IWICBitmapFrameEncode_WriteSource(frame, (IWICBitmapSource *)bitmap, NULL)) &&
        SUCCEEDED(IWICBitmapFrameEncode_Commit(frame)) && SUCCEEDED(IWICBitmapEncoder_Commit(encoder)))
        IWICStream_Seek(stream, (LARGE_INTEGER){0}, STREAM_SEEK_CUR, &end);
    if (frame) IWICBitmapFrameEncode_Release(frame);
    if (encoder) IWICBitmapEncoder_Release(encoder);
    if (stream) IWICStream_Release(stream);
    if (bitmap) IWICBitmap_Release(bitmap);
    return end.QuadPart && end.QuadPart <= cap ? (end.LowPart << 8) | 3 : 2;
}

uint32_t bc_copied(void) {
    DWORD sequence = GetClipboardSequenceNumber();
    return !sequence || sequence != ui.sequence;
}

void bc_tidy(void) {
    if (ui.visible) return;
    canvas_tidy();
    for (unsigned i = 0; i < ARRAYSIZE(ui.icons); ++i) releaseIcon(&ui.icons[i]);
}

uint32_t bc_rich(uint8_t *out, size_t cap) {
    DWORD sequence = GetClipboardSequenceNumber();
    if (sequence && sequence == ui.sequence) return 1;
    if (!out || !cap || !panel_clipboard()) return 2;
    cap = min(cap, RichLimit);
    uint32_t result = 2;
    if (!privateClipboard()) {
        if (IsClipboardFormatAvailable(CF_HDROP)) result = readFiles(out, cap);
        else if (IsClipboardFormatAvailable(ui.png)) result = readPng(ui.png, out, cap);
        else if (IsClipboardFormatAvailable(ui.mimePng)) result = readPng(ui.mimePng, out, cap);
        else if (IsClipboardFormatAvailable(CF_BITMAP)) result = encodeBitmap(GetClipboardData(CF_BITMAP), out, cap);
        else if (IsClipboardFormatAvailable(CF_UNICODETEXT)) result = 0;
    }
    ui.sequence = GetClipboardSequenceNumber();
    CloseClipboard();
    return result;
}

static HGLOBAL fileDrop(const uint8_t *data, size_t len) {
    if (memchr(data, 0, len) || memchr(data, '\r', len) || *data == '\n' || data[len - 1] == '\n') return NULL;
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (LPCCH)data, (int)len, NULL, 0);
    if (!n) return NULL;
    HGLOBAL handle = GlobalAlloc(GHND, sizeof(DROPFILES) + (n + 2) * sizeof(wchar_t));
    DROPFILES *drop = handle ? GlobalLock(handle) : NULL;
    if (!drop) {
        GlobalFree(handle);
        return NULL;
    }
    drop->pFiles = sizeof *drop;
    drop->fWide = TRUE;
    wchar_t *paths = (wchar_t *)(drop + 1);
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (LPCCH)data, (int)len, paths, n);
    BOOL valid = TRUE;
    unsigned count = 1;
    for (int i = 0; i < n; ++i) {
        if (paths[i] != L'\n') continue;
        if (paths[i + 1] == L'\n' || ++count > 4096) valid = FALSE;
        paths[i] = 0;
    }
    GlobalUnlock(handle);
    if (!valid) {
        GlobalFree(handle);
        return NULL;
    }
    return handle;
}

static HGLOBAL pngDib(const uint8_t *data, size_t len) {
    UINT width, height;
    IWICBitmapFrameDecode *frame = pngFrame(data, len, &width, &height);
    if (!frame) return NULL;
    IWICBitmapSource *source = NULL;
    UINT bytes = width * height * 4;
    HGLOBAL handle = GlobalAlloc(GHND, sizeof(BITMAPV5HEADER) + bytes);
    BITMAPV5HEADER *dib = handle ? GlobalLock(handle) : NULL;
    BOOL ok = FALSE;
    if (dib) {
        *dib = (BITMAPV5HEADER){.bV5Size = sizeof *dib, .bV5Width = width, .bV5Height = -(LONG)height,
            .bV5Planes = 1, .bV5BitCount = 32, .bV5Compression = BI_BITFIELDS, .bV5SizeImage = bytes,
            .bV5RedMask = 0xff0000, .bV5GreenMask = 0xff00, .bV5BlueMask = 0xff, .bV5AlphaMask = 0xff000000,
            .bV5CSType = LCS_sRGB, .bV5Intent = LCS_GM_IMAGES};
        ok = SUCCEEDED(WICConvertBitmapSource(&GUID_WICPixelFormat32bppBGRA, (IWICBitmapSource *)frame, &source)) &&
             SUCCEEDED(IWICBitmapSource_CopyPixels(source, NULL, width * 4, bytes, (BYTE *)(dib + 1)));
        GlobalUnlock(handle);
    }
    if (source) IWICBitmapSource_Release(source);
    IWICBitmapFrameDecode_Release(frame);
    if (ok) return handle;
    GlobalFree(handle);
    return NULL;
}

uint32_t bc_copy_rich(uint32_t kind, const uint8_t *data, size_t len) {
    if (!data || !len || len > RichLimit || (kind != 3 && kind != 4)) return 0;
    HGLOBAL handle = kind == 4 ? fileDrop(data, len) : pngDib(data, len);
    if (!handle) return 0;
    BOOL ok = FALSE;
    if (panel_clipboard()) {
        if (EmptyClipboard()) {
            if (kind == 3) {
                HGLOBAL png = GlobalAlloc(GMEM_MOVEABLE, len);
                void *buffer = png ? GlobalLock(png) : NULL;
                if (buffer) {
                    memcpy(buffer, data, len);
                    GlobalUnlock(png);
                    ok = SetClipboardData(ui.png, png) != NULL;
                }
                if (!ok) GlobalFree(png);
            }
            if (SetClipboardData(kind == 4 ? CF_HDROP : CF_DIBV5, handle)) {
                handle = NULL;
                ok = TRUE;
            }
        }
        CloseClipboard();
    }
    if (handle) GlobalFree(handle);
    return ok;
}

uint32_t bc_update(void) { return 0; }

uint32_t bc_lock(void) { return LockWorkStation() != 0; }

uint32_t bc_quit(const uint8_t *path, size_t len) {
    (void)path;
    (void)len;
    return 0;
}

void bc_snippets(uint32_t on, const uint8_t *data, size_t len) {
    (void)on;
    (void)data;
    (void)len;
}

uint32_t bc_expand(const uint8_t *data, size_t len) {
    (void)data;
    (void)len;
    return 0;
}

uint32_t bc_related(const uint8_t *word, size_t len, uint8_t *data, size_t cap) {
    (void)word; (void)len; (void)data; (void)cap;
    return 0;
}

uint32_t bc_clipboard(uint8_t *text, size_t capacity) {
    if (!panel_clipboard()) return 0;
    if (privateClipboard()) {
        CloseClipboard();
        return 0;
    }
    HANDLE data = GetClipboardData(CF_UNICODETEXT);
    const wchar_t *src = data ? GlobalLock(data) : NULL;
    uint32_t len = 0;
    if (src) {
        size_t n = min(GlobalSize(data) / sizeof *src, min(capacity, INT_MAX) + 1);
        const wchar_t *end = wmemchr(src, 0, n);
        if (end && end - src <= INT_MAX) len = utf8(src, (int)(end - src), text, capacity);
        GlobalUnlock(data);
    }
    CloseClipboard();
    return len;
}
