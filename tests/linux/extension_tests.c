// Checks how the Linux app draws extension pages. It needs a display, so CI runs it under xvfb-run.
#include "../../native/linux/launcher.h"
#include <glib/gstdio.h>
#include <libsoup/soup.h>
#include <string.h>

uint32_t bc_open(void);
void bc_close(void);
void bc_show(uint32_t visible);
uint32_t bc_poll(uint32_t wait_ms, uint8_t *text, size_t capacity);
void bc_view(const uint8_t *data, size_t len);
void bc_begin(uint32_t light, uint32_t glass, uint32_t back, const uint8_t *query, size_t qlen, const uint8_t *placeholder, size_t plen,
              const uint8_t *filter, size_t flen);
void bc_layout(uint32_t mode, const uint8_t *title, size_t tl, const uint8_t *preview, size_t pl, const uint8_t *meta, size_t ml);
void bc_row(uint32_t index, const uint8_t *group, size_t glen, const uint8_t *title, size_t tlen, const uint8_t *sub, size_t slen,
            const uint8_t *meta, size_t mlen, const uint8_t *icon, size_t ilen, uint32_t rgb);
void bc_end(uint32_t selected, const uint8_t *status, size_t slen, const uint8_t *action, size_t alen, const uint8_t *text, size_t dlen,
            uint32_t loading);
void bc_action(uint32_t index, const uint8_t *label, size_t len, uint32_t filter);
SoupSession *picture_session(void);

#define TEXT(value) (const uint8_t *)(value), strlen(value)
#define ICONS "{\"kind\":\"list\",\"items\":["
static uint8_t typed[1024];

// Draws a page with this many rows the way the app does.
static void draw(const char *view, uint32_t rows, const char *columns) {
    bc_view(TEXT(view));
    bc_begin(0, 0, 1, TEXT(""), TEXT("Search"), TEXT(""));
    bc_layout(columns ? 3 : 0, TEXT(""), TEXT(""), TEXT(columns ? columns : ""));
    for (uint32_t i = 0; i < rows; i++) bc_row(i, TEXT(""), TEXT("Row"), TEXT(""), TEXT(""), TEXT(""), 0);
    bc_end(0, TEXT("Page"), TEXT("Open"), TEXT(""), 0);
}

static void collect(GtkWidget *widget, gpointer images) {
    if (GTK_IS_IMAGE(widget)) g_ptr_array_add(images, widget);
    else if (GTK_IS_CONTAINER(widget)) gtk_container_foreach(GTK_CONTAINER(widget), collect, images);
}

static GtkWidget *image_in(GtkWidget *widget, guint index) {
    g_autoptr(GPtrArray) images = g_ptr_array_new();
    collect(widget, images);
    g_assert_cmpuint(index, <, images->len);
    return images->pdata[index];
}

static GtkWidget *row_image(int row) { return image_in(GTK_WIDGET(gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), row)), 0); }

// The color in the middle of an image, or 0 while it is empty.
static uint32_t middle(GtkWidget *image) {
    cairo_surface_t *surface = NULL;
    g_object_get(image, "surface", &surface, NULL);
    if (!surface) return 0;
    cairo_surface_flush(surface);
    int w = cairo_image_surface_get_width(surface), h = cairo_image_surface_get_height(surface);
    uint32_t pixel;
    memcpy(&pixel, cairo_image_surface_get_data(surface) + h / 2 * cairo_image_surface_get_stride(surface) + w / 2 * 4, 4);
    cairo_surface_destroy(surface);
    return pixel;
}

static guint solid(GtkWidget *image) {
    cairo_surface_t *surface = NULL;
    guint count = 0;
    g_object_get(image, "surface", &surface, NULL);
    if (!surface) return 0;
    cairo_surface_flush(surface);
    for (int y = 0; y < cairo_image_surface_get_height(surface); y++)
        for (int x = 0; x < cairo_image_surface_get_width(surface); x++)
            count += cairo_image_surface_get_data(surface)[y * cairo_image_surface_get_stride(surface) + x * 4 + 3] > 100;
    cairo_surface_destroy(surface);
    return count;
}

