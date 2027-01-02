#include "launcher.h"
#include <string.h>

#ifdef GDK_WINDOWING_X11
#include <poll.h>
#endif

char *paste_target;
gboolean clipboard_dirty = TRUE;
gulong clipboard_watch;
GdkAtom pending_text;

uint32_t bc_copy(const uint8_t *text, size_t len) {
    if (len > G_MAXINT) return 0;
    GtkClipboard *clipboard = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    g_autofree char *value = string(text, len);
    gtk_clipboard_set_text(clipboard, value, len);
    clipboard_dirty = TRUE;
    gtk_clipboard_set_can_store(clipboard, NULL, 0);
    gtk_clipboard_store(clipboard);
    return 1;
}

static void clipboard_changed(GtkClipboard *clipboard, GdkEventOwnerChange *event, gpointer data) {
    (void)clipboard;
    (void)event;
    (void)data;
    clipboard_dirty = TRUE;
}

static gboolean private_format(const char *name) {
    g_autofree char *lower = g_ascii_strdown(name, -1);
    return strstr(lower, "password") || strstr(lower, "secret") || strstr(lower, "sensitive") ||
           strstr(lower, "keepass") || strstr(lower, "bitwarden") || strstr(lower, "concealed") ||
           strstr(lower, "transient") || strstr(lower, "exclude-from");
}

#ifdef GDK_WINDOWING_X11
static gboolean wait_selection(Display *x, Window requestor, Atom dest, int type, gint64 deadline) {
    XEvent event;
    struct pollfd fd = {.fd = ConnectionNumber(x), .events = POLLIN};
    for (;;) {
        while (XCheckTypedWindowEvent(x, requestor, type, &event)) {
            if (type == SelectionNotify) return event.xselection.property == dest;
            if (event.xproperty.atom == dest && event.xproperty.state == PropertyNewValue) return TRUE;
        }
        gint64 left = deadline - g_get_monotonic_time();
        if (left <= 0 || poll(&fd, 1, (int)((left + 999) / 1000)) <= 0) return FALSE;
    }
}

static GBytes *x11_contents(Display *x, Atom target, size_t cap) {
    Window requestor = XCreateSimpleWindow(x, DefaultRootWindow(x), 0, 0, 1, 1, 0, 0, 0);
    Atom dest = gdk_x11_get_xatom_by_name("CUEBAR_SELECTION");
    Atom incr = gdk_x11_get_xatom_by_name("INCR");
    gint64 deadline = g_get_monotonic_time() + 500000;
    XSelectInput(x, requestor, PropertyChangeMask);
    XConvertSelection(x, gdk_x11_get_xatom_by_name("CLIPBOARD"), target, dest, requestor, CurrentTime);
    g_autoptr(GByteArray) bytes = g_byte_array_new();
    gboolean complete = FALSE, incremental = FALSE;
    while (wait_selection(x, requestor, dest, incremental ? PropertyNotify : SelectionNotify, deadline)) {
        if (!incremental) {
            XEvent event;
            while (XCheckTypedWindowEvent(x, requestor, PropertyNotify, &event)) {}
        }
        Atom type;
        int format;
        unsigned long count, extra;
        unsigned char *chunk = NULL;
        int status = XGetWindowProperty(x, requestor, dest, 0, (cap - bytes->len + 3) / 4,
                                        False, AnyPropertyType, &type, &format, &count, &extra, &chunk);
        gboolean ok = status == Success && !extra;
        if (ok && type == incr && !incremental) {
            ok = format == 32 && (!count || (count == 1 && *(unsigned long *)chunk <= cap));
            incremental = TRUE;
        } else if (ok) {
            ok = format == 8 && count <= cap - bytes->len;
            if (ok && count) g_byte_array_append(bytes, chunk, count);
            complete = ok && (!incremental || !count);
        }
        if (chunk) XFree(chunk);
        if (!ok) break;
        XDeleteProperty(x, requestor, dest);
        if (complete || g_get_monotonic_time() >= deadline) break;
    }
    XDestroyWindow(x, requestor);
    XFlush(x);
    return complete ? g_byte_array_free_to_bytes(g_steal_pointer(&bytes)) : NULL;
}
#endif

