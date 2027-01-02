#include "canvas.h"
#include <algorithm>
#include <commctrl.h>
#include <map>
#include <math.h>
#include <shlobj.h>
#include <uxtheme.h>
#include <windowsx.h>

static const int LabelWidth = 174, ControlLeft = 190, ControlWidth = 360;

struct Field {
    std::wstring name, kind;
    HWND control = nullptr, note = nullptr, extra = nullptr;
    std::vector<std::wstring> chosen;
    int top = 0, height = 0;
};

static HWND panel;
static HBRUSH paper, well;
static COLORREF wellColor;
static HFONT caption;
static std::vector<Field> controls;
static std::vector<HBITMAP> pictures;
static Json fields;
static std::map<std::wstring, int> revisions;
// How often each field has asked for the keyboard, as far as it got it.
static std::map<std::wstring, double> asked;
static bool shown, filling;
static int scrolled, height;

static int px(int value) { return MulDiv(value, panel_look().dpi, 96); }

void darken(HWND control, const wchar_t *theme) {
    // The names are undocumented, but File Explorer and Notepad use them for their dark theme too.
    typedef BOOL (WINAPI *Allow)(HWND, BOOL);
    typedef int (WINAPI *Prefer)(int);
    typedef void (WINAPI *Flush)();
    static Allow allow;
    static Prefer prefer;
    static Flush flush;
    static bool ready;
    if (!ready) {
        ready = true;
        OSVERSIONINFOW version = {sizeof version};
        typedef LONG (WINAPI *Version)(OSVERSIONINFOW *);
        Version ask = (Version)(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
        HMODULE uxtheme = GetModuleHandleW(L"uxtheme.dll");
        if (ask && !ask(&version) && version.dwBuildNumber >= 18362 && uxtheme) {
            allow = (Allow)(void *)GetProcAddress(uxtheme, MAKEINTRESOURCEA(133));
            prefer = (Prefer)(void *)GetProcAddress(uxtheme, MAKEINTRESOURCEA(135));
            flush = (Flush)(void *)GetProcAddress(uxtheme, MAKEINTRESOURCEA(136));
        }
    }
    bool light = panel_look().light;
    // Menus take one theme for the whole app.
    if (prefer && flush) { prefer(light ? 3 : 2); flush(); }
    if (allow) allow(control, !light);
    SetWindowTheme(control, light || !allow ? nullptr : theme, nullptr);
    SendMessageW(control, WM_THEMECHANGED, 0, 0);
}

static std::wstring textOf(HWND control) {
    int n = GetWindowTextLengthW(control);
    std::wstring text(n + 1, 0);
    text.resize(GetWindowTextW(control, &text[0], n + 1));
    std::wstring out;
    for (wchar_t c : text) if (c != L'\r') out += c;
    return out;
}

static void setText(HWND control, const std::wstring &text) {
    if (textOf(control) == text) return;
    std::wstring out;
    for (wchar_t c : text) { if (c == L'\n') out += L'\r'; out += c; }
    SetWindowTextW(control, out.c_str());
}

static const Json &fieldOf(const std::wstring &name) {
    for (auto &field : fields.items) if (field[L"id"].text == name) return field;
    return Json::none();
}

static void send(const wchar_t *event, const std::wstring &name, const std::wstring *value = nullptr) {
    if (filling || name.empty()) return;
    std::wstring message = L"{\"op\":\"field\",\"id\":" + quoted(name) + L",\"event\":\"" + event + L"\"";
    if (value) {
        revisions[name]++;
        message += L",\"value\":" + *value;
    }
    panel_emit_text(47, (message + L",\"revision\":" + std::to_wstring(revisions[name]) + L"}").c_str());
}

static std::wstring listOf(const std::vector<std::wstring> &values) {
    std::wstring out = L"[";
    for (auto &value : values) out += (out.size() > 1 ? L"," : L"") + quoted(value);
    return out + L"]";
}

// Dates travel as UTC text and are shown in local time.
static bool dateFrom(const Json &value, SYSTEMTIME *local) {
    SYSTEMTIME utc = {};
    int year, month, day, hour, minute, second;
    if (swscanf(value.text.c_str(), L"%d-%d-%dT%d:%d:%d", &year, &month, &day, &hour, &minute, &second) != 6) return false;
    utc.wYear = (WORD)year; utc.wMonth = (WORD)month; utc.wDay = (WORD)day;
    utc.wHour = (WORD)hour; utc.wMinute = (WORD)minute; utc.wSecond = (WORD)second;
    return SystemTimeToTzSpecificLocalTime(nullptr, &utc, local) != 0;
}

static std::wstring dateText(SYSTEMTIME local, bool whole) {
    SYSTEMTIME utc;
    wchar_t text[40];
    if (whole) local.wHour = local.wMinute = local.wSecond = 0;
    local.wMilliseconds = 0;
    if (!TzSpecificLocalTimeToSystemTime(nullptr, &local, &utc)) return L"null";
    swprintf(text, ARRAYSIZE(text), L"\"%04d-%02d-%02dT%02d:%02d:%02d.000Z\"", utc.wYear, utc.wMonth, utc.wDay, utc.wHour, utc.wMinute, utc.wSecond);
    return text;
}

static void nameFiles(Field &field) {
    std::wstring line;
    for (auto &path : field.chosen) line += (line.empty() ? L"" : L", ") + path.substr(path.find_last_of(L"\\/") + 1);
    SetWindowTextW(field.extra, line.empty() ? L"No selection" : line.c_str());
}

static void nameTags(Field &field, const Json &about) {
    std::wstring line;
    for (auto &option : about[L"options"].items)
        if (std::find(field.chosen.begin(), field.chosen.end(), option[L"value"].text) != field.chosen.end())
            line += (line.empty() ? L"" : L", ") + option[L"title"].text;
    if (line.empty()) line = about[L"placeholder"] ? about[L"placeholder"].text : L"None";
    SetWindowTextW(field.control, line.c_str());
}

static void chooseFiles(Field &field) {
    const Json &about = fieldOf(field.name);
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return;
    // Windows picks either files or folders. A field that takes both gets files.
    DWORD options = FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST;
    if (about[L"folders"] && !about[L"files"]) options |= FOS_PICKFOLDERS;
    if (about[L"multiple"]) options |= FOS_ALLOWMULTISELECT;
    if (about[L"hidden"]) options |= FOS_FORCESHOWHIDDEN;
    dialog->SetOptions(options);
    std::wstring name = field.name;
    panel_hold(TRUE);
    HRESULT result = dialog->Show(panel_look().window);
    panel_hold(FALSE);
    ComPtr<IShellItemArray> items;
    if (FAILED(result) || FAILED(dialog->GetResults(&items))) return;
    std::vector<std::wstring> paths;
    DWORD count = 0;
    items->GetCount(&count);
    for (DWORD i = 0; i < count; i++) {
        ComPtr<IShellItem> item;
        wchar_t *path = nullptr;
        if (SUCCEEDED(items->GetItemAt(i, &item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) paths.push_back(path);
        CoTaskMemFree(path);
    }
    for (auto &entry : controls) if (entry.name == name) {
        entry.chosen = paths;
        nameFiles(entry);
        std::wstring value = listOf(paths);
        send(L"change", name, &value);
    }
}

static void chooseTags(Field &field) {
    const Json &options = fieldOf(field.name)[L"options"];
    HMENU menu = CreatePopupMenu();
    std::vector<HBITMAP> images;
    for (size_t i = 0; i < options.size(); i++) {
        const Json &option = options.at(i);
        bool on = std::find(field.chosen.begin(), field.chosen.end(), option[L"value"].text) != field.chosen.end();
        AppendMenuW(menu, MF_STRING | (on ? MF_CHECKED : 0), i + 1, option[L"title"].text.c_str());
        Source source = sourceFrom(option[L"image"]);
        HBITMAP image = source && !on ? bitmapOf(source, px(16), colorOf(GetSysColor(COLOR_MENUTEXT))) : nullptr;
        if (!image) continue;
        MENUITEMINFOW info = {sizeof info, MIIM_BITMAP};
        info.hbmpItem = image;
        SetMenuItemInfoW(menu, (UINT)i + 1, FALSE, &info);
        images.push_back(image);
    }
    RECT rect;
    GetWindowRect(field.control, &rect);
    UINT choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, rect.left, rect.bottom, 0, panel, nullptr);
    DestroyMenu(menu);
    for (HBITMAP image : images) DeleteObject(image);
    if (!choice) return;
    std::wstring value = options.at(choice - 1)[L"value"].text;
    auto at = std::find(field.chosen.begin(), field.chosen.end(), value);
    if (at == field.chosen.end()) field.chosen.push_back(value);
    else field.chosen.erase(at);
    nameTags(field, fieldOf(field.name));
    std::wstring list = listOf(field.chosen);
    send(L"change", field.name, &list);
}

static void scrollTo(int to) {
    RECT client;
    GetClientRect(panel, &client);
    to = std::max(0, std::min(to, height - (int)client.bottom));
    if (to != scrolled) ScrollWindowEx(panel, 0, scrolled - to, nullptr, nullptr, nullptr, nullptr, SW_SCROLLCHILDREN | SW_INVALIDATE | SW_ERASE);
    scrolled = to;
    SCROLLINFO info = {sizeof info, SIF_ALL, 0, height - 1, (UINT)client.bottom, scrolled};
    SetScrollInfo(panel, SB_VERT, &info, TRUE);
}

static void reveal(const Field &field) {
    RECT client;
    GetClientRect(panel, &client);
    if (field.top - px(12) < scrolled) scrollTo(field.top - px(12));
    else if (field.top + field.height + px(12) > scrolled + client.bottom) scrollTo(field.top + field.height + px(12) - client.bottom);
}

static LRESULT CALLBACK hintProc(HWND edit, UINT msg, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
    (void)id;
    LRESULT result = DefSubclassProc(edit, msg, w, l);
    // Only single lines have a placeholder of their own.
    if (msg == WM_PAINT && !GetWindowTextLengthW(edit)) {
        size_t index = (size_t)data;
        std::wstring hint = index < controls.size() ? fieldOf(controls[index].name)[L"placeholder"].text : L"";
        HDC dc = GetDC(edit);
        RECT r;
        SendMessageW(edit, EM_GETRECT, 0, (LPARAM)&r);
        HGDIOBJ old = SelectObject(dc, panel_look().body);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, panel_look().muted);
        DrawTextW(dc, hint.c_str(), -1, &r, DT_NOPREFIX | DT_WORDBREAK);
        SelectObject(dc, old);
        ReleaseDC(edit, dc);
    }
    if (msg == WM_KEYUP || msg == WM_CHAR) if (GetWindowTextLengthW(edit) < 2) InvalidateRect(edit, nullptr, TRUE);
    return result;
}

static LRESULT CALLBACK fieldProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    if (msg == WM_SIZE || msg == WM_SHOWWINDOW) panel_round(hwnd, px(8));
    LRESULT result = DefSubclassProc(hwnd, msg, w, l);
    if (msg == WM_PAINT || msg == WM_NCPAINT) {
        HDC dc = GetWindowDC(hwnd);
        RECT r;
        GetWindowRect(hwnd, &r);
        OffsetRect(&r, -r.left, -r.top);
        HPEN pen = CreatePen(PS_SOLID, 1, panel_look().muted);
        HGDIOBJ oldPen = SelectObject(dc, pen);
        HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        RoundRect(dc, r.left, r.top, r.right, r.bottom, px(16), px(16));
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
        DeleteObject(pen);
        ReleaseDC(hwnd, dc);
    }
    return result;
}

