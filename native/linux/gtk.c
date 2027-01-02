#include "launcher.h"
#include <string.h>

GtkWidget *window, *entry, *hint, *search, *page_title, *back_button, *filter_button, *filter_label;
GtkWidget *store_mark;
GtkWidget *list, *results, *detail, *reader, *status_label, *primary, *submit_key, *action_label, *actions, *menu;
GtkWidget *content, *footer, *preview_box, *preview_title, *preview_meta, *thumbnail;
GtkWidget *grid, *grid_scroll, *skeleton;
GtkWidget *settings, *editor, *welcome;
GtkCssProvider *style;
gboolean registered, updating, confirming, compact, light_theme;
guint blur_check;
static GQueue events;

typedef struct {
    uint32_t code;
    char text[];
} Event;

char *string(const uint8_t *s, size_t len) {
    return len ? g_strndup((const char *)s, len) : g_strdup("");
}

void enqueue_text(uint32_t code, const char *text) {
    size_t len = strlen(text) + 1;
    Event *event = g_malloc(sizeof *event + len);
    event->code = code;
    memcpy(event->text, text, len);
    g_queue_push_tail(&events, event);
}

void enqueue(uint32_t code) {
    enqueue_text(code, code == 1 ? gtk_entry_get_text(GTK_ENTRY(entry)) : "");
}

