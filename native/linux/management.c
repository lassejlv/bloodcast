#include "launcher.h"
#include <string.h>

#ifdef GDK_WINDOWING_X11
#include <X11/Xatom.h>
#include <unistd.h>

typedef struct {
    GdkRectangle rect;
    gboolean maximized;
} Frame;

Window previous_window;
GHashTable *frames;
static Window recent[512];
static gboolean watching_root;

typedef struct {
    Window id, leader;
    unsigned long pid;
    guint app_class;
} SwitchTarget;

static SwitchTarget targets[G_N_ELEMENTS(recent)];
static uint32_t target_count;

static unsigned long property(Display *x, Window target, const char *name, unsigned long *values, long limit) {
    Atom type;
    int format;
    unsigned long count = 0, extra;
    unsigned char *data = NULL;
    if (XGetWindowProperty(x, target, gdk_x11_get_xatom_by_name(name), 0, limit, False, AnyPropertyType,
                           &type, &format, &count, &extra, &data) != Success || format != 32)
        count = 0;
    if (count) memcpy(values, data, count * sizeof *values);
    if (data) XFree(data);
    return count;
}

static gboolean own_window(Display *x, Window target) {
    GdkWindow *local = gdk_x11_window_lookup_for_display(gdk_display_get_default(), target);
    if (local && gdk_window_get_window_type(local) != GDK_WINDOW_FOREIGN) return TRUE;
    unsigned long pid = 0;
    property(x, target, "_NET_WM_PID", &pid, 1);
    return pid == (unsigned long)getpid();
}

Window foreground(Display *x) {
    Window target = None;
    if (!property(x, DefaultRootWindow(x), "_NET_ACTIVE_WINDOW", &target, 1)) {
        int revert;
        XGetInputFocus(x, &target, &revert);
    }
    if (target <= PointerRoot || target == DefaultRootWindow(x)) return None;
    if (own_window(x, target)) return previous_window;
    Atom type = None;
    property(x, target, "_NET_WM_WINDOW_TYPE", &type, 1);
    if (type == gdk_x11_get_xatom_by_name("_NET_WM_WINDOW_TYPE_DESKTOP") ||
        type == gdk_x11_get_xatom_by_name("_NET_WM_WINDOW_TYPE_DOCK")) return None;
    return target;
}

static gboolean wm_request(Display *x, Window target, const char *name, long a, long b, long c, long d, long e) {
    XEvent event = {.xclient = {.type = ClientMessage, .window = target, .format = 32,
        .message_type = gdk_x11_get_xatom_by_name(name), .data.l = {a, b, c, d, e}}};
    return XSendEvent(x, DefaultRootWindow(x), False, SubstructureNotifyMask | SubstructureRedirectMask, &event);
}

static void remember(Window id) {
    if (!id || id == recent[0]) return;
    size_t i = 0;
    while (i + 1 < G_N_ELEMENTS(recent) && recent[i] && recent[i] != id) i++;
    memmove(recent + 1, recent, i * sizeof *recent);
    recent[0] = id;
}

static GdkFilterReturn track_focus(GdkXEvent *native, GdkEvent *event, gpointer data) {
    (void)event;
    (void)data;
    XEvent *x = native;
    if (x->type == PropertyNotify && x->xproperty.atom == gdk_x11_get_xatom_by_name("_NET_ACTIVE_WINDOW")) {
        Window active = None;
        property(x->xproperty.display, x->xproperty.window, "_NET_ACTIVE_WINDOW", &active, 1);
        remember(active);
    }
    return GDK_FILTER_CONTINUE;
}

void watch_focus(gboolean enabled) {
    GdkWindow *root = gdk_get_default_root_window();
    GdkEventMask events = gdk_window_get_events(root);
    if (enabled) {
        watching_root = !(events & GDK_PROPERTY_CHANGE_MASK);
        if (watching_root) gdk_window_set_events(root, events | GDK_PROPERTY_CHANGE_MASK);
        gdk_window_add_filter(root, track_focus, NULL);
    } else {
        gdk_window_remove_filter(root, track_focus, NULL);
        if (watching_root) gdk_window_set_events(root, events & ~GDK_PROPERTY_CHANGE_MASK);
        target_count = 0;
        memset(recent, 0, sizeof recent);
    }
}

