#include "launcher.h"
#include <string.h>

// Draws the blocks the bridge made from markdown with labels, boxes and grids, so text wraps, can be selected and
// has real links.

enum { STRONG = 1, ITALIC = 2, STRUCK = 4, CODE = 8 };

// A piece of a paragraph: text with its styles, or a picture.
typedef struct {
    char *text, *link;
    JsonObject *image;
    unsigned int styles;
} Run;

typedef struct {
    GtkWidget *box;
    int width;
    const char *class;
    double align;
} Flow;

static void blocks(Flow flow, JsonArray *nodes, unsigned int from, int gap);

static JsonArray *node_at(JsonArray *array, unsigned int index) {
    JsonNode *node = index < array_size(array) ? json_array_get_element(array, index) : NULL;
    return node && JSON_NODE_HOLDS_ARRAY(node) ? json_node_get_array(node) : NULL;
}

static const char *tag_of(JsonArray *node) { return array_size(node) ? node_text(json_array_get_element(node, 0)) : ""; }

static gboolean is_heading(const char *tag) { return strlen(tag) == 2 && *tag == 'h' && g_ascii_isdigit(tag[1]); }

static gboolean is_block(const char *tag) {
    static const char *const names[] = {"p", "ul", "ol", "li", "pre", "blockquote", "hr", "table", "div", NULL};
    return is_heading(tag) || g_strv_contains(names, tag);
}

static gboolean opens(const char *link) {
    g_autofree char *scheme = g_uri_parse_scheme(link);
    return scheme && (!g_ascii_strcasecmp(scheme, "https") || !g_ascii_strcasecmp(scheme, "http") || !g_ascii_strcasecmp(scheme, "mailto"));
}

// Extensions write these links, so only ones for a browser or a mail app open.
static gboolean follow(GtkWidget *widget, const char *link, gpointer data) {
    (void)widget;
    (void)data;
    if (opens(link)) gtk_show_uri_on_window(GTK_WINDOW(window), link, gtk_get_current_event_time(), NULL);
    return TRUE;
}

static gboolean follow_picture(GtkWidget *widget, GdkEventButton *event, gpointer link) {
    return event->button == GDK_BUTTON_PRIMARY && follow(widget, link, NULL);
}

static void free_run(gpointer data) {
    Run *run = data;
    g_free(run->text);
    g_free(run->link);
    g_clear_pointer(&run->image, json_object_unref);
    g_free(run);
}

static void add_run(GPtrArray *runs, const char *text, JsonObject *image, unsigned int styles, const char *link) {
    Run *run = g_new0(Run, 1);
    *run = (Run){g_strdup(text), g_strdup(link), image ? json_object_ref(image) : NULL, styles};
    g_ptr_array_add(runs, run);
}

static void inline_node(GPtrArray *runs, JsonNode *node, unsigned int styles, const char *link) {
    if (!JSON_NODE_HOLDS_ARRAY(node)) {
        add_run(runs, node_text(node), NULL, styles, link);
        return;
    }
    JsonArray *array = json_node_get_array(node);
    const char *tag = tag_of(array), *href = text_member(object_at(array, 1), "href");
    if (!strcmp(tag, "br")) add_run(runs, "\n", NULL, styles, link);
    if (!strcmp(tag, "img")) add_run(runs, "", object_at(array, 1), styles, link);
    if (!strcmp(tag, "strong")) styles |= STRONG;
    if (!strcmp(tag, "em")) styles |= ITALIC;
    if (!strcmp(tag, "del")) styles |= STRUCK;
    if (!strcmp(tag, "code")) styles |= CODE;
    if (!strcmp(tag, "a") && opens(href)) link = href;
    for (unsigned int i = 2; i < json_array_get_length(array); i++) inline_node(runs, json_array_get_element(array, i), styles, link);
}

static char *markup(const Run *run, gboolean linked) {
    g_autofree char *text = g_markup_escape_text(run->text, -1), *link = linked && run->link ? g_markup_escape_text(run->link, -1) : NULL;
    return g_strconcat(link ? "<a href=\"" : "", link ? link : "", link ? "\">" : "",
                       run->styles & STRONG ? "<span weight=\"600\">" : "", run->styles & ITALIC ? "<i>" : "", run->styles & STRUCK ? "<s>" : "",
                       run->styles & CODE ? "<span font_family=\"monospace\" size=\"92%\" background=\"#808080\" bgalpha=\"22%\">" : "", text,
                       run->styles & CODE ? "</span>" : "", run->styles & STRUCK ? "</s>" : "", run->styles & ITALIC ? "</i>" : "",
                       run->styles & STRONG ? "</span>" : "", link ? "</a>" : "", NULL);
}

