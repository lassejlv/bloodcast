#include "launcher.h"
#include <gio/gdesktopappinfo.h>
#include <string.h>

static GtkWidget *store_row;
uint32_t layout, selected_item;
static unsigned int columns;
static gboolean has_preview;
static gboolean scroll_pending;

static void set_text(GtkWidget *widget, const uint8_t *text, size_t len) {
    g_autofree char *value = string(text, len);
    gtk_label_set_text(GTK_LABEL(widget), value);
}

void heading(GtkListBoxRow *row, GtkListBoxRow *before, gpointer data) {
    (void)before;
    (void)data;
    const char *text = g_object_get_data(G_OBJECT(row), "group");
    if (text && !gtk_list_box_row_get_header(row))
        gtk_list_box_row_set_header(row, label(text, "heading"));
}

static uint32_t row_index(GtkListBoxRow *row) {
    return GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(row), "index"));
}

void activate(GtkListBox *box, GtkListBoxRow *row, gpointer data) {
    (void)box;
    (void)data;
    enqueue(12 + (row_index(row) << 8));
    gtk_entry_grab_focus_without_selecting(GTK_ENTRY(entry));
}

void select_result(GtkListBox *box, GtkListBoxRow *row, gpointer data) {
    (void)box;
    (void)data;
    if ((layout == 2 || extension_split()) && row && !updating) {
        enqueue(14 | (row_index(row) << 8));
        gtk_entry_grab_focus_without_selecting(GTK_ENTRY(entry));
    }
}

static GtkWidget *selected_tile(void) {
    g_autoptr(GList) selected = gtk_flow_box_get_selected_children(GTK_FLOW_BOX(grid));
    return selected ? selected->data : NULL;
}

void tile_activated(GtkFlowBox *box, GtkFlowBoxChild *tile, gpointer data) {
    (void)box;
    (void)data;
    static uint32_t last_index, last_time;
    uint32_t index = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(tile), "index"));
    uint32_t now = gtk_get_current_event_time();
    int interval;
    g_object_get(gtk_settings_get_default(), "gtk-double-click-time", &interval, NULL);
    gboolean activate = last_time && last_index == index && now - last_time <= (uint32_t)interval;
    last_time = activate ? 0 : now;
    last_index = index;
    enqueue((activate ? 12 : 14) | (index << 8));
    gtk_entry_grab_focus_without_selecting(GTK_ENTRY(entry));
}

gboolean context(GtkWidget *widget, GdkEventButton *event, gpointer data) {
    (void)data;
    if (event->button != GDK_BUTTON_SECONDARY) return FALSE;
    if (event->type != GDK_BUTTON_RELEASE) return TRUE;
    GtkWidget *row = widget == grid
        ? GTK_WIDGET(gtk_flow_box_get_child_at_pos(GTK_FLOW_BOX(widget), (int)event->x, (int)event->y))
        : GTK_WIDGET(gtk_list_box_get_row_at_y(GTK_LIST_BOX(widget), (int)event->y));
    if (row) enqueue(15 | (GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(row), "index")) << 8));
    return TRUE;
}

void reveal(GtkWidget *widget, GtkAllocation *allocation, gpointer data) {
    (void)allocation;
    (void)data;
    if (!scroll_pending) return;
    scroll_pending = FALSE;
    GtkWidget *row = layout == 3 ? selected_tile() : GTK_WIDGET(gtk_list_box_get_selected_row(GTK_LIST_BOX(list)));
    GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(widget));
    if (row && (layout == 3 || gtk_list_box_row_get_index(GTK_LIST_BOX_ROW(row)) > 0)) {
        GtkAllocation bounds;
        gtk_widget_get_allocation(row, &bounds);
        gtk_adjustment_clamp_page(adj, bounds.y, bounds.y + bounds.height);
    } else {
        gtk_adjustment_set_value(adj, 0);
    }
}

static void placeholder(cairo_t *cr, double x, double y, double w, double h, double r) {
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI_2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI_2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI_2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI_2);
    cairo_close_path(cr);
}

