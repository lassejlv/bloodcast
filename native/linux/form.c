#include "launcher.h"
#include <string.h>

enum { NAME_WIDTH = 182, CONTROL_LEFT = 16, CONTROL_WIDTH = 380, AREA_HEIGHT = 92, CHOICES_HEIGHT = 190, SEARCHABLE = 8 };

// A field of the form. What a person typed stays in `value` when the controls are built again.
typedef struct {
    char *name, *kind;
    JsonObject *about;
    JsonNode *value;
    int revision;
    // How often the extension has asked for the keyboard here, as far as the field got it.
    double asked;
    GtkWidget *control, *line, *note, *extra;
} Field;

GtkWidget *form;
static GtkWidget *body, *first;
static GPtrArray *fields;
static JsonArray *described;
static char *shown_page;
static gboolean filling, built_light;

static void free_field(gpointer data) {
    Field *field = data;
    g_free(field->name);
    g_free(field->kind);
    json_object_unref(field->about);
    json_node_unref(field->value);
    g_free(field);
}

static Field *field_named(const char *name) {
    for (guint i = 0; fields && i < fields->len; i++) if (!strcmp(((Field *)fields->pdata[i])->name, name)) return fields->pdata[i];
    return NULL;
}

static JsonNode *text_node(const char *text) { return json_node_init_string(json_node_alloc(), text); }

static JsonNode *list_node(const GPtrArray *texts) {
    JsonArray *list = json_array_new();
    for (guint i = 0; i < texts->len; i++) json_array_add_string_element(list, texts->pdata[i]);
    return json_node_init_array(json_node_alloc(), list);
}

static GPtrArray *texts_of(JsonNode *value) {
    GPtrArray *texts = g_ptr_array_new_with_free_func(g_free);
    JsonArray *list = JSON_NODE_HOLDS_ARRAY(value) ? json_node_get_array(value) : NULL;
    for (unsigned int i = 0; i < array_size(list); i++) g_ptr_array_add(texts, g_strdup(node_text(json_array_get_element(list, i))));
    return texts;
}

// Tells the extension what happened. A change carries its new value, which the field takes over.
static void send(Field *field, const char *event, JsonNode *value) {
    if (filling) {
        g_clear_pointer(&value, json_node_unref);
        return;
    }
    JsonObject *message = json_object_new();
    json_object_set_string_member(message, "op", "field");
    json_object_set_string_member(message, "id", field->name);
    json_object_set_string_member(message, "event", event);
    if (value) {
        field->revision++;
        json_node_unref(field->value);
        field->value = value;
        json_object_set_member(message, "value", json_node_copy(value));
    }
    json_object_set_int_member(message, "revision", field->revision);
    g_autoptr(JsonNode) root = json_node_init_object(json_node_alloc(), message);
    g_autofree char *text = json_to_string(root, FALSE);
    json_object_unref(message);
    if (strlen(text) < NOTE_LIMIT) enqueue_text(47, text);
}

static void reveal_field(GtkWidget *control) {
    GtkWidget *row = control;
    while (row && gtk_widget_get_parent(row) != body) row = gtk_widget_get_parent(row);
    if (!row) return;
    GtkAllocation place;
    gtk_widget_get_allocation(row, &place);
    gtk_adjustment_clamp_page(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(form)), place.y - 12, place.y + place.height + 12);
}

// What has the border of a field. A text area's is around its scroll view.
static GtkStyleContext *frame_of(GtkWidget *control) {
    return gtk_widget_get_style_context(GTK_IS_TEXT_VIEW(control) ? gtk_widget_get_parent(control) : control);
}

static gboolean focused(GtkWidget *widget, GdkEventFocus *event, gpointer field) {
    if (event->in) reveal_field(widget);
    if (event->in) gtk_style_context_add_class(frame_of(widget), "focused");
    else gtk_style_context_remove_class(frame_of(widget), "focused");
    send(field, event->in ? "focus" : "blur", NULL);
    return FALSE;
}

static void watch_field(GtkWidget *control, Field *field) {
    g_signal_connect(control, "focus-in-event", G_CALLBACK(focused), field);
    g_signal_connect(control, "focus-out-event", G_CALLBACK(focused), field);
}