static GBytes *clipboard_contents(GtkClipboard *clipboard, GdkAtom target, size_t cap) {
#ifdef GDK_WINDOWING_X11
    GdkDisplay *display = gtk_clipboard_get_display(clipboard);
    if (GDK_IS_X11_DISPLAY(display)) {
        Display *x = gdk_x11_display_get_xdisplay(display);
        Window owner = XGetSelectionOwner(x, gdk_x11_get_xatom_by_name("CLIPBOARD"));
        if (!owner) return NULL;
        GdkWindow *local = gdk_x11_window_lookup_for_display(display, owner);
        if (!local || gdk_window_get_window_type(local) == GDK_WINDOW_FOREIGN)
            return x11_contents(x, gdk_x11_atom_to_xatom(target), cap);
    }
#endif
    g_autoptr(GtkSelectionData) value = gtk_clipboard_wait_for_contents(clipboard, target);
    if (!value || gtk_selection_data_get_format(value) != 8) return NULL;
    int len;
    const uint8_t *data = gtk_selection_data_get_data_with_length(value, &len);
    if (!data || len <= 0 || (size_t)len > cap) return NULL;
    return g_bytes_new(data, len);
}

static uint32_t file_paths(const uint8_t *data, size_t len, uint8_t *out, size_t cap, gboolean gnome) {
    if (len && !data[len - 1]) len--;
    if (!len || memchr(data, 0, len)) return 2;
    g_autofree char *text = string(data, len);
    char *start = text;
    if (gnome) {
        if (!g_str_has_prefix(start, "copy\n") && !g_str_has_prefix(start, "cut\n")) return 2;
        start = strchr(start, '\n') + 1;
    }
    size_t used = 0;
    g_auto(GStrv) uris = g_uri_list_extract_uris(start);
    for (size_t i = 0; uris[i]; i++) {
        g_autofree char *host = NULL;
        g_autofree char *path = g_filename_from_uri(uris[i], &host, NULL);
        if (!path || !g_path_is_absolute(path) || (host && *host && g_ascii_strcasecmp(host, "localhost")) ||
            !g_utf8_validate(path, -1, NULL) || strpbrk(path, "\r\n")) return 2;
        size_t n = strlen(path);
        if (used + n + (i != 0) > cap) return 2;
        if (i) out[used++] = '\n';
        memcpy(out + used, path, n);
        used += n;
    }
    return used ? ((uint32_t)used << 8) | 4 : 2;
}

uint32_t bc_copied(void) {
    return !clipboard_watch || clipboard_dirty || !gdk_display_supports_selection_notification(gdk_display_get_default());
}

uint32_t bc_rich(uint8_t *out, size_t cap) {
    GtkClipboard *clipboard = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    pending_text = GDK_NONE;
    if (!clipboard_watch)
        clipboard_watch = g_signal_connect(clipboard, "owner-change", G_CALLBACK(clipboard_changed), NULL);
    if (!clipboard_dirty && gdk_display_supports_selection_notification(gdk_display_get_default())) return 1;
    clipboard_dirty = FALSE;
    cap = MIN(cap, RICH_LIMIT);
    g_autofree GdkAtom *targets = NULL;
    int count;
    if (!gtk_clipboard_wait_for_targets(clipboard, &targets, &count)) return 2;
    GdkAtom files = GDK_NONE, gnome = GDK_NONE, image = GDK_NONE, utf8 = GDK_NONE;
    for (int i = 0; i < count; i++) {
        g_autofree char *name = gdk_atom_name(targets[i]);
        if (!name || private_format(name)) return 2;
        if (!strcmp(name, "text/uri-list")) files = targets[i];
        if (!strcmp(name, "x-special/gnome-copied-files")) gnome = targets[i];
        if (!strcmp(name, "image/png")) image = targets[i];
        if (!strcmp(name, "UTF8_STRING") || !g_ascii_strcasecmp(name, "text/plain;charset=utf-8")) utf8 = targets[i];
    }
    GdkAtom target = files ? files : gnome ? gnome : image;
    if (!target) {
        pending_text = utf8;
        return utf8 || gtk_targets_include_text(targets, count) ? 0 : 2;
    }
    g_autoptr(GBytes) value = clipboard_contents(clipboard, target, target == image ? cap : RICH_LIMIT);
    if (!value) return 2;
    size_t len;
    const uint8_t *data = g_bytes_get_data(value, &len);
    if (!data || !len) return 2;
    if (target != image) return file_paths(data, len, out, cap, target == gnome);
    g_autoptr(GdkPixbuf) pixels = preview_png(data, len);
    if (!pixels) return 2;
    memcpy(out, data, len);
    return ((uint32_t)len << 8) | 3;
}

// KDE made this mark up, and clipboard managers on every desktop look for it.
static const char concealed_mark[] = "secret";
enum { OfferContent, OfferMark };

static void offer_rich(GtkClipboard *clipboard, GtkSelectionData *selection, guint info, gpointer data) {
    (void)clipboard;
    gsize len = sizeof concealed_mark - 1;
    const uint8_t *bytes = info == OfferMark ? (const uint8_t *)concealed_mark : g_bytes_get_data(data, &len);
    gtk_selection_data_set(selection, gtk_selection_data_get_target(selection), 8, bytes, len);
}