gboolean draw_skeleton(GtkWidget *view, cairo_t *cr, gpointer data) {
    (void)data;
    GdkRGBA ink;
    gtk_style_context_get_color(gtk_widget_get_style_context(view), GTK_STATE_FLAG_NORMAL, &ink);
    cairo_set_source_rgba(cr, ink.red, ink.green, ink.blue, 0.12);
    int width = gtk_widget_get_allocated_width(view);
    int pitch = layout == 1 ? 54 : 40;
    placeholder(cr, 18, 10, 84, 9, 4.5);
    for (int i = 0; 27 + i * pitch < gtk_widget_get_allocated_height(view); i++) {
        int y = 27 + i * pitch + pitch / 2;
        placeholder(cr, 17, y - 12, 24, 24, 6);
        placeholder(cr, 53, y - (layout == 1 ? 14 : 5), 88 + (i * 47) % 105, 10, 5);
        if (layout == 1) {
            placeholder(cr, 53, y + 6, 300 + (i * 113) % 200, 8, 4);
            placeholder(cr, width - 36, y - 8, 16, 16, 8);
        }
        placeholder(cr, width - 112, y - 4, 55, 8, 4);
    }
    cairo_fill(cr);
    return TRUE;
}

void bc_begin(uint32_t light, uint32_t glass, uint32_t back, const uint8_t *query, size_t qlen,
              const uint8_t *placeholder, size_t plen, const uint8_t *filter, size_t flen) {
    (void)glass;
    theme(light != 0);
    g_autofree char *text = string(query, qlen);
    if (strcmp(gtk_entry_get_text(GTK_ENTRY(entry)), text)) {
        updating = TRUE;
        gtk_entry_set_text(GTK_ENTRY(entry), text);
        gtk_editable_set_position(GTK_EDITABLE(entry), -1);
        updating = FALSE;
    }
    set_text(hint, placeholder, plen);
    gtk_widget_set_visible(back_button, back != 0);
    set_text(filter_label, filter, flen);
    gtk_widget_set_visible(filter_button, flen != 0);
    layout = 0;
    has_preview = FALSE;
    store_row = NULL;
    gtk_container_foreach(GTK_CONTAINER(list), remove_child, NULL);
    gtk_container_foreach(GTK_CONTAINER(grid), remove_child, NULL);
}

static void set_reader(const uint8_t *text, size_t len) {
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(reader));
    gtk_text_buffer_set_text(buffer, len ? (const char *)text : "", len);
    gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(detail)), 0);
}

void bc_layout(uint32_t mode, const uint8_t *title, size_t tl, const uint8_t *preview, size_t pl,
               const uint8_t *meta, size_t ml) {
    gtk_image_clear(GTK_IMAGE(thumbnail));
    gtk_widget_hide(thumbnail);
    gtk_widget_show(detail);
    layout = mode;
    if (mode == 3) {
        columns = ml == 1 && *meta >= '2' && *meta <= '8' ? *meta - '0' : 4;
        gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(grid), columns);
        gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(grid), columns);
    }
    has_preview = mode == 2 && (tl || pl || ml);
    if (has_preview) {
        set_text(preview_title, title, tl);
        set_text(preview_meta, meta, ml);
        set_reader(preview, pl);
    }
}

GdkPixbuf *preview_png(const uint8_t *data, size_t len) {
    static const uint8_t header[] = {137,80,78,71,13,10,26,10,0,0,0,13,'I','H','D','R'};
    if (len < 33 || len > RICH_LIMIT || memcmp(data, header, sizeof header)) return NULL;
    uint32_t w, h;
    memcpy(&w, data + 16, 4);
    memcpy(&h, data + 20, 4);
    w = GUINT32_FROM_BE(w);
    h = GUINT32_FROM_BE(h);
    if (!w || !h || w > 16384 || h > 16384 || (uint64_t)w * h > 16777216) return NULL;
    g_autoptr(GdkPixbufLoader) loader = gdk_pixbuf_loader_new_with_type("png", NULL);
    if (!loader) return NULL;
    double ratio = MIN(1.0, MIN(370.0 / w, 268.0 / h));
    gdk_pixbuf_loader_set_size(loader, MAX(1, (int)(w * ratio)), MAX(1, (int)(h * ratio)));
    gboolean ok = gdk_pixbuf_loader_write(loader, data, len, NULL);
    if (!gdk_pixbuf_loader_close(loader, NULL) || !ok) return NULL;
    GdkPixbuf *pixels = gdk_pixbuf_loader_get_pixbuf(loader);
    return pixels ? g_object_ref(pixels) : NULL;
}

void bc_thumbnail(const uint8_t *data, size_t len) {
    if (layout != 2) return;
    g_autoptr(GdkPixbuf) pixels = preview_png(data, len);
    if (!pixels) return;
    has_preview = TRUE;
    gtk_image_set_from_pixbuf(GTK_IMAGE(thumbnail), pixels);
    gtk_widget_hide(detail);
    gtk_widget_show(thumbnail);
}