static void typed_line(GtkEditable *entry, gpointer field) { send(field, "change", text_node(gtk_entry_get_text(GTK_ENTRY(entry)))); }

static void typed_area(GtkTextBuffer *buffer, gpointer data) {
    Field *field = data;
    GtkTextIter from, to;
    gtk_text_buffer_get_bounds(buffer, &from, &to);
    gtk_widget_set_visible(field->extra, gtk_text_iter_equal(&from, &to));
    g_autofree char *text = gtk_text_buffer_get_text(buffer, &from, &to, FALSE);
    send(field, "change", text_node(text));
}

static void toggled(GtkToggleButton *box, gpointer field) {
    send(field, "change", json_node_init_boolean(json_node_alloc(), gtk_toggle_button_get_active(box)));
}

// Dropdowns and tag pickers

static gboolean holds(const Field *field, const char *value) {
    g_autoptr(GPtrArray) chosen = texts_of(field->value);
    return !strcmp(field->kind, "tags") ? g_ptr_array_find_with_equal_func(chosen, value, g_str_equal, NULL) : !strcmp(node_text(field->value), value);
}

static void name_choice(Field *field) {
    g_autoptr(GString) names = g_string_new(NULL);
    JsonArray *options = array_member(field->about, "options");
    for (unsigned int i = 0; i < array_size(options); i++) {
        JsonObject *option = object_at(options, i);
        if (holds(field, text_member(option, "value"))) g_string_append_printf(names, "%s%s", names->len ? ", " : "", text_member(option, "title"));
    }
    const char *hint = text_member(field->about, "placeholder");
    gtk_label_set_text(GTK_LABEL(field->line), names->len ? names->str : *hint ? hint : !strcmp(field->kind, "tags") ? "None" : "");
}

static void mark_choice(GtkWidget *row, gpointer field) {
    gtk_widget_set_opacity(g_object_get_data(G_OBJECT(row), "mark"), holds(field, g_object_get_data(G_OBJECT(row), "value")) ? 1 : 0);
}

static void choose(GtkListBox *list, GtkListBoxRow *row, gpointer data) {
    Field *field = data;
    const char *value = g_object_get_data(G_OBJECT(row), "value");
    if (!strcmp(field->kind, "tags")) {
        g_autoptr(GPtrArray) chosen = texts_of(field->value);
        guint at;
        if (g_ptr_array_find_with_equal_func(chosen, value, g_str_equal, &at)) g_ptr_array_remove_index(chosen, at);
        else g_ptr_array_add(chosen, g_strdup(value));
        send(field, "change", list_node(chosen));
    } else {
        send(field, "change", text_node(value));
        gtk_popover_popdown(gtk_menu_button_get_popover(GTK_MENU_BUTTON(field->control)));
    }
    gtk_container_foreach(GTK_CONTAINER(list), mark_choice, field);
    name_choice(field);
}

static gboolean matches(GtkListBoxRow *row, gpointer search) {
    return g_str_match_string(gtk_entry_get_text(GTK_ENTRY(search)), g_object_get_data(G_OBJECT(row), "title"), TRUE);
}

static void search_changed(GtkWidget *search, gpointer list) {
    (void)search;
    gtk_list_box_invalidate_filter(GTK_LIST_BOX(list));
}

// Enter in the search field takes the first match.
static void search_entered(GtkWidget *search, gpointer list) {
    for (int i = 0;; i++) {
        GtkListBoxRow *row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), i);
        if (!row) return;
        if (!matches(row, search)) continue;
        g_signal_emit_by_name(list, "row-activated", row);
        return;
    }
}

// Typing while the list has the keyboard searches too.
static gboolean search_typed(GtkWidget *list, GdkEvent *event, gpointer search) {
    (void)list;
    if (gtk_search_entry_handle_event(GTK_SEARCH_ENTRY(search), event) != GDK_EVENT_STOP) return FALSE;
    gtk_entry_grab_focus_without_selecting(GTK_ENTRY(search));
    return TRUE;
}

