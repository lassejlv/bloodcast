#include "launcher.h"
#include <math.h>
#include <string.h>

// The page an extension shows, as the bridge describes it.
static JsonParser *parser;
static JsonObject *view;
static GBytes *view_data;
// The detail of the row selected since the page was described.
static JsonNode *newer_detail;

static JsonArray *items(void) { return array_member(view, "items"); }

static gboolean view_is(const char *kind) { return !strcmp(text_member(view, "kind"), kind); }

void bc_view(const uint8_t *data, size_t len) {
    g_autoptr(GBytes) next = g_bytes_new(data, len);
    if (view_data && g_bytes_equal(next, view_data)) return;
    g_clear_pointer(&view_data, g_bytes_unref);
    view_data = g_steal_pointer(&next);
    view = NULL;
    g_clear_pointer(&newer_detail, json_node_unref);
    g_clear_object(&parser);
    if (!len) return;
    parser = json_parser_new_immutable();
    if (!json_parser_load_from_data(parser, (const char *)data, (gssize)len, NULL)) return;
    JsonNode *root = json_parser_get_root(parser);
    if (root && JSON_NODE_HOLDS_OBJECT(root)) view = json_node_get_object(root);
}

// Whether the list has a panel with the details of the selected row beside it.
gboolean extension_split(void) { return view_is("list") && array_size(items()) && flag_member(view, "split"); }

static void show_panel(void) { show_detail(newer_detail ? json_node_get_object(newer_detail) : object_member(view, "detail"), TRUE); }

void bc_detail(const uint8_t *data, size_t len) {
    g_autoptr(JsonParser) next = json_parser_new();
    if (!extension_split() || !json_parser_load_from_data(next, (const char *)data, (gssize)len, NULL)) return;
    JsonNode *root = json_parser_get_root(next);
    if (!root || !JSON_NODE_HOLDS_OBJECT(root)) return;
    g_clear_pointer(&newer_detail, json_node_unref);
    newer_detail = json_node_copy(root);
    if (gtk_widget_get_visible(pane)) show_panel();
}

// Actions of whatever the action menu and shortcuts apply to.
static JsonArray *page_actions(void) {
    JsonObject *item = object_at(items(), selected_item);
    return array_member(item ? item : view, "actions");
}

void color_label(GtkWidget *widget, const GdkRGBA *color) {
    PangoAttrList *attributes = pango_attr_list_new();
    pango_attr_list_insert(attributes, pango_attr_foreground_new((guint16)(color->red * 65535), (guint16)(color->green * 65535), (guint16)(color->blue * 65535)));
    pango_attr_list_insert(attributes, pango_attr_foreground_alpha_new((guint16)(color->alpha * 65535)));
    gtk_label_set_attributes(GTK_LABEL(widget), attributes);
    pango_attr_list_unref(attributes);
}

static gboolean draw_tag(GtkWidget *chip, cairo_t *cr, gpointer data) {
    fill_rounded(cr, 0, 0, gtk_widget_get_allocated_width(chip), gtk_widget_get_allocated_height(chip), 6, data);
    return FALSE;
}

// A tag, or plain text, with an icon in front of it.
static GtkWidget *accessory(JsonObject *entry, gboolean tag) {
    const char *text = text_member(entry, "text"), *tooltip = text_member(entry, "tooltip");
    JsonObject *image = object_member(entry, "image");
    GdkRGBA color = ink(0.62);
    gboolean colored = view_color(member(entry, "color"), &color);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
    if (image) pack(box, picture(image, tag ? 14 : 16, tag ? 14 : 16, PICTURE_ICON, color), FALSE);
    if (*text) {
        GtkWidget *name = label(text, "meta");
        gtk_label_set_max_width_chars(GTK_LABEL(name), 30);
        color_label(name, &color);
        pack(box, name, FALSE);
    }
    if (tag) {
        GdkRGBA *fill = g_new(GdkRGBA, 1);
        *fill = colored ? color : ink(1);
        fill->alpha *= colored ? 0.16 : 0.08;
        gtk_widget_set_size_request(box, -1, 20);
        gtk_style_context_add_class(gtk_widget_get_style_context(box), "chip");
        g_signal_connect_data(box, "draw", G_CALLBACK(draw_tag), fill, (GClosureNotify)(void (*)(void))g_free, 0);
    }
    if (*tooltip) gtk_widget_set_tooltip_text(box, tooltip);
    return box;
}

GtkWidget *chip(JsonObject *tag) { return accessory(tag, TRUE); }