static char *clean_field(const char *text, size_t len) {
    g_autofree char *valid = g_utf8_make_valid(text, len);
    GString *field = g_string_sized_new(len);
    for (const char *p = valid; *p; p = g_utf8_next_char(p)) {
        gunichar ch = g_utf8_get_char(p);
        if (g_unichar_iscntrl(ch) || ch == 0xfeff || ch == 0x2028 || ch == 0x2029) ch = ' ';
        g_string_append_unichar(field, ch);
    }
    g_strstrip(field->str);
    return g_string_free(field, FALSE);
}

static char *window_title(Display *x, Window id) {
    const char *names[] = {"_NET_WM_VISIBLE_NAME", "_NET_WM_NAME", "WM_NAME"};
    for (size_t i = 0; i < G_N_ELEMENTS(names); i++) {
        unsigned char *raw = NULL;
        unsigned long n, extra;
        int format;
        Atom type;
        int status = XGetWindowProperty(x, id, gdk_x11_get_xatom_by_name(names[i]), 0, 1024, False,
                                        AnyPropertyType, &type, &format, &n, &extra, &raw);
        char *title = NULL;
        if (status == Success && format == 8 && n) {
            for (unsigned long j = 0; j < n; j++)
                if (!raw[j]) raw[j] = ' ';
            title = clean_field((const char *)raw, n);
        }
        if (raw) XFree(raw);
        if (title && *title) return title;
        g_free(title);
    }
    return NULL;
}

static gboolean switchable(Display *x, Window id, SwitchTarget *target, char **app, gboolean *minimized) {
    XWindowAttributes attributes;
    if (!XGetWindowAttributes(x, id, &attributes) || attributes.override_redirect ||
        attributes.class != InputOutput || own_window(x, id)) return FALSE;
    Atom type = None;
    property(x, id, "_NET_WM_WINDOW_TYPE", &type, 1);
    if (type && type != gdk_x11_get_xatom_by_name("_NET_WM_WINDOW_TYPE_NORMAL") &&
        type != gdk_x11_get_xatom_by_name("_NET_WM_WINDOW_TYPE_DIALOG")) return FALSE;
    Atom states[64];
    unsigned long count = property(x, id, "_NET_WM_STATE", states, G_N_ELEMENTS(states));
    unsigned long state = NormalState;
    property(x, id, "WM_STATE", &state, 1);
    if (state == WithdrawnState) return FALSE;
    *minimized = state == IconicState;
    for (unsigned long i = 0; i < count; i++) {
        if (states[i] == gdk_x11_get_xatom_by_name("_NET_WM_STATE_SKIP_TASKBAR")) return FALSE;
        if (states[i] == gdk_x11_get_xatom_by_name("_NET_WM_STATE_HIDDEN")) *minimized = TRUE;
    }
    *target = (SwitchTarget){.id = id};
    property(x, id, "_NET_WM_PID", &target->pid, 1);
    property(x, id, "WM_CLIENT_LEADER", &target->leader, 1);
    XClassHint hint = {0};
    XGetClassHint(x, id, &hint);
    const char *name = hint.res_class && *hint.res_class ? hint.res_class : hint.res_name;
    if (name && *name) target->app_class = g_str_hash(name);
    if (app) *app = name ? clean_field(name, strlen(name)) : g_strdup("");
    if (hint.res_class) XFree(hint.res_class);
    if (hint.res_name) XFree(hint.res_name);
    return target->pid || target->leader || target->app_class;
}

