#pragma once
#define COBJMACROS
#include "launcher.h"
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <richedit.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <uxtheme.h>
#include <wincodec.h>
#include <winreg.h>

typedef struct Event {
    struct Event *next;
    uint32_t code;
    wchar_t text[];
} Event;

typedef struct Row {
    uint32_t index, rgb;
    wchar_t *title, *sub, *meta, *icon, *avatar;
    // A calculator answer: the question, its note, the answer and its note.
    wchar_t *card[4];
    struct Row *next;
} Row;

typedef struct {
    wchar_t *path;
    HBITMAP png;
    HICON shell;
    int size;
    BOOL avatar;
} Icon;

typedef struct {
    HWND window, owner;
    DWORD pid, thread;
} Target;

enum { Width = PanelWidth, Height = PanelHeight, Header = PanelHeader, Footer = PanelFooter, Split = 296, NoteLimit = 1048576 };
enum { CardHeight = 107, CardInset = 16, CardGap = 6 };
enum { MaxBindings = 256, RichLimit = 4 * 1024 * 1024, MaxPixels = 16 * 1024 * 1024 };
enum { DarkMode = 20, CornerPreference = 33, BackdropType = 38, NoBackdrop = 1, Acrylic = 3 };
enum { TimerMotion = 3, TimerToastMotion = 4 };
extern struct Panel {
    HWND window, query, back, filter, list, detail, status, primary, actions, heading, metadata, previous;
    HWND dialog, note, hintLabel, picture, grid, brand, toast, page;
    wchar_t *toastText, *toastChoices[2];
    uint32_t toastTone, toastSerial;
    int toastStep, toastHover;
    // Whether the app still waits to hear about the buttons of the toast.
    BOOL toastOffers;
    HIMAGELIST gridImages;
    UINT editorKind;
    int columns, cellWidth;
    struct { UINT id, mods, key; } bindings[MaxBindings];
    struct { HWND window; DWORD pid; RECT frame; BOOL zoomed; } frames[32];
    HWINEVENTHOOK foregroundHook;
    HWND recent[512];
    Target targets[512];
    unsigned targetCount;
    unsigned nextFrame;
    DWORD sequence;
    UINT png, mimePng;
    BOOL thumbnail, hasAvatars;
    HMODULE richEdit;
    HBITMAP logo, mark, arrow, store;
    uint32_t cancel, mode;
    BOOL confirming, doubleClick, split, loading;
    ViewKind view;
    HFONT search, title, body, fine, key, answer, smallAnswer;
    HBRUSH paper;
    COLORREF bg, ink, muted, hint, selection, quiet;
    int dpi, top, hover;
    BOOL visible, compact, changing, hotkey, supportsGlass, requestedGlass, glass, com;
    wchar_t *cue;
    Event *first, *last;
    Row *rows;
    IWICImagingFactory *wic;
    Icon icons[48];
    unsigned slot;
} ui;

// windows.c owns the launcher window, its events, fonts and theme.
int px(int value);
wchar_t *wide(const uint8_t *s, size_t len);
uint32_t utf8(const wchar_t *s, int len, uint8_t *dest, size_t capacity);
void enqueue(Event *event);
void emit(uint32_t code);
void panelFocus(void);
void theme(BOOL light);

// images.c loads icons, avatars and thumbnails.
BOOL validSize(UINT w, UINT h);
HBITMAP loadImage(const wchar_t *path, int n);
HBITMAP asset(const wchar_t *file, int size);
uint32_t pngUint(const uint8_t *p);
IWICBitmapFrameDecode *pngFrame(const uint8_t *data, size_t len, UINT *w, UINT *h);
void clearThumbnail(void);
void releaseIcon(Icon *icon);
void clearIcons(void);
Icon *iconFor(const wchar_t *path, int size, BOOL avatar);

// drawing.c paints rows, cards, labels and buttons.
void rounded(HDC dc, RECT r, COLORREF color, int radius);
void strokeRound(HDC dc, RECT r, COLORREF color, int radius);
void drawIcon(HDC dc, const Row *row, int x, int y, int tile);
int measure(HDC dc, HFONT font, const wchar_t *text);
void label(HDC dc, RECT r, HFONT font, COLORREF color, const wchar_t *text, UINT align);
void drawItem(const DRAWITEMSTRUCT *item);
int button(HWND h, const wchar_t *text, int right, int y);

// page.c fills the search field, list, grid and footer.
void clearRows(void);
LRESULT CALLBACK editProc(HWND edit, UINT msg, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data);
LRESULT CALLBACK listProc(HWND list, UINT msg, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data);
LRESULT gridNotify(NMHDR *notify);
void drawSkeleton(HDC dc);

// motion.c shows, hides and resizes the launcher, and shows toasts.
LRESULT CALLBACK toastProc(HWND window, UINT msg, WPARAM w, LPARAM l);
void layered(HWND window, BYTE alpha);
BOOL backdrop(BOOL enable);
void stepMotion(void);
void bc_show(uint32_t visible);

// management.c lists, focuses and moves other apps' windows.
void rememberForeground(HWND window);

// dialogs.c holds Settings, the editor, the welcome window and confirmations.
void saveNote(void);