static const char css[] =
    "#launcher, #launcher * { transition:none; text-shadow:none; }"
    "#launcher { background:transparent; color:@ink; font-size:13px; }"
    "menu#action-menu { background:@surface; color:@ink; }"
    "menu#action-menu menuitem, menu#action-menu menuitem label {"
    " background:transparent; color:@ink; text-shadow:none; }"
    "menu#action-menu menuitem:hover { background:alpha(@ink,0.10); }"
    "menu#action-menu menuitem label.heading { color:alpha(@ink,0.62); font-size:12px;"
    " margin:0; min-height:0; }"
    "menu#action-menu separator { background:alpha(@ink,0.12); min-height:1px; margin:4px 0; }"
    "#history:checked { background:@theme_fg_color; border-color:@theme_fg_color; }"
    "#history:checked slider { background:@theme_bg_color; }"
    "button.bc-primary { background:@theme_fg_color; border-color:@theme_fg_color;"
    " color:@theme_bg_color; text-shadow:none; }"
    "button.bc-primary:hover { background:alpha(@theme_fg_color,0.88); }"
    "#panel { background:@surface; }"
    "#panel.rounded { border-radius:20px; }"
    "#toast { background:transparent; }"
    "#toast-body { background:@surface; color:@ink; font-size:13px; font-weight:500; padding:9px 16px; min-height:18px;"
    " box-shadow:inset 0 0 0 1px alpha(@ink,0.14); }"
    "#toast-body.rounded { border-radius:18px; }"
    "#toast-body .mark { color:white; font-size:10px; font-weight:700; border-radius:8px;"
    " min-width:16px; min-height:16px; }"
    "#toast-body.offers { padding-right:6px; }"
    "#toast-body .choices { margin:-3px 0 -3px 6px; }"
    "#toast-body button { background:alpha(@ink,0.08); color:@ink; font-size:12px; font-weight:500; text-shadow:none;"
    " border:0; box-shadow:none; border-radius:12px; padding:0 10px; min-height:24px; }"
    "#toast-body button:hover { background:alpha(@ink,0.14); }"
    "#toast-body .success { background:#2f9e55; }"
    "#toast-body .failure { background:#d9423c; }"
    "#header entry, #header button, #footer button, #launcher row, #launcher list, #launcher viewport,"
    "#launcher scrolledwindow, #launcher textview, #launcher text {"
    " background:transparent; color:@ink; padding:0; margin:0; border:0; box-shadow:none; }"
    "#header entry, #launcher .hint { font-size:17px; caret-color:@ink; }"
    "#launcher .hint { color:alpha(@ink,0.48); padding-left:2px; }"
    "#launcher selection { background:alpha(@ink,0.2); color:@ink; }"
    "#launcher #header { padding:0 10px 0 16px; }"
    "#launcher #footer { padding:0 8px; }"
    "#launcher #status, #launcher #commands { background:alpha(@ink,0.035); border-radius:14px;"
    " box-shadow:inset 0 0 0 1px alpha(@ink,0.08); }"
    "#launcher #status { min-height:24px; padding:0 10px; }"
    "#launcher #store-mark { background:#ed4850; border-radius:4px; min-width:17px; min-height:17px; }"
    "#launcher #commands button { border-radius:12px; padding:0 9px; }"
    "#launcher #actions { color:alpha(@ink,0.70); }"
    "#launcher .preview { border-left:1px solid alpha(@ink,0.10); }"
    "#launcher #preview-title { margin:16px 18px 0; font-weight:500; font-size:15px; }"
    "#launcher #preview-meta { margin:0 18px 12px; padding-top:9px; border-top:1px solid alpha(@ink,0.10); }"
    "#launcher flowbox { padding:0; background:transparent; }"
    "#launcher flowboxchild, #launcher flowboxchild:selected { padding:0; background:transparent; color:@ink; }"
    "#launcher .chip { padding:0 7px; }"
    "#launcher .plate { background:alpha(@ink,0.06); border:2px solid transparent; border-radius:10px; }"
    "#launcher flowboxchild:hover .plate { background:alpha(@ink,0.10); }"
    "#launcher flowboxchild:selected .plate { border-color:@ink; }"
    "#launcher .tile { font-size:12px; font-weight:500; }"
    "#launcher .note { color:alpha(@ink,0.62); font-size:11px; }"
    "#header button, #footer button { min-height:24px; min-width:0; padding:0 7px; border-radius:6px;"
    " font-size:12px; font-weight:500; }"
    "#launcher #back { padding:0; min-width:24px; }"
    "#launcher button.filter { color:alpha(@ink,0.76); font-size:13px; font-weight:400; }"
    "#header button:hover, #footer button:hover, #launcher row.activatable:hover { background:alpha(@ink,0.05); }"
    "#header button:active, #footer button:active { background:alpha(@ink,0.10); }"
    "#launcher .key { padding:0 4px; min-width:10px; min-height:17px; border-radius:5px; font-size:11px;"
    " box-shadow:inset 0 0 0 1px alpha(@ink,0.18); color:alpha(@ink,0.72); font-weight:400; }"
    "#launcher list { padding:4px 8px; }"
    "#launcher row { border-radius:9px; padding:0 8px; min-height:40px; font-size:13px; }"
    "#launcher row:selected, #launcher row.activatable:selected:hover { background:@selected; }"
    "#launcher .name { font-weight:500; }"
    "#launcher .muted, #launcher .meta, #launcher .heading { color:alpha(@ink,0.62); font-size:12px; }"
    "#launcher .heading { margin:0 8px; min-height:28px; font-weight:500; }"
    "#launcher .page-title { font-size:15px; font-weight:500; }"
    "#launcher .quiet, #launcher .quiet text { color:alpha(@ink,0.62); }"
    "#launcher .h1 { font-size:21px; font-weight:600; }"
    "#launcher .h2 { font-size:17px; font-weight:600; }"
    "#launcher .h3 { font-size:15px; font-weight:600; }"
    "#launcher .h4 { font-weight:600; }"
    "#launcher .fact { font-size:12.5px; }"
    "#launcher .code { font-family:monospace; font-size:12px; padding:8px 10px; border-radius:8px; background:alpha(@ink,0.06); }"
    "#launcher .bar { min-width:3px; border-radius:1.5px; background:alpha(@ink,0.16); }"
    "#launcher .table { border:solid alpha(@ink,0.14); border-width:1px 0 0 1px; }"
    "#launcher .cell { border:solid alpha(@ink,0.14); border-width:0 1px 1px 0; padding:5px 7px; }"
    "#launcher separator { background:alpha(@ink,0.12); min-width:1px; min-height:1px; }"
    "#form .field-name, #form .field-text { margin-top:5px; }"
    "#form .field-name, #form .field-note { color:alpha(@ink,0.62); }"
    "#form .field-note { font-size:11px; margin-left:2px; }"
    "#form .field-note.wrong { color:@wrong; }"
    // The colors are the launcher's own, because its light or dark look can differ from the desktop's.
    "#form entry, #form button, #form .area, #launcher popover entry, #launcher popover button {"
    " min-height:20px; padding:3px 9px; border:1px solid alpha(@ink,0.16); border-radius:6px;"
    " background:alpha(@ink,0.05); color:@ink; box-shadow:none; outline:0; }"
    "#form button:hover, #form button:checked, #launcher popover button:hover { background:alpha(@ink,0.10); }"
    "#form entry:focus, #form button:focus, #form .area.focused, #launcher popover entry:focus, #launcher popover button:focus {"
    " border-color:alpha(@ink,0.5); }"
    "#form entry.wrong, #form button.wrong, #form .area.wrong { border-color:@wrong; }"
    "#form .area { padding:0; }"
    "#form .area textview { padding:5px 9px; }"
    "#form .area-hint { padding:6px 10px; color:alpha(@ink,0.48); }"
    "#form checkbutton { min-height:28px; outline:0; }"
    "#form check { background:alpha(@ink,0.05); border:1px solid alpha(@ink,0.3); box-shadow:none; color:@surface; }"
    "#form check:checked { background:@ink; border-color:@ink; }"
    "#form checkbutton:focus check { border-color:@ink; box-shadow:0 0 0 2px alpha(@ink,0.25); }"
    "#launcher popover { background:@surface; border:1px solid alpha(@ink,0.16); color:@ink; }"
    "#launcher popover list { padding:0; }"
    "#launcher popover row { min-height:28px; border-radius:6px; outline:0; }"
    "#launcher popover row:focus { background:alpha(@ink,0.10); }"
    "#launcher popover calendar { background:transparent; border:0; color:@ink; outline:0; }"
    "#launcher popover calendar:selected { background:@ink; color:@surface; border-radius:5px; }"
    "#launcher popover calendar:indeterminate { color:alpha(@ink,0.34); }"
    "#launcher popover calendar.header, #launcher popover calendar.button { background:transparent; border:0; color:@ink; }"
    "#launcher popover spinbutton { padding:0; border:0; background:transparent; box-shadow:none; }"
    "#launcher label link { color:@link; }"
    "#launcher .icon { min-width:24px; min-height:24px; border-radius:6px; }";

