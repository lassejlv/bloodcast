#include "launcher.h"

GtkWidget *toast;
guint toast_timer;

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

void bc_toast(uint32_t tone, const uint8_t *text, size_t len) {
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
    gtk_widget_show_all(body);
    int width;
    gtk_widget_get_preferred_width(line, NULL, &width);
    gtk_widget_set_size_request(line, width, -1);
    place_toast();
    gtk_widget_show(toast);
    cairo_region_t *none = cairo_region_create();
    gtk_widget_input_shape_combine_region(toast, none);
    cairo_region_destroy(none);
    if (tone != 3) toast_timer = g_timeout_add(tone == 2 ? 5000 : 2500, dismiss_toast, NULL);
}