// Runs the app's loop until the image shows something else than `before`.
static uint32_t wait_for(GtkWidget *image, uint32_t before) {
    gint64 end = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;
    while (middle(image) == before && g_get_monotonic_time() < end) bc_poll(10, typed, sizeof typed);
    return middle(image);
}

static void icons(void) {
    g_autofree char *dir = g_dir_make_tmp("cuebar-XXXXXX", NULL), *file = g_build_filename(dir, "blue.png", NULL);
    g_autoptr(GdkPixbuf) blue = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 64, 64);
    gdk_pixbuf_fill(blue, 0x0000ffff);
    g_assert_true(gdk_pixbuf_save(blue, file, "png", NULL, NULL));
    g_autofree char *view = g_strdup_printf(ICONS
        "{\"title\":\"File\",\"image\":{\"file\":\"%s\"}},"
        "{\"title\":\"Color\",\"image\":{\"fill\":[255,0,0,255]}},"
        "{\"title\":\"Symbol\",\"image\":{\"symbol\":\"CircleFilled\",\"tint\":[0,255,0,255]}},"
        "{\"title\":\"SVG\",\"image\":{\"url\":\"data:image/svg+xml,%%3Csvg xmlns='http://www.w3.org/2000/svg' width='4' height='4'%%3E%%3Crect width='4' height='4' fill='%%23ffff00'/%%3E%%3C/svg%%3E\"}},"
        "{\"title\":\"Missing\",\"image\":{\"file\":\"/nowhere.png\",\"fallback\":{\"fill\":[255,0,255,255]}}},"
        "{\"title\":\"Letter\",\"image\":{\"text\":\"W\"}},"
        "{\"title\":\"Round\",\"image\":{\"file\":\"%s\",\"mask\":\"circle\"}},"
        "{\"title\":\"None\"}]}", file, file);
    draw(view, 8, NULL);
    g_assert_cmphex(middle(row_image(0)), ==, 0xff0000ff);
    g_assert_cmphex(middle(row_image(1)), ==, 0xffff0000);
    g_assert_cmphex(middle(row_image(2)), ==, 0xff00ff00);
    g_assert_cmphex(middle(row_image(3)), ==, 0xffffff00);
    g_assert_cmphex(middle(row_image(4)), ==, 0xffff00ff);
    g_assert_cmpuint(solid(row_image(5)), >, 20);
    g_assert_cmpuint(solid(row_image(0)), ==, 24 * 24);
    g_assert_cmpuint(solid(row_image(6)), <, 24 * 24 * 85 / 100);
    g_autoptr(GPtrArray) images = g_ptr_array_new();
    collect(GTK_WIDGET(gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), 7)), images);
    g_assert_cmpuint(images->len, ==, 0);
    g_remove(file);
    g_rmdir(dir);
}

// Every name has an icon of its own in the table, and none of them falls back to the missing one.
static void built_in_icons(void) {
    g_autofree char *path = asset("data", "raycast-icons.txt"), *own = asset("data", "raycast-icons-linux.txt"), *all = NULL, *ours = NULL;
    g_assert_true(g_file_get_contents(path, &all, NULL, NULL) && g_file_get_contents(own, &ours, NULL, NULL));
    g_auto(GStrv) lines = g_strsplit(g_strchomp(all), "\n", -1), mapped = g_strsplit(g_strchomp(ours), "\n", -1);
    g_assert_cmpuint(g_strv_length(lines), ==, g_strv_length(mapped));
    for (int i = 0; lines[i]; i++) {
        g_auto(GStrv) name = g_strsplit(lines[i], "\t", 2), icon = g_strsplit(mapped[i], "\t", 2);
        g_assert_cmpstr(name[0], ==, icon[0]);
        g_autofree char *symbolic = g_strconcat(icon[1], "-symbolic", NULL);
        if (strspn(icon[1], "0123456789ABCDEF") != strlen(icon[1]) && !gtk_icon_theme_has_icon(gtk_icon_theme_get_default(), symbolic))
            g_error("%s has no icon %s", name[0], symbolic);
    }
}

