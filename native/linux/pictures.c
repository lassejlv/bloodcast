#include "launcher.h"
#include <glib/gstdio.h>
#include <libsoup/soup.h>
#include <math.h>
#include <string.h>
#include <sys/stat.h>

enum {
    DOWNLOAD_LIMIT = 10 << 20, FILE_LIMIT = 40 << 20, INLINE_LIMIT = 256 << 10, CACHE_LIMIT = 64 << 20,
    PIXEL_LIMIT = 100000000, CHUNK = 64 << 10, PATIENCE = 30, TEXT_SIDE = 17,
};

// A picture that is ready, on its way, or failed. A failed one is tried again after a while.
typedef struct {
    GdkPixbuf *pixels;
    gint64 used;
    gboolean pending;
    GSList *waiting;
} Entry;

typedef struct {
    GtkWidget *image;
    JsonObject *source;
    int width, height;
    PictureStyle style;
    GdkRGBA plain;
} Drawing;

typedef struct {
    char *key, *file;
    int side;
    GBytes *data;
    GByteArray *received;
    SoupMessage *message;
    GCancellable *stop;
    guint timer;
} Work;

// How much of a tile a symbol or an emoji takes.
static const double SMALL = 0.6;
// Names the longest side a picture had before it was made to fit.
static const char LONGEST[] = "cuebar-longest";
static GHashTable *cache;

static void settle(Drawing *drawing, gboolean visible);

GdkRGBA ink(double alpha) {
    double shade = light_theme ? 0x17 / 255.0 : 0xfa / 255.0;
    return (GdkRGBA){shade, shade, shade, alpha};
}

gboolean named_color(const char *name, GdkRGBA *out) {
    static const struct { const char *name, *light, *dark; } names[] = {
        {"blue", "#0067c0", "#4ca0ff"}, {"green", "#107c10", "#4ec96e"}, {"magenta", "#c2186f", "#ff69af"},
        {"orange", "#c85000", "#ff9940"}, {"purple", "#744da9", "#b88cff"}, {"red", "#c42b1c", "#ff6b61"},
        {"yellow", "#9d5d00", "#fcca46"},
    };
    for (size_t i = 0; i < G_N_ELEMENTS(names); i++)
        if (!strcmp(name, names[i].name)) return gdk_rgba_parse(out, light_theme ? names[i].light : names[i].dark);
    if (strcmp(name, "primary-text") && strcmp(name, "secondary-text")) return FALSE;
    *out = ink(*name == 'p' ? 1 : 0.62);
    return TRUE;
}

// A name, or red, green, blue and alpha.
gboolean view_color(JsonNode *value, GdkRGBA *out) {
    if (!value || !JSON_NODE_HOLDS_ARRAY(value)) return named_color(node_text(value), out);
    JsonArray *parts = json_node_get_array(value);
    if (json_array_get_length(parts) != 4) return FALSE;
    double part[4];
    for (int i = 0; i < 4; i++) part[i] = json_array_get_double_element(parts, i) / 255;
    *out = (GdkRGBA){part[0], part[1], part[2], part[3]};
    return TRUE;
}

static void free_entry(gpointer data) {
    Entry *entry = data;
    g_clear_object(&entry->pixels);
    g_free(entry);
}

static void free_drawing(gpointer data) {
    Drawing *drawing = data;
    if (drawing->image) g_object_remove_weak_pointer(G_OBJECT(drawing->image), (gpointer *)&drawing->image);
    json_object_unref(drawing->source);
    g_free(drawing);
}

static void free_work(gpointer data) {
    Work *work = data;
    g_clear_handle_id(&work->timer, g_source_remove);
    g_clear_pointer(&work->data, g_bytes_unref);
    g_clear_pointer(&work->received, g_byte_array_unref);
    g_clear_object(&work->message);
    g_clear_object(&work->stop);
    g_free(work->key);
    g_free(work->file);
    g_free(work);
}