char *asset(const char *folder, const char *file) {
    const char *assets = g_getenv("CUEBAR_ASSETS");
    g_autofree char *exe = assets ? NULL : g_file_read_link("/proc/self/exe", NULL);
    g_autofree char *dir = exe ? g_path_get_dirname(exe) : NULL;
    return assets || dir ? g_build_filename(assets ? assets : dir, folder, file, NULL) : NULL;
}

static GtkWidget *glyph(const char *file, int size, gboolean light) {
    g_autofree char *path = asset("icons", file);
    if (!path) return NULL;
    int scale = gtk_widget_get_scale_factor(window);
    g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new_from_file_at_scale(path, size * scale, size * scale, TRUE, NULL);
    if (!pixels) return NULL;
    cairo_surface_t *surface = gdk_cairo_surface_create_from_pixbuf(pixels, scale, NULL);
    if (light) {
        cairo_t *cr = cairo_create(surface);
        cairo_set_operator(cr, CAIRO_OPERATOR_IN);
        cairo_set_source_rgb(cr, 0, 0, 0);
        cairo_paint(cr);
        cairo_destroy(cr);
    }
    GtkWidget *image = gtk_image_new_from_surface(surface);
    cairo_surface_destroy(surface);
    return image;
}

void theme(gboolean light) {
    static int previous = -1;
    if (light == previous && style) return;
    previous = light_theme = light;
    if (!style) {
        style = gtk_css_provider_new();
        gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(style),
                                                  GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    }
    g_autofree char *rules = g_strconcat(light ? "@define-color surface white; @define-color ink #171717;"
                                                "@define-color selected alpha(@ink,0.07);"
                                              : "@define-color surface #1c1c1c; @define-color ink #fafafa;"
                                                "@define-color selected alpha(@ink,0.12);",
                                        "@define-color link ", LINK_COLOR, "; @define-color wrong ", light ? "#c42b1c;" : "#ff6b61;", css, NULL);
    gtk_css_provider_load_from_data(style, rules, -1, NULL);
    g_object_set(gtk_settings_get_default(), "gtk-application-prefer-dark-theme", !light, NULL);
    GtkWidget *arrow = glyph("chevron-left.png", 18, light);
    if (!arrow) arrow = glyph("arrow-left.png", 18, light);
    if (arrow) {
        gtk_widget_set_opacity(arrow, 0.72);
        gtk_button_set_image(GTK_BUTTON(back_button), arrow);
    } else {
        gtk_button_set_label(GTK_BUTTON(back_button), "Back");
    }
}