static uint32_t list_targets(Display *x, uint8_t *out, size_t cap) {
    Window clients[4096];
    Window root = DefaultRootWindow(x);
    size_t n = property(x, root, "_NET_CLIENT_LIST_STACKING", clients, G_N_ELEMENTS(clients));
    if (!n) n = property(x, root, "_NET_CLIENT_LIST", clients, G_N_ELEMENTS(clients));
    remember(foreground(x));
    size_t used = 0;
    for (size_t i = 0; i < G_N_ELEMENTS(recent) + n && target_count < G_N_ELEMENTS(targets); i++) {
        Window id;
        if (i < G_N_ELEMENTS(recent)) {
            if (!recent[i]) continue;
            size_t j = 0;
            while (j < n && clients[j] != recent[i]) j++;
            if (j == n) continue;
            id = clients[j];
            clients[j] = None;
        } else {
            id = clients[n + G_N_ELEMENTS(recent) - 1 - i];
        }
        if (!id) continue;
        gboolean minimized;
        g_autofree char *app = NULL;
        SwitchTarget target;
        if (!switchable(x, id, &target, &app, &minimized)) continue;
        g_autofree char *title = window_title(x, id);
        if (!title && !*app) continue;
        g_autofree char *icon = g_utf8_strdown(app, -1);
        if (!gtk_icon_theme_has_icon(gtk_icon_theme_get_default(), icon)) *icon = 0;
        g_autofree char *line = g_strdup_printf("%s\t%s\t%s\t%s\n", title ? title : app,
            title && strcmp(title, app) ? app : "", icon, minimized ? "Minimized" : "Window");
        size_t len = strlen(line);
        if (len > cap - used) break;
        memcpy(out + used, line, len);
        used += len;
        targets[target_count++] = target;
    }
    return used;
}

static gboolean activate_target(Display *x, SwitchTarget saved) {
    SwitchTarget live;
    gboolean minimized;
    if (!switchable(x, saved.id, &live, NULL, &minimized) || saved.pid != live.pid ||
        saved.leader != live.leader || saved.app_class != live.app_class) return FALSE;
    Window root = DefaultRootWindow(x);
    unsigned long desktop, current;
    if (property(x, saved.id, "_NET_WM_DESKTOP", &desktop, 1) && desktop < UINT32_MAX &&
        property(x, root, "_NET_CURRENT_DESKTOP", &current, 1) && current != desktop)
        wm_request(x, root, "_NET_CURRENT_DESKTOP", desktop, CurrentTime, 0, 0, 0);
    if (minimized) XMapRaised(x, saved.id);
    if (!wm_request(x, saved.id, "_NET_ACTIVE_WINDOW", 2, CurrentTime, 0, 0, 0)) return FALSE;
    gint64 deadline = g_get_monotonic_time() + 150000;
    do {
        Window active = None;
        if (property(x, root, "_NET_ACTIVE_WINDOW", &active, 1) && active == saved.id) return TRUE;
        g_usleep(2000);
    } while (g_get_monotonic_time() < deadline);
    return FALSE;
}

static GdkRectangle workarea(GdkMonitor *monitor, int scale) {
    GdkRectangle rect;
    gdk_monitor_get_workarea(monitor, &rect);
    return (GdkRectangle){rect.x * scale, rect.y * scale, rect.width * scale, rect.height * scale};
}

static gboolean maximized_window(Display *x, Window target, Atom h, Atom v) {
    Atom states[64];
    unsigned long count = property(x, target, "_NET_WM_STATE", states, G_N_ELEMENTS(states));
    for (unsigned long i = 0; i < count; i++)
        if (states[i] == h || states[i] == v) return TRUE;
    return FALSE;
}

static gboolean frame_extents(Display *x, Window target, int *border, unsigned long *csd) {
    unsigned long wm[4] = {0};
    property(x, target, "_NET_FRAME_EXTENTS", wm, 4);
    memset(csd, 0, 4 * sizeof *csd);
    property(x, target, "_GTK_FRAME_EXTENTS", csd, 4);
    for (int i = 0; i < 4; i++) {
        if (wm[i] > 2048 || csd[i] > 2048) return FALSE;
        border[i] = (int)wm[i] - (int)csd[i];
    }
    return TRUE;
}