static void tiles(void) {
    draw("{\"kind\":\"grid\",\"tile\":{\"columns\":5,\"aspect\":2,\"inset\":\"sm\"},\"items\":["
         "{\"title\":\"Red\",\"image\":{\"fill\":\"red\"}},{\"title\":\"Blue\",\"image\":{\"fill\":\"blue\"}}]}", 2, "5");
    while (gtk_events_pending()) gtk_main_iteration();
    GtkWidget *tile = GTK_WIDGET(gtk_flow_box_get_child_at_index(GTK_FLOW_BOX(grid), 0)), *image = image_in(tile, 0);
    GtkWidget *other = image_in(GTK_WIDGET(gtk_flow_box_get_child_at_index(GTK_FLOW_BOX(grid), 1)), 0);
    g_assert_cmpint(gtk_widget_get_allocated_width(tile), ==, (WIDTH - 2 * TILE_EDGE - 4 * TILE_GAP) / 5);
    g_assert_cmpint(gtk_widget_get_allocated_width(image), >, gtk_widget_get_allocated_height(image) * 3 / 2);
    g_assert_cmphex(middle(image), !=, 0);
    g_assert_cmphex(middle(image), !=, middle(other));
}

static void serve(SoupServer *server, SoupServerMessage *message, const char *path, GHashTable *query, gpointer picture) {
    (void)server;
    (void)query;
    GBytes *body = picture;
    if (!strcmp(path, "/plain")) {
        soup_server_message_set_redirect(message, SOUP_STATUS_FOUND, "http://127.0.0.1:9/blue.png");
        return;
    }
    if (!strcmp(path, "/gone")) {
        soup_server_message_set_status(message, SOUP_STATUS_NOT_FOUND, NULL);
        return;
    }
    soup_server_message_set_status(message, SOUP_STATUS_OK, NULL);
    SoupMessageBody *out = soup_server_message_get_response_body(message);
    soup_message_body_append_bytes(out, body);
    // A picture with this much behind it is still a picture, so only the limit can refuse it.
    if (!strcmp(path, "/large")) soup_message_body_append_take(out, g_malloc0(11 << 20), 11 << 20);
}