static void open_choices(GtkToggleButton *button, gpointer data) {
    Field *field = data;
    if (!gtk_toggle_button_get_active(button)) return;
    GtkWidget *search = g_object_get_data(G_OBJECT(field->extra), "search");
    if (search) gtk_entry_set_text(GTK_ENTRY(search), "");
    gtk_container_foreach(GTK_CONTAINER(field->extra), mark_choice, field);
    for (int i = 0;; i++) {
        GtkListBoxRow *row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(field->extra), i);
        if (!row) break;
        if (!holds(field, g_object_get_data(G_OBJECT(row), "value"))) continue;
        gtk_widget_grab_focus(GTK_WIDGET(row));
        break;
    }
}

static GtkWidget *choice_control(Field *field) {
    GtkWidget *button = gtk_menu_button_new(), *face = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    field->line = gtk_label_new("");
    gtk_label_set_ellipsize(GTK_LABEL(field->line), PANGO_ELLIPSIZE_END);
    gtk_label_set_xalign(GTK_LABEL(field->line), 0);
    gtk_container_add(GTK_CONTAINER(button), face);
    pack(face, field->line, TRUE);
    pack(face, gtk_image_new_from_icon_name("pan-down-symbolic", GTK_ICON_SIZE_MENU), FALSE);

    GtkWidget *popover = gtk_popover_new(button), *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6), *list = gtk_list_box_new();
    gtk_container_set_border_width(GTK_CONTAINER(popover), 6);
    gtk_container_add(GTK_CONTAINER(popover), box);
    JsonArray *options = array_member(field->about, "options");
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
    if (array_size(options) > SEARCHABLE) {
        GtkWidget *search = gtk_search_entry_new();
        pack(box, search, FALSE);
        gtk_list_box_set_filter_func(GTK_LIST_BOX(list), matches, search, NULL);
        g_signal_connect(search, "search-changed", G_CALLBACK(search_changed), list);
        g_signal_connect(search, "activate", G_CALLBACK(search_entered), list);
        g_signal_connect(list, "key-press-event", G_CALLBACK(search_typed), search);
        g_object_set_data(G_OBJECT(list), "search", search);
    }
    for (unsigned int i = 0; i < array_size(options); i++) {
        JsonObject *option = object_at(options, i), *image = object_member(option, "image");
        GtkWidget *row = gtk_list_box_row_new(), *line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8), *name = gtk_label_new(text_member(option, "title"));
        GtkWidget *mark = gtk_image_new_from_icon_name("object-select-symbolic", GTK_ICON_SIZE_MENU);
        if (image) pack(line, picture(image, 16, 16, PICTURE_ICON, ink(1)), FALSE);
        gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
        gtk_label_set_xalign(GTK_LABEL(name), 0);
        pack(line, name, TRUE);
        pack(line, mark, FALSE);
        gtk_container_add(GTK_CONTAINER(row), line);
        g_object_set_data(G_OBJECT(row), "mark", mark);
        g_object_set_data_full(G_OBJECT(row), "value", g_strdup(text_member(option, "value")), g_free);
        g_object_set_data_full(G_OBJECT(row), "title", g_strdup(text_member(option, "title")), g_free);
        gtk_container_add(GTK_CONTAINER(list), row);
    }
    g_signal_connect(list, "row-activated", G_CALLBACK(choose), field);
    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll), CHOICES_HEIGHT);
    gtk_widget_set_size_request(scroll, CONTROL_WIDTH - 24, -1);
    gtk_container_add(GTK_CONTAINER(scroll), list);
    pack(box, scroll, TRUE);
    gtk_widget_show_all(box);
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(button), popover);
    field->extra = list;
    g_signal_connect(button, "toggled", G_CALLBACK(open_choices), field);
    return button;
}

// Dates travel as UTC text and are shown in local time.

static GDateTime *date_of(JsonNode *value) {
    g_autoptr(GTimeZone) utc = g_time_zone_new_utc();
    g_autoptr(GDateTime) date = g_date_time_new_from_iso8601(node_text(value), utc);
    return date ? g_date_time_to_local(date) : NULL;
}

static gboolean whole_day(const Field *field) { return !strcmp(text_member(field->about, "type"), "date"); }