static HWND add(const wchar_t *type, const std::wstring &text, DWORD style, DWORD extended, int x, int y, int w, int h, HFONT font) {
    HWND control = CreateWindowExW(extended, type, text.c_str(), WS_CHILD | WS_VISIBLE | style, px(x), y, px(w), h, panel,
                                   nullptr, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(control, WM_SETFONT, (WPARAM)font, FALSE);
    if (!wcscmp(type, L"EDIT") || !wcscmp(type, L"COMBOBOX") || !wcscmp(type, DATETIMEPICK_CLASSW) || (!wcscmp(type, L"BUTTON") && (style & BS_TYPEMASK) == BS_PUSHBUTTON)) {
        SetWindowSubclass(control, fieldProc, 3, 0);
        panel_round(control, px(8));
    }
    return control;
}

static int wrapped(const std::wstring &text, HFONT font, int width) {
    HDC dc = GetDC(panel);
    HGDIOBJ old = SelectObject(dc, font);
    RECT r = {0, 0, px(width), 0};
    DrawTextW(dc, text.c_str(), -1, &r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dc, old);
    ReleaseDC(panel, dc);
    return r.bottom;
}

static void fill(Field &field, const Json &about) {
    if (!field.control || about[L"revision"].number < revisions[field.name]) return;
    const Json &value = about[L"value"];
    filling = true;
    if (field.kind == L"text" || field.kind == L"area") {
        std::wstring text = value.kind == Json::Number ? std::to_wstring((long long)value.number) : value.text;
        setText(field.control, text);
    } else if (field.kind == L"password") {
        if (!about[L"filled"] && GetWindowTextLengthW(field.control)) SetWindowTextW(field.control, L"");
        SendMessageW(field.control, EM_SETCUEBANNER, TRUE, (LPARAM)(about[L"filled"] ? L"••••••••" : about[L"placeholder"].text.c_str()));
    } else if (field.kind == L"check") SendMessageW(field.control, BM_SETCHECK, value ? BST_CHECKED : BST_UNCHECKED, 0);
    else if (field.kind == L"choice") {
        const Json &options = about[L"options"];
        int index = -1;
        for (size_t i = 0; i < options.size(); i++) if (options.at(i)[L"value"].text == value.text) { index = (int)i; break; }
        SendMessageW(field.control, CB_SETCURSEL, index, 0);
    } else if (field.kind == L"date") {
        SYSTEMTIME local;
        bool set = dateFrom(value, &local);
        SendMessageW(field.control, DTM_SETSYSTEMTIME, set ? GDT_VALID : GDT_NONE, (LPARAM)&local);
    } else {
        field.chosen.clear();
        for (auto &item : value.items) field.chosen.push_back(item.text);
        if (field.kind == L"files") nameFiles(field);
        else nameTags(field, about);
    }
    filling = false;
}

static LRESULT CALLBACK dateProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    Look look = panel_look();
    if (!look.light && (msg == WM_PAINT || msg == WM_PRINTCLIENT || msg == WM_ERASEBKGND)) {
        PAINTSTRUCT paint = {};
        HDC dc = msg == WM_PAINT ? BeginPaint(hwnd, &paint) : (HDC)w;
        RECT r;
        GetClientRect(hwnd, &r);
        FillRect(dc, &r, well);
        HPEN pen = CreatePen(PS_SOLID, 1, look.muted);
        HGDIOBJ oldPen = SelectObject(dc, pen);
        HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        RoundRect(dc, r.left, r.top, r.right, r.bottom, px(16), px(16));
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
        DeleteObject(pen);
        int left = r.left + px(6);
        if (GetWindowLongPtrW(hwnd, GWL_STYLE) & DTS_SHOWNONE) {
            RECT mark = {r.left + px(4), r.top + (r.bottom - r.top - px(13)) / 2, r.left + px(17), 0};
            mark.bottom = mark.top + px(13);
            bool on = SendMessageW(hwnd, DTM_GETSYSTEMTIME, 0, 0) == GDT_VALID;
            DrawFrameControl(dc, &mark, DFC_BUTTON, DFCS_BUTTONCHECK | (on ? DFCS_CHECKED : 0) | DFCS_FLAT);
            left = mark.right + px(6);
        }
        wchar_t date[80] = L"";
        GetWindowTextW(hwnd, date, ARRAYSIZE(date));
        std::wstring text = date;
        RECT label = {left, r.top, r.right - px(20), r.bottom};
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, look.ink);
        HGDIOBJ old = SelectObject(dc, look.body);
        DrawTextW(dc, text.c_str(), -1, &label, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        SelectObject(dc, old);
        RECT mark = {r.right - px(18), r.top + 1, r.right - 1, r.bottom - 1};
        DrawFrameControl(dc, &mark, DFC_SCROLL, DFCS_SCROLLDOWN | DFCS_FLAT);
        if (msg == WM_PAINT) EndPaint(hwnd, &paint);
        return msg == WM_ERASEBKGND ? 1 : 0;
    }
    return DefSubclassProc(hwnd, msg, w, l);
}