static void web_images(void) {
    g_autofree char *dir = g_dir_make_tmp("cuebar-XXXXXX", NULL), *pem = g_build_filename(dir, "server.pem", NULL);
    const char *make[] = {"openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "2", "-subj", "/CN=127.0.0.1",
                          "-addext", "subjectAltName=IP:127.0.0.1", "-keyout", pem, "-out", "-", NULL};
    g_autofree char *certificate = NULL, *key = NULL;
    int status;
    g_assert_true(g_spawn_sync(NULL, (char **)make, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &certificate, NULL, &status, NULL) && !status);
    g_assert_true(g_file_get_contents(pem, &key, NULL, NULL));
    g_autofree char *both = g_strconcat(certificate, key, NULL);
    g_assert_true(g_file_set_contents(pem, both, -1, NULL));
    g_autoptr(GTlsCertificate) identity = g_tls_certificate_new_from_file(pem, NULL);
    g_autoptr(GTlsDatabase) trusted = g_tls_file_database_new(pem, NULL);
    g_assert_true(identity && trusted);
    soup_session_set_tls_database(picture_session(), trusted);

    g_autoptr(GdkPixbuf) blue = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 64, 64);
    gdk_pixbuf_fill(blue, 0x0000ffff);
    char *png;
    gsize len;
    g_assert_true(gdk_pixbuf_save_to_buffer(blue, &png, &len, "png", NULL, NULL));
    g_autoptr(GBytes) picture = g_bytes_new_take(png, len);
    g_autoptr(SoupServer) server = soup_server_new("tls-certificate", identity, NULL);
    soup_server_add_handler(server, NULL, serve, picture, NULL);
    g_assert_true(soup_server_listen_local(server, 0, SOUP_SERVER_LISTEN_HTTPS | SOUP_SERVER_LISTEN_IPV4_ONLY, NULL));
    GSList *uris = soup_server_get_uris(server);
    int port = g_uri_get_port(uris->data);
    g_slist_free_full(uris, (GDestroyNotify)g_uri_unref);

    g_autofree char *view = g_strdup_printf(ICONS
        "{\"title\":\"Works\",\"image\":{\"url\":\"https://127.0.0.1:%d/blue.png\",\"fallback\":{\"fill\":[255,0,0,255]}}},"
        "{\"title\":\"Too large\",\"image\":{\"url\":\"https://127.0.0.1:%d/large\",\"fallback\":{\"fill\":[255,0,0,255]}}},"
        "{\"title\":\"Leaves https\",\"image\":{\"url\":\"https://127.0.0.1:%d/plain\",\"fallback\":{\"fill\":[255,0,0,255]}}},"
        "{\"title\":\"Gone\",\"image\":{\"url\":\"https://127.0.0.1:%d/gone\",\"fallback\":{\"fill\":[255,0,0,255]}}}]}", port, port, port, port);
    draw(view, 4, NULL);
    // Drawing came back before anything was downloaded.
    for (int i = 0; i < 4; i++) g_assert_cmphex(middle(row_image(i)), ==, 0);
    g_assert_cmphex(wait_for(row_image(0), 0), ==, 0xff0000ff);
    for (int i = 1; i < 4; i++) g_assert_cmphex(wait_for(row_image(i), 0), ==, 0xffff0000);
    // Drawn again, the picture is there at once.
    draw(view, 4, NULL);
    g_assert_cmphex(middle(row_image(0)), ==, 0xff0000ff);
    soup_session_abort(picture_session());
    g_remove(pem);
    g_rmdir(dir);
}

static uint32_t press(guint key, GdkModifierType held) {
    while (bc_poll(1, typed, sizeof typed)) {}
    g_autofree GdkKeymapKey *places = NULL;
    int count = 0;
    gdk_keymap_get_entries_for_keyval(gdk_keymap_get_for_display(gdk_display_get_default()), key, &places, &count);
    g_assert_cmpint(count, >, 0);
    GdkEvent *event = gdk_event_new(GDK_KEY_PRESS);
    event->key.window = g_object_ref(gtk_widget_get_window(window));
    event->key.keyval = key;
    event->key.state = held;
    event->key.hardware_keycode = (guint16)places[0].keycode;
    event->key.group = (guint8)places[0].group;
    gdk_event_set_device(event, gdk_seat_get_keyboard(gdk_display_get_default_seat(gdk_display_get_default())));
    gtk_widget_event(window, event);
    gdk_event_free(event);
    return bc_poll(1, typed, sizeof typed);
}

static const char shortcuts_page[] = ICONS "{\"title\":\"One\",\"actions\":[{\"title\":\"Open\"},"
    "{\"title\":\"Rename\",\"shortcut\":{\"key\":\"r\",\"modifiers\":[\"cmd\"]}},"
    "{\"title\":\"Top\",\"section\":\"Move\",\"shortcut\":{\"key\":\"arrowUp\",\"modifiers\":[\"cmd\",\"opt\"]}},"
    "{\"title\":\"Menu\",\"shortcut\":{\"key\":\"k\",\"modifiers\":[\"cmd\"]}},"
    "{\"title\":\"Pin\",\"shortcut\":{\"key\":\"p\",\"modifiers\":[\"cmd\",\"shift\"]}},"
    "{\"title\":\"Letter\",\"shortcut\":{\"key\":\"b\",\"modifiers\":[]}}]}]}";