static void name_date(Field *field) {
    g_autoptr(GDateTime) date = date_of(field->value);
    g_autofree char *text = date ? g_date_time_format(date, whole_day(field) ? "%x" : "%x  %H:%M") : g_strdup("Choose Date…");
    gtk_label_set_text(GTK_LABEL(field->line), text);
}

static GtkWidget *part(Field *field, const char *name) { return g_object_get_data(G_OBJECT(field->control), name); }

static void picked_date(GtkWidget *widget, gpointer data) {
    (void)widget;
    Field *field = data;
    if (filling) return;
    guint year, month, day;
    gtk_calendar_get_date(GTK_CALENDAR(part(field, "calendar")), &year, &month, &day);
    int hour = 0, minute = 0;
    if (!whole_day(field)) {
        hour = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(part(field, "hour")));
        minute = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(part(field, "minute")));
    }
    g_autoptr(GDateTime) local = g_date_time_new_local((int)year, (int)month + 1, (int)day, hour, minute, 0);
    g_autoptr(GDateTime) date = local ? g_date_time_to_utc(local) : NULL;
    if (!date) return;
    g_autoptr(GDateTime) least = date_of(member(field->about, "min")), most = date_of(member(field->about, "max"));
    if ((least && g_date_time_compare(date, least) < 0) || (most && g_date_time_compare(date, most) > 0)) {
        gtk_widget_error_bell(field->control);
        return;
    }
    g_autofree char *text = g_date_time_format(date, "%Y-%m-%dT%H:%M:%S.000Z");
    send(field, "change", text_node(text));
    name_date(field);
}

static void clear_date(GtkWidget *button, gpointer data) {
    (void)button;
    Field *field = data;
    send(field, "change", json_node_init_null(json_node_alloc()));
    name_date(field);
    gtk_popover_popdown(gtk_menu_button_get_popover(GTK_MENU_BUTTON(field->control)));
}

static void open_date(GtkToggleButton *button, gpointer data) {
    Field *field = data;
    if (!gtk_toggle_button_get_active(button)) return;
    g_autoptr(GDateTime) date = date_of(field->value);
    if (!date) date = g_date_time_new_now_local();
    filling = TRUE;
    gtk_calendar_select_month(GTK_CALENDAR(part(field, "calendar")), (guint)g_date_time_get_month(date) - 1, (guint)g_date_time_get_year(date));
    gtk_calendar_select_day(GTK_CALENDAR(part(field, "calendar")), (guint)g_date_time_get_day_of_month(date));
    if (!whole_day(field)) {
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(part(field, "hour")), g_date_time_get_hour(date));
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(part(field, "minute")), g_date_time_get_minute(date));
    }
    filling = FALSE;
}

static gboolean two_digits(GtkSpinButton *spin, gpointer data) {
    (void)data;
    g_autofree char *text = g_strdup_printf("%02d", gtk_spin_button_get_value_as_int(spin));
    gtk_entry_set_text(GTK_ENTRY(spin), text);
    return TRUE;
}

static GtkWidget *date_control(Field *field) {
    GtkWidget *button = gtk_menu_button_new(), *popover = gtk_popover_new(button), *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    field->control = button;
    field->line = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(field->line), 0);
    gtk_container_add(GTK_CONTAINER(button), field->line);
    gtk_container_set_border_width(GTK_CONTAINER(popover), 8);
    gtk_container_add(GTK_CONTAINER(popover), box);
    GtkWidget *calendar = gtk_calendar_new(), *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6), *clear = gtk_button_new_with_label("Clear");
    g_object_set_data(G_OBJECT(button), "calendar", calendar);
    pack(box, calendar, FALSE);
    if (!whole_day(field)) {
        const char *names[] = {"hour", "minute"};
        for (int i = 0; i < 2; i++) {
            GtkWidget *spin = gtk_spin_button_new_with_range(0, i ? 59 : 23, 1);
            gtk_spin_button_set_wrap(GTK_SPIN_BUTTON(spin), TRUE);
            gtk_entry_set_width_chars(GTK_ENTRY(spin), 2);
            atk_object_set_name(gtk_widget_get_accessible(spin), i ? "Minute" : "Hour");
            g_object_set_data(G_OBJECT(button), names[i], spin);
            g_signal_connect(spin, "output", G_CALLBACK(two_digits), NULL);
            g_signal_connect(spin, "value-changed", G_CALLBACK(picked_date), field);
            if (i) pack(row, gtk_label_new(":"), FALSE);
            pack(row, spin, FALSE);
        }
    }
    gtk_box_pack_end(GTK_BOX(row), clear, FALSE, FALSE, 0);
    pack(box, row, FALSE);
    gtk_widget_show_all(box);
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(button), popover);
    gtk_widget_set_halign(button, GTK_ALIGN_START);
    g_signal_connect(calendar, "day-selected", G_CALLBACK(picked_date), field);
    g_signal_connect(clear, "clicked", G_CALLBACK(clear_date), field);
    g_signal_connect(button, "toggled", G_CALLBACK(open_date), field);
    return button;
}