GtkWidget *wrapped(const char *text, const char *class) {
    GtkWidget *widget = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(widget), text);
    gtk_label_set_line_wrap(GTK_LABEL(widget), TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(widget), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_xalign(GTK_LABEL(widget), 0);
    gtk_label_set_selectable(GTK_LABEL(widget), TRUE);
    gtk_label_set_track_visited_links(GTK_LABEL(widget), FALSE);
    gtk_style_context_add_class(gtk_widget_get_style_context(widget), class);
    g_signal_connect(widget, "activate-link", G_CALLBACK(follow), NULL);
    return widget;
}

static void space_lines(GtkWidget *text) {
    PangoAttrList *spacing = pango_attr_list_new();
    pango_attr_list_insert(spacing, pango_attr_line_height_new(1.15));
    gtk_label_set_attributes(GTK_LABEL(text), spacing);
    pango_attr_list_unref(spacing);
}

static GtkWidget *linked_picture(const Run *run, int width) {
    GtkWidget *image = picture(run->image, width, width, PICTURE_NATURAL, ink(1));
    if (!run->link) return image;
    GtkWidget *area = gtk_event_box_new();
    gtk_event_box_set_visible_window(GTK_EVENT_BOX(area), FALSE);
    gtk_container_add(GTK_CONTAINER(area), image);
    gtk_widget_set_tooltip_text(area, run->link);
    g_signal_connect_data(area, "button-release-event", G_CALLBACK(follow_picture), g_strdup(run->link), (GClosureNotify)(void (*)(void))g_free, 0);
    return area;
}

static const char *link_at(GtkWidget *view, double x, double y) {
    int left, top;
    GtkTextIter at;
    gtk_text_view_window_to_buffer_coords(GTK_TEXT_VIEW(view), GTK_TEXT_WINDOW_TEXT, (int)x, (int)y, &left, &top);
    if (!gtk_text_view_get_iter_at_location(GTK_TEXT_VIEW(view), &at, left, top)) return NULL;
    g_autoptr(GSList) tags = gtk_text_iter_get_tags(&at);
    for (GSList *tag = tags; tag; tag = tag->next) {
        const char *link = g_object_get_data(tag->data, "link");
        if (link) return link;
    }
    return NULL;
}

static gboolean press_text(GtkWidget *view, GdkEventButton *event, gpointer data) {
    (void)data;
    const char *link = event->button == GDK_BUTTON_PRIMARY ? link_at(view, event->x, event->y) : NULL;
    return link && follow(view, link, NULL);
}

static gboolean point_text(GtkWidget *view, GdkEventMotion *event, gpointer data) {
    (void)data;
    g_autoptr(GdkCursor) hand = link_at(view, event->x, event->y) ? gdk_cursor_new_from_name(gtk_widget_get_display(view), "pointer") : NULL;
    gdk_window_set_cursor(event->window, hand);
    return FALSE;
}

// Labels can't hold pictures, so a paragraph with some is a text view with the pictures placed in it.
static GtkWidget *illustrated(GPtrArray *runs, const Flow *flow, const char *class) {
    GtkWidget *view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(view), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(view), FALSE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(view), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_justification(GTK_TEXT_VIEW(view), flow->align == 1 ? GTK_JUSTIFY_RIGHT : flow->align ? GTK_JUSTIFY_CENTER : GTK_JUSTIFY_LEFT);
    gtk_widget_set_can_focus(view, FALSE);
    gtk_style_context_add_class(gtk_widget_get_style_context(view), class);
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
    for (guint i = 0; i < runs->len; i++) {
        const Run *run = runs->pdata[i];
        GtkTextIter from, to;
        gtk_text_buffer_get_end_iter(buffer, &to);
        if (run->image) {
            gtk_text_view_add_child_at_anchor(GTK_TEXT_VIEW(view), linked_picture(run, flow->width), gtk_text_buffer_create_child_anchor(buffer, &to));
            continue;
        }
        g_autofree char *text = markup(run, FALSE);
        int start = gtk_text_iter_get_offset(&to);
        gtk_text_buffer_insert_markup(buffer, &to, text, -1);
        if (!run->link) continue;
        GdkRGBA color;
        gdk_rgba_parse(&color, LINK_COLOR);
        GtkTextTag *tag = gtk_text_buffer_create_tag(buffer, NULL, "foreground-rgba", &color, "underline", PANGO_UNDERLINE_SINGLE, NULL);
        g_object_set_data_full(G_OBJECT(tag), "link", g_strdup(run->link), g_free);
        gtk_text_buffer_get_iter_at_offset(buffer, &from, start);
        gtk_text_buffer_apply_tag(buffer, tag, &from, &to);
    }
    // A text view measures its height for the width it had last, which is none at first.
    GtkRequisition size;
    gtk_widget_show_all(view);
    gtk_widget_get_preferred_size(view, &size, NULL);
    gtk_widget_size_allocate(view, &(GtkAllocation){0, 0, flow->width, MAX(1, size.height)});
    g_signal_connect(view, "button-press-event", G_CALLBACK(press_text), NULL);
    g_signal_connect(view, "motion-notify-event", G_CALLBACK(point_text), NULL);
    return view;
}