static GtkWidget *icon_widget(const char *path, uint32_t rgb) {
    GtkIconTheme *icons = gtk_icon_theme_get_default();
    GtkWidget *image = gtk_image_new();
    gtk_widget_set_valign(image, GTK_ALIGN_CENTER);
    gtk_style_context_add_class(gtk_widget_get_style_context(image), "icon");
    if (rgb) {
        g_autofree char *rules = g_strdup_printf("image { background-color:#%06x; }", rgb & 0xffffff);
        g_autoptr(GtkCssProvider) color = gtk_css_provider_new();
        gtk_css_provider_load_from_data(color, rules, -1, NULL);
        gtk_style_context_add_provider(gtk_widget_get_style_context(image), GTK_STYLE_PROVIDER(color),
                                       GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    }
    int size = layout == 3 ? (rgb ? 32 : 48) : (rgb ? 17 : 24);
    if (layout == 3) gtk_widget_set_size_request(image, 48, 48);
    int scale = gtk_widget_get_scale_factor(window);
    g_autoptr(GdkPixbuf) pixels = NULL;
    if (rgb || strchr(path, '/')) {
        if (layout == 1 || rgb || g_str_has_suffix(path, ".png") || g_str_has_suffix(path, ".svg") ||
            g_str_has_suffix(path, ".xpm") || g_str_has_suffix(path, ".ico") ||
            g_str_has_suffix(path, ".jpg") || g_str_has_suffix(path, ".jpeg"))
            pixels = gdk_pixbuf_new_from_file_at_scale(path, size * scale, size * scale, TRUE, NULL);
        if (!pixels && !rgb) {
            g_autoptr(GDesktopAppInfo) app = g_str_has_suffix(path, ".desktop")
                ? g_desktop_app_info_new_from_filename(path) : NULL;
            g_autoptr(GFileInfo) info = NULL;
            GIcon *icon = app ? g_app_info_get_icon(G_APP_INFO(app)) : NULL;
            if (!icon) {
                g_autoptr(GFile) file = g_file_new_for_path(path);
                info = g_file_query_info(file, G_FILE_ATTRIBUTE_STANDARD_ICON, 0, NULL, NULL);
                if (info) icon = g_file_info_get_icon(info);
            }
            if (icon) {
                gtk_image_set_from_gicon(GTK_IMAGE(image), icon, GTK_ICON_SIZE_LARGE_TOOLBAR);
                gtk_image_set_pixel_size(GTK_IMAGE(image), size);
                return image;
            }
        }
    } else if (*path) {
        pixels = gtk_icon_theme_load_icon_for_scale(icons, path, size, scale, GTK_ICON_LOOKUP_FORCE_SIZE, NULL);
    }
    if (pixels) {
        cairo_surface_t *surface = gdk_cairo_surface_create_from_pixbuf(pixels, scale, NULL);
        gtk_image_set_from_surface(GTK_IMAGE(image), surface);
        cairo_surface_destroy(surface);
    } else {
        gtk_image_set_from_icon_name(GTK_IMAGE(image), "application-x-executable", GTK_ICON_SIZE_LARGE_TOOLBAR);
        gtk_image_set_pixel_size(GTK_IMAGE(image), size);
    }
    return image;
}

void bc_row(uint32_t index, const uint8_t *group, size_t glen, const uint8_t *title, size_t tlen,
            const uint8_t *sub, size_t slen, const uint8_t *meta, size_t mlen,
            const uint8_t *icon, size_t ilen, uint32_t rgb) {
    gboolean tile = layout == 3;
    GtkWidget *row = tile ? gtk_flow_box_child_new() : gtk_list_box_row_new();
    gtk_widget_set_can_focus(row, FALSE);
    if (glen) g_object_set_data_full(G_OBJECT(row), "group", string(group, glen), g_free);
    g_object_set_data(G_OBJECT(row), "index", GUINT_TO_POINTER(index));
    if (tile ? extension_tile(row, index, columns) : extension_row(row, index)) {
        gtk_widget_show_all(row);
        gtk_container_add(GTK_CONTAINER(tile ? grid : list), row);
        return;
    }
    GtkWidget *box = gtk_box_new(tile ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL, tile ? 9 : 8);
    gtk_container_add(GTK_CONTAINER(row), box);
    g_autofree char *path = string(icon, ilen);
    GtkWidget *image = icon_widget(path, rgb);
    pack(box, image, FALSE);
    GtkWidget *name = label("", "name");
    set_text(name, title, tlen);
    if (tile) {
        gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
        gtk_widget_set_halign(image, GTK_ALIGN_CENTER);
        gtk_label_set_xalign(GTK_LABEL(name), 0.5);
        pack(box, name, FALSE);
        gtk_widget_show_all(row);
        gtk_container_add(GTK_CONTAINER(grid), row);
        return;
    }
    GtkWidget *titles = box;
    if (layout == 1) {
        store_row = row;
        gtk_widget_set_size_request(row, -1, 54);
        titles = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
        gtk_widget_set_valign(titles, GTK_ALIGN_CENTER);
        pack(box, titles, TRUE);
    }
    pack(titles, name, !slen);
    if (slen) {
        GtkWidget *subtitle = label("", layout == 1 ? "meta" : "muted");
        set_text(subtitle, sub, slen);
        pack(titles, subtitle, TRUE);
    }
    if (mlen) {
        GtkWidget *suffix = label("", "meta");
        set_text(suffix, meta, mlen);
        pack(box, suffix, FALSE);
    }
    gtk_widget_show_all(row);
    gtk_container_add(GTK_CONTAINER(list), row);
}

void bc_accessory(uint32_t index, const uint8_t *avatar, size_t alen) {
    if (!store_row || row_index(GTK_LIST_BOX_ROW(store_row)) != index) return;
    GtkWidget *image = gtk_image_new();
    gtk_widget_set_size_request(image, 16, 16);
    gtk_widget_set_margin_start(image, 4);
    gtk_widget_set_valign(image, GTK_ALIGN_CENTER);
    pack(gtk_bin_get_child(GTK_BIN(store_row)), image, FALSE);
    gtk_widget_show(image);
    if (!alen) return;
    g_autofree char *path = string(avatar, alen);
    int scale = gtk_widget_get_scale_factor(window);
    int size = 16 * scale;
    g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new_from_file_at_scale(path, size * 2, size * 2, TRUE, NULL);
    if (!pixels) return;
    int w = gdk_pixbuf_get_width(pixels), h = gdk_pixbuf_get_height(pixels);
    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, size, size);
    cairo_t *cr = cairo_create(surface);
    cairo_arc(cr, size / 2, size / 2, size / 2, 0, 2 * G_PI);
    cairo_clip(cr);
    cairo_translate(cr, size / 2, size / 2);
    double factor = (double)size / MIN(w, h);
    cairo_scale(cr, factor, factor);
    gdk_cairo_set_source_pixbuf(cr, pixels, -w / 2.0, -h / 2.0);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_set_device_scale(surface, scale, scale);
    gtk_image_set_from_surface(GTK_IMAGE(image), surface);
    cairo_surface_destroy(surface);
}