// Drops the pictures that went unused the longest.
static void trim(void) {
    for (;;) {
        gsize total = 0;
        const char *oldest = NULL;
        gint64 used = G_MAXINT64;
        GHashTableIter all;
        gpointer key, value;
        g_hash_table_iter_init(&all, cache);
        while (g_hash_table_iter_next(&all, &key, &value)) {
            Entry *entry = value;
            if (!entry->pixels) continue;
            total += gdk_pixbuf_get_byte_length(entry->pixels);
            if (entry->used < used) { used = entry->used; oldest = key; }
        }
        if (total <= CACHE_LIMIT || !oldest) return;
        g_hash_table_remove(cache, oldest);
    }
}

static void keep(const char *key, GdkPixbuf *pixels) {
    Entry *entry = g_hash_table_lookup(cache, key);
    if (!entry) {
        entry = g_new0(Entry, 1);
        g_hash_table_insert(cache, g_strdup(key), entry);
    }
    entry->pending = FALSE;
    entry->used = g_get_monotonic_time();
    g_set_object(&entry->pixels, pixels);
}

static void finish(Work *work, GdkPixbuf *pixels) {
    if (!cache) return;
    keep(work->key, pixels);
    Entry *entry = g_hash_table_lookup(cache, work->key);
    GSList *waiting = g_steal_pointer(&entry->waiting);
    for (GSList *at = waiting; at; at = at->next) {
        Drawing *drawing = at->data;
        if (drawing->image) settle(drawing, TRUE);
        else free_drawing(drawing);
    }
    g_slist_free(waiting);
    trim();
}

static void sized(GdkPixbufLoader *loader, int width, int height, gpointer data) {
    int *longest = data, side = *longest;
    *longest = MAX(width, height);
    if (width < 1 || height < 1 || (gint64)width * height > PIXEL_LIMIT) {
        gdk_pixbuf_loader_set_size(loader, 0, 0);
        return;
    }
    double ratio = (double)side / MAX(width, height);
    if (ratio < 1 || gdk_pixbuf_format_is_scalable(gdk_pixbuf_loader_get_format(loader)))
        gdk_pixbuf_loader_set_size(loader, MAX(1, (int)lround(width * ratio)), MAX(1, (int)lround(height * ratio)));
}

static GdkPixbuf *decode(GBytes *data, int side) {
    gsize len;
    const guchar *bytes = g_bytes_get_data(data, &len);
    if (!len) return NULL;
    g_autoptr(GdkPixbufLoader) loader = gdk_pixbuf_loader_new();
    int longest = side;
    g_signal_connect(loader, "size-prepared", G_CALLBACK(sized), &longest);
    gboolean ok = gdk_pixbuf_loader_write(loader, bytes, len, NULL);
    if (!gdk_pixbuf_loader_close(loader, NULL) || !ok) return NULL;
    GdkPixbuf *pixels = gdk_pixbuf_loader_get_pixbuf(loader), *upright = pixels ? gdk_pixbuf_apply_embedded_orientation(pixels) : NULL;
    if (upright) {
        g_autofree char *size = g_strdup_printf("%d", longest);
        gdk_pixbuf_set_option(upright, LONGEST, size);
    }
    return upright;
}

static GBytes *read_file(const char *path) {
    GStatBuf about;
    char *text;
    gsize len;
    if (g_stat(path, &about) || !S_ISREG(about.st_mode) || about.st_size > FILE_LIMIT || !g_file_get_contents(path, &text, &len, NULL)) return NULL;
    return g_bytes_new_take(text, len);
}

static GBytes *read_embedded(const char *address) {
    const char *comma = strchr(address, ',');
    if (!comma) return NULL;
    gsize len;
    if (g_strstr_len(address, comma - address, ";base64")) {
        guchar *bytes = g_base64_decode(comma + 1, &len);
        return g_bytes_new_take(bytes, len);
    }
    return g_uri_unescape_bytes(comma + 1, -1, NULL, NULL);
}