static void release_rich(GtkClipboard *clipboard, gpointer data) {
    (void)clipboard;
    g_bytes_unref(data);
}

static GBytes *uri_list(const uint8_t *data, size_t len) {
    if (!g_utf8_validate((const char *)data, len, NULL) || memchr(data, '\r', len)) return NULL;
    g_autofree char *text = string(data, len);
    g_auto(GStrv) paths = g_strsplit(text, "\n", -1);
    g_autoptr(GString) uris = g_string_new(NULL);
    for (size_t i = 0; paths[i]; i++) {
        if (!g_path_is_absolute(paths[i])) return NULL;
        g_autofree char *uri = g_filename_to_uri(paths[i], NULL, NULL);
        if (!uri || uris->len + strlen(uri) + 2 > RICH_LIMIT) return NULL;
        g_string_append(uris, uri);
        g_string_append(uris, "\r\n");
    }
    return g_string_free_to_bytes(g_steal_pointer(&uris));
}

static uint32_t offer(const GtkTargetEntry *targets, guint count, GBytes *content) {
    g_autoptr(GBytes) bytes = content;
    if (!bytes) return 0;
    GtkClipboard *clipboard = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    if (!gtk_clipboard_set_with_data(clipboard, targets, count, offer_rich, release_rich, bytes)) return 0;
    g_steal_pointer(&bytes);
    clipboard_dirty = TRUE;
    gtk_clipboard_set_can_store(clipboard, NULL, 0);
    gtk_clipboard_store(clipboard);
    return 1;
}

uint32_t bc_copy_rich(uint32_t kind, const uint8_t *data, size_t len) {
    if (!len || len > RICH_LIMIT) return 0;
    if (kind == 3) {
        g_autoptr(GdkPixbuf) pixels = preview_png(data, len);
        if (!pixels) return 0;
    } else if (kind != 4) {
        return 0;
    }
    GtkTargetEntry target = {kind == 3 ? "image/png" : "text/uri-list", 0, OfferContent};
    return offer(&target, 1, kind == 3 ? g_bytes_new(data, len) : uri_list(data, len));
}

uint32_t bc_copy_concealed(uint32_t kind, const uint8_t *data, size_t len) {
    if (!len || len > RICH_LIMIT || (kind && kind != 4)) return 0;
    GtkTargetEntry text[] = {{"UTF8_STRING", 0, OfferContent}, {"text/plain;charset=utf-8", 0, OfferContent},
                             {"text/plain", 0, OfferContent}, {"x-kde-passwordManagerHint", 0, OfferMark}};
    GtkTargetEntry files[] = {{"text/uri-list", 0, OfferContent}, {"x-kde-passwordManagerHint", 0, OfferMark}};
    return kind ? offer(files, G_N_ELEMENTS(files), uri_list(data, len))
                : offer(text, G_N_ELEMENTS(text), g_bytes_new(data, len));
}

uint32_t bc_clipboard(uint8_t *text, size_t capacity) {
    GtkClipboard *clipboard = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    if (pending_text) {
        GdkAtom target = pending_text;
        pending_text = GDK_NONE;
        if (clipboard_dirty) return 0;
        g_autoptr(GBytes) bytes = clipboard_contents(clipboard, target, MIN(capacity, RICH_LIMIT));
        if (!bytes) return 0;
        size_t len;
        const char *data = g_bytes_get_data(bytes, &len);
        if (len && !data[len - 1]) len--;
        if (!len || !g_utf8_validate(data, len, NULL)) return 0;
        memcpy(text, data, len);
        return (uint32_t)len;
    }
    g_autofree char *value = gtk_clipboard_wait_for_text(clipboard);
    if (!value) return 0;
    size_t len = strlen(value);
    if (len > capacity || len > UINT32_MAX) return 0;
    if (len) memcpy(text, value, len);
    return (uint32_t)len;
}

uint32_t bc_paste(uint32_t kind, const uint8_t *data, size_t len) {
#ifdef GDK_WINDOWING_X11
    if (!gtk_widget_get_visible(window) && GDK_IS_X11_DISPLAY(gdk_display_get_default())) {
        Display *x = gdk_x11_display_get_xdisplay(gdk_display_get_default());
        Window target;
        int revert;
        XGetInputFocus(x, &target, &revert);
        g_clear_pointer(&paste_target, g_free);
        if (target > PointerRoot) paste_target = g_strdup_printf("%lu", target);
    }
#endif
    if (!paste_target || !(kind ? bc_copy_rich(kind, data, len) : bc_copy(data, len))) return 0;
    char *argv[] = {"xdotool", "key", "--window", paste_target, "--clearmodifiers", "ctrl+v", NULL};
    return g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL);
}
