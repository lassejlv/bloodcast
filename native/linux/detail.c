#include "launcher.h"
#include <string.h>

enum { SIDE_WIDTH = 240, INSET = 18 };

GtkWidget *pane, *empty;
static GtkWidget *main_scroll, *side_scroll, *side_rule, *list_rule;
static JsonNode *shown;
static gboolean shown_light, shown_split;

static GtkWidget *tag_lines(JsonArray *tags, int room, gboolean stacked) {
    GtkWidget *lines = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5), *line = NULL;
    int used = 0;
    for (unsigned int i = 0; i < array_size(tags); i++) {
        JsonObject *tag = object_at(tags, i);
        int width = MIN(room, accessory_width(tag, TRUE));
        if (!line || (used && used + width > room)) {
            line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
            gtk_widget_set_halign(line, stacked ? GTK_ALIGN_START : GTK_ALIGN_END);
            pack(lines, line, FALSE);
            used = 0;
        }
        pack(line, chip(tag), FALSE);
        used += width + 5;
    }
    return lines;
}

static GtkWidget *fact(JsonObject *entry, int room, gboolean stacked) {
    const char *type = text_member(entry, "type"), *text = text_member(entry, "text");
    if (!strcmp(type, "tags")) return tag_lines(array_member(entry, "tags"), room, stacked);
    g_autofree char *plain = g_markup_escape_text(text, -1);
    if (!strcmp(type, "link")) {
        const char *target = text_member(entry, "target");
        g_autofree char *link = g_markup_escape_text(target, -1), *markup = g_strdup_printf("<a href=\"%s\">%s ↗</a>", link, plain);
        GtkWidget *widget = wrapped(markup, "fact");
        gtk_widget_set_tooltip_text(widget, target);
        return widget;
    }
    JsonObject *image = object_member(entry, "image");
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
    if (image) pack(row, picture(image, 16, 16, PICTURE_ICON, ink(0.62)), FALSE);
    if (!*text) return row;
    GtkWidget *value = wrapped(plain, "fact");
    GdkRGBA color;
    if (view_color(member(entry, "color"), &color)) color_label(value, &color);
    gtk_label_set_lines(GTK_LABEL(value), 6);
    gtk_label_set_ellipsize(GTK_LABEL(value), PANGO_ELLIPSIZE_END);
    pack(row, value, FALSE);
    return row;
}

// Names above their values in a narrow column, or beside them under the text.
static GtkWidget *metadata(JsonArray *entries, int width, gboolean stacked) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    for (unsigned int i = 0; i < array_size(entries); i++) {
        JsonObject *entry = object_at(entries, i);
        if (!strcmp(text_member(entry, "type"), "separator")) {
            GtkWidget *rule = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
            gtk_widget_set_margin_bottom(rule, stacked ? 12 : 9);
            pack(box, rule, FALSE);
            continue;
        }
        GtkWidget *row = gtk_box_new(stacked ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL, stacked ? 3 : 16);
        GtkWidget *name = label(text_member(entry, "title"), "meta"), *value = fact(entry, stacked ? width : width * 55 / 100, stacked);
        gtk_widget_set_valign(name, GTK_ALIGN_START);
        pack(row, name, FALSE);
        if (stacked) gtk_widget_set_halign(value, GTK_ALIGN_START);
        if (stacked) pack(row, value, FALSE);
        else gtk_box_pack_end(GTK_BOX(row), value, FALSE, FALSE, 0);
        gtk_widget_set_margin_bottom(row, stacked ? 12 : 9);
        pack(box, row, FALSE);
    }
    return box;
}

static void fill(GtkWidget *scroll, GtkWidget *child) {
    GtkWidget *old = gtk_bin_get_child(GTK_BIN(scroll));
    if (old) gtk_widget_destroy(old);
    gtk_widget_set_margin_start(child, INSET);
    gtk_widget_set_margin_end(child, INSET);
    gtk_widget_set_margin_top(child, 14);
    gtk_widget_set_margin_bottom(child, 14);
    gtk_container_add(GTK_CONTAINER(scroll), child);
    gtk_widget_show_all(child);
}

void build_detail(void) {
    pane = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    main_scroll = gtk_scrolled_window_new(NULL, NULL);
    side_scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(main_scroll), GTK_POLICY_EXTERNAL, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(side_scroll), GTK_POLICY_EXTERNAL, GTK_POLICY_AUTOMATIC);
    side_rule = gtk_separator_new(GTK_ORIENTATION_VERTICAL);
    list_rule = gtk_separator_new(GTK_ORIENTATION_VERTICAL);
    gtk_widget_set_size_request(side_scroll, SIDE_WIDTH, -1);
    pack(pane, list_rule, FALSE);
    pack(pane, main_scroll, TRUE);
    pack(pane, side_rule, FALSE);
    pack(pane, side_scroll, FALSE);
    empty = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_valign(empty, GTK_ALIGN_CENTER);
}