void bc_end(uint32_t selected, const uint8_t *status, size_t slen, const uint8_t *action, size_t alen,
            const uint8_t *text, size_t dlen, uint32_t loading) {
    selected_item = selected;
    if (store_mark) gtk_widget_set_visible(store_mark, layout == 1);
    gtk_widget_set_visible(gtk_widget_get_parent(status_label), slen != 0);
    set_text(status_label, status, slen);
    set_text(action_label, action, alen);
    gtk_widget_set_visible(primary, alen != 0);
    gtk_widget_set_visible(actions, alen != 0);
    if (gtk_widget_get_visible(content) == compact) {
        gtk_widget_set_visible(content, !compact);
        gtk_widget_set_visible(footer, !compact);
        gtk_window_set_default_size(GTK_WINDOW(window), WIDTH, compact ? COMPACT_HEIGHT : HEIGHT);
        gtk_window_resize(GTK_WINDOW(window), WIDTH, compact ? COMPACT_HEIGHT : HEIGHT);
        place_toast();
    }
    gboolean split = has_preview && !dlen && gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), 0);
    gboolean panel = extension_split();
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(list), layout != 2 && !panel);
    gtk_box_set_child_packing(GTK_BOX(content), results, !split && !panel, TRUE, 0, GTK_PACK_START);
    gtk_widget_set_size_request(results, panel ? SPLIT_WIDTH : split ? WIDTH * 42 / 100 : -1, -1);
    GtkStyleContext *pane = gtk_widget_get_style_context(preview_box);
    if (split) gtk_style_context_add_class(pane, "preview");
    else gtk_style_context_remove_class(pane, "preview");
    gtk_widget_set_visible(preview_title, split && *gtk_label_get_text(GTK_LABEL(preview_title)));
    gtk_widget_set_visible(preview_meta, split && *gtk_label_get_text(GTK_LABEL(preview_meta)));
    if (dlen) {
        gtk_widget_hide(thumbnail);
        gtk_widget_show(detail);
        set_reader(text, dlen);
    } else if (layout == 3) {
        updating = TRUE;
        for (int i = 0;; i++) {
            GtkFlowBoxChild *tile = gtk_flow_box_get_child_at_index(GTK_FLOW_BOX(grid), i);
            if (!tile) break;
            if (GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(tile), "index")) == selected) {
                gtk_flow_box_select_child(GTK_FLOW_BOX(grid), tile);
                break;
            }
        }
        updating = FALSE;
        scroll_pending = TRUE;
        gtk_widget_queue_resize(grid_scroll);
    } else {
        for (int i = 0;; i++) {
            GtkListBoxRow *row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), i);
            if (!row || row_index(row) == selected) {
                updating = TRUE;
                gtk_list_box_select_row(GTK_LIST_BOX(list), row);
                updating = FALSE;
                break;
            }
        }
        scroll_pending = TRUE;
        gtk_widget_queue_resize(results);
        if (gtk_widget_has_focus(reader)) gtk_entry_grab_focus_without_selecting(GTK_ENTRY(entry));
    }
    gboolean drawn = extension_page(loading || compact);
    gtk_widget_set_visible(skeleton, loading);
    gtk_widget_set_visible(results, !drawn && !loading && !dlen && layout != 3);
    gtk_widget_set_visible(grid_scroll, !drawn && !loading && !dlen && layout == 3);
    gtk_widget_set_visible(preview_box, !drawn && (split || dlen != 0));
}

