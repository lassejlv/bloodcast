#include "launcher.h"
#include <string.h>

uint32_t bc_confirm(const uint8_t *title, size_t tl, const uint8_t *message, size_t ml,
                    const uint8_t *verb, size_t vl, const uint8_t *no, size_t nl,
                    const uint8_t *icon, size_t il, uint32_t flags) {
    gboolean destructive = flags & 1;
    g_autofree char *cancel = string(no, nl);
    g_autofree char *heading = string(title, tl);
    g_autofree char *body = string(message, ml);
    g_autofree char *action = string(verb, vl);
    confirming = TRUE;
    g_clear_handle_id(&blur_check, g_source_remove);
    GtkWidget *dialog = gtk_message_dialog_new(GTK_WINDOW(window), GTK_DIALOG_MODAL,
        destructive ? GTK_MESSAGE_WARNING : GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "%s", heading);
    if (ml) gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s", body);
    GtkWidget *decline = gtk_dialog_add_button(GTK_DIALOG(dialog), cancel, GTK_RESPONSE_CANCEL);
    GtkWidget *accept = gtk_dialog_add_button(GTK_DIALOG(dialog), action, GTK_RESPONSE_ACCEPT);
    gtk_style_context_add_class(gtk_widget_get_style_context(accept),
                                destructive ? GTK_STYLE_CLASS_DESTRUCTIVE_ACTION : "bc-primary");
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_CANCEL);
    g_autoptr(JsonParser) parser = json_parser_new();
    JsonNode *source = il && json_parser_load_from_data(parser, (const char *)icon, il, NULL) ? json_parser_get_root(parser) : NULL;
    if (source && JSON_NODE_HOLDS_OBJECT(source)) {
        // The system's theme draws the dialog, so a symbol takes its color and not the launcher's.
        GdkRGBA plain;
        gtk_style_context_get_color(gtk_widget_get_style_context(dialog), GTK_STATE_FLAG_NORMAL, &plain);
        GtkWidget *image = picture(json_node_get_object(source), 48, 48, PICTURE_ICON, plain);
        gtk_widget_set_valign(image, GTK_ALIGN_START);
        gtk_widget_show(image);
        G_GNUC_BEGIN_IGNORE_DEPRECATIONS
        gtk_message_dialog_set_image(GTK_MESSAGE_DIALOG(dialog), image);
        G_GNUC_END_IGNORE_DEPRECATIONS
    }
    GtkWidget *quiet = NULL;
    if (flags & 2) {
        quiet = gtk_check_button_new_with_label("Don’t ask again");
        gtk_widget_set_halign(quiet, GTK_ALIGN_CENTER);
        gtk_widget_show(quiet);
        gtk_box_pack_start(GTK_BOX(gtk_message_dialog_get_message_area(GTK_MESSAGE_DIALOG(dialog))), quiet, FALSE, FALSE, 0);
    }
    // Otherwise the checkbox has the keyboard, and Enter ticks it.
    gtk_widget_grab_focus(decline);
    int response = gtk_dialog_run(GTK_DIALOG(dialog));
    uint32_t remember = quiet && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(quiet)) ? 2 : 0;
    gtk_widget_destroy(dialog);
    if (gtk_widget_get_visible(window)) gtk_window_present(GTK_WINDOW(window));
    confirming = FALSE;
    return (response == GTK_RESPONSE_ACCEPT) | remember;
}

static GtkWidget *command_button(const char *title, GCallback callback, gpointer data, gboolean primary) {
    GtkWidget *button = gtk_button_new_with_label(title);
    if (primary) gtk_style_context_add_class(gtk_widget_get_style_context(button), "bc-primary");
    g_signal_connect(button, "clicked", callback, data);
    return button;
}

static void dismiss(GtkWidget *button, gpointer parent) {
    (void)button;
    gtk_widget_destroy(parent);
}

typedef struct {
    gint offset;
    char *text;
} Snapshot;

static GtkWidget *note_view, *note_hint, *note_error;
static GQueue undo, redo;

static void free_snapshot(gpointer data) {
    Snapshot *snapshot = data;
    g_free(snapshot->text);
    g_free(snapshot);
}

static char *note_text(GtkTextBuffer *buffer) {
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds(buffer, &start, &end);
    return gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
}

static void snapshot_note(GtkTextBuffer *buffer, GQueue *stack) {
    Snapshot *snapshot = g_new(Snapshot, 1);
    GtkTextIter cursor;
    gtk_text_buffer_get_iter_at_mark(buffer, &cursor, gtk_text_buffer_get_insert(buffer));
    snapshot->offset = gtk_text_iter_get_offset(&cursor);
    snapshot->text = note_text(buffer);
    size_t len = strlen(snapshot->text) + 1;
    g_queue_push_head(stack, snapshot);
    while (stack->length > 100 || (stack->length > 1 && stack->length * len > 8 * NOTE_LIMIT))
        free_snapshot(g_queue_pop_tail(stack));
}