static int text_width(const char *text) {
    int width;
    g_autoptr(PangoLayout) layout = gtk_widget_create_pango_layout(window, text);
    pango_layout_get_pixel_size(layout, &width, NULL);
    return width;
}

int accessory_width(JsonObject *entry, gboolean tag) {
    const char *text = text_member(entry, "text");
    int width = *text ? text_width(text) : 0;
    if (object_member(entry, "image")) width += (tag ? 14 : 16) + (*text ? 4 : 0);
    return width + (tag ? 14 : 0);
}

gboolean extension_row(GtkWidget *row, uint32_t index) {
    JsonObject *item = view_is("list") ? object_at(items(), index) : NULL;
    if (!item) return FALSE;
    const char *subtitle = text_member(item, "subtitle"), *tooltip = text_member(item, "tooltip");
    JsonObject *image = object_member(item, "image");
    JsonArray *accessories = array_member(item, "accessories");
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_container_add(GTK_CONTAINER(row), box);
    if (image) pack(box, picture(image, 24, 24, PICTURE_ICON, ink(1)), FALSE);
    GtkWidget *title = label(text_member(item, "title"), "name");
    if (*tooltip) gtk_widget_set_tooltip_text(title, tooltip);
    pack(box, title, FALSE);
    GtkWidget *trailing = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    // The last ones matter most. What doesn't fit next to the title is left out.
    int width = (extension_split() ? SPLIT_WIDTH : WIDTH) - 32, left = (image ? 32 : 0) + 12, wanted = text_width(text_member(item, "title"));
    int room = width - left - MIN(wanted, width * 45 / 100), spare = width - left - wanted;
    for (unsigned int i = array_size(accessories); i-- > 0;) {
        JsonObject *entry = object_at(accessories, i);
        gboolean tag = flag_member(entry, "tag");
        if ((room -= accessory_width(entry, tag)) < 0) break;
        room -= 10;
        spare -= accessory_width(entry, tag) + 10;
        gtk_box_pack_end(GTK_BOX(trailing), accessory(entry, tag), FALSE, FALSE, 0);
    }
    if (*subtitle && spare > 24) pack(box, label(subtitle, "muted"), FALSE);
    gtk_box_pack_end(GTK_BOX(box), trailing, FALSE, FALSE, 0);
    return TRUE;
}

gboolean extension_tile(GtkWidget *row, uint32_t index, unsigned int columns) {
    JsonObject *item = view_is("grid") ? object_at(items(), index) : NULL;
    if (!item) return FALSE;
    JsonObject *style = object_member(view, "tile");
    const char *inset = text_member(style, "inset"), *title = text_member(item, "title"), *subtitle = text_member(item, "subtitle");
    const char *tooltip = text_member(item, "tooltip");
    double aspect = number_member(style, "aspect");
    double share = !strcmp(inset, "sm") ? 0.08 : !strcmp(inset, "md") ? 0.16 : !strcmp(inset, "lg") ? 0.24 : 0;
    int width = (WIDTH - 2 * TILE_EDGE - TILE_GAP * ((int)columns - 1)) / (int)columns, height = (int)round(width / (aspect > 0 ? aspect : 1));
    int edge = (int)round(MIN(width, height) * share) + 2;
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_valign(box, GTK_ALIGN_START);
    gtk_container_add(GTK_CONTAINER(row), box);
    GtkWidget *plate = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(plate), "plate");
    gtk_widget_set_size_request(plate, width, height);
    PictureStyle fit = !strcmp(text_member(style, "fit"), "fill") ? PICTURE_COVER : PICTURE_TILE;
    GtkWidget *image = picture(object_member(item, "image"), MAX(1, width - 2 * edge), MAX(1, height - 2 * edge), fit, ink(1));
    gtk_box_set_center_widget(GTK_BOX(plate), image);
    pack(box, plate, FALSE);
    if (*title) {
        GtkWidget *name = label(title, "tile");
        gtk_widget_set_margin_top(name, 5);
        pack(box, name, FALSE);
    }
    if (*subtitle) pack(box, label(subtitle, "note"), FALSE);
    if (*tooltip) gtk_widget_set_tooltip_text(row, tooltip);
    return TRUE;
}