// Files

static void name_files(Field *field) {
    g_autoptr(GPtrArray) paths = texts_of(field->value);
    g_autoptr(GString) names = g_string_new(NULL), all = g_string_new(NULL);
    for (guint i = 0; i < paths->len; i++) {
        g_autofree char *name = g_path_get_basename(paths->pdata[i]), *shown = g_filename_display_name(name);
        g_string_append_printf(names, "%s%s", i ? ", " : "", shown);
        g_string_append_printf(all, "%s%s", i ? "\n" : "", (char *)paths->pdata[i]);
    }
    gtk_label_set_text(GTK_LABEL(field->line), paths->len ? names->str : "No selection");
    gtk_widget_set_tooltip_text(field->line, paths->len ? all->str : NULL);
}

static void chose_files(GtkNativeDialog *dialog, int response, gpointer name) {
    // The form can be gone by now, or have been drawn again.
    Field *field = field_named(name);
    if (response == GTK_RESPONSE_ACCEPT && field && !strcmp(field->kind, "files")) {
        g_autoptr(GPtrArray) paths = g_ptr_array_new_with_free_func(g_free);
        GSList *files = gtk_file_chooser_get_filenames(GTK_FILE_CHOOSER(dialog));
        for (GSList *file = files; file; file = file->next) g_ptr_array_add(paths, file->data);
        g_slist_free(files);
        send(field, "change", list_node(paths));
        name_files(field);
    }
    gtk_native_dialog_destroy(dialog);
    g_object_unref(dialog);
    if (gtk_widget_get_visible(window)) gtk_window_present(GTK_WINDOW(window));
    confirming = FALSE;
}

static void choose_files(GtkWidget *button, gpointer data) {
    (void)button;
    Field *field = data;
    // GTK picks either files or folders. A field that takes both gets files.
    gboolean folders = flag_member(field->about, "folders") && !flag_member(field->about, "files");
    GtkFileChooserNative *dialog = gtk_file_chooser_native_new(folders ? "Choose Folder" : "Choose File", GTK_WINDOW(window),
        folders ? GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER : GTK_FILE_CHOOSER_ACTION_OPEN, "Choose", "Cancel");
    gtk_file_chooser_set_select_multiple(GTK_FILE_CHOOSER(dialog), flag_member(field->about, "multiple"));
    gtk_file_chooser_set_show_hidden(GTK_FILE_CHOOSER(dialog), flag_member(field->about, "hidden"));
    gtk_native_dialog_set_modal(GTK_NATIVE_DIALOG(dialog), TRUE);
    confirming = TRUE;
    g_clear_handle_id(&blur_check, g_source_remove);
    g_signal_connect_data(dialog, "response", G_CALLBACK(chose_files), g_strdup(field->name), (GClosureNotify)(void (*)(void))g_free, 0);
    gtk_native_dialog_show(GTK_NATIVE_DIALOG(dialog));
}

// Building and filling

