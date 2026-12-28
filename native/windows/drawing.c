#include "panel.h"

static void drawBitmap(HDC dc, HBITMAP image, int x, int y, int size) {
    HDC src = CreateCompatibleDC(dc);
    HGDIOBJ old = SelectObject(src, image);
    AlphaBlend(dc, x, y, size, size, src, 0, 0, size, size, (BLENDFUNCTION){AC_SRC_OVER, 0, 255, AC_SRC_ALPHA});
    SelectObject(src, old);
    DeleteDC(src);
}

void rounded(HDC dc, RECT r, COLORREF color, int radius) {
    SelectObject(dc, GetStockObject(NULL_PEN));
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SetDCBrushColor(dc, color);
    RoundRect(dc, r.left, r.top, r.right + 1, r.bottom + 1, px(radius * 2), px(radius * 2));
}

void strokeRound(HDC dc, RECT r, COLORREF color, int radius) {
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

void drawIcon(HDC dc, const Row *row, int x, int y, int tile) {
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

int measure(HDC dc, HFONT font, const wchar_t *text) {
    SIZE size = {0};
    SelectObject(dc, font);
    GetTextExtentPoint32W(dc, text, lstrlenW(text), &size);
    return size.cx;
}

void label(HDC dc, RECT r, HFONT font, COLORREF color, const wchar_t *text, UINT align) {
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

void drawItem(const DRAWITEMSTRUCT *item) {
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

int button(HWND h, const wchar_t *text, int right, int y) {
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