static GdkModifierType modifiers(JsonArray *names) {
    gboolean command = FALSE, control = FALSE;
    GdkModifierType held = 0;
    for (unsigned int i = 0; i < array_size(names); i++) {
        const char *name = node_text(json_array_get_element(names, i));
        command |= !strcmp(name, "cmd");
        control |= !strcmp(name, "ctrl");
        if (!strcmp(name, "opt") || !strcmp(name, "alt")) held |= GDK_MOD1_MASK;
        if (!strcmp(name, "shift")) held |= GDK_SHIFT_MASK;
        if (!strcmp(name, "windows")) held |= GDK_SUPER_MASK;
    }
    // Shortcuts written for a Mac use ⌘ where Linux has Ctrl. With both, Alt stands in for the second key.
    if (command || control) held |= GDK_CONTROL_MASK;
    if (command && control) held |= GDK_MOD1_MASK;
    return held;
}

static guint key_named(const char *name) {
    static const struct { const char *name; guint key; } names[] = {
        {"return", GDK_KEY_Return}, {"enter", GDK_KEY_Return}, {"delete", GDK_KEY_BackSpace}, {"backspace", GDK_KEY_BackSpace},
        {"deleteForward", GDK_KEY_Delete}, {"tab", GDK_KEY_Tab}, {"space", GDK_KEY_space}, {"escape", GDK_KEY_Escape},
        {"arrowUp", GDK_KEY_Up}, {"arrowDown", GDK_KEY_Down}, {"arrowLeft", GDK_KEY_Left}, {"arrowRight", GDK_KEY_Right},
        {"home", GDK_KEY_Home}, {"end", GDK_KEY_End}, {"pageUp", GDK_KEY_Page_Up}, {"pageDown", GDK_KEY_Page_Down},
    };
    for (size_t i = 0; i < G_N_ELEMENTS(names); i++) if (!strcmp(name, names[i].name)) return names[i].key;
    gunichar letter = g_utf8_strlen(name, -1) == 1 ? g_utf8_get_char(name) : 0;
    return letter ? gdk_unicode_to_keyval(g_unichar_tolower(letter)) : 0;
}

static guint plain_key(guint key) {
    switch (key) {
        case GDK_KEY_KP_Enter: case GDK_KEY_ISO_Enter: return GDK_KEY_Return;
        case GDK_KEY_ISO_Left_Tab: return GDK_KEY_Tab;
        case GDK_KEY_KP_Up: return GDK_KEY_Up;
        case GDK_KEY_KP_Down: return GDK_KEY_Down;
        case GDK_KEY_KP_Left: return GDK_KEY_Left;
        case GDK_KEY_KP_Right: return GDK_KEY_Right;
        default: return gdk_keyval_to_lower(key);
    }
}

static gboolean presses(GdkEventKey *event, guint key, GdkModifierType wanted) {
    GdkKeymap *map = gdk_keymap_get_for_display(gtk_widget_get_display(window));
    GdkModifierType held = event->state, every = gtk_accelerator_get_default_mod_mask();
    gdk_keymap_add_virtual_modifiers(map, &held);
    held &= every;
    guint base = event->keyval;
    gdk_keymap_translate_keyboard_state(map, event->hardware_keycode, 0, event->group, &base, NULL, NULL, NULL);
    if (held == wanted && plain_key(base) == key) return TRUE;
    // Signs such as ? and + need Shift on many keyboards, which the shortcut doesn't mention.
    if (held == (wanted | GDK_SHIFT_MASK) && event->keyval == key && gdk_keyval_to_upper(key) == gdk_keyval_to_lower(key)) return TRUE;
    // Keyboards for other scripts also have a Latin layout, which says where the letter would be.
    if (held != wanted || gdk_keyval_to_unicode(base) < 0x250) return FALSE;
    g_autofree GdkKeymapKey *places = NULL;
    int count = 0;
    gdk_keymap_get_entries_for_keyval(map, key, &places, &count);
    for (int i = 0; i < count; i++) if (places[i].keycode == event->hardware_keycode && !places[i].level) return TRUE;
    return FALSE;
}

static gboolean text_selected(void) {
    GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(window));
    if (GTK_IS_LABEL(focus)) return gtk_label_get_selection_bounds(GTK_LABEL(focus), NULL, NULL);
    if (GTK_IS_TEXT_VIEW(focus)) return gtk_text_buffer_get_has_selection(gtk_text_view_get_buffer(GTK_TEXT_VIEW(focus)));
    return GTK_IS_EDITABLE(focus) && gtk_editable_get_selection_bounds(GTK_EDITABLE(focus), NULL, NULL);
}