static void preedit(GtkEntry *input, const char *text, gpointer data) {
    (void)data;
    gtk_widget_set_visible(hint, !*text && !gtk_entry_get_text_length(input));
}

static void changed(GtkEntry *input, gpointer data) {
    preedit(input, "", data);
    if (!updating) enqueue(1);
}

// Keys go to the field that has the cursor, except the few that are for the whole page.
static gboolean form_key(const GdkEventKey *event) {
    guint key = gdk_keyval_to_lower(event->keyval);
    gboolean enter = key == GDK_KEY_Return || key == GDK_KEY_KP_Enter;
    uint32_t code = 0;
    if (event->state & GDK_CONTROL_MASK) code = enter ? 4 : key == GDK_KEY_k ? 6 : key == GDK_KEY_comma ? 8 : key == GDK_KEY_w ? 31 : 0;
    else if (key == GDK_KEY_Escape) code = gtk_widget_get_ancestor(gtk_window_get_focus(GTK_WINDOW(window)) ?: window, GTK_TYPE_POPOVER) ? 0 : 5;
    if (code) enqueue(code);
    return code != 0;
}

static gboolean key_press(GtkWidget *widget, GdkEventKey *event, gpointer data) {
    (void)widget;
    (void)data;
    gboolean ctrl = (event->state & GDK_CONTROL_MASK) != 0;
    if (extension_shortcut(event) || extension_scroll(event)) return TRUE;
    if (form_visible()) return form_key(event);
    if (ctrl) {
        uint32_t command = 0;
        switch (gdk_keyval_to_lower(event->keyval)) {
            case GDK_KEY_k: command = 6; break;
            case GDK_KEY_p: command = 33; break;
            case GDK_KEY_comma: command = 8; break;
            case GDK_KEY_n: command = 26; break;
            case GDK_KEY_period: command = 27; break;
            case GDK_KEY_f: command = 28; break;
            case GDK_KEY_Return: case GDK_KEY_KP_Enter: command = 29; break;
            case GDK_KEY_BackSpace: command = 30; break;
            case GDK_KEY_w: command = 31; break;
        }
        if (command) {
            enqueue(command);
            return TRUE;
        }
    }
    // Text selected beside a list has the keyboard until something is typed.
    if (GTK_IS_LABEL(gtk_window_get_focus(GTK_WINDOW(window))) && gtk_widget_get_visible(search) && !ctrl && gdk_keyval_to_unicode(event->keyval) >= ' ')
        gtk_entry_grab_focus_without_selecting(GTK_ENTRY(entry));
    uint32_t code;
    switch (gdk_keyval_to_lower(event->keyval)) {
        case GDK_KEY_Left: case GDK_KEY_Right:
            if (layout != 3 || ctrl || (event->state & GDK_SHIFT_MASK)) return FALSE;
            code = event->keyval == GDK_KEY_Left ? 35 : 36;
            break;
        case GDK_KEY_Down: case GDK_KEY_KP_Down: code = 2; break;
        case GDK_KEY_Up: case GDK_KEY_KP_Up: code = 3; break;
        case GDK_KEY_Return: case GDK_KEY_KP_Enter: code = 4; break;
        case GDK_KEY_Escape: code = 5; break;
        case GDK_KEY_Tab: case GDK_KEY_ISO_Left_Tab: code = 7; break;
        default: return FALSE;
    }
    enqueue(code);
    return TRUE;
}

static gboolean closing(GtkWidget *widget, GdkEvent *event, gpointer data) {
    (void)widget;
    (void)event;
    (void)data;
    enqueue(11);
    return TRUE;
}

static gboolean check_blur(gpointer data) {
    (void)data;
    blur_check = 0;
    if (registered && !confirming && gtk_widget_get_visible(window) && !gtk_window_is_active(GTK_WINDOW(window)) &&
        !gtk_grab_get_current()) enqueue(10);
    return G_SOURCE_REMOVE;
}

static void active_changed(GtkWindow *widget, GParamSpec *pspec, gpointer data) {
    (void)pspec;
    (void)data;
    if (registered && !confirming && gtk_widget_get_visible(GTK_WIDGET(widget)) &&
        !gtk_window_is_active(widget) && !menu && !blur_check)
        blur_check = g_idle_add(check_blur, NULL);
}

