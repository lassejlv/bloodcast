#include "canvas.h"
#include <algorithm>
#include <dwmapi.h>
#include <math.h>
#include <windowsx.h>

// The action and filter menus, with search, shortcuts and Ctrl+1 to Ctrl+9.
static const float RowHeight = 30, SearchHeight = 40, Edge = 6;

struct Item {
    uint32_t code = 0;
    std::wstring title, keys;
    Source image;
    enum { Row, Heading, Separator } kind = Row;
    bool destructive = false, checked = false;
};
struct Line { size_t item; float top, height; };

static std::vector<Item> every;
static std::vector<Line> lines;
static HWND window;
static ComPtr<ID2D1HwndRenderTarget> target;
static std::wstring query;
static int current;
static bool searchable, pictured, done;
static uint32_t chosen;
static float width, scroll, content, visible;

static float scale() { return panel_look().dpi / 96.0f; }
static int px(float value) { return (int)lroundf(value * scale()); }
static Rgba ink(float alpha) { return colorOf(panel_look().ink, alpha); }

static bool animationsOn() {
    BOOL animate = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
    return animate;
}

static void fadeMenu(BYTE alpha) {
    LONG style = GetWindowLongW(window, GWL_EXSTYLE);
    if (!(style & WS_EX_LAYERED)) SetWindowLongW(window, GWL_EXSTYLE, style | WS_EX_LAYERED);
    SetLayeredWindowAttributes(window, 0, alpha, LWA_ALPHA);
}

static void frostMenu() {
    Look look = panel_look();
    if (!look.glass) return;
    typedef struct { DWORD state, flags, color, animation; } AccentPolicy;
    typedef struct { DWORD attribute; void *data; SIZE_T size; } CompositionData;
    typedef BOOL (WINAPI *SetCompositionFn)(HWND, CompositionData *);
    static SetCompositionFn set = (SetCompositionFn)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetWindowCompositionAttribute");
    if (!set) return;
    AccentPolicy policy = {4, 2, look.light ? 0xD0F2F2F2u : 0xD0141414u, 0};
    CompositionData data = {19, &policy, sizeof policy};
    set(window, &data);
}

static void playMenu(BYTE from, BYTE to, int ms) {
    if (!animationsOn() || ms <= 0) { fadeMenu(to); return; }
    ULONGLONG start = GetTickCount64();
    for (;;) {
        int elapsed = (int)(GetTickCount64() - start);
        if (elapsed >= ms) break;
        int t = elapsed * 1000 / ms, u = 1000 - t;
        int curved = 1000 - (u * u / 1000) * u / 1000;
        fadeMenu((BYTE)(from + (to - from) * curved / 1000));
        Sleep(16);
    }
    fadeMenu(to);
}

void menu_add(uint32_t index, const wchar_t *title, BOOL filter) {
    Item item;
    item.title = title;
    item.code = (filter ? 32 : 13) | (index << 8);
    if (filter) item.image = sourceFrom(canvas_view()[L"choices"].at(index)[L"image"]);
    else {
        const Json &actions = canvas_actions();
        const Json &action = actions.at(index);
        if (action) {
            const std::wstring &section = action[L"section"].text;
            if (section != (index ? actions.at(index - 1)[L"section"].text : L"")) {
                Item head;
                head.kind = section.empty() ? Item::Separator : Item::Heading;
                head.title = section;
                every.push_back(head);
            }
            item.image = sourceFrom(action[L"image"]);
            item.destructive = !!action[L"destructive"];
            item.keys = shortcutText(action[L"shortcut"]);
        }
        if (!index) item.keys = form_visible() ? L"Ctrl+Enter" : L"Enter";
    }
    every.push_back(item);
}

static bool matches(const std::wstring &title) {
    for (size_t at = 0; at < query.size();) {
        size_t end = query.find(L' ', at);
        if (end == std::wstring::npos) end = query.size();
        if (end > at && FindNLSStringEx(LOCALE_NAME_USER_DEFAULT, FIND_FROMSTART | LINGUISTIC_IGNORECASE | LINGUISTIC_IGNOREDIACRITIC,
                                        title.data(), (int)title.size(), &query[at], (int)(end - at), nullptr, nullptr, nullptr, 0) < 0) return false;
        at = end + 1;
    }
    return true;
}

static bool selectable(int line) { return line >= 0 && line < (int)lines.size() && every[lines[line].item].kind == Item::Row; }

static void reveal() {
    if (!selectable(current)) return;
    const Line &line = lines[current];
    if (line.top < scroll) scroll = line.top;
    if (line.top + line.height > scroll + visible) scroll = line.top + line.height - visible;
}