static void note_before_edit(GtkTextBuffer *buffer, gpointer data) {
    (void)data;
    snapshot_note(buffer, &undo);
    g_queue_clear_full(&redo, free_snapshot);
}

static void restore_note(GQueue *from, GQueue *to) {
    Snapshot *snapshot = g_queue_pop_head(from);
    if (!snapshot) return;
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(note_view));
    snapshot_note(buffer, to);
    gtk_text_buffer_set_text(buffer, snapshot->text, -1);
    GtkTextIter cursor;
    gtk_text_buffer_get_iter_at_offset(buffer, &cursor, snapshot->offset);
    gtk_text_buffer_place_cursor(buffer, &cursor);
    gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(note_view), gtk_text_buffer_get_insert(buffer));
    free_snapshot(snapshot);
}

static void note_changed(GtkTextBuffer *buffer, gpointer data) {
    (void)data;
    gtk_widget_set_visible(note_hint, !gtk_text_buffer_get_char_count(buffer));
    gtk_widget_hide(note_error);
}

static void note_closed(GtkWidget *widget, gpointer data) {
    (void)widget;
    (void)data;
    if (editor) enqueue(23);
    editor = NULL;
    g_queue_clear_full(&undo, free_snapshot);
    g_queue_clear_full(&redo, free_snapshot);
}

static void save_note(GtkWidget *widget, gpointer data) {
    (void)widget;
    (void)data;
    g_autofree char *text = note_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(note_view)));
    const char *p = text;
    while (*p && g_unichar_isspace(g_utf8_get_char(p))) p = g_utf8_next_char(p);
    if (!*p || strlen(text) > NOTE_LIMIT) {
        gtk_label_set_text(GTK_LABEL(note_error), *p ? "Text can be up to 1 MiB." : "Enter some text to save.");
        gtk_widget_show(note_error);
        gtk_widget_grab_focus(note_view);
        return;
    }
    enqueue_text(22, text);
    GtkWidget *parent = editor;
    editor = NULL;
    gtk_widget_destroy(parent);
}

static gboolean note_key(GtkWidget *widget, GdkEventKey *event, gpointer data) {
    if (!(event->state & GDK_CONTROL_MASK)) return FALSE;
    switch (gdk_keyval_to_lower(event->keyval)) {
        case GDK_KEY_s: save_note(widget, data); break;
        case GDK_KEY_z:
            if (event->state & GDK_SHIFT_MASK) restore_note(&redo, &undo);
            else restore_note(&undo, &redo);
            break;
        case GDK_KEY_y: restore_note(&redo, &undo); break;
        default: return FALSE;
    }
    return TRUE;
}

void bc_editor(const uint8_t *content, size_t len, uint32_t fresh) {
    if (editor) {
        gtk_window_present(GTK_WINDOW(editor));
        return;
    }
    static const char *titles[] = {"Edit Note", "New Note", "Edit Snippet", "New Snippet", "Edit Quicklink", "New Quicklink", "Edit AI Command", "New AI Command"};
    editor = secondary_window(titles[fresh < G_N_ELEMENTS(titles) ? fresh : 0], TRUE);
    gtk_window_set_default_size(GTK_WINDOW(editor), 540, 360);
    g_signal_connect(editor, "destroy", G_CALLBACK(note_closed), NULL);
    g_signal_connect(editor, "key-press-event", G_CALLBACK(note_key), NULL);
    GtkHeaderBar *bar = GTK_HEADER_BAR(gtk_window_get_titlebar(GTK_WINDOW(editor)));
    gtk_header_bar_set_show_close_button(bar, FALSE);
    gtk_header_bar_pack_start(bar, command_button("Cancel", G_CALLBACK(dismiss), editor, FALSE));
    gtk_header_bar_pack_end(bar, command_button("Save", G_CALLBACK(save_note), NULL, TRUE));
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(editor), box);
    GtkWidget *overlay = gtk_overlay_new();
    pack(box, overlay, TRUE);
    note_view = gtk_text_view_new();
    atk_object_set_name(gtk_widget_get_accessible(note_view), fresh >= 6 ? "AI Command" : fresh >= 4 ? "Quicklink" : fresh >= 2 ? "Snippet" : "Note");
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(note_view), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(note_view), 18);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(note_view), 18);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(note_view), 16);
    gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(note_view), 16);
    gtk_container_add(GTK_CONTAINER(overlay), scroller(note_view));
    note_hint = gtk_label_new(fresh >= 6 ? "Name: …\nKeyword: …\nPrompt, with {selection} for the selected text" :
                              fresh >= 4 ? "Name: …\nKeyword: …\nURL" :
                              fresh >= 2 ? "Name: …\nKeyword: …\nSnippet text" : "The first line becomes the note title.");
    gtk_style_context_add_class(gtk_widget_get_style_context(note_hint), "dim-label");
    gtk_label_set_xalign(GTK_LABEL(note_hint), 0);
    gtk_widget_set_margin_start(note_hint, 20);
    gtk_widget_set_margin_top(note_hint, 16);
    gtk_widget_set_valign(note_hint, GTK_ALIGN_START);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), note_hint);
    gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(overlay), note_hint, TRUE);
    note_error = label("", "error");
    gtk_widget_set_margin_start(note_error, 18);
    gtk_widget_set_margin_top(note_error, 8);
    gtk_widget_set_margin_bottom(note_error, 8);
    pack(box, note_error, FALSE);
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(note_view));
    if (len) gtk_text_buffer_set_text(buffer, (const char *)content, len);
    g_signal_connect(buffer, "begin-user-action", G_CALLBACK(note_before_edit), NULL);
    g_signal_connect(buffer, "changed", G_CALLBACK(note_changed), NULL);
    gtk_widget_show_all(editor);
    note_changed(buffer, NULL);
    gtk_window_present(GTK_WINDOW(editor));
    gtk_widget_grab_focus(note_view);
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(buffer, &end);
    gtk_text_buffer_place_cursor(buffer, &end);
    gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(note_view), gtk_text_buffer_get_insert(buffer));
}