static HWND build(const Json &about, const std::wstring &type, int y, int *tall, size_t index) {
    Look look = panel_look();
    std::wstring title = about[L"title"] ? about[L"title"].text : about[L"label"].text;
    DWORD stop = WS_TABSTOP;
    *tall = px(27);
    HWND control;
    if (type == L"area") {
        *tall = px(92);
        control = add(L"EDIT", L"", stop | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL, 0, ControlLeft, y, ControlWidth, *tall, look.body);
        SendMessageW(control, EM_SETLIMITTEXT, 1048576, 0);
        SetWindowSubclass(control, hintProc, 1, index);
        darken(control, L"DarkMode_Explorer");
    } else if (type == L"check") {
        control = add(L"BUTTON", about[L"label"].text, stop | BS_AUTOCHECKBOX | BS_NOTIFY, 0, ControlLeft, y, ControlWidth, *tall, look.body);
        darken(control, L"DarkMode_Explorer");
    } else if (type == L"choice") {
        control = add(L"COMBOBOX", L"", stop | CBS_DROPDOWNLIST | WS_VSCROLL, 0, ControlLeft, y, ControlWidth, px(300), look.body);
        for (auto &option : about[L"options"].items) SendMessageW(control, CB_ADDSTRING, 0, (LPARAM)option[L"title"].text.c_str());
        darken(control, L"DarkMode_CFD");
    } else if (type == L"tags") {
        control = add(L"BUTTON", L"", stop | BS_PUSHBUTTON | BS_LEFT | BS_NOTIFY, 0, ControlLeft, y, ControlWidth, *tall, look.body);
        darken(control, L"DarkMode_Explorer");
    } else if (type == L"date") {
        control = add(DATETIMEPICK_CLASSW, L"", stop | DTS_SHOWNONE | DTS_SHORTDATECENTURYFORMAT, 0, ControlLeft, y, 220, *tall, look.body);
        if (!about[L"type"].is(L"date")) {
            wchar_t date[80] = L"";
            GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_SSHORTDATE, date, ARRAYSIZE(date));
            wcscat_s(date, L"  HH':'mm");
            SendMessageW(control, DTM_SETFORMATW, 0, (LPARAM)date);
        }
        SYSTEMTIME range[2];
        DWORD flags = (dateFrom(about[L"min"], &range[0]) ? GDTR_MIN : 0) | (dateFrom(about[L"max"], &range[1]) ? GDTR_MAX : 0);
        if (flags) SendMessageW(control, DTM_SETRANGE, flags, (LPARAM)range);
        darken(control, L"DarkMode_Explorer");
        SetWindowSubclass(control, dateProc, 2, 0);
        if (!look.light) {
            SendMessageW(control, DTM_SETMCCOLOR, MCSC_BACKGROUND, RGB(38, 38, 38));
            SendMessageW(control, DTM_SETMCCOLOR, MCSC_MONTHBK, RGB(38, 38, 38));
            SendMessageW(control, DTM_SETMCCOLOR, MCSC_TEXT, look.ink);
            SendMessageW(control, DTM_SETMCCOLOR, MCSC_TITLEBK, RGB(28, 28, 28));
            SendMessageW(control, DTM_SETMCCOLOR, MCSC_TITLETEXT, look.ink);
            SendMessageW(control, DTM_SETMCCOLOR, MCSC_TRAILINGTEXT, look.muted);
        }
    } else if (type == L"files") {
        control = add(L"BUTTON", L"Choose…", stop | BS_PUSHBUTTON | BS_NOTIFY, 0, ControlLeft, y, 88, *tall, look.body);
        darken(control, L"DarkMode_Explorer");
    } else {
        control = add(L"EDIT", L"", stop | ES_AUTOHSCROLL | (type == L"password" ? ES_PASSWORD : 0), 0, ControlLeft, y, ControlWidth, *tall, look.body);
        SendMessageW(control, EM_SETCUEBANNER, TRUE, (LPARAM)about[L"placeholder"].text.c_str());
        darken(control, L"DarkMode_CFD");
    }
    return control;
}

