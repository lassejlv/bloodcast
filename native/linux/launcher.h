#pragma once
#include <gtk/gtk.h>
#include <stdint.h>
#include <stddef.h>

#ifdef GDK_WINDOWING_X11
#include <gdk/gdkx.h>
#endif

enum { WIDTH = 704, HEIGHT = 470, COMPACT_HEIGHT = 50, TOAST_GAP = 12, TOAST_CHARS = 60, NOTE_LIMIT = 1048576, RICH_LIMIT = 4194304 };

// gtk.c
extern GtkWidget *window, *entry, *hint, *back_button, *filter_button, *filter_label;
extern GtkWidget *store_mark;
extern GtkWidget *list, *results, *detail, *reader, *status_label, *primary, *action_label, *actions, *menu;
extern GtkWidget *content, *footer, *preview_box, *preview_title, *preview_meta, *thumbnail;
extern GtkWidget *grid, *grid_scroll, *skeleton;
extern GtkWidget *settings, *editor, *welcome;
extern GtkCssProvider *style;
extern gboolean registered, updating, confirming, compact;
extern guint blur_check;
char *string(const uint8_t *s, size_t len);
void enqueue_text(uint32_t code, const char *text);
void enqueue(uint32_t code);
void theme(gboolean light);
GtkWidget *label(const char *text, const char *name);
void pack(GtkWidget *box, GtkWidget *child, gboolean expand);
void clicked(GtkWidget *widget, gpointer code);
GtkWidget *scroller(GtkWidget *child);

#ifdef GDK_WINDOWING_X11
// hotkeys.c
typedef struct {
    unsigned int keycode, modifiers;
} Hotkey;

extern Hotkey shortcuts[257];
GdkFilterReturn hotkey(GdkXEvent *native, GdkEvent *event, gpointer data);
gboolean set_shortcut(unsigned int slot, unsigned int mask, KeySym key);
uint32_t register_hotkey(void);

// management.c
extern Window previous_window;
extern GHashTable *frames;
Window foreground(Display *x);
void watch_focus(gboolean enabled);
#endif

// page.c
extern uint32_t layout;
void heading(GtkListBoxRow *row, GtkListBoxRow *before, gpointer data);
void activate(GtkListBox *box, GtkListBoxRow *row, gpointer data);
void select_result(GtkListBox *box, GtkListBoxRow *row, gpointer data);
void tile_activated(GtkFlowBox *box, GtkFlowBoxChild *tile, gpointer data);
gboolean context(GtkWidget *widget, GdkEventButton *event, gpointer data);
void reveal(GtkWidget *widget, GtkAllocation *allocation, gpointer data);
gboolean draw_skeleton(GtkWidget *view, cairo_t *cr, gpointer data);
GdkPixbuf *preview_png(const uint8_t *data, size_t len);

// toast.c
extern GtkWidget *toast;
extern guint toast_timer;
void place_toast(void);

// settings.c
GtkWidget *secondary_window(const char *title, gboolean resizable);
GtkWidget *preferences_box(GtkWidget *parent);
void preference(GtkWidget *box, const char *title, const char *note, GtkWidget *control);
const char *shortcut_text(uint32_t flags);
GtkWidget *appearance_control(GtkWidget *box, uint32_t light);
GtkWidget *history_control(GtkWidget *box, uint32_t history);
GtkWidget *extensions_control(GtkWidget *box, uint32_t flags);

// clipboard.c
extern char *paste_target;
extern gboolean clipboard_dirty;
extern gulong clipboard_watch;
extern GdkAtom pending_text;