static void step(int by) {
    int count = (int)lines.size(), at = current;
    for (int i = 0; i < count; i++) {
        at = (at + by + count) % count;
        if (selectable(at)) { current = at; break; }
    }
    reveal();
}

static void filterItems() {
    lines.clear();
    content = scroll = 0;
    current = -1;
    for (size_t i = 0; i < every.size(); i++) {
        const Item &item = every[i];
        if (!query.empty() && (item.kind != Item::Row || !matches(item.title))) continue;
        float height = item.kind == Item::Separator ? 11 : item.kind == Item::Heading ? 24 : RowHeight;
        lines.push_back({i, content, height});
        content += height;
    }
    if (lines.empty()) content = RowHeight;
    for (int i = 0; i < (int)lines.size(); i++) if (every[lines[i].item].checked) current = i;
    if (current < 0) step(1);
    reveal();
}

static float textAt(const std::wstring &text, float x, float y, float room, float size, int weight, Rgba color, bool trailing = false) {
    if (room <= 0) return 0;
    auto layout = textLayout(text, size, weight, room);
    float shown = std::min(room, textWidth(layout.Get()));
    drawLayout(target.Get(), layout.Get(), trailing ? x + room - shown : x, y, color);
    return shown;
}

static void paint() {
    RECT client;
    GetClientRect(window, &client);
    float dpi = (float)panel_look().dpi, tall = client.bottom / scale();
    if (!target) {
        auto options = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(), dpi, dpi);
        if (FAILED(drawing()->CreateHwndRenderTarget(options, D2D1::HwndRenderTargetProperties(window, D2D1::SizeU(client.right, client.bottom)), &target))) return;
    }
    Look look = panel_look();
    Rgba red = look.light ? colorOf(RGB(196, 43, 28)) : colorOf(RGB(255, 107, 97)), muted = colorOf(look.muted);
    ComPtr<ID2D1SolidColorBrush> brush;
    target->BeginDraw();
    target->Clear(look.light ? colorOf(RGB(250, 250, 250)) : colorOf(RGB(32, 32, 32)));
    target->CreateSolidColorBrush(ink(0.14f), &brush);
    ComPtr<ID2D1RoundedRectangleGeometry> clip;
    if (drawing()) drawing()->CreateRoundedRectangleGeometry({box(0, 0, width, tall), 12, 12}, &clip);
    if (clip) target->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), clip.Get()), nullptr);
    target->DrawRoundedRectangle({box(0.5f, 0.5f, width - 1, tall - 1), 12, 12}, brush.Get(), 1);
    target->PushAxisAlignedClip(box(0, Edge, width, visible), D2D1_ANTIALIAS_MODE_ALIASED);
    if (lines.empty()) {
        auto layout = textLayout(L"No Results", 13, 400, width);
        drawLayout(target.Get(), layout.Get(), (width - textWidth(layout.Get())) / 2, Edge + 6, muted);
    }
    for (int i = 0; i < (int)lines.size(); i++) {
        const Item &item = every[lines[i].item];
        float y = Edge + lines[i].top - scroll;
        if (item.kind == Item::Separator) { brush->SetColor(ink(0.12f)); target->FillRectangle(box(16, y + 5, width - 32, 1), brush.Get()); continue; }
        if (item.kind == Item::Heading) { textAt(item.title, 16, y + 6, width - 32, 11, 600, muted); continue; }
        if (i == current) { brush->SetColor(ink(0.10f)); target->FillRoundedRectangle({box(Edge, y, width - 2 * Edge, RowHeight), 6, 6}, brush.Get()); }
        Rgba color = item.destructive ? red : ink(1);
        float left = searchable ? 16.0f : 32.0f;
        if (item.checked) textAt(L"✓", 14, y + 6, 16, 13, 500, ink(1));
        if (pictured) {
            drawSource(target.Get(), item.image, box(left, y + 7, 16, 16), color, scale());
            left += 26;
        }
        float keys = item.keys.empty() ? 0 : textAt(item.keys, left, y + 7, width - left - 16, 12, 400, muted, true) + 12;
        textAt(item.title, left, y + 6, width - left - 14 - keys, 13, 400, color);
    }
    target->PopAxisAlignedClip();
    if (content > visible) {
        float size = std::max(24.0f, visible * visible / content);
        brush->SetColor(ink(0.22f));
        target->FillRoundedRectangle({box(width - 6, Edge + (visible - size) * scroll / (content - visible), 3, size), 1.5f, 1.5f}, brush.Get());
    }
    if (searchable) {
        float top = tall - SearchHeight;
        brush->SetColor(ink(0.12f));
        target->FillRectangle(box(1, top, width - 2, 1), brush.Get());
        float typed = query.empty() ? 0 : textAt(query, 16, top + 11, width - 32, 13, 400, ink(1));
        if (query.empty()) textAt(L"Search for actions…", 18, top + 11, width - 34, 13, 400, muted);
        UINT blink = GetCaretBlinkTime();
        if (blink == INFINITE || (GetTickCount64() / std::max(1u, blink)) % 2 == 0) {
            brush->SetColor(ink(1));
            target->FillRectangle(box(16 + typed, top + 12, 1.2f, 16), brush.Get());
        }
    }
    if (clip) target->PopLayer();
    if (target->EndDraw() == D2DERR_RECREATE_TARGET) target.Reset();
}