static uint32_t arrange(GdkDisplay *display, uint32_t action) {
    Display *x = gdk_x11_display_get_xdisplay(display);
    Window target = gtk_widget_get_visible(window) ? previous_window : foreground(x);
    XWindowAttributes attributes;
    if (!target || !XGetWindowAttributes(x, target, &attributes) || attributes.override_redirect ||
        attributes.map_state != IsViewable) return 0;
    if (own_window(x, target)) return 0;
    Window child;
    int left, top;
    if (!XTranslateCoordinates(x, target, DefaultRootWindow(x), 0, 0, &left, &top, &child)) return 3;
    unsigned long csd[4];
    int border[4];
    if (!frame_extents(x, target, border, csd)) return 3;
    int horizontal = border[0] + border[1], vertical = border[2] + border[3];
    Frame current = {{left - border[0], top - border[2], attributes.width + horizontal,
                      attributes.height + vertical}, FALSE};
    Atom max_h = gdk_x11_get_xatom_by_name("_NET_WM_STATE_MAXIMIZED_HORZ");
    Atom max_v = gdk_x11_get_xatom_by_name("_NET_WM_STATE_MAXIMIZED_VERT");
    current.maximized = maximized_window(x, target, max_h, max_v);
    int scale = gdk_window_get_scale_factor(gdk_get_default_root_window());
    GdkRectangle dest = current.rect;
    GdkMonitor *monitor = gdk_display_get_monitor_at_point(display, (dest.x + dest.width / 2) / scale,
                                                          (dest.y + dest.height / 2) / scale);
    if (!monitor) return 3;
    GdkRectangle area = workarea(monitor, scale);
    gpointer key = GSIZE_TO_POINTER(target);
    if (!frames) frames = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);
    Frame *saved = g_hash_table_lookup(frames, key);
    gboolean maximize = action == 9;
    if (action <= 8) {
        gboolean half_width = action != 3 && action != 4;
        gboolean right = action == 2 || action == 6 || action == 8;
        gboolean bottom = action == 4 || action == 7 || action == 8;
        dest = area;
        if (half_width) dest.width /= 2;
        if (action >= 3) dest.height /= 2;
        if (right) { dest.x += dest.width; dest.width = area.width - dest.width; }
        if (bottom) { dest.y += dest.height; dest.height = area.height - dest.height; }
    } else if (action == 10) {
        dest.x = area.x + (area.width - dest.width) / 2;
        dest.y = area.y + (area.height - dest.height) / 2;
    } else if (action == 11) {
        if (!saved) return 0;
        dest = saved->rect;
        maximize = saved->maximized;
    } else if (action == 12 || action == 13) {
        int monitors = gdk_display_get_n_monitors(display);
        if (monitors < 2) return 2;
        int i = 0;
        while (i < monitors && gdk_display_get_monitor(display, i) != monitor) i++;
        int next = (i + (action == 12 ? 1 : monitors - 1)) % monitors;
        GdkRectangle other = workarea(gdk_display_get_monitor(display, next), scale);
        dest.width = MIN(dest.width, other.width);
        dest.height = MIN(dest.height, other.height);
        dest.x = other.x + CLAMP(dest.x - area.x, 0, other.width - dest.width);
        dest.y = other.y + CLAMP(dest.y - area.y, 0, other.height - dest.height);
    } else if (action >= 14) {
        int third = action - 14;
        dest = area;
        dest.x += area.width * third / 3;
        dest.width = area.width * (third + 1) / 3 - area.width * third / 3;
    }
    if (maximize || current.maximized) {
        if (!wm_request(x, target, "_NET_WM_STATE", maximize ? 1 : 0, max_h, max_v, 2, 0)) return 3;
        if (!maximize) {
            gint64 deadline = g_get_monotonic_time() + 150000;
            while (maximized_window(x, target, max_h, max_v)) {
                if (g_get_monotonic_time() > deadline) return 3;
                g_usleep(2000);
            }
            if (!frame_extents(x, target, border, csd)) return 3;
            horizontal = border[0] + border[1];
            vertical = border[2] + border[3];
        }
    }
    if (!maximize) {
        int width = MAX(1, dest.width - horizontal);
        int height = MAX(1, dest.height - vertical);
        if (!wm_request(x, target, "_NET_MOVERESIZE_WINDOW", NorthWestGravity | (15 << 8) | (2 << 12),
                        dest.x + (int)csd[0], dest.y + (int)csd[2], width, height)) return 3;
    }
    if (action == 11) g_hash_table_remove(frames, key);
    else if (!saved) {
        Frame *original = g_new(Frame, 1);
        *original = current;
        g_hash_table_insert(frames, key, original);
    }
    return 1;
}
#endif