static void decode_apart(GTask *task, gpointer object, gpointer data, GCancellable *stop) {
    (void)object;
    (void)stop;
    Work *work = data;
    if (!work->data) work->data = g_str_has_prefix(work->file, "data:") ? read_embedded(work->file) : read_file(work->file);
    g_task_return_pointer(task, work->data ? decode(work->data, work->side) : NULL, g_object_unref);
}

static void decoded(GObject *object, GAsyncResult *result, gpointer data) {
    (void)object;
    (void)data;
    g_autoptr(GdkPixbuf) pixels = g_task_propagate_pointer(G_TASK(result), NULL);
    finish(g_task_get_task_data(G_TASK(result)), pixels);
}

static void decode_later(Work *work) {
    g_autoptr(GTask) task = g_task_new(NULL, NULL, decoded, NULL);
    g_task_set_task_data(task, work, free_work);
    g_task_run_in_thread(task, decode_apart);
}

static void give_up(Work *work) {
    finish(work, NULL);
    free_work(work);
}

static void received(GObject *stream, GAsyncResult *result, gpointer data) {
    Work *work = data;
    g_autoptr(GBytes) part = g_input_stream_read_bytes_finish(G_INPUT_STREAM(stream), result, NULL);
    if (!part || work->received->len + g_bytes_get_size(part) > DOWNLOAD_LIMIT) {
        give_up(work);
        return;
    }
    if (g_bytes_get_size(part)) {
        g_byte_array_append(work->received, g_bytes_get_data(part, NULL), g_bytes_get_size(part));
        g_input_stream_read_bytes_async(G_INPUT_STREAM(stream), CHUNK, G_PRIORITY_DEFAULT_IDLE, work->stop, received, work);
        return;
    }
    g_clear_handle_id(&work->timer, g_source_remove);
    work->data = g_byte_array_free_to_bytes(g_steal_pointer(&work->received));
    decode_later(work);
}

static gboolean secure(SoupMessage *message) { return !strcmp(g_uri_get_scheme(soup_message_get_uri(message)), "https"); }

static void answered(GObject *session, GAsyncResult *result, gpointer data) {
    Work *work = data;
    g_autoptr(GInputStream) stream = soup_session_send_finish(SOUP_SESSION(session), result, NULL);
    if (!stream || soup_message_get_status(work->message) != SOUP_STATUS_OK || !secure(work->message) ||
        soup_message_headers_get_content_length(soup_message_get_response_headers(work->message)) > DOWNLOAD_LIMIT) {
        give_up(work);
        return;
    }
    work->received = g_byte_array_new();
    g_input_stream_read_bytes_async(stream, CHUNK, G_PRIORITY_DEFAULT_IDLE, work->stop, received, work);
}

static void redirected(SoupMessage *message, gpointer data) {
    Work *work = data;
    if (!secure(message)) g_cancellable_cancel(work->stop);
}

static gboolean out_of_time(gpointer data) {
    Work *work = data;
    work->timer = 0;
    g_cancellable_cancel(work->stop);
    return G_SOURCE_REMOVE;
}

// Without a cookie jar, so sites can't follow anyone.
SoupSession *picture_session(void) {
    static SoupSession *session;
    if (!session) session = soup_session_new_with_options("user-agent", "Cuebar", "timeout", 15, "max-conns", 24, "max-conns-per-host", 6, NULL);
    return session;
}

static void download(Work *work, const char *address) {
    work->message = soup_message_new(SOUP_METHOD_GET, address);
    if (!work->message || !secure(work->message)) {
        give_up(work);
        return;
    }
    work->stop = g_cancellable_new();
    work->timer = g_timeout_add_seconds(PATIENCE, out_of_time, work);
    g_signal_connect(work->message, "restarted", G_CALLBACK(redirected), work);
    soup_session_send_async(picture_session(), work->message, G_PRIORITY_DEFAULT_IDLE, work->stop, answered, work);
}