static GtkWidget *area_control(Field *field) {
    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL), *overlay = gtk_overlay_new(), *text = gtk_text_view_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(text), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_accepts_tab(GTK_TEXT_VIEW(text), FALSE);
    gtk_container_add(GTK_CONTAINER(scroll), text);
    gtk_container_add(GTK_CONTAINER(overlay), scroll);
    gtk_style_context_add_class(gtk_widget_get_style_context(scroll), "area");
    gtk_widget_set_size_request(overlay, -1, AREA_HEIGHT);
    field->extra = gtk_label_new(text_member(field->about, "placeholder"));
    gtk_style_context_add_class(gtk_widget_get_style_context(field->extra), "area-hint");
    gtk_widget_set_halign(field->extra, GTK_ALIGN_START);
    gtk_widget_set_valign(field->extra, GTK_ALIGN_START);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), field->extra);
    gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(overlay), field->extra, TRUE);
    field->control = text;
    g_signal_connect(gtk_text_view_get_buffer(GTK_TEXT_VIEW(text)), "changed", G_CALLBACK(typed_area), field);
    return overlay;
}

// Makes the control of a field and returns what goes in the form, which can be more than the control itself.
static GtkWidget *control(Field *field) {
    const char *kind = field->kind;
    if (!strcmp(kind, "area")) return area_control(field);
    if (!strcmp(kind, "choice") || !strcmp(kind, "tags")) return field->control = choice_control(field);
    if (!strcmp(kind, "date")) return field->control = date_control(field);
    if (!strcmp(kind, "check")) {
        field->control = gtk_check_button_new_with_label(text_member(field->about, "label"));
        gtk_widget_set_halign(field->control, GTK_ALIGN_START);
        g_signal_connect(field->control, "toggled", G_CALLBACK(toggled), field);
        return field->control;
    }
    if (!strcmp(kind, "files")) {
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        field->control = gtk_button_new_with_label("Choose…");
        field->line = gtk_label_new("");
        gtk_label_set_ellipsize(GTK_LABEL(field->line), PANGO_ELLIPSIZE_MIDDLE);
        gtk_label_set_xalign(GTK_LABEL(field->line), 0);
        gtk_style_context_add_class(gtk_widget_get_style_context(field->line), "quiet");
        pack(row, field->control, FALSE);
        pack(row, field->line, TRUE);
        g_signal_connect(field->control, "clicked", G_CALLBACK(choose_files), field);
        return row;
    }
    field->control = gtk_entry_new();
    if (!strcmp(kind, "password")) {
        gtk_entry_set_visibility(GTK_ENTRY(field->control), FALSE);
        gtk_entry_set_input_purpose(GTK_ENTRY(field->control), GTK_INPUT_PURPOSE_PASSWORD);
    }
    g_signal_connect(field->control, "changed", G_CALLBACK(typed_line), field);
    return field->control;
}

static void show_value(Field *field) {
    const char *kind = field->kind;
    gboolean was = filling;
    filling = TRUE;
    if (!strcmp(kind, "area")) {
        GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(field->control));
        GtkTextIter from, to;
        gtk_text_buffer_get_bounds(buffer, &from, &to);
        g_autofree char *text = gtk_text_buffer_get_text(buffer, &from, &to, FALSE);
        if (strcmp(text, node_text(field->value))) gtk_text_buffer_set_text(buffer, node_text(field->value), -1);
    } else if (!strcmp(kind, "check")) {
        JsonNode *value = field->value;
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(field->control), JSON_NODE_HOLDS_VALUE(value) && json_node_get_boolean(value));
    } else if (!strcmp(kind, "choice") || !strcmp(kind, "tags")) {
        name_choice(field);
        gtk_container_foreach(GTK_CONTAINER(field->extra), mark_choice, field);
    } else if (!strcmp(kind, "date")) name_date(field);
    else if (!strcmp(kind, "files")) name_files(field);
    else if (strcmp(gtk_entry_get_text(GTK_ENTRY(field->control)), node_text(field->value))) {
        gtk_entry_set_text(GTK_ENTRY(field->control), node_text(field->value));
    }
    filling = was;
}