static GtkWidget *welcome_appearance, *welcome_history, *welcome_extensions;

static void welcome_closed(GtkWidget *widget, gpointer data) {
    (void)widget;
    (void)data;
    if (welcome) enqueue(25);
    welcome = NULL;
}

static void finish_welcome(GtkWidget *button, gpointer store) {
    (void)button;
    uint32_t light = gtk_combo_box_get_active(GTK_COMBO_BOX(welcome_appearance));
    uint32_t history = gtk_switch_get_active(GTK_SWITCH(welcome_history));
    enqueue(39 | (gtk_switch_get_active(GTK_SWITCH(welcome_extensions)) << 8));
    enqueue(24 | (light << 8) | (history << 9) | (GPOINTER_TO_UINT(store) << 10));
    GtkWidget *parent = welcome;
    welcome = NULL;
    gtk_widget_destroy(parent);
}

void bc_welcome(uint32_t flags, uint32_t light, uint32_t history, const uint8_t *logo, size_t logo_len) {
    if (welcome) {
        gtk_window_present(GTK_WINDOW(welcome));
        return;
    }
    welcome = secondary_window("Welcome to Cuebar", FALSE);
    g_signal_connect(welcome, "destroy", G_CALLBACK(welcome_closed), NULL);
    GtkWidget *box = preferences_box(welcome);
    g_autofree char *path = string(logo, logo_len);
    g_autoptr(GdkPixbuf) image = gdk_pixbuf_new_from_file_at_scale(path, 64, 64, TRUE, NULL);
    if (image) {
        gtk_window_set_icon(GTK_WINDOW(welcome), image);
        pack(box, gtk_image_new_from_pixbuf(image), FALSE);
    }
    GtkWidget *keys = gtk_box_new(GTK_ORIENTATION_VERTICAL, 7);
    preference(keys, "Open Cuebar", NULL, gtk_label_new(flags & 2 ? shortcut_text(flags) : "Launch manually"));
    preference(keys, "Open a result", NULL, gtk_label_new("Enter"));
    preference(keys, "Show actions", NULL, gtk_label_new("Ctrl + K"));
    pack(box, keys, FALSE);
    pack(box, gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE);
    welcome_appearance = appearance_control(box, light);
    welcome_history = history_control(box, history);
    welcome_extensions = extensions_control(box, flags);
    GtkWidget *commands = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget *skip = command_button("Skip", G_CALLBACK(dismiss), welcome, FALSE);
    gtk_widget_set_halign(skip, GTK_ALIGN_START);
    pack(commands, skip, TRUE);
    pack(commands, command_button("Open Store", G_CALLBACK(finish_welcome), GUINT_TO_POINTER(1), FALSE), FALSE);
    GtkWidget *start = command_button("Start Searching", G_CALLBACK(finish_welcome), NULL, TRUE);
    pack(commands, start, FALSE);
    pack(box, commands, FALSE);
    gtk_widget_show_all(welcome);
    gtk_window_present(GTK_WINDOW(welcome));
    gtk_widget_grab_focus(start);
}