// Keeps its place when the same page changes, and starts at the top of another one. A full page has its metadata in a
// column of its own, and the panel beside a list has it under the text.
void show_detail(JsonObject *detail, gboolean split) {
    g_autoptr(JsonObject) nothing = detail ? NULL : json_object_new();
    if (!detail) detail = nothing;
    JsonObject *before = shown ? json_node_get_object(shown) : NULL;
    JsonNode *text = member(detail, "markdown"), *old = member(before, "markdown");
    const char *page = text_member(detail, "page");
    g_autoptr(JsonNode) next = json_node_new(JSON_NODE_OBJECT);
    json_node_set_object(next, detail);
    if (shown && shown_light == light_theme && shown_split == split && json_node_equal(next, shown)) return;
    gboolean same = (*page && !strcmp(page, text_member(before, "page"))) || (text && old && json_node_equal(text, old));
    GtkAdjustment *place = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(main_scroll));
    double at = same ? gtk_adjustment_get_value(place) : 0;
    JsonArray *facts = array_member(detail, "metadata");
    gboolean beside = !split && array_size(facts) > 0;
    int room = WIDTH - (split ? SPLIT_WIDTH + 1 : beside ? SIDE_WIDTH + 1 : 0) - 2 * INSET;
    GtkWidget *words = markdown(array_member(detail, "markdown"), room);
    if (split && array_size(facts)) pack(words, metadata(facts, room, FALSE), FALSE);
    fill(main_scroll, words);
    if (beside) fill(side_scroll, metadata(facts, SIDE_WIDTH - 2 * INSET, TRUE));
    gtk_widget_set_visible(side_scroll, beside);
    gtk_widget_set_visible(side_rule, beside);
    gtk_widget_set_visible(list_rule, split);
    gtk_widget_show(main_scroll);
    // The new content has to be measured before the old place exists in it.
    gtk_adjustment_configure(place, at, 0, MAX(gtk_adjustment_get_upper(place), at + gtk_adjustment_get_page_size(place)),
                             gtk_adjustment_get_step_increment(place), gtk_adjustment_get_page_increment(place), gtk_adjustment_get_page_size(place));
    g_clear_pointer(&shown, json_node_unref);
    shown = g_steal_pointer(&next);
    shown_light = light_theme;
    shown_split = split;
}

void clear_detail(void) { g_clear_pointer(&shown, json_node_unref); }

void show_empty(JsonObject *about) {
    gtk_container_foreach(GTK_CONTAINER(empty), remove_child, NULL);
    JsonObject *image = object_member(about, "image");
    if (image) pack(empty, picture(image, 56, 56, PICTURE_ICON, ink(0.62)), FALSE);
    GtkWidget *title = label(text_member(about, "title"), "h3");
    gtk_widget_set_halign(title, GTK_ALIGN_CENTER);
    pack(empty, title, FALSE);
    if (*text_member(about, "text")) {
        g_autofree char *plain = g_markup_escape_text(text_member(about, "text"), -1);
        GtkWidget *text = wrapped(plain, "quiet");
        gtk_label_set_selectable(GTK_LABEL(text), FALSE);
        gtk_label_set_max_width_chars(GTK_LABEL(text), 56);
        gtk_label_set_justify(GTK_LABEL(text), GTK_JUSTIFY_CENTER);
        gtk_widget_set_halign(text, GTK_ALIGN_CENTER);
        pack(empty, text, FALSE);
    }
    gtk_widget_show_all(empty);
}

gboolean scroll_detail(const GdkEventKey *event) {
    GtkAdjustment *place = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(main_scroll));
    double page = gtk_adjustment_get_page_size(place) - 40, by;
    if (event->state & (GDK_CONTROL_MASK | GDK_MOD1_MASK | GDK_SUPER_MASK)) return FALSE;
    switch (event->keyval) {
        case GDK_KEY_Down: case GDK_KEY_KP_Down: by = 44; break;
        case GDK_KEY_Up: case GDK_KEY_KP_Up: by = -44; break;
        case GDK_KEY_Page_Down: case GDK_KEY_KP_Page_Down: by = page; break;
        case GDK_KEY_Page_Up: case GDK_KEY_KP_Page_Up: by = -page; break;
        case GDK_KEY_space: by = event->state & GDK_SHIFT_MASK ? -page : page; break;
        case GDK_KEY_Home: case GDK_KEY_KP_Home: by = -gtk_adjustment_get_upper(place); break;
        case GDK_KEY_End: case GDK_KEY_KP_End: by = gtk_adjustment_get_upper(place); break;
        default: return FALSE;
    }
    gtk_adjustment_set_value(place, gtk_adjustment_get_value(place) + by);
    return TRUE;
}