// Takes over what the extension says, unless something newer was typed since.
static void fill_field(Field *field, JsonObject *about) {
    json_object_ref(about);
    json_object_unref(field->about);
    field->about = about;
    const char *error = text_member(about, "error"), *info = text_member(about, "info");
    gtk_label_set_text(GTK_LABEL(field->note), *error ? error : info);
    gtk_widget_set_visible(field->note, *error || *info);
    GtkStyleContext *style = gtk_widget_get_style_context(field->note), *frame = frame_of(field->control);
    if (*error) { gtk_style_context_add_class(style, "wrong"); gtk_style_context_add_class(frame, "wrong"); }
    else { gtk_style_context_remove_class(style, "wrong"); gtk_style_context_remove_class(frame, "wrong"); }
    gboolean secret = !strcmp(field->kind, "password"), filled = flag_member(about, "filled");
    if (GTK_IS_ENTRY(field->control)) gtk_entry_set_placeholder_text(GTK_ENTRY(field->control), secret && filled ? "••••••••" : text_member(about, "placeholder"));
    if (number_member(about, "revision") >= field->revision) {
        // The extension never sends a password back, only whether there is one.
        JsonNode *value = secret ? NULL : member(about, "value");
        if (!secret || !filled) {
            json_node_unref(field->value);
            field->value = value ? json_node_copy(value) : json_node_init_null(json_node_alloc());
        }
    }
    show_value(field);
}

static GtkWidget *row_of(const char *title, GtkWidget *child) {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, CONTROL_LEFT), *name = gtk_label_new(title);
    gtk_label_set_xalign(GTK_LABEL(name), 1);
    gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
    gtk_widget_set_size_request(name, NAME_WIDTH, -1);
    gtk_label_set_max_width_chars(GTK_LABEL(name), 1);
    gtk_widget_set_valign(name, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(name), "field-name");
    pack(row, name, FALSE);
    gtk_widget_set_size_request(child, CONTROL_WIDTH, -1);
    gtk_widget_set_hexpand(child, FALSE);
    pack(row, child, FALSE);
    gtk_widget_set_margin_bottom(row, 12);
    pack(body, row, FALSE);
    return name;
}

static void build_field(JsonObject *about, GPtrArray *before) {
    const char *kind = text_member(about, "kind"), *name = text_member(about, "id"), *title = text_member(about, "title");
    if (!strcmp(kind, "separator")) {
        GtkWidget *rule = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
        gtk_widget_set_margin_start(rule, 40);
        gtk_widget_set_margin_end(rule, 40);
        gtk_widget_set_margin_top(rule, 4);
        gtk_widget_set_margin_bottom(rule, 16);
        pack(body, rule, FALSE);
        return;
    }
    if (!*name || !strcmp(kind, "link") || !strcmp(kind, "description")) {
        g_autofree char *text = g_markup_escape_text(text_member(about, "text"), -1);
        GtkWidget *words = wrapped(text, "field-text");
        gtk_widget_set_can_focus(words, FALSE);
        row_of(title, words);
        return;
    }
    Field *field = g_new0(Field, 1);
    *field = (Field){.name = g_strdup(name), .kind = g_strdup(kind), .about = json_object_ref(about), .value = json_node_init_null(json_node_alloc())};
    for (guint i = 0; before && i < before->len; i++) {
        const Field *old = before->pdata[i];
        if (strcmp(old->name, name) || strcmp(old->kind, kind)) continue;
        field->revision = old->revision;
        field->asked = old->asked;
        json_node_unref(field->value);
        field->value = json_node_copy(old->value);
    }
    g_ptr_array_add(fields, field);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    pack(box, control(field), FALSE);
    watch_field(field->control, field);
    field->note = wrapped("", "field-note");
    gtk_widget_set_can_focus(field->note, FALSE);
    gtk_widget_set_no_show_all(field->note, TRUE);
    pack(box, field->note, FALSE);
    GtkWidget *caption = row_of(title, box);
    gtk_label_set_mnemonic_widget(GTK_LABEL(caption), field->control);
    atk_object_set_name(gtk_widget_get_accessible(field->control), *title ? title : text_member(about, "label"));
    fill_field(field, about);
    if (!first || flag_member(about, "focus")) first = field->control;
}

