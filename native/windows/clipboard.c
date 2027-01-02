#include "panel.h"

// Another program can hold the clipboard for a moment.
BOOL panel_clipboard(void) {
    for (int i = 0; i < 20; ++i) {
        if (OpenClipboard(ui.window)) return TRUE;
        Sleep(10);
    }
    return FALSE;
}

void panel_clipboard_seen(void) { ui.sequence = GetClipboardSequenceNumber(); }

static BOOL mark(const wchar_t *format) {
    HGLOBAL data = GlobalAlloc(GHND, sizeof(DWORD));
    if (data && SetClipboardData(RegisterClipboardFormatW(format), data)) return TRUE;
    if (data) GlobalFree(data);
    return FALSE;
}

// Keeps what's being copied out of Windows' clipboard history, other devices and clipboard managers.
// The clipboard has to be open. A zero in the last two means no.
static BOOL markConcealed(void) {
    return mark(L"ExcludeClipboardContentFromMonitorProcessing") && mark(L"CanIncludeInClipboardHistory") &&
           mark(L"CanUploadToCloudClipboard");
}

static uint32_t copyText(const uint8_t *text, size_t len, BOOL concealed) {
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
        // Marked first, so there's no moment when it's readable without the marks.
        BOOL ok = EmptyClipboard() && (!concealed || markConcealed()) && SetClipboardData(CF_UNICODETEXT, data);
        CloseClipboard();
        if (ok) return 1;
    }
    if (data) GlobalFree(data);
    return 0;
}

uint32_t bc_copy(const uint8_t *text, size_t len) { return copyText(text, len, FALSE); }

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

static uint32_t copyRich(uint32_t kind, const uint8_t *data, size_t len, BOOL concealed) {
    if (!data || !len || len > RichLimit || (kind != 3 && kind != 4)) return 0;
    HGLOBAL handle = kind == 4 ? fileDrop(data, len) : pngDib(data, len);
    if (!handle) return 0;
    BOOL ok = FALSE;
    if (panel_clipboard()) {
        if (EmptyClipboard() && (!concealed || markConcealed())) {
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

uint32_t bc_copy_rich(uint32_t kind, const uint8_t *data, size_t len) { return copyRich(kind, data, len, FALSE); }

uint32_t bc_copy_concealed(uint32_t kind, const uint8_t *data, size_t len) {
    return kind ? copyRich(kind, data, len, TRUE) : copyText(data, len, TRUE);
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