static void rounded(cairo_t *cr, double x, double y, double w, double h, double r) {
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI_2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI_2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI_2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI_2);
    cairo_close_path(cr);
}

void fill_rounded(cairo_t *cr, double x, double y, double w, double h, double r, const GdkRGBA *color) {
    rounded(cr, x, y, w, h, MIN(r, MIN(w, h) / 2));
    gdk_cairo_set_source_rgba(cr, color);
    cairo_fill(cr);
}

static void draw_text(cairo_t *cr, const char *text, double size, double width, double height, double enlarged, const GdkRGBA *color) {
    g_autoptr(PangoLayout) layout = gtk_widget_create_pango_layout(window, text);
    PangoFontDescription *font = pango_font_description_copy(pango_context_get_font_description(pango_layout_get_context(layout)));
    pango_font_description_set_absolute_size(font, size * PANGO_SCALE);
    pango_layout_set_font_description(layout, font);
    pango_font_description_free(font);
    PangoRectangle box;
    pango_layout_get_pixel_extents(layout, &box, NULL);
    double ratio = MIN(enlarged, MIN(width / MAX(1, box.width), height / MAX(1, box.height)));
    cairo_save(cr);
    cairo_translate(cr, (width - box.width * ratio) / 2, (height - box.height * ratio) / 2);
    cairo_scale(cr, ratio, ratio);
    cairo_move_to(cr, -box.x, -box.y);
    gdk_cairo_set_source_rgba(cr, color);
    pango_cairo_show_layout(cr, layout);
    cairo_restore(cr);
}

// A character from an emoji font has its own colors. Its light and dark parts become more and less solid, so it can
// be drawn in one color like the other symbols.
static GdkPixbuf *character(gunichar letter, int side, gboolean bright) {
    char text[7] = "";
    g_unichar_to_utf8(letter, text);
    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, side, side);
    cairo_t *cr = cairo_create(surface);
    GdkRGBA plain = bright ? (GdkRGBA){1, 1, 1, 1} : (GdkRGBA){0, 0, 0, 1};
    // Arrows and signs are small for their font size, and would look lost next to other symbols. Emoji fill theirs.
    double edge = letter < 0x1F000 ? side * 0.1 : 0;
    cairo_translate(cr, edge, edge);
    draw_text(cr, text, side * 0.8, side - 2 * edge, side - 2 * edge, 1.6, &plain);
    cairo_destroy(cr);
    GdkPixbuf *pixels = gdk_pixbuf_get_from_surface(surface, 0, 0, side, side);
    cairo_surface_destroy(surface);
    guchar *row = gdk_pixbuf_get_pixels(pixels);
    for (int y = 0; y < side; y++, row += gdk_pixbuf_get_rowstride(pixels))
        for (guchar *at = row; at < row + side * 4; at += 4) {
            double shade = (0.3 * at[0] + 0.59 * at[1] + 0.11 * at[2]) / 255;
            at[3] = (guchar)(at[3] * (bright ? 0.5 + 0.5 * shade : 1 - 0.5 * shade));
        }
    return pixels;
}

// The symbolic icon or the code point that stands for each of Raycast's icons.
static const char *symbol_name(const char *name) {
    static GHashTable *names;
    if (!names) {
        names = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
        g_autofree char *path = asset("data", "raycast-icons-linux.txt"), *text = NULL;
        if (path && g_file_get_contents(path, &text, NULL, NULL)) {
            g_auto(GStrv) lines = g_strsplit(text, "\n", -1);
            for (int i = 0; lines[i]; i++) {
                char *tab = strchr(lines[i], '\t');
                if (tab) g_hash_table_insert(names, g_strndup(lines[i], tab - lines[i]), g_strdup(tab + 1));
            }
        }
    }
    const char *found = g_hash_table_lookup(names, name);
    return found ? found : "image-missing";
}