static int lineAt(LPARAM l) {
    float x = GET_X_LPARAM(l) / scale(), y = GET_Y_LPARAM(l) / scale() - Edge;
    if (x < 0 || x >= width || y < 0 || y >= visible) return -1;
    for (int i = 0; i < (int)lines.size(); i++) if (y + scroll >= lines[i].top && y + scroll < lines[i].top + lines[i].height) return selectable(i) ? i : -1;
    return -1;
}

static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    switch (msg) {
    case WM_ERASEBKGND: return TRUE;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        paint();
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_TIMER:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}

static void pick(int line) {
    if (!selectable(line)) return;
    chosen = every[lines[line].item].code;
    done = true;
}

static void retype(const std::wstring &next) {
    query = next;
    filterItems();
}

static void paste() {
    if (!panel_clipboard()) return;
    HANDLE data = GetClipboardData(CF_UNICODETEXT);
    const wchar_t *text = data ? (const wchar_t *)GlobalLock(data) : nullptr;
    if (text) {
        size_t n = wcsnlen(text, std::min<size_t>(200, GlobalSize(data) / sizeof *text));
        std::wstring line(text, n);
        GlobalUnlock(data);
        CloseClipboard();
        retype(query + line.substr(0, line.find_first_of(L"\r\n")));
    } else CloseClipboard();
}

static void key(const MSG &msg) {
    bool control = GetKeyState(VK_CONTROL) < 0, alt = GetKeyState(VK_MENU) < 0;
    UINT code = (UINT)msg.wParam;
    if (control && !alt) {
        int digit = code >= '1' && code <= '9' ? (int)(code - '0') : code >= VK_NUMPAD1 && code <= VK_NUMPAD9 ? (int)(code - VK_NUMPAD0) : 0;
        if (digit) {
            for (int i = 0; i < (int)lines.size(); i++) if (selectable(i) && !--digit) { pick(i); break; }
            return;
        }
        if (searchable && code == VK_BACK) {
            size_t end = query.find_last_not_of(L' ');
            size_t space = end == std::wstring::npos ? end : query.find_last_of(L' ', end);
            retype(space == std::wstring::npos ? L"" : query.substr(0, space + 1));
            return;
        }
        if (searchable && code == 'V') { paste(); return; }
        if (code == VK_CONTROL) return;
        done = true;
        return;
    }
    switch (code) {
    case VK_ESCAPE:
        if (query.empty()) done = true;
        else retype(L"");
        return;
    case VK_RETURN: pick(current); return;
    case VK_SPACE: if (!searchable) pick(current); return;
    case VK_UP: step(-1); return;
    case VK_DOWN: step(1); return;
    case VK_TAB: step(GetKeyState(VK_SHIFT) < 0 ? -1 : 1); return;
    case VK_HOME: current = (int)lines.size() - 1; step(1); return;
    case VK_END: current = 0; step(-1); return;
    case VK_BACK:
        if (searchable && !query.empty()) {
            size_t end = query.size() - 1;
            if (end && IS_LOW_SURROGATE(query[end]) && IS_HIGH_SURROGATE(query[end - 1])) end--;
            retype(query.substr(0, end));
        }
        return;
    }
}

static void letter(wchar_t c) {
    static ULONGLONG last;
    if (c < 32 || c == 127 || (c == L' ' && query.empty())) return;
    if (searchable) { retype(query + c); return; }
    // Without a search field, typing jumps to the first title that starts like that.
    static std::wstring prefix;
    ULONGLONG now = GetTickCount64();
    prefix = now - last < 650 ? prefix + c : std::wstring(1, c);
    last = now;
    for (int i = 0; i < (int)lines.size(); i++)
        if (selectable(i) && !_wcsnicmp(every[lines[i].item].title.c_str(), prefix.c_str(), prefix.size())) { current = i; reveal(); return; }
}

