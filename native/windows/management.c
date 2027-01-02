#include "panel.h"

void rememberForeground(HWND window) {
    DWORD pid = 0;
    if (!window || !GetWindowThreadProcessId(window, &pid) || pid == GetCurrentProcessId()) return;
    size_t i = 0;
    while (i + 1 < ARRAYSIZE(ui.recent) && ui.recent[i] && ui.recent[i] != window) ++i;
    memmove(ui.recent + 1, ui.recent, i * sizeof(HWND));
    ui.recent[0] = window;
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

uint32_t bc_frontmost(uint8_t *out, size_t cap) {
    HWND target = ui.visible ? ui.previous : GetForegroundWindow();
    DWORD pid = 0;
    if (!target || !GetWindowThreadProcessId(target, &pid) || pid == GetCurrentProcessId()) return 0;
    enum { PathSize = 32768 };
    wchar_t *path = malloc(PathSize * sizeof *path);
    if (!path) return 0;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    DWORD size = PathSize;
    uint32_t used = 0;
    if (process && QueryFullProcessImageNameW(process, 0, path, &size)) {
        const wchar_t *file = wcsrchr(path, L'\\');
        wchar_t name[MAX_PATH], handle[32];
        lstrcpynW(name, file ? file + 1 : path, ARRAYSIZE(name));
        wchar_t *suffix = wcsrchr(name, L'.');
        if (suffix && !_wcsicmp(suffix, L".exe")) *suffix = 0;
        swprintf(handle, ARRAYSIZE(handle), L"%lld", (long long)(intptr_t)target);
        const wchar_t *fields[] = {name, path, L"", handle};
        for (int f = 0; f < 4; ++f) {
            int n = WideCharToMultiByte(CP_UTF8, 0, fields[f], -1, NULL, 0, NULL, NULL);
            if (!n || (size_t)n > cap - used) {
                used = 0;
                break;
            }
            utf8(fields[f], -1, out + used, n);
            used += n;
            out[used - 1] = '\n';
        }
        if (used) --used;
    }
    if (process) CloseHandle(process);
    free(path);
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