static GdkPixbuf *symbol(const char *name, int side, gboolean bright) {
    const char *found = symbol_name(name);
    if (strspn(found, "0123456789ABCDEF") == strlen(found)) return character((gunichar)strtoul(found, NULL, 16), side, bright);
    g_autofree char *symbolic = g_strconcat(found, "-symbolic", NULL);
    const char *wanted[] = {symbolic, "image-missing-symbolic", NULL};
    g_autoptr(GtkIconInfo) info = gtk_icon_theme_choose_icon(gtk_icon_theme_get_default(), wanted, side, GTK_ICON_LOOKUP_FORCE_SIZE);
    GdkRGBA white = {1, 1, 1, 1};
    return info ? gtk_icon_info_load_symbolic(info, &white, NULL, NULL, NULL, NULL, NULL) : NULL;
}

static GdkPixbuf *file_icon(const char *path, int side) {
    g_autoptr(GFile) file = g_file_new_for_path(path);
    g_autoptr(GFileInfo) about = g_file_query_info(file, G_FILE_ATTRIBUTE_STANDARD_ICON, 0, NULL, NULL);
    GIcon *icon = about ? g_file_info_get_icon(about) : NULL;
    g_autoptr(GtkIconInfo) info = icon ? gtk_icon_theme_lookup_by_gicon(gtk_icon_theme_get_default(), icon, side, GTK_ICON_LOOKUP_FORCE_SIZE) : NULL;
    return info ? gtk_icon_info_load_icon(info, NULL) : NULL;
}

static void draw_pixels(cairo_t *cr, GdkPixbuf *pixels, double width, double height, gboolean cover, gboolean circle,
                        double corner, const GdkRGBA *tint) {
    double w = gdk_pixbuf_get_width(pixels), h = gdk_pixbuf_get_height(pixels);
    double ratio = cover ? MAX(width / w, height / h) : MIN(width / w, height / h);
    double x = (width - w * ratio) / 2, y = (height - h * ratio) / 2;
    double left = MAX(0, x), top = MAX(0, y), wide = MIN(width, w * ratio), tall = MIN(height, h * ratio);
    double radius = circle ? MIN(wide, tall) / 2 : corner;
    cairo_save(cr);
    if (radius) {
        rounded(cr, left, top, wide, tall, radius);
        cairo_clip(cr);
    }
    cairo_translate(cr, x, y);
    cairo_scale(cr, ratio, ratio);
    if (tint) cairo_push_group(cr);
    gdk_cairo_set_source_pixbuf(cr, pixels, 0, 0);
    cairo_paint(cr);
    if (tint) {
        cairo_pattern_t *shape = cairo_pop_group(cr);
        gdk_cairo_set_source_rgba(cr, tint);
        cairo_mask(cr, shape);
        cairo_pattern_destroy(shape);
    }
    cairo_restore(cr);
}

enum { MISSING, READY, WAITING, UNSEEN };