static void paragraph(GPtrArray *runs, const Flow *flow, const char *class, int gap) {
    gboolean pictures = FALSE;
    while (runs->len) {
        Run *last = runs->pdata[runs->len - 1];
        g_strchomp(last->text);
        if (last->image || *last->text) break;
        g_ptr_array_remove_index(runs, runs->len - 1);
    }
    if (!runs->len) return;
    g_autoptr(GString) text = g_string_new(NULL);
    for (guint i = 0; i < runs->len; i++) {
        g_autofree char *part = markup(runs->pdata[i], TRUE);
        g_string_append(text, part);
        pictures |= ((Run *)runs->pdata[i])->image != NULL;
    }
    GtkWidget *widget;
    if (pictures) widget = illustrated(runs, flow, class);
    else {
        widget = wrapped(text->str, class);
        gtk_label_set_xalign(GTK_LABEL(widget), (float)flow->align);
        gtk_label_set_justify(GTK_LABEL(widget), flow->align == 1 ? GTK_JUSTIFY_RIGHT : flow->align ? GTK_JUSTIFY_CENTER : GTK_JUSTIFY_LEFT);
        space_lines(widget);
    }
    gtk_widget_set_margin_bottom(widget, gap);
    pack(flow->box, widget, FALSE);
    g_ptr_array_set_size(runs, 0);
}

static void heading_node(Flow flow, JsonArray *node) {
    static const char *const classes[] = {"h1", "h2", "h3", "h4"};
    g_autoptr(GPtrArray) runs = g_ptr_array_new_with_free_func(free_run);
    for (unsigned int i = 2; i < json_array_get_length(node); i++) inline_node(runs, json_array_get_element(node, i), 0, NULL);
    g_autoptr(GList) before = gtk_container_get_children(GTK_CONTAINER(flow.box));
    paragraph(runs, &flow, classes[CLAMP(tag_of(node)[1] - '1', 0, 3)], 7);
    g_autoptr(GList) after = gtk_container_get_children(GTK_CONTAINER(flow.box));
    if (before && g_list_length(after) > g_list_length(before)) gtk_widget_set_margin_top(g_list_last(after)->data, 8);
}

static GtkWidget *column(Flow *flow, GtkWidget *row, int indent) {
    flow->box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    flow->width -= indent;
    pack(row, flow->box, TRUE);
    return flow->box;
}

static void list_node(Flow flow, JsonArray *node) {
    gboolean ordered = !strcmp(tag_of(node), "ol");
    JsonObject *about = object_at(node, 1);
    int number = member(about, "start") ? (int)number_member(about, "start") : 1;
    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_bottom(outer, 5);
    pack(flow.box, outer, FALSE);
    for (unsigned int i = 2; i < json_array_get_length(node); i++) {
        JsonArray *item = node_at(node, i);
        if (!item) continue;
        JsonNode *checked = member(object_at(item, 1), "checked");
        g_autofree char *mark = checked ? g_strdup(json_node_get_boolean(checked) ? "☑" : "☐") : ordered ? g_strdup_printf("%d.", number++) : g_strdup("•");
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4), *sign = gtk_label_new(mark);
        gtk_style_context_add_class(gtk_widget_get_style_context(sign), "quiet");
        gtk_label_set_xalign(GTK_LABEL(sign), 0);
        space_lines(sign);
        gtk_widget_set_size_request(sign, 18, -1);
        gtk_widget_set_valign(sign, GTK_ALIGN_START);
        pack(row, sign, FALSE);
        Flow inner = flow;
        column(&inner, row, 22);
        blocks(inner, item, 2, 4);
        pack(outer, row, FALSE);
    }
}

