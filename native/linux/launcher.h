#pragma once
#include <gtk/gtk.h>
#include <stdint.h>
#include <stddef.h>
#include <json-glib/json-glib.h>

#ifdef GDK_WINDOWING_X11
#include <gdk/gdkx.h>
#endif

enum { WIDTH = 704, HEIGHT = 470, COMPACT_HEIGHT = 50, TOAST_GAP = 12, TOAST_CHARS = 60, NOTE_LIMIT = 1048576, RICH_LIMIT = 4194304, TILE_GAP = 10, TILE_EDGE = 17, SPLIT_WIDTH = 300 };

#define LINK_COLOR (light_theme ? "#005fb8" : "#6eb2ff")

// gtk.c
extern GtkWidget *window, *entry, *hint, *search, *page_title, *back_button, *filter_button, *filter_label;
extern GtkWidget *store_mark;
extern GtkWidget *list, *results, *detail, *reader, *status_label, *primary, *submit_key, *action_label, *actions, *menu;
extern GtkWidget *content, *footer, *preview_box, *preview_title, *preview_meta, *thumbnail;
extern GtkWidget *grid, *grid_scroll, *skeleton;
extern GtkWidget *settings, *editor, *welcome;
extern GtkCssProvider *style;
extern gboolean registered, updating, confirming, compact, light_theme;
extern guint blur_check;
char *string(const uint8_t *s, size_t len);
void enqueue_text(uint32_t code, const char *text);
void enqueue(uint32_t code);
void theme(gboolean light);
char *asset(const char *folder, const char *file);
GtkWidget *label(const char *text, const char *name);
void pack(GtkWidget *box, GtkWidget *child, gboolean expand);
void clicked(GtkWidget *widget, gpointer code);
void remove_child(GtkWidget *child, gpointer data);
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
extern uint32_t layout, selected_item;
void heading(GtkListBoxRow *row, GtkListBoxRow *before, gpointer data);
void activate(GtkListBox *box, GtkListBoxRow *row, gpointer data);
void select_result(GtkListBox *box, GtkListBoxRow *row, gpointer data);
void tile_activated(GtkFlowBox *box, GtkFlowBoxChild *tile, gpointer data);
gboolean context(GtkWidget *widget, GdkEventButton *event, gpointer data);
void reveal(GtkWidget *widget, GtkAllocation *allocation, gpointer data);
gboolean draw_skeleton(GtkWidget *view, cairo_t *cr, gpointer data);
GdkPixbuf *preview_png(const uint8_t *data, size_t len);

// json.c
JsonNode *member(JsonObject *object, const char *name);
JsonObject *object_member(JsonObject *object, const char *name);
JsonArray *array_member(JsonObject *object, const char *name);
const char *text_member(JsonObject *object, const char *name);
double number_member(JsonObject *object, const char *name);
gboolean flag_member(JsonObject *object, const char *name);
const char *node_text(JsonNode *node);
unsigned int array_size(JsonArray *array);
JsonObject *object_at(JsonArray *array, unsigned int index);

// pictures.c
// A symbol, an emoji or a picture on its own, one on a tile, which a cover fills, or one in a text at its own size.
typedef enum { PICTURE_ICON, PICTURE_TILE, PICTURE_COVER, PICTURE_NATURAL } PictureStyle;
GdkRGBA ink(double alpha);
gboolean named_color(const char *name, GdkRGBA *out);
gboolean view_color(JsonNode *value, GdkRGBA *out);
void fill_rounded(cairo_t *cr, double x, double y, double w, double h, double r, const GdkRGBA *color);
GtkWidget *picture(JsonObject *source, int width, int height, PictureStyle style, GdkRGBA plain);

// extension.c
gboolean extension_row(GtkWidget *row, uint32_t index);
gboolean extension_tile(GtkWidget *row, uint32_t index, unsigned int columns);
GtkWidget *menu_item(const char *title, uint32_t index, gboolean filter);
gboolean extension_shortcut(GdkEventKey *event);
gboolean extension_page(gboolean waiting);
gboolean extension_scroll(const GdkEventKey *event);
void color_label(GtkWidget *widget, const GdkRGBA *color);
GtkWidget *chip(JsonObject *tag);
int accessory_width(JsonObject *entry, gboolean tag);
gboolean extension_split(void);

// markdown.c
GtkWidget *wrapped(const char *markup, const char *class);
GtkWidget *markdown(JsonArray *nodes, int width);

// form.c
extern GtkWidget *form;
void build_form(void);
void show_form(JsonArray *fields, const char *page);
void hide_form(void);
gboolean form_visible(void);
void focus_form(void);

// detail.c
extern GtkWidget *pane, *empty;
void build_detail(void);
void show_detail(JsonObject *detail, gboolean split);
void clear_detail(void);
void show_empty(JsonObject *about);
gboolean scroll_detail(const GdkEventKey *event);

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