static int find(Drawing *drawing, const char *kind, const char *value, int side, gboolean bright, gboolean visible, GdkPixbuf **pixels) {
    g_autofree char *key = g_strdup_printf("%s:%d:%d:%s", kind, side, bright, value);
    Entry *entry = g_hash_table_lookup(cache, key);
    gint64 now = g_get_monotonic_time();
    if (entry && entry->pending) {
        entry->waiting = g_slist_prepend(entry->waiting, drawing);
        return WAITING;
    }
    if (entry && (entry->pixels || now - entry->used < PATIENCE * G_USEC_PER_SEC)) {
        entry->used = now;
        *pixels = entry->pixels;
        return entry->pixels ? READY : MISSING;
    }
    gboolean embedded = g_str_has_prefix(value, "data:"), file = !strcmp(kind, "file");
    GStatBuf about;
    // Small ones are read right away, so a page that redraws its own picture never shows a blank frame.
    gboolean small = file ? g_stat(value, &about) || about.st_size <= INLINE_LIMIT : embedded && strlen(value) <= INLINE_LIMIT;
    if (small || (!file && strcmp(kind, "url"))) {
        g_autoptr(GBytes) data = !small ? NULL : file ? read_file(value) : read_embedded(value);
        g_autoptr(GdkPixbuf) made = data ? decode(data, side) : small ? NULL :
            !strcmp(kind, "symbol") ? symbol(value, side, bright) : file_icon(value, side);
        keep(key, made);
        trim();
        *pixels = made;
        return made ? READY : MISSING;
    }
    // Rows out of sight wait until they are scrolled to.
    if (!visible) return UNSEEN;
    keep(key, NULL);
    entry = g_hash_table_lookup(cache, key);
    entry->pending = TRUE;
    entry->waiting = g_slist_prepend(entry->waiting, drawing);
    Work *work = g_new0(Work, 1);
    work->key = g_strdup(key);
    work->side = side;
    if (file || embedded) {
        work->file = g_strdup(value);
        decode_later(work);
    } else {
        download(work, value);
    }
    return WAITING;
}

static gboolean appeared(GtkWidget *image, cairo_t *cr, gpointer data) {
    (void)cr;
    g_signal_handlers_disconnect_by_func(image, appeared, data);
    settle(g_object_steal_data(G_OBJECT(image), "drawing"), TRUE);
    return FALSE;
}

// The size a picture asks for, or its own, within the width it was given.
static void measure(Drawing *drawing, JsonObject *source, GdkPixbuf *pixels) {
    double width = number_member(source, "width"), height = number_member(source, "height"), w = TEXT_SIDE, h = TEXT_SIDE;
    const char *longest = pixels ? gdk_pixbuf_get_option(pixels, LONGEST) : NULL;
    if (longest) {
        w = gdk_pixbuf_get_width(pixels);
        h = gdk_pixbuf_get_height(pixels);
        double ratio = atoi(longest) / MAX(w, h);
        w *= ratio;
        h *= ratio;
    }
    double scale = width > 0 ? width / w : height > 0 ? height / h : 1;
    w = width > 0 ? width : w * scale;
    h = height > 0 ? height : h * scale;
    scale = MIN(1, drawing->width / w);
    drawing->width = MAX(1, (int)round(w * scale));
    drawing->height = CLAMP((int)round(h * scale), 1, 8000);
    gtk_widget_set_size_request(drawing->image, drawing->width, drawing->height);
}

static void show(Drawing *drawing, JsonObject *source, const char *kind, GdkPixbuf *pixels) {
    if (drawing->style == PICTURE_NATURAL) measure(drawing, source, pixels);
    gboolean tile = drawing->style == PICTURE_TILE || drawing->style == PICTURE_COVER;
    int scale = gtk_widget_get_scale_factor(window);
    double width = drawing->width, height = drawing->height;
    const char *mask = text_member(source, "mask"), *value = text_member(source, kind);
    gboolean circle = !strcmp(mask, "circle");
    double corner = tile ? 8 : !strcmp(mask, "roundedRectangle") ? MIN(width, height) * 0.22 : 0;
    GdkRGBA color = drawing->plain, fill;
    gboolean tinted = view_color(member(source, "tint"), &color), symbolic = !strcmp(kind, "symbol"), text = !strcmp(kind, "text");
    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, drawing->width * scale, drawing->height * scale);
    cairo_surface_set_device_scale(surface, scale, scale);
    cairo_t *cr = cairo_create(surface);
    if (tile && (symbolic || text)) {
        double side = MIN(width, height) * SMALL;
        cairo_translate(cr, round((width - side) / 2), round((height - side) / 2));
        width = height = side;
    }
    if (!strcmp(kind, "fill")) {
        if (view_color(member(source, "fill"), &fill)) fill_rounded(cr, 0, 0, width, height, circle ? MIN(width, height) / 2 : corner, &fill);
    } else if (pixels) {
        draw_pixels(cr, pixels, width, height, drawing->style == PICTURE_COVER && !symbolic, circle && !symbolic, symbolic ? 0 : corner, symbolic || tinted ? &color : NULL);
    } else {
        draw_text(cr, symbolic ? value + 6 : value, height * (symbolic ? 0.62 : 0.8), width, height, 1, &color);
    }
    cairo_destroy(cr);
    gtk_image_set_from_surface(GTK_IMAGE(drawing->image), surface);
    cairo_surface_destroy(surface);
}

