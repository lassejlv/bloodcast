#include "launcher.h"

// Keep edits local until close so typing a custom ID doesn't write settings per key.
static void model_changed(GtkEntry *entry, gpointer key) {
    g_object_set_data_full(G_OBJECT(settings), key, g_strdup(gtk_entry_get_text(entry)), g_free);
}

static void settings_closed(GtkWidget *widget, gpointer data) {
    (void)data;
    const char *codex = g_object_get_data(G_OBJECT(widget), "codex-model");
    const char *claude = g_object_get_data(G_OBJECT(widget), "claude-model");
    if (codex) enqueue_text(42, codex);
    if (claude) enqueue_text(43, claude);
    settings = NULL;
    enqueue(21);
}

static gboolean escape_close(GtkWidget *widget, GdkEventKey *event, gpointer data) {
    (void)data;
    if (event->keyval != GDK_KEY_Escape) return FALSE;
    gtk_window_close(GTK_WINDOW(widget));
    return TRUE;
}

GtkWidget *secondary_window(const char *title, gboolean resizable) {
    GtkWidget *widget = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(widget), title);
    gtk_window_set_resizable(GTK_WINDOW(widget), resizable);
    gtk_window_set_position(GTK_WINDOW(widget), GTK_WIN_POS_CENTER);
    GtkWidget *bar = gtk_header_bar_new();
    gtk_header_bar_set_title(GTK_HEADER_BAR(bar), title);
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(bar), TRUE);
    gtk_window_set_titlebar(GTK_WINDOW(widget), bar);
    g_signal_connect(widget, "key-press-event", G_CALLBACK(escape_close), NULL);
    return widget;
}

GtkWidget *preferences_box(GtkWidget *parent) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 18);
    gtk_container_set_border_width(GTK_CONTAINER(box), 22);
    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    GdkRectangle area;
    GdkDisplay *display = gdk_display_get_default();
    gdk_monitor_get_workarea(gdk_display_get_monitor_at_window(display, gtk_widget_get_window(window) ?: gdk_get_default_root_window()), &area);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(scroll), TRUE);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll), MAX(240, area.height - 90));
    gtk_container_add(GTK_CONTAINER(scroll), box);
    gtk_container_add(GTK_CONTAINER(parent), scroll);
    return box;
}

static void appearance_changed(GtkComboBox *combo, gpointer data) {
    (void)data;
    int light = gtk_combo_box_get_active(combo);
    if (light >= 0) enqueue(16 | (light << 8));
}

static void provider_changed(GtkComboBox *combo, gpointer data) {
    (void)data;
    int index = gtk_combo_box_get_active(combo);
    if (index >= 0) enqueue(41 | ((index + 1) << 8));
}

static void history_changed(GtkSwitch *toggle, GParamSpec *spec, gpointer data) {
    (void)spec;
    (void)data;
    enqueue(17 | (gtk_switch_get_active(toggle) << 8));
}

static gboolean scroll_past(GtkWidget *combo, GdkEvent *event, gpointer data) {
    (void)event;
    (void)data;
    g_signal_stop_emission_by_name(combo, "scroll-event");
    return FALSE;
}

void preference(GtkWidget *box, const char *title, const char *note, GtkWidget *control) {
    if (GTK_IS_COMBO_BOX(control)) g_signal_connect(control, "scroll-event", G_CALLBACK(scroll_past), NULL);
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 24);
    GtkWidget *text = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
    GtkWidget *caption = gtk_label_new(title);
    gtk_label_set_xalign(GTK_LABEL(caption), 0);
    gtk_label_set_mnemonic_widget(GTK_LABEL(caption), control);
    pack(text, caption, FALSE);
    if (note) pack(text, label(note, "dim-label"), FALSE);
    gtk_widget_set_valign(text, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(control, GTK_ALIGN_CENTER);
    pack(row, text, TRUE);
    pack(row, control, FALSE);
    pack(box, row, FALSE);
}

const char *shortcut_text(uint32_t flags) {
    return flags & 8 ? "Ctrl + Alt + Space" : flags & 2 ? "Alt + Space" : "Not registered";
}

GtkWidget *appearance_control(GtkWidget *box, uint32_t light) {
    GtkWidget *combo = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo), "Dark");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo), "Light");
    gtk_combo_box_set_active(GTK_COMBO_BOX(combo), light != 0);
    preference(box, "Launcher appearance", NULL, combo);
    return combo;
}

GtkWidget *history_control(GtkWidget *box, uint32_t history) {
    GtkWidget *toggle = gtk_switch_new();
    gtk_widget_set_name(toggle, "history");
    gtk_switch_set_active(GTK_SWITCH(toggle), history != 0);
    preference(box, "Clipboard history", "Text, images and files. In memory by default.", toggle);
    return toggle;
}

GtkWidget *extensions_control(GtkWidget *box, uint32_t flags) {
    GtkWidget *toggle = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(toggle), (flags & 256) != 0);
    preference(box, "Raycast extensions", "Adds the Raycast Store. Needs Bun 1.5 or newer.", toggle);
    return toggle;
}