static void layout(bool keep) {
    HWND active = GetFocus();
    std::wstring focused, wanted;
    DWORD from = 0, to = 0;
    std::map<std::wstring, std::wstring> typed;
    for (auto &field : controls) {
        if (field.control == active) {
            focused = field.name;
            SendMessageW(active, EM_GETSEL, (WPARAM)&from, (LPARAM)&to);
        }
        if (field.kind == L"password" && keep) typed[field.name] = textOf(field.control);
    }
    filling = true;
    while (HWND child = GetWindow(panel, GW_CHILD)) DestroyWindow(child);
    controls.clear();
    scrollTo(0);
    int y = px(14);
    HFONT body = panel_look().body;
    for (auto &about : fields.items) {
        std::wstring type = about[L"kind"].text, name = about[L"id"].text;
        if (type == L"separator") {
            SetWindowLongPtrW(add(L"STATIC", L"", 0, 0, 36, y + px(7), PanelWidth - 90, 1, body), GWLP_USERDATA, 1);
            y += px(22);
            continue;
        }
        if (about[L"title"]) add(L"STATIC", about[L"title"].text, SS_RIGHT | SS_NOPREFIX | SS_ENDELLIPSIS, 0, 8, y + px(5), LabelWidth, px(18), body);
        if (name.empty() || type == L"link" || type == L"description") {
            int tall = wrapped(about[L"text"].text, body, ControlWidth);
            add(L"STATIC", about[L"text"].text, SS_NOPREFIX, 0, ControlLeft, y + px(5), ControlWidth, tall, body);
            y += tall + px(16);
            continue;
        }
        Field field;
        field.name = name;
        field.kind = type;
        field.top = y;
        field.control = build(about, type, y, &field.height, controls.size());
        if (type == L"files") field.extra = add(L"STATIC", L"", SS_NOPREFIX | SS_PATHELLIPSIS, 0, ControlLeft + 98, y + px(6), ControlWidth - 98, px(18), body);
        if (typed.count(name)) SetWindowTextW(field.control, typed[name].c_str());
        y += field.height;
        const std::wstring &note = about[L"error"] ? about[L"error"].text : about[L"info"].text;
        if (!note.empty()) {
            int tall = wrapped(note, caption, ControlWidth);
            field.note = add(L"STATIC", note, SS_NOPREFIX, 0, ControlLeft + 2, y + px(3), ControlWidth, tall, caption);
            y += tall + px(3);
        }
        field.height = y - field.top;
        y += px(12);
        controls.push_back(field);
        if (about[L"focus"]) wanted = name;
    }
    filling = false;
    height = y + px(8);
    for (auto &field : controls) {
        fill(field, fieldOf(field.name));
        panel_round(field.control, px(8));
        InvalidateRect(field.control, nullptr, TRUE);
    }
    scrollTo(0);
    if (controls.empty()) { SetFocus(panel); return; }
    const Field *target = &controls[0];
    for (auto &field : controls) if (field.name == (focused.empty() ? wanted : focused)) target = &field;
    SetFocus(target->control);
    if (!focused.empty() && target->name == focused) SendMessageW(target->control, EM_SETSEL, from, to);
    reveal(*target);
}