// Draws the source, or the first fallback that works.
static void settle(Drawing *drawing, gboolean visible) {
    static const char *const kinds[] = {"symbol", "text", "file", "url", "icon", "fill"};
    double side = MAX(drawing->width, drawing->height);
    for (JsonObject *source = drawing->source; source; source = object_member(source, "fallback")) {
        const char *kind = NULL;
        for (size_t i = 0; i < G_N_ELEMENTS(kinds) && !kind; i++) if (member(source, kinds[i])) kind = kinds[i];
        if (!kind) continue;
        const char *value = text_member(source, kind);
        gboolean symbolic = !strcmp(kind, "symbol"), number = symbolic && strlen(value) == 8 && g_str_has_prefix(value, "Number");
        GdkPixbuf *pixels = NULL;
        if (!number && strcmp(kind, "text") && strcmp(kind, "fill")) {
            GdkRGBA color = drawing->plain;
            view_color(member(source, "tint"), &color);
            gboolean bright = symbolic && 0.3 * color.red + 0.59 * color.green + 0.11 * color.blue > 0.5;
            if (symbolic && drawing->style == PICTURE_NATURAL) side = TEXT_SIDE;
            else if (symbolic) side = MIN(drawing->width, drawing->height) * (drawing->style == PICTURE_ICON ? 1 : SMALL);
            else if (drawing->style == PICTURE_COVER) side *= 2;
            int state = find(drawing, kind, value, (int)ceil(side * gtk_widget_get_scale_factor(window)), bright, visible, &pixels);
            if (state == UNSEEN) {
                g_object_set_data_full(G_OBJECT(drawing->image), "drawing", drawing, free_drawing);
                g_signal_connect(drawing->image, "draw", G_CALLBACK(appeared), NULL);
            }
            if (state == UNSEEN || state == WAITING) return;
            if (state == MISSING) continue;
        }
        show(drawing, source, kind, pixels);
        break;
    }
    free_drawing(drawing);
}

// An image of this size that draws itself as soon as its picture is there. `plain` colors symbols without a tint.
GtkWidget *picture(JsonObject *source, int width, int height, PictureStyle style, GdkRGBA plain) {
    if (!cache) cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, free_entry);
    GtkWidget *image = gtk_image_new();
    // A picture in a text has no size before it is there.
    gtk_widget_set_size_request(image, style == PICTURE_NATURAL ? 1 : width, style == PICTURE_NATURAL ? 1 : height);
    gtk_widget_set_halign(image, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(image, GTK_ALIGN_CENTER);
    if (!source) return image;
    Drawing *drawing = g_new0(Drawing, 1);
    *drawing = (Drawing){image, json_object_ref(source), width, height, style, plain};
    g_object_add_weak_pointer(G_OBJECT(image), (gpointer *)&drawing->image);
    settle(drawing, FALSE);
    return image;
}

// The launcher is hidden and lets go of its pictures.
void bc_tidy(void) {
    GHashTableIter all;
    gpointer value;
    if (!cache) return;
    g_hash_table_iter_init(&all, cache);
    while (g_hash_table_iter_next(&all, NULL, &value)) if (!((Entry *)value)->pending) g_hash_table_iter_remove(&all);
}