GtkWidget *label(const char *text, const char *name) {
    GtkWidget *widget = gtk_label_new(text);
    gtk_style_context_add_class(gtk_widget_get_style_context(widget), name);
    gtk_label_set_single_line_mode(GTK_LABEL(widget), TRUE);
    gtk_label_set_ellipsize(GTK_LABEL(widget), PANGO_ELLIPSIZE_END);
    gtk_label_set_xalign(GTK_LABEL(widget), 0);
    return widget;
}

void pack(GtkWidget *box, GtkWidget *child, gboolean expand) {
    gtk_box_pack_start(GTK_BOX(box), child, expand, TRUE, 0);
}

void remove_child(GtkWidget *child, gpointer data) {
    (void)data;
    gtk_widget_destroy(child);
}

void clicked(GtkWidget *widget, gpointer code) {
    (void)widget;
    enqueue(GPOINTER_TO_UINT(code));
}

static GtkWidget *button(GtkWidget *caption, const char *shortcut, uint32_t code) {
    GtkWidget *widget = gtk_button_new();
    g_object_bind_property(caption, "label", gtk_widget_get_accessible(widget), "accessible-name", G_BINDING_SYNC_CREATE);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
    gtk_container_add(GTK_CONTAINER(widget), box);
    pack(box, caption, FALSE);
    if (shortcut) {
        g_auto(GStrv) keys = g_strsplit(shortcut, " ", -1);
        for (int i = 0; keys[i]; i++) {
            GtkWidget *key = label(keys[i], "key");
            gtk_label_set_xalign(GTK_LABEL(key), 0.5);
            gtk_widget_set_valign(key, GTK_ALIGN_CENTER);
            pack(box, key, FALSE);
        }
    }
    gtk_widget_set_focus_on_click(widget, FALSE);
    gtk_widget_set_valign(widget, GTK_ALIGN_CENTER);
    g_signal_connect(widget, "clicked", G_CALLBACK(clicked), GUINT_TO_POINTER(code));
    return widget;
}

GtkWidget *scroller(GtkWidget *child) {
    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_EXTERNAL, GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(scroll), child);
    return scroll;
}

