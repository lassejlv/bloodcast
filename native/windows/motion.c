#include "panel.h"

enum { ToastGap = 12, ToastText = 420, ToastFailure = 2, ToastWorking = 3 };
enum { ShowMs = 190, HideMs = 100, ToastInMs = 190, ToastOutMs = 120, CompactMs = 170, MotionTick = 16 };
enum { MotionShow = 1, MotionHide = 2, MotionCompact = 3, ToastIn = 1, ToastOut = 2 };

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

static int panelHeight(void) {
    return ui.compact ? Header : Height;
}

static void stepToastMotion(void);
static void showToastMotion(BOOL replacing);
static void hideToastMotion(void);

LRESULT CALLBACK toastProc(HWND window, UINT msg, WPARAM w, LPARAM l) {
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

void layered(HWND window, BYTE alpha) {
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

BOOL backdrop(BOOL enable) {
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

void stepMotion(void) {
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