uint32_t bc_window(uint32_t action) {
    if (!action || action > 16) return 3;
#ifdef GDK_WINDOWING_X11
    GdkDisplay *display = gdk_display_get_default();
    if (window && GDK_IS_X11_DISPLAY(display)) {
        if (!gdk_x11_screen_supports_net_wm_hint(gdk_screen_get_default(),
                gdk_atom_intern_static_string("_NET_MOVERESIZE_WINDOW"))) return 2;
        gdk_x11_display_error_trap_push(display);
        uint32_t result = arrange(display, action);
        int error = gdk_x11_display_error_trap_pop(display);
        return error == BadWindow ? 0 : error ? 3 : result;
    }
#endif
    return 2;
}

uint32_t bc_targets(uint8_t *out, size_t cap) {
#ifdef GDK_WINDOWING_X11
    target_count = 0;
    GdkDisplay *display = gdk_display_get_default();
    if (window && GDK_IS_X11_DISPLAY(display) &&
        gdk_x11_screen_supports_net_wm_hint(gdk_screen_get_default(), gdk_atom_intern_static_string("_NET_ACTIVE_WINDOW"))) {
        gdk_x11_display_error_trap_push(display);
        uint32_t n = list_targets(gdk_x11_display_get_xdisplay(display), out, MIN(cap, UINT32_MAX - 1));
        gdk_x11_display_error_trap_pop_ignored(display);
        return n;
    }
#else
    (void)out;
    (void)cap;
#endif
    return UINT32_MAX;
}

uint32_t bc_frontmost(uint8_t *out, size_t cap) {
#ifdef GDK_WINDOWING_X11
    GdkDisplay *display = gdk_display_get_default();
    if (!window || !GDK_IS_X11_DISPLAY(display)) return 0;
    Display *x = gdk_x11_display_get_xdisplay(display);
    gdk_x11_display_error_trap_push(display);
    Window target = gtk_widget_get_visible(window) ? previous_window : foreground(x);
    g_autofree char *name = NULL;
    unsigned long pid = 0;
    if (target && !own_window(x, target)) {
        XClassHint hint = {0};
        XGetClassHint(x, target, &hint);
        const char *found = hint.res_class && *hint.res_class ? hint.res_class : hint.res_name;
        if (found) name = clean_field(found, strlen(found));
        if (hint.res_class) XFree(hint.res_class);
        if (hint.res_name) XFree(hint.res_name);
        property(x, target, "_NET_WM_PID", &pid, 1);
    }
    gdk_x11_display_error_trap_pop_ignored(display);
    if (!name || !*name) return 0;
    g_autofree char *link = g_strdup_printf("/proc/%lu/exe", pid);
    g_autofree char *program = pid ? g_file_read_link(link, NULL) : NULL;
    g_autofree char *path = program ? clean_field(program, strlen(program)) : g_strdup("");
    g_autofree char *line = g_strdup_printf("%s\n%s\n\n%lu", name, path, target);
    size_t len = strlen(line);
    if (len > cap) return 0;
    memcpy(out, line, len);
    return (uint32_t)len;
#else
    (void)out;
    (void)cap;
    return 0;
#endif
}

uint32_t bc_focus(uint32_t index) {
#ifdef GDK_WINDOWING_X11
    if (index >= target_count) return 0;
    GdkDisplay *display = gdk_display_get_default();
    gdk_x11_display_error_trap_push(display);
    gboolean focused = activate_target(gdk_x11_display_get_xdisplay(display), targets[index]);
    return !gdk_x11_display_error_trap_pop(display) && focused;
#else
    (void)index;
    return 0;
#endif
}