uint32_t bc_open(void) {
    if (!gtk_init_check(NULL, NULL)) return 0;
    g_object_set(gtk_settings_get_default(), "gtk-enable-animations", FALSE, "gtk-label-select-on-focus", FALSE, NULL);
    window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_widget_set_name(window, "launcher");
    gtk_window_set_title(GTK_WINDOW(window), "Cuebar");
    gtk_window_set_decorated(GTK_WINDOW(window), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(window), FALSE);
    gtk_window_set_keep_above(GTK_WINDOW(window), TRUE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(window), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(window), WIDTH, HEIGHT);
    g_signal_connect(window, "key-press-event", G_CALLBACK(key_press), NULL);
    g_signal_connect(window, "delete-event", G_CALLBACK(closing), NULL);
    g_signal_connect(window, "notify::is-active", G_CALLBACK(active_changed), NULL);

    GtkWidget *panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_name(panel, "panel");
    GdkVisual *visual = gdk_screen_get_rgba_visual(gdk_screen_get_default());
    if (visual && gdk_screen_is_composited(gdk_screen_get_default())) {
        gtk_widget_set_visual(window, visual);
        gtk_style_context_add_class(gtk_widget_get_style_context(panel), "rounded");
    }
    gtk_container_add(GTK_CONTAINER(window), panel);
    GtkWidget *header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_name(header, "header");
    gtk_widget_set_size_request(header, -1, 50);
    pack(panel, header, FALSE);
    back_button = gtk_button_new();
    gtk_widget_set_name(back_button, "back");
    gtk_button_set_always_show_image(GTK_BUTTON(back_button), TRUE);
    gtk_widget_set_focus_on_click(back_button, FALSE);
    gtk_widget_set_valign(back_button, GTK_ALIGN_CENTER);
    gtk_widget_set_tooltip_text(back_button, "Back (Esc)");
    atk_object_set_name(gtk_widget_get_accessible(back_button), "Back");
    g_signal_connect(back_button, "clicked", G_CALLBACK(clicked), GUINT_TO_POINTER(5));
    pack(header, back_button, FALSE);
    entry = gtk_entry_new();
    atk_object_set_name(gtk_widget_get_accessible(entry), "Search");
    gtk_entry_set_has_frame(GTK_ENTRY(entry), FALSE);
    g_signal_connect(entry, "changed", G_CALLBACK(changed), NULL);
    g_signal_connect(entry, "preedit-changed", G_CALLBACK(preedit), NULL);
    search = gtk_overlay_new();
    hint = label("", "hint");
    gtk_container_add(GTK_CONTAINER(search), entry);
    gtk_overlay_add_overlay(GTK_OVERLAY(search), hint);
    gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(search), hint, TRUE);
    pack(header, search, TRUE);
    page_title = label("", "page-title");
    pack(header, page_title, TRUE);
    filter_label = label("", "category");
    filter_button = button(filter_label, "Tab", 33);
    gtk_style_context_add_class(gtk_widget_get_style_context(filter_button), "filter");
    pack(header, filter_button, FALSE);

    content = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    pack(panel, content, TRUE);
    skeleton = gtk_drawing_area_new();
    gtk_widget_set_no_show_all(skeleton, TRUE);
    g_signal_connect(skeleton, "draw", G_CALLBACK(draw_skeleton), NULL);
    pack(content, skeleton, TRUE);
    list = gtk_list_box_new();
    gtk_list_box_set_header_func(GTK_LIST_BOX(list), heading, NULL, NULL);
    g_signal_connect(list, "row-activated", G_CALLBACK(activate), NULL);
    g_signal_connect(list, "row-selected", G_CALLBACK(select_result), NULL);
    g_signal_connect(list, "button-press-event", G_CALLBACK(context), NULL);
    g_signal_connect(list, "button-release-event", G_CALLBACK(context), NULL);
    results = scroller(list);
    g_signal_connect_after(results, "size-allocate", G_CALLBACK(reveal), NULL);
    pack(content, results, TRUE);
    grid = gtk_flow_box_new();
    gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(grid), TRUE);
    gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(grid), TILE_GAP);
    gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(grid), 12);
    gtk_widget_set_valign(grid, GTK_ALIGN_START);
    gtk_widget_set_margin_start(grid, TILE_EDGE);
    gtk_widget_set_margin_end(grid, TILE_EDGE);
    gtk_widget_set_margin_top(grid, 4);
    gtk_widget_set_margin_bottom(grid, 12);
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(grid), GTK_SELECTION_SINGLE);
    gtk_flow_box_set_activate_on_single_click(GTK_FLOW_BOX(grid), TRUE);
    g_signal_connect(grid, "child-activated", G_CALLBACK(tile_activated), NULL);
    g_signal_connect(grid, "button-press-event", G_CALLBACK(context), NULL);
    g_signal_connect(grid, "button-release-event", G_CALLBACK(context), NULL);
    grid_scroll = scroller(grid);
    g_signal_connect_after(grid_scroll, "size-allocate", G_CALLBACK(reveal), NULL);
    pack(content, grid_scroll, TRUE);
    preview_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    pack(content, preview_box, TRUE);
    preview_title = label("", "name");
    gtk_widget_set_name(preview_title, "preview-title");
    pack(preview_box, preview_title, FALSE);
    reader = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(reader), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(reader), FALSE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(reader), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(reader), 18);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(reader), 18);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(reader), 14);
    gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(reader), 14);
    detail = scroller(reader);
    pack(preview_box, detail, TRUE);
    thumbnail = gtk_image_new();
    pack(preview_box, thumbnail, TRUE);
    preview_meta = label("", "meta");
    gtk_widget_set_name(preview_meta, "preview-meta");
    pack(preview_box, preview_meta, FALSE);
    build_detail();
    pack(content, pane, TRUE);
    pack(content, empty, TRUE);
    build_form();
    pack(content, form, TRUE);

    footer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_name(footer, "footer");
    gtk_widget_set_size_request(footer, -1, 34);
    pack(panel, footer, FALSE);
    GtkWidget *status = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 7);
    gtk_widget_set_name(status, "status");
    gtk_widget_set_halign(status, GTK_ALIGN_START);
    gtk_widget_set_valign(status, GTK_ALIGN_CENTER);
    pack(footer, status, TRUE);
    store_mark = glyph("store.png", 13, FALSE);
    if (store_mark) {
        gtk_widget_set_name(store_mark, "store-mark");
        gtk_widget_set_valign(store_mark, GTK_ALIGN_CENTER);
        pack(status, store_mark, FALSE);
    }
    status_label = label("", "meta");
    pack(status, status_label, FALSE);
    GtkWidget *commands = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_name(commands, "commands");
    gtk_widget_set_valign(commands, GTK_ALIGN_CENTER);
    gtk_box_pack_end(GTK_BOX(footer), commands, FALSE, FALSE, 0);
    action_label = label("", "name");
    primary = button(action_label, "Ctrl ↵", 4);
    g_autoptr(GList) parts = gtk_container_get_children(GTK_CONTAINER(gtk_bin_get_child(GTK_BIN(primary))));
    submit_key = parts->next->data;
    actions = button(label("Actions", "name"), "Ctrl K", 6);
    gtk_widget_set_name(actions, "actions");
    pack(commands, primary, FALSE);
    pack(commands, actions, FALSE);
    theme(FALSE);
    gtk_widget_show_all(panel);
    if (store_mark) gtk_widget_hide(store_mark);
    gtk_widget_hide(grid_scroll);
    gtk_widget_hide(thumbnail);
    gtk_widget_hide(preview_box);
    gtk_widget_hide(pane);
    gtk_widget_hide(empty);
    gtk_widget_hide(form);
    gtk_widget_hide(page_title);
    gtk_widget_hide(submit_key);
    gtk_widget_hide(back_button);
    gtk_widget_hide(filter_button);
    gtk_widget_hide(primary);
    gtk_widget_hide(actions);