static void extensions_changed(GtkSwitch *toggle, GParamSpec *spec, gpointer data) {
    (void)spec;
    (void)data;
    enqueue(39 | (gtk_switch_get_active(toggle) << 8));
}

static void compact_changed(GtkSwitch *toggle, GParamSpec *spec, gpointer data) {
    (void)spec;
    (void)data;
    enqueue(46 | (gtk_switch_get_active(toggle) << 8));
}

static void model_control(GtkWidget *box, const char *title, const char *key, const uint8_t *menu, size_t len) {
    g_autofree char *value = string(menu, len);
    g_auto(GStrv) lines = g_strsplit(value, "\n", -1);
    GtkWidget *combo = gtk_combo_box_text_new_with_entry();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo), "Automatic");
    for (size_t i = 1; lines[i]; ++i) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo), lines[i]);
    GtkEntry *field = GTK_ENTRY(gtk_bin_get_child(GTK_BIN(combo)));
    gtk_entry_set_max_length(field, 256);
    gtk_entry_set_text(field, *lines[0] ? lines[0] : "Automatic");
    g_signal_connect(field, "changed", G_CALLBACK(model_changed), (gpointer)key);
    preference(box, title, "Choose or enter a model ID.", combo);
}

static void effort_changed(GtkComboBox *combo, gpointer code) {
    int index = gtk_combo_box_get_active(combo);
    if (index >= 0) enqueue(GPOINTER_TO_UINT(code) | ((uint32_t)index << 8));
}

static void effort_control(GtkWidget *box, const char *title, uint32_t code, uint32_t index) {
    const char *names[] = {"Automatic", "Low", "Medium", "High", "Extra High", "Max"};
    GtkWidget *combo = gtk_combo_box_text_new();
    for (guint i = 0; i < G_N_ELEMENTS(names); ++i) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo), names[i]);
    gtk_combo_box_set_active(GTK_COMBO_BOX(combo), (int)index);
    g_signal_connect(combo, "changed", G_CALLBACK(effort_changed), GUINT_TO_POINTER(code));
    preference(box, title, NULL, combo);
}

void bc_settings(uint32_t light, uint32_t glass, uint32_t history, uint32_t flags,
                 const uint8_t *codex, size_t clen, const uint8_t *claude, size_t alen) {
    (void)glass;
    if (settings) {
        gtk_window_present(GTK_WINDOW(settings));
        return;
    }
    settings = secondary_window("Bloodcast Settings", FALSE);
    g_signal_connect(settings, "destroy", G_CALLBACK(settings_closed), NULL);
    GtkWidget *box = preferences_box(settings);
    GtkWidget *combo = appearance_control(box, light);
    g_signal_connect(combo, "changed", G_CALLBACK(appearance_changed), NULL);
    GtkWidget *small = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(small), (flags >> 20) & 1);
    g_signal_connect(small, "notify::active", G_CALLBACK(compact_changed), NULL);
    preference(box, "Compact mode", "Show only the search bar until you type.", small);
    GtkWidget *toggle = history_control(box, history);
    g_signal_connect(toggle, "notify::active", G_CALLBACK(history_changed), NULL);
    g_signal_connect(extensions_control(box, flags), "notify::active", G_CALLBACK(extensions_changed), NULL);
    GtkWidget *provider = gtk_combo_box_text_new();
    const char *names[] = {"Ollama", "Codex CLI", "Claude Code", "OpenAI", "Anthropic"};
    for (guint i = 0; i < G_N_ELEMENTS(names); ++i) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(provider), names[i]);
    gtk_combo_box_set_active(GTK_COMBO_BOX(provider), (int)((flags >> 9) & 7) - 1);
    g_signal_connect(provider, "changed", G_CALLBACK(provider_changed), NULL);
    preference(box, "Ask AI", "Default provider for questions.", provider);
    model_control(box, "Codex CLI model", "codex-model", codex, clen);
    effort_control(box, "Codex CLI reasoning effort", 44, (flags >> 14) & 7);
    model_control(box, "Claude Code model", "claude-model", claude, alen);
    effort_control(box, "Claude Code reasoning effort", 45, (flags >> 17) & 7);
    preference(box, "Global shortcut", NULL, gtk_label_new(shortcut_text(flags)));
    pack(box, gtk_separator_new(GTK_ORIENTATION_HORIZONTAL), FALSE);
    GtkWidget *commands = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget *folder = gtk_button_new_with_label("Open Extensions Folder");
    GtkWidget *refresh = gtk_button_new_with_label("Refresh Commands");
    g_signal_connect(folder, "clicked", G_CALLBACK(clicked), GUINT_TO_POINTER(19));
    g_signal_connect(refresh, "clicked", G_CALLBACK(clicked), GUINT_TO_POINTER(20));
    pack(commands, folder, TRUE);
    pack(commands, refresh, TRUE);
    pack(box, commands, FALSE);
    gtk_widget_show_all(settings);
    gtk_window_present(GTK_WINDOW(settings));
}