static void shortcut_keys(void) {
    draw(shortcuts_page, 1, NULL);
    g_assert_cmphex(press(GDK_KEY_r, GDK_CONTROL_MASK), ==, 13 | 1 << 8);
    g_assert_cmphex(press(GDK_KEY_Up, GDK_CONTROL_MASK | GDK_MOD1_MASK), ==, 13 | 2 << 8);
    g_assert_cmphex(press(GDK_KEY_P, GDK_CONTROL_MASK | GDK_SHIFT_MASK), ==, 13 | 4 << 8);
    g_assert_cmphex(press(GDK_KEY_R, GDK_CONTROL_MASK | GDK_SHIFT_MASK), ==, 0);
    // Cuebar's own keys keep working.
    g_assert_cmphex(press(GDK_KEY_k, GDK_CONTROL_MASK), ==, 6);
    g_assert_cmphex(press(GDK_KEY_p, GDK_CONTROL_MASK), ==, 33);
    // Typing isn't a shortcut, and other pages have none.
    g_assert_cmphex(press(GDK_KEY_b, 0) & 0xff, !=, 13);
    draw("", 1, NULL);
    g_assert_cmphex(press(GDK_KEY_r, GDK_CONTROL_MASK), ==, 0);
}

static void find_shortcut(GtkWidget *widget, gpointer text) {
    if (GTK_IS_ACCEL_LABEL(widget)) {
        guint key;
        GdkModifierType mods;
        gtk_accel_label_get_accel(GTK_ACCEL_LABEL(widget), &key, &mods);
        g_autofree char *name = gtk_accelerator_name(key, mods);
        g_string_append_printf(text, "%s=%s;", gtk_label_get_text(GTK_LABEL(widget)), key ? name : "");
    } else if (GTK_IS_SEPARATOR_MENU_ITEM(widget)) g_string_append(text, "---;");
    else if (GTK_IS_LABEL(widget)) g_string_append_printf(text, "# %s;", gtk_label_get_text(GTK_LABEL(widget)));
    else if (GTK_IS_CONTAINER(widget)) gtk_container_foreach(GTK_CONTAINER(widget), find_shortcut, text);
}

static void shortcuts_in_menu(void) {
    draw(shortcuts_page, 1, NULL);
    bc_action(0, TEXT("Open"), 0);
    bc_action(1, TEXT("Rename"), 0);
    bc_action(2, TEXT("Top"), 0);
    g_autoptr(GString) text = g_string_new(NULL);
    find_shortcut(menu, text);
    g_assert_cmpstr(text->str, ==, "Open=Return;Rename=<Primary>r;---;# Move;Top=<Primary><Alt>Up;");
    gtk_widget_destroy(menu);
}

// Lets GTK place what was drawn.
static void arrange(void) {
    for (gint64 end = g_get_monotonic_time() + 100000; g_get_monotonic_time() < end;) bc_poll(10, typed, sizeof typed);
}

// Draws a page that the plain rows describe with this text.
static void draw_text_page(const char *view, const char *text) {
    bc_view(TEXT(view));
    bc_begin(0, 0, 1, TEXT(""), TEXT("Search"), TEXT(""));
    bc_layout(0, TEXT(""), TEXT(""), TEXT(""));
    bc_end(0, TEXT("Notes"), TEXT(""), TEXT(text), 0);
    arrange();
}

static void find_label(GtkWidget *widget, gpointer data) {
    gpointer *found = data;
    if (GTK_IS_LABEL(widget) && !strcmp(gtk_label_get_text(GTK_LABEL(widget)), found[0])) found[1] = widget;
    else if (GTK_IS_CONTAINER(widget)) gtk_container_forall(GTK_CONTAINER(widget), find_label, data);
}

static GtkWidget *labelled(GtkWidget *within, const char *text) {
    gpointer found[] = {(gpointer)text, NULL};
    find_label(within, found);
    if (!found[1]) g_error("No label says %s", text);
    return found[1];
}

