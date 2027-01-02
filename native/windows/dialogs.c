#include "panel.h"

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

uint32_t bc_confirm(const uint8_t *title, size_t tl, const uint8_t *message, size_t ml,
                    const uint8_t *verb, size_t vl, const uint8_t *no, size_t nl,
                    const uint8_t *picture, size_t pl, uint32_t flags) {
    BOOL destructive = flags & 1, quiet = FALSE;
    wchar_t *heading = wide(title, tl), *body = wide(message, ml), *action = wide(verb, vl), *cancel = wide(no, nl);
    HICON icon = pl ? picture_icon(picture, pl, px(32)) : NULL;
    // A button that says what the system's Cancel does takes its place.
    TASKDIALOG_BUTTON buttons[] = {{100, action}, {IDCANCEL, cancel}};
    TASKDIALOGCONFIG config = {.cbSize = sizeof config, .hwndParent = ui.window,
        .dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW | (icon ? TDF_USE_HICON_MAIN : 0),
        .pszWindowTitle = L"Cuebar", .pszMainInstruction = heading, .pszContent = body,
        .pButtons = buttons, .cButtons = ARRAYSIZE(buttons), .nDefaultButton = destructive ? IDCANCEL : 100,
        .pszVerificationText = flags & 2 ? L"Don’t ask again" : NULL};
    if (icon) config.hMainIcon = icon;
    else if (destructive) config.pszMainIcon = TD_WARNING_ICON;
    typedef HRESULT (WINAPI *TaskDialogFn)(const TASKDIALOGCONFIG *, int *, int *, BOOL *);
    TaskDialogFn show = (TaskDialogFn)GetProcAddress(GetModuleHandleW(L"comctl32.dll"), "TaskDialogIndirect");
    int choice = IDCANCEL;
    ui.confirming = TRUE;
    if (heading && body && action && cancel && (!show || FAILED(show(&config, &choice, NULL, &quiet)))) {
        UINT style = MB_OKCANCEL | (destructive ? MB_ICONWARNING | MB_DEFBUTTON2 : 0);
        choice = MessageBoxW(ui.window, body, heading, style) == IDOK ? 100 : IDCANCEL;
    }
    if (ui.visible) panelFocus();
    ui.confirming = FALSE;
    free(heading);
    free(body);
    free(action);
    free(cancel);
    if (icon) DestroyIcon(icon);
    return (choice == 100) | (quiet ? 2 : 0);
}

void saveNote(void) {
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
    if (!newDialog(L"Cuebar Settings", 400, 620 + offset, 21)) return;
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
    const wchar_t *titles[] = {L"Edit Note", L"New Note", L"Edit Snippet", L"New Snippet", L"Edit Quicklink", L"New Quicklink", L"Edit AI Command", L"New AI Command"};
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
    const wchar_t *hint = fresh >= 6 ? L"Name, keyword, then the prompt. {selection} is the selected text." :
                          fresh >= 4 ? L"Name, keyword, then the URL on line 3." :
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
    if (!newDialog(L"Welcome to Cuebar", 400, 334, 25)) return;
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
    setting(0, flags & 8 ? L"Press Ctrl + Alt + Space to open Cuebar." :
               flags & 2 ? L"Press Alt + Space to open Cuebar." : L"Launch Cuebar manually to search.",
               0, 84, 48, 294, 22);
    setting(0, L"Press Enter to open a result or Ctrl + K for actions.", 0, 22, 88, 356, 22);
    preferences(127, light, history, flags, FALSE);
    setting(24, L"Open Store", BS_PUSHBUTTON, 22, 282, 175, 30);
    HWND start = setting(IDOK, L"Start Searching", BS_DEFPUSHBUTTON, 205, 282, 173, 30);
    present(start);
}