// Runs the action whose shortcut was pressed. The keys that edit the search text and open the menu stay as they are.
gboolean extension_shortcut(GdkEventKey *event) {
    if (!view) return FALSE;
    GdkModifierType held = event->state & gtk_accelerator_get_default_mod_mask();
    guint letter = gdk_keyval_to_lower(event->keyval);
    if (!(held & ~GDK_SHIFT_MASK)) return FALSE;
    if (held == GDK_CONTROL_MASK && (letter == GDK_KEY_k || letter == GDK_KEY_w || letter == GDK_KEY_v || letter == GDK_KEY_a || letter == GDK_KEY_z)) return FALSE;
    if (held == GDK_CONTROL_MASK && (letter == GDK_KEY_c || letter == GDK_KEY_x) && text_selected()) return FALSE;
    JsonArray *actions = page_actions();
    for (unsigned int i = 0; i < array_size(actions); i++) {
        JsonObject *shortcut = object_member(object_at(actions, i), "shortcut");
        guint key = shortcut ? key_named(text_member(shortcut, "key")) : 0;
        if (!key || !presses(event, key, modifiers(array_member(shortcut, "modifiers")))) continue;
        enqueue(13 | (i << 8));
        return TRUE;
    }
    return FALSE;
}

// A line and the title of a section, where a new one starts.
static void menu_section(JsonArray *actions, uint32_t index) {
    const char *section = text_member(object_at(actions, index), "section");
    if (!strcmp(section, index ? text_member(object_at(actions, index - 1), "section") : "")) return;
    if (index) gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    if (!*section) return;
    GtkWidget *item = gtk_menu_item_new();
    gtk_container_add(GTK_CONTAINER(item), label(section, "heading"));
    gtk_widget_set_sensitive(item, FALSE);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
}

// A menu row with the icon and shortcut the extension gave it.
GtkWidget *menu_item(const char *title, uint32_t index, gboolean filter) {
    JsonArray *actions = filter ? NULL : page_actions();
    JsonObject *action = object_at(actions, index);
    JsonObject *image = object_member(filter ? object_at(array_member(view, "choices"), index) : action, "image");
    menu_section(actions, index);
    GtkWidget *item = gtk_menu_item_new(), *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_container_add(GTK_CONTAINER(item), box);
    GdkRGBA color = ink(1);
    if (flag_member(action, "destructive")) named_color("red", &color);
    gboolean pictured = image != NULL;
    for (unsigned int i = 0; i < array_size(actions); i++) pictured |= object_member(object_at(actions, i), "image") != NULL;
    if (pictured) pack(box, picture(image, 16, 16, PICTURE_ICON, color), FALSE);
    GtkWidget *name = gtk_accel_label_new(title);
    gtk_label_set_xalign(GTK_LABEL(name), 0);
    if (flag_member(action, "destructive")) color_label(name, &color);
    JsonObject *shortcut = object_member(action, "shortcut");
    guint key = shortcut ? key_named(text_member(shortcut, "key")) : 0;
    if (action && !index) gtk_accel_label_set_accel(GTK_ACCEL_LABEL(name), GDK_KEY_Return, view_is("form") ? GDK_CONTROL_MASK : 0);
    else if (key) gtk_accel_label_set_accel(GTK_ACCEL_LABEL(name), key, modifiers(array_member(shortcut, "modifiers")));
    pack(box, name, TRUE);
    return item;
}

// Shows the page in place of the plain one and returns whether it did. Lists and grids with rows are drawn by page.c.
gboolean extension_page(gboolean waiting) {
    gboolean detail = !waiting && view_is("detail"), rows = view_is("list") || view_is("grid");
    gboolean blank = !waiting && rows && !array_size(items()) && !flag_member(view, "loading");
    gboolean split = !waiting && extension_split();
    if (detail) show_detail(object_member(view, "detail"), FALSE);
    else if (split) show_panel();
    else clear_detail();
    if (blank) show_empty(object_member(view, "empty"));
    gboolean fields = !waiting && view_is("form");
    if (fields) show_form(array_member(view, "fields"), text_member(view, "page"));
    else hide_form();
    gtk_widget_set_visible(pane, detail || split);
    gtk_widget_set_visible(empty, blank);
    // A page of text and a form have nothing to search, so their title stands where the search field is.
    gboolean titled = gtk_widget_get_visible(page_title), title = detail || fields;
    gtk_label_set_text(GTK_LABEL(page_title), title ? gtk_label_get_text(GTK_LABEL(status_label)) : "");
    gtk_widget_set_visible(page_title, title);
    gtk_widget_set_visible(search, !title);
    gtk_widget_set_visible(submit_key, fields);
    if (titled && !title) gtk_entry_grab_focus_without_selecting(GTK_ENTRY(entry));
    return title || blank;
}

gboolean extension_scroll(const GdkEventKey *event) { return view_is("detail") && gtk_widget_get_visible(pane) && scroll_detail(event); }
