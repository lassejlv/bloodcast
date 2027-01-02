#include "launcher.h"

GtkWidget *toast;
guint toast_timer;
// The number of a toast with buttons, which the app hears back with a click or the end of it.
static uint32_t offered;
static gboolean offering;
static guint patience;

static void report(uint32_t what) { enqueue(61 | (offered << 2 | what) << 8); }

void place_toast(void) {
    if (!toast) return;
    GtkRequisition size;
    gtk_widget_get_preferred_size(toast, NULL, &size);
    GdkDisplay *display = gtk_widget_get_display(window);
    gboolean anchored = gtk_widget_get_visible(window);
    int x = 0, y = 0;
    if (anchored) gtk_window_get_position(GTK_WINDOW(window), &x, &y);
    else gdk_device_get_position(gdk_seat_get_pointer(gdk_display_get_default_seat(display)), NULL, &x, &y);
    GdkRectangle area;
    gdk_monitor_get_workarea(gdk_display_get_monitor_at_point(display, x, y), &area);
    if (anchored) {
        x += (WIDTH - size.width) / 2;
        y = MIN(y + (compact ? COMPACT_HEIGHT : HEIGHT) + TOAST_GAP, area.y + area.height - size.height - TOAST_GAP);
    } else {
        x = area.x + (area.width - size.width) / 2;
        y = area.y + area.height - size.height - 48;
    }
    gtk_window_move(GTK_WINDOW(toast), x, y);
}

static gboolean dismiss_toast(gpointer data) {
    (void)data;
    toast_timer = 0;
    g_clear_pointer(&toast, gtk_widget_destroy);
    return G_SOURCE_REMOVE;
}

static gboolean expire_toast(gpointer data) {
    if (offering) report(3);
    offering = FALSE;
    return dismiss_toast(data);
}

static void choose(GtkWidget *button, gpointer index) {
    (void)button;
    if (!offering) return;
    offering = FALSE;
    report(GPOINTER_TO_UINT(index));
}

// Waits while the pointer is on it, so a button never leaves from under it.
static gboolean hover_toast(GtkWidget *widget, GdkEventCrossing *event, gpointer data) {
    (void)widget;
    (void)data;
    if (event->detail == GDK_NOTIFY_INFERIOR || !patience) return FALSE;
    g_clear_handle_id(&toast_timer, g_source_remove);
    if (event->type == GDK_LEAVE_NOTIFY) toast_timer = g_timeout_add(2500, expire_toast, NULL);
    return FALSE;
}

void bc_toast(uint32_t tone, const uint8_t *text, size_t len, const uint8_t *choices, size_t clen, uint32_t number) {
    offering = FALSE;
    g_clear_handle_id(&toast_timer, g_source_remove);
    dismiss_toast(NULL);
    if (len && tone == 3) gtk_settings_reset_property(gtk_settings_get_default(), "gtk-enable-animations");
    else g_object_set(gtk_settings_get_default(), "gtk-enable-animations", FALSE, NULL);
    if (!len) return;
    toast = gtk_window_new(GTK_WINDOW_POPUP);
    gtk_widget_set_name(toast, "toast");
    gtk_window_set_type_hint(GTK_WINDOW(toast), GDK_WINDOW_TYPE_HINT_NOTIFICATION);
    gtk_window_set_accept_focus(GTK_WINDOW(toast), FALSE);
#ifdef GDK_WINDOWING_X11
    if (!GDK_IS_X11_DISPLAY(gdk_display_get_default()))
#endif
        gtk_window_set_transient_for(GTK_WINDOW(toast), GTK_WINDOW(window));
    GtkWidget *body = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_name(body, "toast-body");
    GdkVisual *visual = gdk_screen_get_rgba_visual(gdk_screen_get_default());
    if (visual && gdk_screen_is_composited(gdk_screen_get_default())) {
        gtk_widget_set_visual(toast, visual);
        gtk_style_context_add_class(gtk_widget_get_style_context(body), "rounded");
    }
    gtk_container_add(GTK_CONTAINER(toast), body);
    if (tone == 3) {
        GtkWidget *spinner = gtk_spinner_new();
        gtk_widget_set_size_request(spinner, 16, 16);
        gtk_spinner_start(GTK_SPINNER(spinner));
        pack(body, spinner, FALSE);
    } else if (tone) {
        GtkWidget *mark = label(tone == 1 ? "✓" : "✕", "mark");
        gtk_style_context_add_class(gtk_widget_get_style_context(mark), tone == 1 ? "success" : "failure");
        gtk_label_set_xalign(GTK_LABEL(mark), 0.5);
        gtk_widget_set_valign(mark, GTK_ALIGN_CENTER);
        pack(body, mark, FALSE);
    }
    g_autofree char *message = string(text, len);
    GtkWidget *line = label(g_strdelimit(message, "\n", ' '), "message");
    gtk_label_set_single_line_mode(GTK_LABEL(line), FALSE);
    gtk_label_set_line_wrap(GTK_LABEL(line), TRUE);
    gtk_label_set_lines(GTK_LABEL(line), 2);
    gtk_label_set_max_width_chars(GTK_LABEL(line), TOAST_CHARS);
    pack(body, line, FALSE);
    if (clen) {
        g_autofree char *titles = string(choices, clen);
        g_auto(GStrv) parts = g_strsplit(titles, "\n", 2);
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        gtk_style_context_add_class(gtk_widget_get_style_context(row), "choices");
        for (guint i = 0; parts[i]; i++) {
            GtkWidget *button = gtk_button_new_with_label(parts[i]);
            GtkWidget *title = gtk_bin_get_child(GTK_BIN(button));
            gtk_label_set_ellipsize(GTK_LABEL(title), PANGO_ELLIPSIZE_END);
            gtk_label_set_max_width_chars(GTK_LABEL(title), 20);
            gtk_widget_set_can_focus(button, FALSE);
            gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
            g_signal_connect(button, "clicked", G_CALLBACK(choose), GUINT_TO_POINTER(i));
            pack(row, button, FALSE);
        }
        pack(body, row, FALSE);
        gtk_style_context_add_class(gtk_widget_get_style_context(body), "offers");
        gtk_widget_add_events(toast, GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
        g_signal_connect(toast, "enter-notify-event", G_CALLBACK(hover_toast), NULL);
        g_signal_connect(toast, "leave-notify-event", G_CALLBACK(hover_toast), NULL);
    }
    gtk_widget_show_all(body);
    int width;
    // Long buttons take their room from the text, so the toast is never wider than the launcher.
    for (int chars = TOAST_CHARS; chars > 20; chars--) {
        gtk_widget_get_preferred_width(body, NULL, &width);
        if (width <= WIDTH) break;
        gtk_label_set_max_width_chars(GTK_LABEL(line), chars);
    }
    gtk_widget_get_preferred_width(line, NULL, &width);
    gtk_widget_set_size_request(line, width, -1);
    place_toast();
    gtk_widget_show(toast);
    if (!clen) {
        cairo_region_t *none = cairo_region_create();
        gtk_widget_input_shape_combine_region(toast, none);
        cairo_region_destroy(none);
    }
    offering = clen > 0;
    offered = number;
    patience = tone == 3 ? 0 : clen || tone == 2 ? 5000 : 2500;
    if (patience) toast_timer = g_timeout_add(patience, expire_toast, NULL);
}