// Forms that look the same keep their controls, so typing is never interrupted.
static gboolean same_shape(JsonArray *a, JsonArray *b) {
    static const char *const parts[] = {"kind", "id", "title", "text", "label", "options", "min", "max", "type", "multiple", "files", "folders", "hidden"};
    if (array_size(a) != array_size(b)) return FALSE;
    for (unsigned int i = 0; i < array_size(a); i++)
        for (size_t j = 0; j < G_N_ELEMENTS(parts); j++) {
            JsonNode *one = member(object_at(a, i), parts[j]), *other = member(object_at(b, i), parts[j]);
            if (!one != !other || (one && !json_node_equal(one, other))) return FALSE;
        }
    return TRUE;
}

static void build(JsonArray *next, gboolean kept) {
    GtkWidget *active = gtk_window_get_focus(GTK_WINDOW(window));
    g_autofree char *name = NULL;
    int from = 0, to = 0;
    for (guint i = 0; kept && fields && i < fields->len; i++) {
        const Field *field = fields->pdata[i];
        if (field->control != active) continue;
        name = g_strdup(field->name);
        if (GTK_IS_ENTRY(active) && !gtk_editable_get_selection_bounds(GTK_EDITABLE(active), &from, &to)) from = to = gtk_editable_get_position(GTK_EDITABLE(active));
    }
    filling = TRUE;
    GPtrArray *before = fields;
    fields = g_ptr_array_new_with_free_func(free_field);
    first = NULL;
    gtk_container_foreach(GTK_CONTAINER(body), remove_child, NULL);
    for (unsigned int i = 0; i < array_size(next); i++) if (object_at(next, i)) build_field(object_at(next, i), kept ? before : NULL);
    if (before) g_ptr_array_unref(before);
    gtk_widget_show_all(body);
    filling = FALSE;
    const Field *field = name ? field_named(name) : NULL;
    if (!field) {
        if (first) gtk_widget_grab_focus(first);
        return;
    }
    filling = TRUE;
    gtk_widget_grab_focus(field->control);
    filling = FALSE;
    if (GTK_IS_ENTRY(field->control)) gtk_editable_select_region(GTK_EDITABLE(field->control), from, to);
}

// Moves the keyboard to the field that the extension asked for since the last time.
static void follow(void) {
    for (guint i = 0; i < fields->len; i++) {
        Field *field = fields->pdata[i];
        double count = number_member(field->about, "focused");
        if (count <= field->asked) continue;
        field->asked = count;
        gtk_widget_grab_focus(field->control);
    }
}

void build_form(void) {
    form = gtk_scrolled_window_new(NULL, NULL);
    gtk_widget_set_name(form, "form");
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(form), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_start(body, 8);
    gtk_widget_set_margin_top(body, 14);
    gtk_widget_set_margin_bottom(body, 8);
    gtk_container_add(GTK_CONTAINER(form), body);
}

void show_form(JsonArray *next, const char *page) {
    gboolean kept = shown_page && !strcmp(shown_page, page);
    gboolean same = kept && built_light == light_theme && same_shape(described, next);
    gtk_widget_show(form);
    json_array_ref(next);
    g_clear_pointer(&described, json_array_unref);
    described = next;
    if (!same) {
        g_free(shown_page);
        shown_page = g_strdup(page);
        built_light = light_theme;
        build(next, kept);
        follow();
        return;
    }
    for (unsigned int i = 0; i < array_size(next); i++) {
        Field *field = field_named(text_member(object_at(next, i), "id"));
        if (field) fill_field(field, object_at(next, i));
    }
    follow();
}

// What was typed, passwords too, doesn't stay behind in hidden controls.
void hide_form(void) {
    gtk_widget_hide(form);
    if (!shown_page) return;
    filling = TRUE;
    gtk_container_foreach(GTK_CONTAINER(body), remove_child, NULL);
    filling = FALSE;
    g_clear_pointer(&fields, g_ptr_array_unref);
    g_clear_pointer(&described, json_array_unref);
    g_clear_pointer(&shown_page, g_free);
    first = NULL;
}

gboolean form_visible(void) { return shown_page != NULL; }

void focus_form(void) {
    GtkWidget *active = gtk_window_get_focus(GTK_WINDOW(window));
    if (first && (!active || !gtk_widget_is_ancestor(active, form))) gtk_widget_grab_focus(first);
}