void bc_select(uint32_t selected, const uint8_t *status, size_t slen, const uint8_t *action, size_t alen) {
    bc_end(selected, status, slen, action, alen, NULL, 0, 0);
}

static gboolean menu_key(GtkWidget *widget, GdkEventKey *event, gpointer data) {
    (void)data;
    if (!extension_shortcut(event)) return FALSE;
    gtk_menu_popdown(GTK_MENU(widget));
    gtk_menu_shell_deactivate(GTK_MENU_SHELL(widget));
    return TRUE;
}

void bc_action(uint32_t index, const uint8_t *label, size_t len, uint32_t filter) {
    if (!menu) {
        menu = gtk_menu_new();
        gtk_widget_set_name(menu, "action-menu");
        gtk_style_context_add_provider(gtk_widget_get_style_context(menu), GTK_STYLE_PROVIDER(style),
                                       GTK_STYLE_PROVIDER_PRIORITY_USER + 1);
        gtk_menu_attach_to_widget(GTK_MENU(menu), window, NULL);
        g_signal_connect(menu, "key-press-event", G_CALLBACK(menu_key), NULL);
        g_signal_connect(menu, "selection-done", G_CALLBACK(gtk_widget_destroy), NULL);
        g_signal_connect(menu, "destroy", G_CALLBACK(gtk_widget_destroyed), &menu);
    }
    g_autofree char *text = string(label, len);
    GtkWidget *item = menu_item(text, index, filter);
    g_signal_connect(item, "activate", G_CALLBACK(clicked), GUINT_TO_POINTER((filter ? 32 : 13) + (index << 8)));
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
}

void bc_menu(uint32_t filter) {
    if (!menu) return;
    gtk_widget_show_all(menu);
    GdkEvent *trigger = gdk_event_new(GDK_BUTTON_PRESS);
    trigger->button.window = g_object_ref(gtk_widget_get_window(window));
    trigger->button.time = gtk_get_current_event_time();
    gdk_event_set_device(trigger, gdk_seat_get_pointer(gdk_display_get_default_seat(gdk_display_get_default())));
    if (filter) gtk_menu_popup_at_widget(GTK_MENU(menu), filter_button, GDK_GRAVITY_SOUTH_EAST, GDK_GRAVITY_NORTH_EAST, trigger);
    else gtk_menu_popup_at_widget(GTK_MENU(menu), actions, GDK_GRAVITY_NORTH_EAST, GDK_GRAVITY_SOUTH_EAST, trigger);
    gdk_event_free(trigger);
}