#ifdef GDK_WINDOWING_X11
    g_autofree char *xdotool = g_find_program_in_path("xdotool");
    if (GDK_IS_X11_DISPLAY(gdk_display_get_default())) watch_focus(TRUE);
    return 1 | register_hotkey() | (xdotool && GDK_IS_X11_DISPLAY(gdk_display_get_default()) ? 16 : 0);
#else
    return 1;
#endif
}

void bc_compact(uint32_t on) { compact = on != 0; }

uint32_t bc_selection(uint8_t *text, size_t cap) {
    (void)text;
    (void)cap;
    return 0;
}

void bc_extensions(const uint8_t *data, size_t len) {
    (void)data;
    (void)len;
}

void bc_front(void) {
    g_autoptr(GList) windows = gtk_window_list_toplevels();
    for (GList *at = windows; at; at = at->next)
        if (at->data != window && at->data != toast && gtk_widget_get_visible(at->data) && gtk_window_get_window_type(at->data) == GTK_WINDOW_TOPLEVEL)
            gtk_window_present(at->data);
}

void bc_masked(uint32_t on) { gtk_entry_set_visibility(GTK_ENTRY(entry), !on); }

void bc_bar_host(const uint8_t *argv, size_t len, uint32_t light) {
    (void)argv;
    (void)len;
    (void)light;
}

void bc_bar(const uint8_t *id, size_t len, const uint8_t *view, size_t view_len) {
    (void)id;
    (void)len;
    (void)view;
    (void)view_len;
}

void bc_sign_in(const uint8_t *url, size_t len, const uint8_t *scheme, size_t scheme_len) {
    (void)url;
    (void)len;
    (void)scheme;
    (void)scheme_len;
}

void bc_show(uint32_t visible) {
    if (!visible) {
        if (menu) gtk_widget_destroy(menu);
        gtk_widget_hide(window);
        return;
    }
    GdkDisplay *display = gtk_widget_get_display(window);
#ifdef GDK_WINDOWING_X11
    g_clear_pointer(&paste_target, g_free);
    if (GDK_IS_X11_DISPLAY(display)) {
        Window target;
        int revert;
        Display *x = gdk_x11_display_get_xdisplay(display);
        gdk_x11_display_error_trap_push(display);
        previous_window = foreground(x);
        gdk_x11_display_error_trap_pop_ignored(display);
        XGetInputFocus(x, &target, &revert);
        if (target > PointerRoot) paste_target = g_strdup_printf("%lu", target);
    }
#endif
    GdkDevice *pointer = gdk_seat_get_pointer(gdk_display_get_default_seat(display));
    int x = 0, y = 0;
    if (pointer) gdk_device_get_position(pointer, NULL, &x, &y);
    GdkRectangle area;
    gdk_monitor_get_workarea(gdk_display_get_monitor_at_point(display, x, y), &area);
    gtk_window_move(GTK_WINDOW(window), area.x + MAX(0, (area.width - WIDTH) / 2),
                    area.y + MAX(0, area.height * 38 / 100 - HEIGHT / 2));
    gtk_window_present(GTK_WINDOW(window));
    place_toast();
    if (form_visible()) focus_form();
    else gtk_entry_grab_focus_without_selecting(GTK_ENTRY(entry));
}

