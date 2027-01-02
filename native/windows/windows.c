#include "panel.h"

static const wchar_t panelClass[] = L"CuebarLauncher", toastClass[] = L"CuebarToast";
struct Panel ui;

int px(int value) {
    return MulDiv(value, ui.dpi, 96);
}

wchar_t *wide(const uint8_t *s, size_t len) {
    if (len > INT_MAX) return NULL;
    wchar_t *w = calloc(len + 1, sizeof *w);
    if (w && len) MultiByteToWideChar(CP_UTF8, 0, (LPCCH)s, (int)len, w, (int)len);
    return w;
}

uint32_t utf8(const wchar_t *s, int len, uint8_t *dest, size_t capacity) {
    if (!len || !capacity || !dest) return 0;
    return WideCharToMultiByte(CP_UTF8, 0, s, len, (char *)dest, (int)min(capacity, INT_MAX), NULL, NULL);
}

void enqueue(Event *event) {
    if (ui.last) ui.last->next = event;
    else ui.first = event;
    ui.last = event;
}

void emit(uint32_t code) {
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

uint32_t bc_bind(uint32_t slot, uint32_t mods, uint32_t key) {
    if (!ui.window || !slot || slot > MaxBindings) return 0;
    unsigned i = slot - 1;
    UINT old = ui.bindings[i].id;
    if (!key) {
        if (old && !UnregisterHotKey(ui.window, old)) return 0;
        ui.bindings[i].id = 0;
        return 1;
    }
    // VK_SPACE is ' ', like letters and digits are their own virtual keys
    if (!mods || mods > 15 || !((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9') || key == VK_SPACE)) return 0;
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

wchar_t *panel_asset(const wchar_t *file) {
    enum { Limit = 1024 };
    wchar_t *path = calloc(Limit, sizeof *path);
    if (!path) return NULL;
    DWORD len = GetEnvironmentVariableW(L"CUEBAR_ASSETS", path, Limit);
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

void panelFocus(void) {
    if (ui.view == ViewForm) form_focus();
    else SetFocus(ui.view == ViewDetail ? canvas_window() : ui.query);
}

static void homeMenu(void) {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, 26, L"New Note\tCtrl+N");
    AppendMenuW(menu, MF_STRING, 8, L"Settings…\tCtrl+,");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, 11, L"Quit Cuebar\tCtrl+Q");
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

void theme(BOOL light) {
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
    free(ui.toastChoices[0]);
    free(ui.toastChoices[1]);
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
    ui.window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED, panelClass, L"Cuebar",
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
    ui.mark = asset(L"cuebar-small.png", 20);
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
    ui.brand = child(L"BUTTON", L"Cuebar", BS_OWNERDRAW, ui.fine);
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

void bc_tidy(void) {
    if (ui.visible) return;
    canvas_tidy();
    for (unsigned i = 0; i < ARRAYSIZE(ui.icons); ++i) releaseIcon(&ui.icons[i]);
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