static gboolean has_class(GtkWidget *widget, const char *class) { return gtk_style_context_has_class(gtk_widget_get_style_context(widget), class); }

static void markdown_page(void) {
    draw_text_page("{\"kind\":\"detail\",\"detail\":{\"page\":\"1\",\"markdown\":[[\"h1\",{},\"Title\"],"
        "[\"p\",{},\"Some \",[\"strong\",{},\"bold\"],\" & \",[\"a\",{\"href\":\"https://a.example/?a=1&b=2\"},\"web\"],\" \",[\"a\",{\"href\":\"file:///etc/passwd\"},\"file\"]],"
        "[\"ul\",{},[\"li\",{},\"One\"],[\"li\",{\"checked\":true},\"Two\"]],"
        "[\"table\",{},[\"thead\",{},[\"tr\",{},[\"th\",{},\"A\"],[\"th\",{\"align\":\"right\"},\"B\"]]],[\"tbody\",{},[\"tr\",{},[\"td\",{},\"1\"],[\"td\",{\"align\":\"right\"},\"2\"]]]],"
        "[\"pre\",{},[\"code\",{},\"x = <1>\\n\"]],"
        "[\"p\",{},[\"img\",{\"url\":\"data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' width='40' height='20'/%3E\",\"width\":100}]]],"
        "\"metadata\":[{\"type\":\"label\",\"title\":\"Status\",\"text\":\"Open\"},{\"type\":\"separator\"},"
        "{\"type\":\"tags\",\"title\":\"Labels\",\"tags\":[{\"text\":\"bug\",\"color\":\"red\"}]},"
        "{\"type\":\"link\",\"title\":\"Site\",\"text\":\"cuebar.app\",\"target\":\"https://cuebar.app\"}]}}", "# Title");
    g_assert_true(gtk_widget_get_mapped(pane));
    g_assert_false(gtk_widget_get_mapped(detail));
    g_assert_true(has_class(labelled(pane, "Title"), "h1"));
    const char *text = gtk_label_get_label(GTK_LABEL(labelled(pane, "Some bold & web file")));
    g_assert_nonnull(strstr(text, "https://a.example/?a=1&amp;b=2"));
    g_assert_null(strstr(text, "file:"));
    labelled(pane, "One");
    labelled(pane, "☑");
    g_assert_true(has_class(labelled(pane, "x = <1>"), "code"));
    GtkWidget *left = labelled(pane, "1"), *right = labelled(pane, "2"), *table = gtk_widget_get_ancestor(left, GTK_TYPE_GRID);
    g_assert_true(table && table == gtk_widget_get_ancestor(right, GTK_TYPE_GRID));
    g_assert_cmpfloat(gtk_label_get_xalign(GTK_LABEL(right)), ==, 1);
    // The metadata has a column of its own, next to the text.
    GtkWidget *status = labelled(pane, "Status");
    int x = 0, title = 0;
    gtk_widget_translate_coordinates(status, window, 0, 0, &x, NULL);
    gtk_widget_translate_coordinates(labelled(pane, "Title"), window, 0, 0, &title, NULL);
    g_assert_cmpint(x, >, WIDTH - 240);
    g_assert_cmpint(title, <, 40);
    labelled(pane, "bug");
    labelled(pane, "cuebar.app ↗");
    // The title stands where the search field is, which comes back with the next page.
    g_assert_true(gtk_widget_get_mapped(labelled(window, "Notes")) && !gtk_widget_get_mapped(entry));
    draw("", 1, NULL);
    arrange();
    g_assert_true(gtk_widget_get_mapped(entry) && !gtk_widget_get_mapped(pane));
}