static void table_node(Flow flow, JsonArray *node) {
    GtkWidget *table = gtk_grid_new();
    gtk_grid_set_column_homogeneous(GTK_GRID(table), TRUE);
    gtk_style_context_add_class(gtk_widget_get_style_context(table), "table");
    gtk_widget_set_margin_bottom(table, 12);
    unsigned int columns = 0;
    int line = 0;
    for (unsigned int i = 2; i < json_array_get_length(node); i++) {
        JsonArray *part = node_at(node, i);
        for (unsigned int j = 2; j < array_size(part); j++) {
            JsonArray *row = node_at(part, j);
            if (!row) continue;
            if (!columns) columns = MAX(1, array_size(row) - 2);
            for (unsigned int c = 0; c < columns; c++) {
                JsonArray *content = node_at(row, c + 2);
                const char *side = text_member(object_at(content, 1), "align");
                Flow cell = flow;
                cell.box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
                cell.width = MAX(1, flow.width / (int)columns - 15);
                cell.align = !strcmp(side, "center") ? 0.5 : !strcmp(side, "right") ? 1 : 0;
                if (!strcmp(tag_of(content), "th")) cell.class = "h4";
                gtk_style_context_add_class(gtk_widget_get_style_context(cell.box), "cell");
                blocks(cell, content, 2, 0);
                gtk_grid_attach(GTK_GRID(table), cell.box, (int)c, line, 1, 1);
            }
            line++;
        }
    }
    pack(flow.box, table, FALSE);
}

static void plain(JsonNode *node, GString *out) {
    g_string_append(out, node_text(node));
    if (!JSON_NODE_HOLDS_ARRAY(node)) return;
    JsonArray *array = json_node_get_array(node);
    for (unsigned int i = 2; i < json_array_get_length(array); i++) plain(json_array_get_element(array, i), out);
}

static void block_node(Flow flow, JsonArray *node, int gap) {
    const char *tag = tag_of(node);
    if (!strcmp(tag, "ul") || !strcmp(tag, "ol")) list_node(flow, node);
    else if (!strcmp(tag, "table")) table_node(flow, node);
    else if (is_heading(tag)) heading_node(flow, node);
    else if (!strcmp(tag, "hr")) {
        GtkWidget *rule = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
        gtk_widget_set_margin_top(rule, 6);
        gtk_widget_set_margin_bottom(rule, 11);
        pack(flow.box, rule, FALSE);
    } else if (!strcmp(tag, "pre")) {
        g_autoptr(GString) code = g_string_new(NULL);
        for (unsigned int i = 2; i < json_array_get_length(node); i++) plain(json_array_get_element(node, i), code);
        g_strchomp(code->str);
        g_autofree char *text = g_markup_escape_text(code->str, -1);
        GtkWidget *block = wrapped(text, "code");
        gtk_widget_set_margin_bottom(block, 10);
        pack(flow.box, block, FALSE);
    } else if (!strcmp(tag, "blockquote")) {
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 11), *bar = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_style_context_add_class(gtk_widget_get_style_context(bar), "bar");
        gtk_widget_set_margin_bottom(bar, 9);
        pack(row, bar, FALSE);
        pack(flow.box, row, FALSE);
        flow.class = "quiet";
        column(&flow, row, 14);
        blocks(flow, node, 2, 9);
    } else blocks(flow, node, 2, gap);
}

static void blocks(Flow flow, JsonArray *nodes, unsigned int from, int gap) {
    g_autoptr(GPtrArray) runs = g_ptr_array_new_with_free_func(free_run);
    for (unsigned int i = from; i < array_size(nodes); i++) {
        JsonArray *child = node_at(nodes, i);
        if (child && is_block(tag_of(child))) {
            paragraph(runs, &flow, flow.class, gap);
            block_node(flow, child, gap);
        } else inline_node(runs, json_array_get_element(nodes, i), 0, NULL);
    }
    paragraph(runs, &flow, flow.class, gap);
}

GtkWidget *markdown(JsonArray *nodes, int width) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(box), "markdown");
    blocks((Flow){box, width, "text", 0}, nodes, 0, 9);
    return box;
}
