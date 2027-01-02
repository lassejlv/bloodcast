#pragma once
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#if defined(__cplusplus) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <stddef.h>
#include <stdint.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

// Sizes at 96 DPI.
enum { PanelWidth = 704, PanelHeight = 470, PanelHeader = 50, PanelFooter = 34, PanelBody = PanelHeight - PanelHeader - PanelFooter, PanelRadius = 26 };

typedef struct {
    HWND window, query;
    COLORREF bg, ink, muted, selection;
    BOOL light, glass;
    int dpi;
    HFONT body, caption;
} Look;

// windows.c, clipboard.c and dialogs.c
Look panel_look(void);
void panel_emit(uint32_t code);
void panel_emit_text(uint32_t code, const wchar_t *text);
// The window that was in front before the launcher opened.
HWND panel_target(void);
void panel_hold(BOOL on);
wchar_t *panel_asset(const wchar_t *file);
BOOL panel_clipboard(void);
void panel_clipboard_seen(void);
// Clips a popup to a rounded rectangle. Radius is in device pixels.
void panel_round(HWND window, int radius);
// Makes a child pane see-through while the launcher is using acrylic.
void panel_frost(HWND child);
// Refreshes the installed-extension list in Settings.
void panel_extensions(void);
void panel_clear_managed(void);
void panel_add_managed(const wchar_t *id, const wchar_t *title, BOOL on);
// The app joins paths with slashes. Windows file and icon functions want backslashes.
static inline void native_slashes(wchar_t *path) {
    if (!path || wcsstr(path, L"://")) return;
    for (; *path; ++path) if (*path == L'/') *path = L'\\';
}

// canvas.cpp draws extension pages and the emoji grid.
typedef enum { ViewNone, ViewList, ViewGrid, ViewDetail, ViewForm, ViewEmoji } ViewKind;
BOOL canvas_open(void);
void canvas_close(void);
void canvas_tidy(void);
ViewKind canvas_show(uint32_t mode, uint32_t selected, BOOL waiting);
void canvas_select(uint32_t selected);
ViewKind canvas_kind(void);
HWND canvas_window(void);
BOOL canvas_scroll(WPARAM key);
BOOL canvas_shortcut(const MSG *msg);
BOOL canvas_wheel(const MSG *msg);

// pictures.cpp draws a picture that the bridge described in JSON. Nothing when it has to be downloaded first.
HICON picture_icon(const uint8_t *json, size_t len, int side);

// form.cpp draws extension forms with native controls.
// Follows the launcher's theme in buttons, menus and scroll bars that Windows draws.
void darken(HWND control, const wchar_t *theme);
void form_hide(void);
BOOL form_visible(void);
BOOL form_owns(HWND window);
void form_focus(void);
BOOL form_key(const MSG *msg);

// menu.cpp draws the action and filter menus.
void menu_add(uint32_t index, const wchar_t *title, BOOL filter);
void menu_show(HWND anchor, BOOL filter, const wchar_t *checked);

// tray.cpp shows menu bar commands in the notification area.
void tray_close(void);
// Draws icons again once a picture has arrived.
void tray_refresh(void);

// shell.cpp
// Whether another copy runs. That one shows its launcher then.
BOOL shell_running(void);
// Asks for the current look of buttons and fields. Cuebar.manifest doesn't, so call this before anything else.
void shell_style(void);
void shell_open(void);
void shell_close(void);

#ifdef __cplusplus
}
#include <string>
static inline std::wstring native_file(std::wstring path) {
    if (path.find(L"://") == std::wstring::npos)
        for (wchar_t &c : path) if (c == L'/') c = L'\\';
    return path;
}
#endif