static gboolean timed_out(gpointer waiting) {
    *(gboolean *)waiting = FALSE;
    return G_SOURCE_REMOVE;
}

uint32_t bc_poll(uint32_t wait_ms, uint8_t *text, size_t capacity) {
    if (g_queue_is_empty(&events)) {
        gboolean waiting = wait_ms != 0;
        guint timer = waiting ? g_timeout_add(wait_ms, timed_out, &waiting) : 0;
        do {
            if (!g_main_context_iteration(NULL, waiting) && !waiting) break;
        } while (g_queue_is_empty(&events) && (waiting || !wait_ms));
        if (waiting) g_source_remove(timer);
    }
    g_autofree Event *event = g_queue_pop_head(&events);
    if (!event) return 0;
    if (event->code != 1 && event->code != 22 && event->code != 42 && event->code != 43 && event->code != 47) return event->code;
    if (event->code == 22 && strlen(event->text) > capacity) {
        g_queue_push_head(&events, g_steal_pointer(&event));
        return 0;
    }
    size_t len = MIN(capacity, strlen(event->text));
    while (len && (event->text[len] & 0xc0) == 0x80) len--;
    if (len) memcpy(text, event->text, len);
    return event->code | ((uint32_t)len << 8);
}

uint32_t bc_update(void) { return 0; }

uint32_t bc_lock(void) { return 0; }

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

void bc_grid(const uint8_t *data, size_t len) {
    (void)data;
    (void)len;
}

uint32_t bc_emoji_version(void) { return 150; }

uint32_t bc_helper(const uint8_t *name, size_t nlen, const uint8_t *input, size_t len, uint8_t *output, size_t cap) {
    (void)name; (void)nlen; (void)input; (void)len; (void)output; (void)cap;
    return 2;
}

uint32_t bc_related(const uint8_t *word, size_t len, uint8_t *data, size_t cap) {
    (void)word; (void)len; (void)data; (void)cap;
    return 0;
}

uint32_t bc_zone_short(const uint8_t *name, size_t len, int64_t time, uint8_t *data, size_t cap) {
    (void)name; (void)len; (void)time; (void)data; (void)cap;
    return 0;
}

void bc_card(uint32_t index, const uint8_t *left, size_t ll, const uint8_t *note, size_t nl, const uint8_t *right, size_t rl, const uint8_t *detail, size_t dl) {
    (void)index; (void)left; (void)ll; (void)note; (void)nl; (void)right; (void)rl; (void)detail; (void)dl;
}

uint32_t bc_zone(const uint8_t *name, size_t len, int64_t time) {
    g_autofree char *id = string(name, len);
    g_autoptr(GTimeZone) zone = g_time_zone_new_identifier(id);
    if (!zone) return 0;
    gint i = g_time_zone_find_interval(zone, G_TIME_TYPE_UNIVERSAL, time);
    return i < 0 ? 0 : (uint32_t)(g_time_zone_get_offset(zone, i) + 100000);
}

void bc_close(void) {
    g_clear_pointer(&paste_target, g_free);
    if (!window) return;
    if (clipboard_watch) {
        g_signal_handler_disconnect(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), clipboard_watch);
        clipboard_watch = 0;
        clipboard_dirty = TRUE;
        pending_text = GDK_NONE;
    }
#ifdef GDK_WINDOWING_X11
    if (GDK_IS_X11_DISPLAY(gdk_display_get_default())) {
        watch_focus(FALSE);
        gdk_window_remove_filter(NULL, hotkey, NULL);
        for (unsigned int i = 0; i < G_N_ELEMENTS(shortcuts); i++)
            if (shortcuts[i].keycode) set_shortcut(i, 0, 0);
        g_clear_pointer(&frames, g_hash_table_unref);
        previous_window = None;
        registered = FALSE;
    }
#endif
    g_clear_handle_id(&toast_timer, g_source_remove);
    g_clear_pointer(&toast, gtk_widget_destroy);
    if (menu) gtk_widget_destroy(menu);
    if (settings) gtk_widget_destroy(settings);
    if (editor) gtk_widget_destroy(editor);
    if (welcome) gtk_widget_destroy(welcome);
    g_clear_handle_id(&blur_check, g_source_remove);
    gtk_widget_destroy(window);
    window = NULL;
    gtk_style_context_remove_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(style));
    g_clear_object(&style);
    g_queue_clear_full(&events, g_free);
}