static void place(HWND anchor) {
    visible = std::min(content, 12 * RowHeight);
    float height = visible + 2 * Edge + (searchable ? SearchHeight : 0);
    RECT rect;
    GetWindowRect(anchor, &rect);
    MONITORINFO monitor = {sizeof monitor};
    GetMonitorInfoW(MonitorFromWindow(anchor, MONITOR_DEFAULTTONEAREST), &monitor);
    int w = px(width), h = px(height), x = std::max<int>(monitor.rcWork.left, rect.right - w), y = searchable ? rect.top - h - px(8) : rect.bottom + px(6);
    y = std::max<int>(monitor.rcWork.top, std::min<int>(y, monitor.rcWork.bottom - h));
    SetWindowPos(window, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    panel_round(window, px(12));
    if (target) target->Resize(D2D1::SizeU(w, h));
}

// Keeps the keyboard in the launcher and reads its messages here, like a menu that Windows draws.
void menu_show(HWND anchor, BOOL filter, const wchar_t *checked) {
    if (every.empty() || window) { every.clear(); return; }
    static bool registered;
    HINSTANCE instance = GetModuleHandleW(nullptr);
    if (!registered) {
        WNDCLASSW type = {};
        type.style = CS_DBLCLKS;
        type.lpfnWndProc = proc;
        type.hInstance = instance;
        type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        type.lpszClassName = L"BloodcastMenu";
        registered = RegisterClassW(&type) != 0;
    }
    searchable = !filter;
    pictured = done = false;
    chosen = 0;
    query.clear();
    width = searchable ? 280.0f : 188.0f;
    for (auto &item : every) {
        item.checked = filter && checked && item.title == checked;
        pictured |= !!item.image;
    }
    for (auto &item : every) {
        float title = textWidth(textLayout(item.title, 13, 400, 10000).Get()), keys = item.keys.empty() ? 0 : textWidth(textLayout(item.keys, 12, 400, 10000).Get()) + 24;
        width = std::max(width, std::min(400.0f, title + keys + (searchable ? 32 : 50) + (pictured ? 26 : 0)));
    }
    width = ceilf(width);
    filterItems();
    window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_LAYERED, L"BloodcastMenu", L"Actions", WS_POPUP, 0, 0, 0, 0, panel_look().window, nullptr, instance, nullptr);
    if (!window) { every.clear(); return; }
    int round = 2;
    DwmSetWindowAttribute(window, 33, &round, sizeof round);
    fadeMenu(0);
    frostMenu();
    place(anchor);
    playMenu(0, 255, 160);
    reveal();
    if (searchable) SetTimer(window, 1, 265, nullptr);
    HWND front = GetForegroundWindow();
    SetCapture(window);
    LPARAM pointer = -1;
    while (!done && GetForegroundWindow() == front) {
        MSG msg;
        MsgWaitForMultipleObjectsEx(0, nullptr, 250, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        while (!done && PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) { PostQuitMessage((int)msg.wParam); done = true; break; }
            if (msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN) {
                float before = content;
                key(msg);
                TranslateMessage(&msg);
                if (before != content) place(anchor);
                InvalidateRect(window, nullptr, FALSE);
                continue;
            }
            if (msg.message == WM_CHAR || msg.message == WM_SYSCHAR) {
                float before = content;
                if (GetKeyState(VK_CONTROL) >= 0 || GetKeyState(VK_RMENU) < 0) letter((wchar_t)msg.wParam);
                if (before != content) place(anchor);
                InvalidateRect(window, nullptr, FALSE);
                continue;
            }
            if (msg.message == WM_KEYUP || msg.message == WM_SYSKEYUP) continue;
            if (msg.message == WM_MOUSEMOVE && msg.hwnd == window) {
                int line = lineAt(msg.lParam);
                // Windows also reports the pointer when the menu appears under it.
                if (pointer != -1 && msg.lParam != pointer && line >= 0 && line != current) { current = line; InvalidateRect(window, nullptr, FALSE); }
                pointer = msg.lParam;
                continue;
            }
            if (msg.message == WM_MOUSEWHEEL) {
                scroll = std::max(0.0f, std::min(std::max(0.0f, content - visible), scroll - GET_WHEEL_DELTA_WPARAM(msg.wParam) / 120.0f * RowHeight));
                InvalidateRect(window, nullptr, FALSE);
                continue;
            }
            if (msg.message == WM_LBUTTONUP && msg.hwnd == window) { pick(lineAt(msg.lParam)); continue; }
            if (msg.message == WM_LBUTTONDOWN || msg.message == WM_RBUTTONDOWN || msg.message == WM_LBUTTONDBLCLK || msg.message == WM_NCLBUTTONDOWN) {
                POINT point;
                RECT rect;
                GetCursorPos(&point);
                GetWindowRect(window, &rect);
                if (!PtInRect(&rect, point)) done = true;
                continue;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (GetCapture() == window) ReleaseCapture();
    playMenu(255, 0, 80);
    target.Reset();
    DestroyWindow(window);
    window = nullptr;
    every.clear();
    lines.clear();
    if (chosen) panel_emit(chosen);
}