// Fields that look the same keep their controls, so typing is never interrupted.
static bool sameShape(const Json &a, const Json &b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++) {
        for (const wchar_t *name : {L"kind", L"id", L"title", L"text", L"label", L"options", L"placeholder", L"info", L"min", L"max", L"type"})
            if (!(a.at(i)[name] == b.at(i)[name])) return false;
        if (!!a.at(i)[L"error"] != !!b.at(i)[L"error"]) return false;
    }
    return true;
}

static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    Look look = panel_look();
    switch (msg) {
    case WM_ERASEBKGND: {
        RECT r;
        GetClientRect(hwnd, &r);
        FillRect((HDC)w, &r, paper);
        return TRUE;
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
        SetTextColor((HDC)w, look.ink);
        SetBkColor((HDC)w, wellColor);
        return (LRESULT)well;
    case WM_CTLCOLORBTN:
    case WM_CTLCOLORSTATIC: {
        COLORREF color = look.muted;
        if (GetWindowLongPtrW((HWND)l, GWLP_USERDATA) == 1) {
            SetDCBrushColor((HDC)w, look.selection);
            return (LRESULT)GetStockObject(DC_BRUSH);
        }
        bool control = false;
        for (auto &field : controls) {
            if (field.note == (HWND)l && fieldOf(field.name)[L"error"]) color = look.light ? RGB(196, 43, 28) : RGB(255, 107, 97);
            control |= field.control == (HWND)l;
        }
        SetTextColor((HDC)w, control ? look.ink : color);
        SetBkColor((HDC)w, look.bg);
        return (LRESULT)paper;
    }
    case WM_NOTIFY: {
        NMHDR *note = (NMHDR *)l;
        for (auto &field : controls) {
            if (field.control != note->hwndFrom) continue;
            if (note->code == DTN_DATETIMECHANGE) {
                NMDATETIMECHANGE *change = (NMDATETIMECHANGE *)l;
                std::wstring value = change->dwFlags == GDT_VALID ? dateText(change->st, fieldOf(field.name)[L"type"].is(L"date")) : L"null";
                send(L"change", field.name, &value);
            }
            if (note->code == NM_CUSTOMDRAW && field.kind == L"date" && !look.light) {
                NMCUSTOMDRAW *draw = (NMCUSTOMDRAW *)l;
                if (draw->dwDrawStage != CDDS_PREPAINT) break;
                FillRect(draw->hdc, &draw->rc, well);
                SetTextColor(draw->hdc, look.ink);
                SetBkMode(draw->hdc, TRANSPARENT);
                std::wstring text = textOf(field.control);
                RECT r = draw->rc;
                r.left += px(8);
                r.right -= px(22);
                HGDIOBJ old = SelectObject(draw->hdc, look.body);
                DrawTextW(draw->hdc, text.c_str(), -1, &r, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
                SelectObject(draw->hdc, old);
                RECT mark = draw->rc;
                mark.left = mark.right - px(18);
                DrawFrameControl(draw->hdc, &mark, DFC_SCROLL, DFCS_SCROLLDOWN);
                return CDRF_SKIPDEFAULT;
            }
            // Checkboxes and buttons ignore text colors while a theme draws them.
            if (note->code == NM_CUSTOMDRAW && field.kind == L"check" && !look.light) {
                NMCUSTOMDRAW *draw = (NMCUSTOMDRAW *)l;
                if (draw->dwDrawStage != CDDS_PREPAINT) break;
                RECT r = draw->rc;
                r.left += px(19);
                SetTextColor(draw->hdc, look.ink);
                SetBkMode(draw->hdc, TRANSPARENT);
                std::wstring text = fieldOf(field.name)[L"label"].text;
                RECT mark = draw->rc;
                mark.right = mark.left + px(15);
                HTHEME theme = OpenThemeData(field.control, L"Button");
                bool on = SendMessageW(field.control, BM_GETCHECK, 0, 0) == BST_CHECKED, hot = (draw->uItemState & CDIS_HOT) != 0;
                InflateRect(&mark, 0, -(int)((mark.bottom - mark.top - px(13)) / 2));
                if (theme) DrawThemeBackground(theme, draw->hdc, 3, (on ? 5 : 1) + (hot ? 1 : 0), &mark, nullptr);
                if (theme) CloseThemeData(theme);
                HGDIOBJ old = SelectObject(draw->hdc, look.body);
                DrawTextW(draw->hdc, text.c_str(), -1, &r, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
                SelectObject(draw->hdc, old);
                if (draw->uItemState & CDIS_FOCUS) {
                    SIZE size;
                    SelectObject(draw->hdc, look.body);
                    GetTextExtentPoint32W(draw->hdc, text.c_str(), (int)text.size(), &size);
                    SelectObject(draw->hdc, old);
                    r.right = std::min<LONG>(r.right, r.left + size.cx);
                    InflateRect(&r, px(2), -px(3));
                    DrawFocusRect(draw->hdc, &r);
                }
                return CDRF_SKIPDEFAULT;
            }
            if (note->code == NM_SETFOCUS) { reveal(field); send(L"focus", field.name); }
            if (note->code == NM_KILLFOCUS) send(L"blur", field.name);
            break;
        }
        break;
    }
    case WM_COMMAND: {
        UINT code = HIWORD(w);
        for (size_t i = 0; l && i < controls.size(); i++) {
            Field &field = controls[i];
            if (field.control != (HWND)l) continue;
            bool edit = field.kind == L"text" || field.kind == L"password" || field.kind == L"area", choice = field.kind == L"choice";
            bool button = !edit && !choice;
            if ((edit && code == EN_SETFOCUS) || (choice && code == CBN_SETFOCUS) || (button && code == BN_SETFOCUS)) {
                if (!filling) reveal(field);
                send(L"focus", field.name);
            } else if ((edit && code == EN_KILLFOCUS) || (choice && code == CBN_KILLFOCUS) || (button && code == BN_KILLFOCUS)) send(L"blur", field.name);
            else if (edit && code == EN_CHANGE) {
                std::wstring value = quoted(textOf(field.control));
                send(L"change", field.name, &value);
            } else if (choice && code == CBN_SELCHANGE) {
                int index = (int)SendMessageW(field.control, CB_GETCURSEL, 0, 0);
                const Json &options = fieldOf(field.name)[L"options"];
                if (index < 0 || index >= (int)options.size()) return 0;
                std::wstring value = quoted(options.at(index)[L"value"].text);
                send(L"change", field.name, &value);
            } else if (button && code == BN_CLICKED) {
                if (field.kind == L"check") {
                    std::wstring value = SendMessageW(field.control, BM_GETCHECK, 0, 0) == BST_CHECKED ? L"true" : L"false";
                    send(L"change", field.name, &value);
                } else if (field.kind == L"files") chooseFiles(field);
                else if (field.kind == L"tags") chooseTags(field);
            }
            break;
        }
        return 0;
    }
    case WM_VSCROLL: {
        SCROLLINFO info = {sizeof info, SIF_TRACKPOS | SIF_PAGE};
        GetScrollInfo(hwnd, SB_VERT, &info);
        int to = scrolled;
        if (LOWORD(w) == SB_LINEUP) to -= px(30);
        if (LOWORD(w) == SB_LINEDOWN) to += px(30);
        if (LOWORD(w) == SB_PAGEUP) to -= info.nPage;
        if (LOWORD(w) == SB_PAGEDOWN) to += info.nPage;
        if (LOWORD(w) == SB_THUMBTRACK) to = info.nTrackPos;
        scrollTo(to);
        return 0;
    }
    case WM_MOUSEWHEEL:
        scrollTo(scrolled - MulDiv(GET_WHEEL_DELTA_WPARAM(w), px(60), 120));
        return 0;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}

static bool open() {
    if (panel) return true;
    Look look = panel_look();
    WNDCLASSW type = {};
    type.lpfnWndProc = proc;
    type.hInstance = GetModuleHandleW(nullptr);
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    type.lpszClassName = L"CuebarForm";
    RegisterClassW(&type);
    panel = CreateWindowExW(WS_EX_CONTROLPARENT, type.lpszClassName, L"", WS_CHILD | WS_VSCROLL | WS_CLIPCHILDREN, 0, px(PanelHeader), px(PanelWidth), px(PanelBody),
                            look.window, nullptr, type.hInstance, nullptr);
    panel_frost(panel);
    INITCOMMONCONTROLSEX dates = {sizeof dates, ICC_DATE_CLASSES};
    InitCommonControlsEx(&dates);
    caption = CreateFontW(-px(11), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                        ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    return panel != nullptr;
}

// Moves the keyboard to the field that the extension asked for since the last time.
static void follow() {
    for (auto &field : controls) {
        double count = fieldOf(field.name)[L"focused"].number;
        if (count <= asked[field.name]) continue;
        asked[field.name] = count;
        SetFocus(field.control);
        reveal(field);
    }
}

void form_show(const Json &next, bool themed) {
    if (!open()) return;
    panel_frost(panel);
    Look look = panel_look();
    if (!paper || themed) {
        if (paper) DeleteObject(paper);
        if (well) DeleteObject(well);
        wellColor = look.light ? RGB(255, 255, 255) : RGB(38, 38, 38);
        paper = CreateSolidBrush(look.bg);
        well = CreateSolidBrush(wellColor);
        darken(panel, L"DarkMode_Explorer");
    }
    bool opened = !shown, same = !opened && !themed && sameShape(fields, next);
    if (opened) {
        revisions.clear();
        asked.clear();
    }
    fields = next;
    shown = true;
    if (!same) {
        layout(!opened);
        follow();
        ShowWindow(panel, SW_SHOWNA);
        InvalidateRect(panel, nullptr, TRUE);
        return;
    }
    for (auto &field : controls) {
        const Json &about = fieldOf(field.name);
        fill(field, about);
        if (field.note && about[L"error"]) setText(field.note, about[L"error"].text);
    }
    follow();
}

void form_hide(void) {
    if (!shown) return;
    shown = false;
    filling = true;
    // Typed passwords don't stay behind in hidden controls.
    while (HWND child = GetWindow(panel, GW_CHILD)) { SetWindowTextW(child, L""); DestroyWindow(child); }
    filling = false;
    controls.clear();
    fields = Json();
    ShowWindow(panel, SW_HIDE);
}

BOOL form_visible(void) { return shown; }
BOOL form_owns(HWND hwnd) { return shown && (hwnd == panel || IsChild(panel, hwnd)); }

void form_focus(void) {
    if (!shown || form_owns(GetFocus())) return;
    SetFocus(controls.empty() ? panel : controls[0].control);
}

BOOL form_key(const MSG *msg) {
    HWND active = GetFocus();
    const Field *field = nullptr;
    for (auto &entry : controls) if (entry.control == active) field = &entry;
    bool control = GetKeyState(VK_CONTROL) < 0;
    if (msg->wParam == VK_TAB && !control) {
        HWND next = GetNextDlgTabItem(panel, active, GetKeyState(VK_SHIFT) < 0);
        if (next) SetFocus(next);
        if (next && field) SendMessageW(next, EM_SETSEL, 0, -1);
        return TRUE;
    }
    if (msg->wParam == VK_RETURN) {
        if (control) { panel_emit(4); return TRUE; }
        if (field && (field->kind == L"text" || field->kind == L"password")) return TRUE;
        if (field && (field->kind == L"files" || field->kind == L"tags")) { SendMessageW(active, BM_CLICK, 0, 0); return TRUE; }
    }
    if (msg->wParam == VK_ESCAPE) {
        if (field && field->kind == L"choice" && SendMessageW(active, CB_GETDROPPEDSTATE, 0, 0)) return FALSE;
        panel_emit(5);
        return TRUE;
    }
    if (control && msg->wParam == 'A' && field) { SendMessageW(active, EM_SETSEL, 0, -1); return TRUE; }
    return FALSE;
}

void form_close() {
    form_hide();
    if (panel) DestroyWindow(panel);
    for (HGDIOBJ object : {(HGDIOBJ)paper, (HGDIOBJ)well, (HGDIOBJ)caption}) if (object) DeleteObject(object);
    panel = nullptr;
    paper = well = nullptr;
    caption = nullptr;
    UnregisterClassW(L"CuebarForm", GetModuleHandleW(nullptr));
}
