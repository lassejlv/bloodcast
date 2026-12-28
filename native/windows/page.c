#include "panel.h"

static void freeRow(Row *row) {
    free(row->title);
    free(row->sub);
    free(row->meta);
    free(row->icon);
    free(row->avatar);
    for (int i = 0; i < 4; ++i) free(row->card[i]);
    free(row);
}

void clearRows(void) {
    while (ui.rows) {
        Row *next = ui.rows->next;
        freeRow(ui.rows);
        ui.rows = next;
    }
}

LRESULT CALLBACK editProc(HWND edit, UINT msg, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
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

LRESULT CALLBACK listProc(HWND list, UINT msg, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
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

LRESULT gridNotify(NMHDR *notify) {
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

void drawSkeleton(HDC dc) {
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

void bc_masked(uint32_t on) {
    WPARAM mark = on ? 0x25CF : 0;
    if ((WPARAM)SendMessageW(ui.query, EM_GETPASSWORDCHAR, 0, 0) == mark) return;
    SendMessageW(ui.query, EM_SETPASSWORDCHAR, mark, 0);
    InvalidateRect(ui.query, NULL, TRUE);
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