static void picture_size(void) {
    draw_text_page("{\"kind\":\"detail\",\"detail\":{\"page\":\"2\",\"markdown\":[[\"p\",{},[\"img\",{\"url\":"
        "\"data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' width='40' height='20'%3E%3Crect width='40' height='20'/%3E%3C/svg%3E\"}]],"
        "[\"p\",{},[\"img\",{\"width\":100,\"url\":"
        "\"data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' width='40' height='20'%3E%3Crect width='40' height='20'/%3E%3C/svg%3E\"}]],"
        "[\"p\",{},[\"img\",{\"url\":"
        "\"data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' width='4000' height='2000'%3E%3Crect width='4000' height='2000'/%3E%3C/svg%3E\"}]]]}}", "x");
    int expected[][2] = {{40, 20}, {100, 50}, {WIDTH - 36, (WIDTH - 36) / 2}};
    for (guint i = 0; i < G_N_ELEMENTS(expected); i++) {
        g_assert_cmpint(gtk_widget_get_allocated_width(image_in(pane, i)), ==, expected[i][0]);
        g_assert_cmpint(gtk_widget_get_allocated_height(image_in(pane, i)), ==, expected[i][1]);
    }
}

static void place_in_page(void) {
    g_autoptr(GString) lines = g_string_new(NULL);
    for (int i = 0; i < 60; i++) g_string_append_printf(lines, ",[\"p\",{},\"Line %d\"]", i);
    const char *form = "{\"kind\":\"detail\",\"detail\":{\"page\":\"%s\",\"markdown\":[[\"h1\",{},\"%s\"]%s]}}";
    g_autofree char *first = g_strdup_printf(form, "a", "One", lines->str), *changed = g_strdup_printf(form, "a", "Two", lines->str);
    g_autofree char *other = g_strdup_printf(form, "b", "Three", lines->str);
    draw_text_page(first, "x");
    GtkAdjustment *place = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(gtk_widget_get_ancestor(labelled(pane, "One"), GTK_TYPE_SCROLLED_WINDOW)));
    g_assert_cmpfloat(gtk_adjustment_get_value(place), ==, 0);
    g_assert_cmphex(press(GDK_KEY_Page_Down, 0), ==, 0);
    double down = gtk_adjustment_get_value(place);
    g_assert_cmpfloat(down, >, 200);
    draw_text_page(changed, "x");
    labelled(pane, "Two");
    g_assert_cmpfloat(gtk_adjustment_get_value(place), ==, down);
    draw_text_page(other, "x");
    g_assert_cmpfloat(gtk_adjustment_get_value(place), ==, 0);
}

static void empty_page(void) {
    draw_text_page("{\"kind\":\"list\",\"items\":[],\"empty\":{\"title\":\"No issues\",\"text\":\"Create one\",\"image\":{\"symbol\":\"Star\"}}}", "No issues");
    g_assert_true(gtk_widget_get_mapped(labelled(empty, "No issues")) && gtk_widget_get_mapped(labelled(empty, "Create one")));
    g_assert_cmpuint(solid(image_in(empty, 0)), >, 20);
    g_assert_true(gtk_widget_get_mapped(entry) && !gtk_widget_get_mapped(detail));
}

int main(int argc, char **argv) {
    g_test_init(&argc, &argv, NULL);
    // Without a desktop session there is no accessibility bus, and its warning would end the run.
    g_setenv("NO_AT_BRIDGE", "1", TRUE);
    if (!bc_open()) g_error("No display to draw on");
    bc_show(1);
    g_test_add_func("/extension/icons", icons);
    g_test_add_func("/extension/built-in-icons", built_in_icons);
    g_test_add_func("/extension/tiles", tiles);
    g_test_add_func("/extension/web-images", web_images);
    g_test_add_func("/extension/shortcut-keys", shortcut_keys);
    g_test_add_func("/extension/shortcuts-in-menu", shortcuts_in_menu);
    g_test_add_func("/extension/markdown", markdown_page);
    g_test_add_func("/extension/picture-size", picture_size);
    g_test_add_func("/extension/place-in-page", place_in_page);
    g_test_add_func("/extension/empty-page", empty_page);
    int failed = g_test_run();
    bc_close();
    return failed;
}
