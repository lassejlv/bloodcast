#include <gtk/gtk.h>
#include <gio/gdesktopappinfo.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>

#ifdef GDK_WINDOWING_X11
#include <gdk/gdkx.h>
#include <X11/Xatom.h>
#include <poll.h>
#include <unistd.h>
#endif

enum { WIDTH = 704, HEIGHT = 470, COMPACT_HEIGHT = 50, TOAST_GAP = 12, TOAST_CHARS = 60, NOTE_LIMIT = 1048576, RICH_LIMIT = 4194304 };

static GtkWidget *window, *entry, *hint, *back_button, *filter_button, *filter_label;
static GtkWidget *store_row, *store_mark;
static GtkWidget *list, *results, *detail, *reader, *status_label, *primary, *action_label, *actions, *menu;
static GtkWidget *content, *footer, *preview_box, *preview_title, *preview_meta, *thumbnail;
static GtkWidget *grid, *grid_scroll, *skeleton;
static uint32_t layout;
static gboolean has_preview;
static char *paste_target;
static GtkWidget *settings, *editor, *welcome;
static GtkCssProvider *style;
static gboolean registered, updating, scroll_pending, confirming, compact;
static GtkWidget *toast;
static guint toast_timer;
static gboolean clipboard_dirty = TRUE;
static gulong clipboard_watch;
static GdkAtom pending_text;
static guint blur_check;
static GQueue events;

typedef struct {
    uint32_t code;
    char text[];
} Event;

static char *string(const uint8_t *s, size_t len) {
    return len ? g_strndup((const char *)s, len) : g_strdup("");
}

static void enqueue_text(uint32_t code, const char *text) {
    size_t len = strlen(text) + 1;
    Event *event = g_malloc(sizeof *event + len);
    event->code = code;
    memcpy(event->text, text, len);
    g_queue_push_tail(&events, event);
}

static void enqueue(uint32_t code) {
    enqueue_text(code, code == 1 ? gtk_entry_get_text(GTK_ENTRY(entry)) : "");
}

#ifdef GDK_WINDOWING_X11
typedef struct {
    unsigned int keycode, modifiers;
} Hotkey;

static Hotkey shortcuts[257];
static const unsigned int locks[] = {0, LockMask, Mod2Mask, LockMask | Mod2Mask};

static GdkFilterReturn hotkey(GdkXEvent *native, GdkEvent *event, gpointer data) {
    (void)event;
    (void)data;
    XEvent *x = native;
    if (x->type != KeyPress) return GDK_FILTER_CONTINUE;
    unsigned int mask = x->xkey.state & (ShiftMask | ControlMask | Mod1Mask | Mod4Mask);
    for (unsigned int slot = 0; slot < G_N_ELEMENTS(shortcuts); slot++) {
        Hotkey binding = shortcuts[slot];
        if (x->xkey.keycode != binding.keycode || mask != binding.modifiers) continue;
        if (slot) enqueue(34 | (slot << 8));
        else if (!confirming && !editor && !welcome) enqueue(9);
        return GDK_FILTER_REMOVE;
    }
    return GDK_FILTER_CONTINUE;
}

static gboolean grab(Hotkey binding, gboolean enable) {
    GdkDisplay *display = gdk_display_get_default();
    Display *x = gdk_x11_display_get_xdisplay(display);
    gdk_x11_display_error_trap_push(display);
    for (size_t i = 0; i < G_N_ELEMENTS(locks); i++) {
        if (enable)
            XGrabKey(x, binding.keycode, binding.modifiers | locks[i], DefaultRootWindow(x), False, GrabModeAsync, GrabModeAsync);
        else
            XUngrabKey(x, binding.keycode, binding.modifiers | locks[i], DefaultRootWindow(x));
    }
    return gdk_x11_display_error_trap_pop(display) == 0;
}

static gboolean set_shortcut(unsigned int slot, unsigned int mask, KeySym key) {
    Display *x = gdk_x11_display_get_xdisplay(gdk_display_get_default());
    Hotkey next = {0};
    if (key) {
        next.keycode = XKeysymToKeycode(x, key);
        if (!next.keycode) return FALSE;
        next.modifiers = mask;
        for (unsigned int i = 0; i < G_N_ELEMENTS(shortcuts); i++)
            if (shortcuts[i].keycode == next.keycode && shortcuts[i].modifiers == mask)
                return i == slot;
        if (!grab(next, TRUE)) {
            grab(next, FALSE);
            return FALSE;
        }
    }
    if (shortcuts[slot].keycode) grab(shortcuts[slot], FALSE);
    shortcuts[slot] = next;
    return TRUE;
}

static uint32_t register_hotkey(void) {
    if (!GDK_IS_X11_DISPLAY(gdk_display_get_default())) return 0;
    gdk_window_add_filter(NULL, hotkey, NULL);
    const unsigned int masks[] = {Mod1Mask, Mod1Mask | ControlMask};
    for (size_t i = 0; i < G_N_ELEMENTS(masks); i++) {
        if (set_shortcut(0, masks[i], GDK_KEY_space)) {
            registered = TRUE;
            return i ? 10 : 2;
        }
    }
    return 0;
}
#endif

uint32_t bc_bind(uint32_t slot, uint32_t mods, uint32_t key) {
#ifdef GDK_WINDOWING_X11
    if (!window || !GDK_IS_X11_DISPLAY(gdk_display_get_default()) || !slot || slot >= G_N_ELEMENTS(shortcuts))
        return 0;
    if (!key) return set_shortcut(slot, 0, 0);
    if (mods > 15 || !((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9'))) return 0;
    unsigned int mask = ((mods & 1) ? ControlMask : 0) | ((mods & 2) ? Mod1Mask : 0) |
                        ((mods & 4) ? ShiftMask : 0) | ((mods & 8) ? Mod4Mask : 0);
    return set_shortcut(slot, mask, key);
#else
    (void)slot;
    (void)mods;
    (void)key;
    return 0;
#endif
}

#ifdef GDK_WINDOWING_X11
typedef struct {
    GdkRectangle rect;
    gboolean maximized;
} Frame;

static Window previous_window;
static GHashTable *frames;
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

static Window foreground(Display *x) {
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

static void watch_focus(gboolean enabled) {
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

static const char css[] =
    "#launcher, #launcher * { transition:none; text-shadow:none; }"
    "#launcher { background:transparent; color:@ink; font-size:13px; }"
    "menu#action-menu { background:@surface; color:@ink; }"
    "menu#action-menu menuitem, menu#action-menu menuitem label {"
    " background:transparent; color:@ink; text-shadow:none; }"
    "menu#action-menu menuitem:hover { background:alpha(@ink,0.10); }"
    "#history:checked { background:@theme_fg_color; border-color:@theme_fg_color; }"
    "#history:checked slider { background:@theme_bg_color; }"
    "button.bc-primary { background:@theme_fg_color; border-color:@theme_fg_color;"
    " color:@theme_bg_color; text-shadow:none; }"
    "button.bc-primary:hover { background:alpha(@theme_fg_color,0.88); }"
    "#panel { background:@surface; }"
    "#panel.rounded { border-radius:20px; }"
    "#toast { background:transparent; }"
    "#toast-body { background:@surface; color:@ink; font-size:13px; font-weight:500; padding:9px 16px;"
    " box-shadow:inset 0 0 0 1px alpha(@ink,0.14); }"
    "#toast-body.rounded { border-radius:18px; }"
    "#toast-body .mark { color:white; font-size:10px; font-weight:700; border-radius:8px;"
    " min-width:16px; min-height:16px; }"
    "#toast-body .success { background:#2f9e55; }"
    "#toast-body .failure { background:#d9423c; }"
    "#launcher entry, #launcher button, #launcher row, #launcher list, #launcher viewport,"
    "#launcher scrolledwindow, #launcher textview, #launcher text {"
    " background:transparent; color:@ink; padding:0; margin:0; border:0; box-shadow:none; }"
    "#launcher entry, #launcher .hint { font-size:17px; caret-color:@ink; }"
    "#launcher .hint { color:alpha(@ink,0.48); padding-left:2px; }"
    "#launcher selection { background:alpha(@ink,0.2); color:@ink; }"
    "#launcher #header { padding:0 10px 0 16px; }"
    "#launcher #footer { padding:0 8px; }"
    "#launcher #status, #launcher #commands { background:alpha(@ink,0.035); border-radius:14px;"
    " box-shadow:inset 0 0 0 1px alpha(@ink,0.08); }"
    "#launcher #status { min-height:24px; padding:0 10px; }"
    "#launcher #store-mark { background:#ed4850; border-radius:4px; min-width:17px; min-height:17px; }"
    "#launcher #commands button { border-radius:12px; padding:0 9px; }"
    "#launcher #actions { color:alpha(@ink,0.70); }"
    "#launcher .preview { border-left:1px solid alpha(@ink,0.10); }"
    "#launcher #preview-title { margin:16px 18px 0; font-weight:500; font-size:15px; }"
    "#launcher #preview-meta { margin:0 18px 12px; padding-top:9px; border-top:1px solid alpha(@ink,0.10); }"
    "#launcher flowbox { padding:6px; background:transparent; }"
    "#launcher flowboxchild { min-height:90px; padding:4px; border-radius:8px; color:@ink; }"
    "#launcher flowboxchild:hover { background:alpha(@ink,0.05); }"
    "#launcher flowboxchild:selected { background:alpha(@ink,0.10); }"
    "#launcher button { min-height:24px; min-width:0; padding:0 7px; border-radius:6px;"
    " font-size:12px; font-weight:500; }"
    "#launcher #back { padding:0; min-width:24px; }"
    "#launcher button.filter { color:alpha(@ink,0.76); font-size:13px; font-weight:400; }"
    "#launcher button:hover, #launcher row.activatable:hover { background:alpha(@ink,0.05); }"
    "#launcher button:active { background:alpha(@ink,0.10); }"
    "#launcher .key { padding:0 4px; min-width:10px; min-height:17px; border-radius:5px; font-size:11px;"
    " box-shadow:inset 0 0 0 1px alpha(@ink,0.18); color:alpha(@ink,0.72); font-weight:400; }"
    "#launcher list { padding:4px 8px; }"
    "#launcher row { border-radius:9px; padding:0 8px; min-height:40px; font-size:13px; }"
    "#launcher row:selected, #launcher row.activatable:selected:hover { background:@selected; }"
    "#launcher .name { font-weight:500; }"
    "#launcher .muted, #launcher .meta, #launcher .heading { color:alpha(@ink,0.62); font-size:12px; }"
    "#launcher .heading { margin:0 8px; min-height:28px; font-weight:500; }"
    "#launcher .icon { min-width:24px; min-height:24px; border-radius:6px; }";

static GtkWidget *glyph(const char *file, int size, gboolean light) {
    const char *assets = g_getenv("BLOODCAST_ASSETS");
    g_autofree char *exe = assets ? NULL : g_file_read_link("/proc/self/exe", NULL);
    g_autofree char *dir = exe ? g_path_get_dirname(exe) : NULL;
    if (!assets && !dir) return NULL;
    g_autofree char *path = g_build_filename(assets ? assets : dir, "icons", file, NULL);
    int scale = gtk_widget_get_scale_factor(window);
    g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new_from_file_at_scale(path, size * scale, size * scale, TRUE, NULL);
    if (!pixels) return NULL;
    cairo_surface_t *surface = gdk_cairo_surface_create_from_pixbuf(pixels, scale, NULL);
    if (light) {
        cairo_t *cr = cairo_create(surface);
        cairo_set_operator(cr, CAIRO_OPERATOR_IN);
        cairo_set_source_rgb(cr, 0, 0, 0);
        cairo_paint(cr);
        cairo_destroy(cr);
    }
    GtkWidget *image = gtk_image_new_from_surface(surface);
    cairo_surface_destroy(surface);
    return image;
}

static void theme(gboolean light) {
    static int previous = -1;
    if (light == previous && style) return;
    previous = light;
    if (!style) {
        style = gtk_css_provider_new();
        gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(style),
                                                  GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    }
    g_autofree char *rules = g_strconcat(light ? "@define-color surface white; @define-color ink #171717;"
                                                "@define-color selected alpha(@ink,0.07);"
                                              : "@define-color surface #1c1c1c; @define-color ink #fafafa;"
                                                "@define-color selected alpha(@ink,0.12);", css, NULL);
    gtk_css_provider_load_from_data(style, rules, -1, NULL);
    g_object_set(gtk_settings_get_default(), "gtk-application-prefer-dark-theme", !light, NULL);
    GtkWidget *arrow = glyph("chevron-left.png", 18, light);
    if (!arrow) arrow = glyph("arrow-left.png", 18, light);
    if (arrow) {
        gtk_widget_set_opacity(arrow, 0.72);
        gtk_button_set_image(GTK_BUTTON(back_button), arrow);
    } else {
        gtk_button_set_label(GTK_BUTTON(back_button), "Back");
    }
}

static void preedit(GtkEntry *input, const char *text, gpointer data) {
    (void)data;
    gtk_widget_set_visible(hint, !*text && !gtk_entry_get_text_length(input));
}

static void changed(GtkEntry *input, gpointer data) {
    preedit(input, "", data);
    if (!updating) enqueue(1);
}

static gboolean key_press(GtkWidget *widget, GdkEventKey *event, gpointer data) {
    (void)widget;
    (void)data;
    gboolean ctrl = (event->state & GDK_CONTROL_MASK) != 0;
    if (ctrl) {
        uint32_t command = 0;
        switch (gdk_keyval_to_lower(event->keyval)) {
            case GDK_KEY_k: command = 6; break;
            case GDK_KEY_p: command = 33; break;
            case GDK_KEY_comma: command = 8; break;
            case GDK_KEY_n: command = 26; break;
            case GDK_KEY_period: command = 27; break;
            case GDK_KEY_f: command = 28; break;
            case GDK_KEY_Return: case GDK_KEY_KP_Enter: command = 29; break;
            case GDK_KEY_BackSpace: command = 30; break;
            case GDK_KEY_w: command = 31; break;
        }
        if (command) {
            enqueue(command);
            return TRUE;
        }
    }
    uint32_t code;
    switch (gdk_keyval_to_lower(event->keyval)) {
        case GDK_KEY_Left: case GDK_KEY_Right:
            if (layout != 3 || ctrl || (event->state & GDK_SHIFT_MASK)) return FALSE;
            code = event->keyval == GDK_KEY_Left ? 35 : 36;
            break;
        case GDK_KEY_Down: case GDK_KEY_KP_Down: code = 2; break;
        case GDK_KEY_Up: case GDK_KEY_KP_Up: code = 3; break;
        case GDK_KEY_Return: case GDK_KEY_KP_Enter: code = 4; break;
        case GDK_KEY_Escape: code = 5; break;
        case GDK_KEY_Tab: case GDK_KEY_ISO_Left_Tab: code = 7; break;
        default: return FALSE;
    }
    enqueue(code);
    return TRUE;
}

static gboolean closing(GtkWidget *widget, GdkEvent *event, gpointer data) {
    (void)widget;
    (void)event;
    (void)data;
    enqueue(11);
    return TRUE;
}

static gboolean check_blur(gpointer data) {
    (void)data;
    blur_check = 0;
    if (registered && !confirming && gtk_widget_get_visible(window) && !gtk_window_is_active(GTK_WINDOW(window)) &&
        !gtk_grab_get_current()) enqueue(10);
    return G_SOURCE_REMOVE;
}

static void active_changed(GtkWindow *widget, GParamSpec *pspec, gpointer data) {
    (void)pspec;
    (void)data;
    if (registered && !confirming && gtk_widget_get_visible(GTK_WIDGET(widget)) &&
        !gtk_window_is_active(widget) && !menu && !blur_check)
        blur_check = g_idle_add(check_blur, NULL);
}

static GtkWidget *label(const char *text, const char *name) {
    GtkWidget *widget = gtk_label_new(text);
    gtk_style_context_add_class(gtk_widget_get_style_context(widget), name);
    gtk_label_set_single_line_mode(GTK_LABEL(widget), TRUE);
    gtk_label_set_ellipsize(GTK_LABEL(widget), PANGO_ELLIPSIZE_END);
    gtk_label_set_xalign(GTK_LABEL(widget), 0);
    return widget;
}

static void set_text(GtkWidget *widget, const uint8_t *text, size_t len) {
    g_autofree char *value = string(text, len);
    gtk_label_set_text(GTK_LABEL(widget), value);
}

static void pack(GtkWidget *box, GtkWidget *child, gboolean expand) {
    gtk_box_pack_start(GTK_BOX(box), child, expand, TRUE, 0);
}

static void clicked(GtkWidget *widget, gpointer code) {
    (void)widget;
    enqueue(GPOINTER_TO_UINT(code));
}

static GtkWidget *button(GtkWidget *caption, const char *shortcut, uint32_t code) {
    GtkWidget *widget = gtk_button_new();
    g_object_bind_property(caption, "label", gtk_widget_get_accessible(widget), "accessible-name", G_BINDING_SYNC_CREATE);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
    gtk_container_add(GTK_CONTAINER(widget), box);
    pack(box, caption, FALSE);
    if (shortcut) {
        g_auto(GStrv) keys = g_strsplit(shortcut, " ", -1);
        for (int i = 0; keys[i]; i++) {
            GtkWidget *key = label(keys[i], "key");
            gtk_label_set_xalign(GTK_LABEL(key), 0.5);
            gtk_widget_set_valign(key, GTK_ALIGN_CENTER);
            pack(box, key, FALSE);
        }
    }
    gtk_widget_set_focus_on_click(widget, FALSE);
    gtk_widget_set_valign(widget, GTK_ALIGN_CENTER);
    g_signal_connect(widget, "clicked", G_CALLBACK(clicked), GUINT_TO_POINTER(code));
    return widget;
}

static GtkWidget *scroller(GtkWidget *child) {
    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_EXTERNAL, GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(scroll), child);
    return scroll;
}

static void heading(GtkListBoxRow *row, GtkListBoxRow *before, gpointer data) {
    (void)before;
    (void)data;
    const char *text = g_object_get_data(G_OBJECT(row), "group");
    if (text && !gtk_list_box_row_get_header(row))
        gtk_list_box_row_set_header(row, label(text, "heading"));
}

static uint32_t row_index(GtkListBoxRow *row) {
    return GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(row), "index"));
}

static void activate(GtkListBox *box, GtkListBoxRow *row, gpointer data) {
    (void)box;
    (void)data;
    enqueue(12 + (row_index(row) << 8));
    gtk_entry_grab_focus_without_selecting(GTK_ENTRY(entry));
}

static void select_result(GtkListBox *box, GtkListBoxRow *row, gpointer data) {
    (void)box;
    (void)data;
    if (layout == 2 && row && !updating) {
        enqueue(14 | (row_index(row) << 8));
        gtk_entry_grab_focus_without_selecting(GTK_ENTRY(entry));
    }
}

static GtkWidget *selected_tile(void) {
    g_autoptr(GList) selected = gtk_flow_box_get_selected_children(GTK_FLOW_BOX(grid));
    return selected ? selected->data : NULL;
}

static void tile_activated(GtkFlowBox *box, GtkFlowBoxChild *tile, gpointer data) {
    (void)box;
    (void)data;
    static uint32_t last_index, last_time;
    uint32_t index = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(tile), "index"));
    uint32_t now = gtk_get_current_event_time();
    int interval;
    g_object_get(gtk_settings_get_default(), "gtk-double-click-time", &interval, NULL);
    gboolean activate = last_time && last_index == index && now - last_time <= (uint32_t)interval;
    last_time = activate ? 0 : now;
    last_index = index;
    enqueue((activate ? 12 : 14) | (index << 8));
    gtk_entry_grab_focus_without_selecting(GTK_ENTRY(entry));
}

static gboolean context(GtkWidget *widget, GdkEventButton *event, gpointer data) {
    (void)data;
    if (event->button != GDK_BUTTON_SECONDARY) return FALSE;
    if (event->type != GDK_BUTTON_RELEASE) return TRUE;
    GtkWidget *row = widget == grid
        ? GTK_WIDGET(gtk_flow_box_get_child_at_pos(GTK_FLOW_BOX(widget), (int)event->x, (int)event->y))
        : GTK_WIDGET(gtk_list_box_get_row_at_y(GTK_LIST_BOX(widget), (int)event->y));
    if (row) enqueue(15 | (GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(row), "index")) << 8));
    return TRUE;
}

static void reveal(GtkWidget *widget, GtkAllocation *allocation, gpointer data) {
    (void)allocation;
    (void)data;
    if (!scroll_pending) return;
    scroll_pending = FALSE;
    GtkWidget *row = layout == 3 ? selected_tile() : GTK_WIDGET(gtk_list_box_get_selected_row(GTK_LIST_BOX(list)));
    GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(widget));
    if (row && (layout == 3 || gtk_list_box_row_get_index(GTK_LIST_BOX_ROW(row)) > 0)) {
        GtkAllocation bounds;
        gtk_widget_get_allocation(row, &bounds);
        gtk_adjustment_clamp_page(adj, bounds.y, bounds.y + bounds.height);
    } else {
        gtk_adjustment_set_value(adj, 0);
    }
}

static void placeholder(cairo_t *cr, double x, double y, double w, double h, double r) {
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI_2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI_2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI_2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI_2);
    cairo_close_path(cr);
}

static gboolean draw_skeleton(GtkWidget *view, cairo_t *cr, gpointer data) {
    (void)data;
    GdkRGBA ink;
    gtk_style_context_get_color(gtk_widget_get_style_context(view), GTK_STATE_FLAG_NORMAL, &ink);
    cairo_set_source_rgba(cr, ink.red, ink.green, ink.blue, 0.12);
    int width = gtk_widget_get_allocated_width(view);
    int pitch = layout == 1 ? 54 : 40;
    placeholder(cr, 18, 10, 84, 9, 4.5);
    for (int i = 0; 27 + i * pitch < gtk_widget_get_allocated_height(view); i++) {
        int y = 27 + i * pitch + pitch / 2;
        placeholder(cr, 17, y - 12, 24, 24, 6);
        placeholder(cr, 53, y - (layout == 1 ? 14 : 5), 88 + (i * 47) % 105, 10, 5);
        if (layout == 1) {
            placeholder(cr, 53, y + 6, 300 + (i * 113) % 200, 8, 4);
            placeholder(cr, width - 36, y - 8, 16, 16, 8);
        }
        placeholder(cr, width - 112, y - 4, 55, 8, 4);
    }
    cairo_fill(cr);
    return TRUE;
}

uint32_t bc_open(void) {
    if (!gtk_init_check(NULL, NULL)) return 0;
    g_object_set(gtk_settings_get_default(), "gtk-enable-animations", FALSE, NULL);
    window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_widget_set_name(window, "launcher");
    gtk_window_set_title(GTK_WINDOW(window), "Bloodcast");
    gtk_window_set_decorated(GTK_WINDOW(window), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(window), FALSE);
    gtk_window_set_keep_above(GTK_WINDOW(window), TRUE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(window), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(window), WIDTH, HEIGHT);
    g_signal_connect(window, "key-press-event", G_CALLBACK(key_press), NULL);
    g_signal_connect(window, "delete-event", G_CALLBACK(closing), NULL);
    g_signal_connect(window, "notify::is-active", G_CALLBACK(active_changed), NULL);

    GtkWidget *panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_name(panel, "panel");
    GdkVisual *visual = gdk_screen_get_rgba_visual(gdk_screen_get_default());
    if (visual && gdk_screen_is_composited(gdk_screen_get_default())) {
        gtk_widget_set_visual(window, visual);
        gtk_style_context_add_class(gtk_widget_get_style_context(panel), "rounded");
    }
    gtk_container_add(GTK_CONTAINER(window), panel);
    GtkWidget *header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_name(header, "header");
    gtk_widget_set_size_request(header, -1, 50);
    pack(panel, header, FALSE);
    back_button = gtk_button_new();
    gtk_widget_set_name(back_button, "back");
    gtk_button_set_always_show_image(GTK_BUTTON(back_button), TRUE);
    gtk_widget_set_focus_on_click(back_button, FALSE);
    gtk_widget_set_valign(back_button, GTK_ALIGN_CENTER);
    gtk_widget_set_tooltip_text(back_button, "Back (Esc)");
    atk_object_set_name(gtk_widget_get_accessible(back_button), "Back");
    g_signal_connect(back_button, "clicked", G_CALLBACK(clicked), GUINT_TO_POINTER(5));
    pack(header, back_button, FALSE);
    entry = gtk_entry_new();
    atk_object_set_name(gtk_widget_get_accessible(entry), "Search");
    gtk_entry_set_has_frame(GTK_ENTRY(entry), FALSE);
    g_signal_connect(entry, "changed", G_CALLBACK(changed), NULL);
    g_signal_connect(entry, "preedit-changed", G_CALLBACK(preedit), NULL);
    GtkWidget *search = gtk_overlay_new();
    hint = label("", "hint");
    gtk_container_add(GTK_CONTAINER(search), entry);
    gtk_overlay_add_overlay(GTK_OVERLAY(search), hint);
    gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(search), hint, TRUE);
    pack(header, search, TRUE);
    filter_label = label("", "category");
    filter_button = button(filter_label, "Tab", 33);
    gtk_style_context_add_class(gtk_widget_get_style_context(filter_button), "filter");
    pack(header, filter_button, FALSE);

    content = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    pack(panel, content, TRUE);
    skeleton = gtk_drawing_area_new();
    gtk_widget_set_no_show_all(skeleton, TRUE);
    g_signal_connect(skeleton, "draw", G_CALLBACK(draw_skeleton), NULL);
    pack(content, skeleton, TRUE);
    list = gtk_list_box_new();
    gtk_list_box_set_header_func(GTK_LIST_BOX(list), heading, NULL, NULL);
    g_signal_connect(list, "row-activated", G_CALLBACK(activate), NULL);
    g_signal_connect(list, "row-selected", G_CALLBACK(select_result), NULL);
    g_signal_connect(list, "button-press-event", G_CALLBACK(context), NULL);
    g_signal_connect(list, "button-release-event", G_CALLBACK(context), NULL);
    results = scroller(list);
    g_signal_connect_after(results, "size-allocate", G_CALLBACK(reveal), NULL);
    pack(content, results, TRUE);
    grid = gtk_flow_box_new();
    gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(grid), TRUE);
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(grid), GTK_SELECTION_SINGLE);
    gtk_flow_box_set_activate_on_single_click(GTK_FLOW_BOX(grid), TRUE);
    g_signal_connect(grid, "child-activated", G_CALLBACK(tile_activated), NULL);
    g_signal_connect(grid, "button-press-event", G_CALLBACK(context), NULL);
    g_signal_connect(grid, "button-release-event", G_CALLBACK(context), NULL);
    grid_scroll = scroller(grid);
    g_signal_connect_after(grid_scroll, "size-allocate", G_CALLBACK(reveal), NULL);
    pack(content, grid_scroll, TRUE);
    preview_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    pack(content, preview_box, TRUE);
    preview_title = label("", "name");
    gtk_widget_set_name(preview_title, "preview-title");
    pack(preview_box, preview_title, FALSE);
    reader = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(reader), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(reader), FALSE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(reader), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(reader), 18);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(reader), 18);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(reader), 14);
    gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(reader), 14);
    detail = scroller(reader);
    pack(preview_box, detail, TRUE);
    thumbnail = gtk_image_new();
    pack(preview_box, thumbnail, TRUE);
    preview_meta = label("", "meta");
    gtk_widget_set_name(preview_meta, "preview-meta");
    pack(preview_box, preview_meta, FALSE);

    footer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_name(footer, "footer");
    gtk_widget_set_size_request(footer, -1, 34);
    pack(panel, footer, FALSE);
    GtkWidget *status = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 7);
    gtk_widget_set_name(status, "status");
    gtk_widget_set_halign(status, GTK_ALIGN_START);
    gtk_widget_set_valign(status, GTK_ALIGN_CENTER);
    pack(footer, status, TRUE);
    store_mark = glyph("store.png", 13, FALSE);
    if (store_mark) {
        gtk_widget_set_name(store_mark, "store-mark");
        gtk_widget_set_valign(store_mark, GTK_ALIGN_CENTER);
        pack(status, store_mark, FALSE);
    }
    status_label = label("", "meta");
    pack(status, status_label, FALSE);
    GtkWidget *commands = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_name(commands, "commands");
    gtk_widget_set_valign(commands, GTK_ALIGN_CENTER);
    gtk_box_pack_end(GTK_BOX(footer), commands, FALSE, FALSE, 0);
    action_label = label("", "name");
    primary = button(action_label, "↵", 4);
    actions = button(label("Actions", "name"), "Ctrl K", 6);
    gtk_widget_set_name(actions, "actions");
    pack(commands, primary, FALSE);
    pack(commands, actions, FALSE);
    theme(FALSE);
    gtk_widget_show_all(panel);
    if (store_mark) gtk_widget_hide(store_mark);
    gtk_widget_hide(grid_scroll);
    gtk_widget_hide(thumbnail);
    gtk_widget_hide(preview_box);
    gtk_widget_hide(back_button);
    gtk_widget_hide(filter_button);
    gtk_widget_hide(primary);
    gtk_widget_hide(actions);
#ifdef GDK_WINDOWING_X11
    g_autofree char *xdotool = g_find_program_in_path("xdotool");
    if (GDK_IS_X11_DISPLAY(gdk_display_get_default())) watch_focus(TRUE);
    return 1 | register_hotkey() | (xdotool && GDK_IS_X11_DISPLAY(gdk_display_get_default()) ? 16 : 0);
#else
    return 1;
#endif
}

static void place_toast(void) {
    if (!toast) return;
    GtkRequisition size;
    gtk_widget_get_preferred_size(toast, NULL, &size);
    GdkDisplay *display = gtk_widget_get_display(window);
    gboolean anchored = gtk_widget_get_visible(window);
    int x = 0, y = 0;
    if (anchored) gtk_window_get_position(GTK_WINDOW(window), &x, &y);
    else gdk_device_get_position(gdk_seat_get_pointer(gdk_display_get_default_seat(display)), NULL, &x, &y);
    GdkRectangle area;
    gdk_monitor_get_workarea(gdk_display_get_monitor_at_point(display, x, y), &area);
    if (anchored) {
        x += (WIDTH - size.width) / 2;
        y = MIN(y + (compact ? COMPACT_HEIGHT : HEIGHT) + TOAST_GAP, area.y + area.height - size.height - TOAST_GAP);
    } else {
        x = area.x + (area.width - size.width) / 2;
        y = area.y + area.height - size.height - 48;
    }
    gtk_window_move(GTK_WINDOW(toast), x, y);
}

static gboolean dismiss_toast(gpointer data) {
    (void)data;
    toast_timer = 0;
    g_clear_pointer(&toast, gtk_widget_destroy);
    return G_SOURCE_REMOVE;
}

void bc_toast(uint32_t tone, const uint8_t *text, size_t len) {
    g_clear_handle_id(&toast_timer, g_source_remove);
    dismiss_toast(NULL);
    if (len && tone == 3) gtk_settings_reset_property(gtk_settings_get_default(), "gtk-enable-animations");
    else g_object_set(gtk_settings_get_default(), "gtk-enable-animations", FALSE, NULL);
    if (!len) return;
    toast = gtk_window_new(GTK_WINDOW_POPUP);
    gtk_widget_set_name(toast, "toast");
    gtk_window_set_type_hint(GTK_WINDOW(toast), GDK_WINDOW_TYPE_HINT_NOTIFICATION);
    gtk_window_set_accept_focus(GTK_WINDOW(toast), FALSE);
#ifdef GDK_WINDOWING_X11
    if (!GDK_IS_X11_DISPLAY(gdk_display_get_default()))
#endif
        gtk_window_set_transient_for(GTK_WINDOW(toast), GTK_WINDOW(window));
    GtkWidget *body = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_name(body, "toast-body");
    GdkVisual *visual = gdk_screen_get_rgba_visual(gdk_screen_get_default());
    if (visual && gdk_screen_is_composited(gdk_screen_get_default())) {
        gtk_widget_set_visual(toast, visual);
        gtk_style_context_add_class(gtk_widget_get_style_context(body), "rounded");
    }
    gtk_container_add(GTK_CONTAINER(toast), body);
    if (tone == 3) {
        GtkWidget *spinner = gtk_spinner_new();
        gtk_widget_set_size_request(spinner, 16, 16);
        gtk_spinner_start(GTK_SPINNER(spinner));
        pack(body, spinner, FALSE);
    } else if (tone) {
        GtkWidget *mark = label(tone == 1 ? "✓" : "✕", "mark");
        gtk_style_context_add_class(gtk_widget_get_style_context(mark), tone == 1 ? "success" : "failure");
        gtk_label_set_xalign(GTK_LABEL(mark), 0.5);
        gtk_widget_set_valign(mark, GTK_ALIGN_CENTER);
        pack(body, mark, FALSE);
    }
    g_autofree char *message = string(text, len);
    GtkWidget *line = label(g_strdelimit(message, "\n", ' '), "message");
    gtk_label_set_single_line_mode(GTK_LABEL(line), FALSE);
    gtk_label_set_line_wrap(GTK_LABEL(line), TRUE);
    gtk_label_set_lines(GTK_LABEL(line), 2);
    gtk_label_set_max_width_chars(GTK_LABEL(line), TOAST_CHARS);
    pack(body, line, FALSE);
    gtk_widget_show_all(body);
    int width;
    gtk_widget_get_preferred_width(line, NULL, &width);
    gtk_widget_set_size_request(line, width, -1);
    place_toast();
    gtk_widget_show(toast);
    cairo_region_t *none = cairo_region_create();
    gtk_widget_input_shape_combine_region(toast, none);
    cairo_region_destroy(none);
    if (tone != 3) toast_timer = g_timeout_add(tone == 2 ? 5000 : 2500, dismiss_toast, NULL);
}

void bc_compact(uint32_t on) { compact = on != 0; }

uint32_t bc_selection(uint8_t *text, size_t cap) {
    (void)text;
    (void)cap;
    return 0;
}

void bc_extensions(const uint8_t *data, size_t len) {
    (void)data;
    (void)len;
}

void bc_front(void) {
    g_autoptr(GList) windows = gtk_window_list_toplevels();
    for (GList *at = windows; at; at = at->next)
        if (at->data != window && at->data != toast && gtk_widget_get_visible(at->data) && gtk_window_get_window_type(at->data) == GTK_WINDOW_TOPLEVEL)
            gtk_window_present(at->data);
}

void bc_masked(uint32_t on) { gtk_entry_set_visibility(GTK_ENTRY(entry), !on); }

void bc_bar_host(const uint8_t *argv, size_t len, uint32_t light) {
    (void)argv;
    (void)len;
    (void)light;
}

void bc_bar(const uint8_t *id, size_t len, const uint8_t *view, size_t view_len) {
    (void)id;
    (void)len;
    (void)view;
    (void)view_len;
}

void bc_sign_in(const uint8_t *url, size_t len, const uint8_t *scheme, size_t scheme_len) {
    (void)url;
    (void)len;
    (void)scheme;
    (void)scheme_len;
}

void bc_view(const uint8_t *data, size_t len) {
    (void)data;
    (void)len;
}

void bc_detail(const uint8_t *data, size_t len) {
    (void)data;
    (void)len;
}

void bc_show(uint32_t visible) {
    if (!visible) {
        if (menu) gtk_widget_destroy(menu);
        gtk_widget_hide(window);
        return;
    }
    GdkDisplay *display = gtk_widget_get_display(window);
#ifdef GDK_WINDOWING_X11
    g_clear_pointer(&paste_target, g_free);
    if (GDK_IS_X11_DISPLAY(display)) {
        Window target;
        int revert;
        Display *x = gdk_x11_display_get_xdisplay(display);
        gdk_x11_display_error_trap_push(display);
        previous_window = foreground(x);
        gdk_x11_display_error_trap_pop_ignored(display);
        XGetInputFocus(x, &target, &revert);
        if (target > PointerRoot) paste_target = g_strdup_printf("%lu", target);
    }
#endif
    GdkDevice *pointer = gdk_seat_get_pointer(gdk_display_get_default_seat(display));
    int x = 0, y = 0;
    if (pointer) gdk_device_get_position(pointer, NULL, &x, &y);
    GdkRectangle area;
    gdk_monitor_get_workarea(gdk_display_get_monitor_at_point(display, x, y), &area);
    gtk_window_move(GTK_WINDOW(window), area.x + MAX(0, (area.width - WIDTH) / 2),
                    area.y + MAX(0, area.height * 38 / 100 - HEIGHT / 2));
    gtk_window_present(GTK_WINDOW(window));
    place_toast();
    gtk_entry_grab_focus_without_selecting(GTK_ENTRY(entry));
}

void bc_begin(uint32_t light, uint32_t glass, uint32_t back, const uint8_t *query, size_t qlen,
              const uint8_t *placeholder, size_t plen, const uint8_t *filter, size_t flen) {
    (void)glass;
    theme(light != 0);
    g_autofree char *text = string(query, qlen);
    if (strcmp(gtk_entry_get_text(GTK_ENTRY(entry)), text)) {
        updating = TRUE;
        gtk_entry_set_text(GTK_ENTRY(entry), text);
        gtk_editable_set_position(GTK_EDITABLE(entry), -1);
        updating = FALSE;
    }
    set_text(hint, placeholder, plen);
    gtk_widget_set_visible(back_button, back != 0);
    set_text(filter_label, filter, flen);
    gtk_widget_set_visible(filter_button, flen != 0);
    layout = 0;
    has_preview = FALSE;
    store_row = NULL;
    gtk_container_foreach(GTK_CONTAINER(list), (GtkCallback)gtk_widget_destroy, NULL);
    gtk_container_foreach(GTK_CONTAINER(grid), (GtkCallback)gtk_widget_destroy, NULL);
}

static void set_reader(const uint8_t *text, size_t len) {
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(reader));
    gtk_text_buffer_set_text(buffer, len ? (const char *)text : "", len);
    gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(detail)), 0);
}

void bc_layout(uint32_t mode, const uint8_t *title, size_t tl, const uint8_t *preview, size_t pl,
               const uint8_t *meta, size_t ml) {
    gtk_image_clear(GTK_IMAGE(thumbnail));
    gtk_widget_hide(thumbnail);
    gtk_widget_show(detail);
    layout = mode;
    if (mode == 3) {
        unsigned int columns = ml == 1 && *meta >= '2' && *meta <= '8' ? *meta - '0' : 4;
        gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(grid), columns);
        gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(grid), columns);
    }
    has_preview = mode == 2 && (tl || pl || ml);
    if (has_preview) {
        set_text(preview_title, title, tl);
        set_text(preview_meta, meta, ml);
        set_reader(preview, pl);
    }
}

static GdkPixbuf *preview_png(const uint8_t *data, size_t len) {
    static const uint8_t header[] = {137,80,78,71,13,10,26,10,0,0,0,13,'I','H','D','R'};
    if (len < 33 || len > RICH_LIMIT || memcmp(data, header, sizeof header)) return NULL;
    uint32_t w, h;
    memcpy(&w, data + 16, 4);
    memcpy(&h, data + 20, 4);
    w = GUINT32_FROM_BE(w);
    h = GUINT32_FROM_BE(h);
    if (!w || !h || w > 16384 || h > 16384 || (uint64_t)w * h > 16777216) return NULL;
    g_autoptr(GdkPixbufLoader) loader = gdk_pixbuf_loader_new_with_type("png", NULL);
    if (!loader) return NULL;
    double ratio = MIN(1.0, MIN(370.0 / w, 268.0 / h));
    gdk_pixbuf_loader_set_size(loader, MAX(1, (int)(w * ratio)), MAX(1, (int)(h * ratio)));
    gboolean ok = gdk_pixbuf_loader_write(loader, data, len, NULL);
    if (!gdk_pixbuf_loader_close(loader, NULL) || !ok) return NULL;
    GdkPixbuf *pixels = gdk_pixbuf_loader_get_pixbuf(loader);
    return pixels ? g_object_ref(pixels) : NULL;
}

void bc_thumbnail(const uint8_t *data, size_t len) {
    if (layout != 2) return;
    g_autoptr(GdkPixbuf) pixels = preview_png(data, len);
    if (!pixels) return;
    has_preview = TRUE;
    gtk_image_set_from_pixbuf(GTK_IMAGE(thumbnail), pixels);
    gtk_widget_hide(detail);
    gtk_widget_show(thumbnail);
}

static GtkWidget *icon_widget(const char *path, uint32_t rgb) {
    GtkIconTheme *icons = gtk_icon_theme_get_default();
    GtkWidget *image = gtk_image_new();
    gtk_widget_set_valign(image, GTK_ALIGN_CENTER);
    gtk_style_context_add_class(gtk_widget_get_style_context(image), "icon");
    if (rgb) {
        g_autofree char *rules = g_strdup_printf("image { background-color:#%06x; }", rgb & 0xffffff);
        g_autoptr(GtkCssProvider) color = gtk_css_provider_new();
        gtk_css_provider_load_from_data(color, rules, -1, NULL);
        gtk_style_context_add_provider(gtk_widget_get_style_context(image), GTK_STYLE_PROVIDER(color),
                                       GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    }
    int size = layout == 3 ? (rgb ? 32 : 48) : (rgb ? 17 : 24);
    if (layout == 3) gtk_widget_set_size_request(image, 48, 48);
    int scale = gtk_widget_get_scale_factor(window);
    g_autoptr(GdkPixbuf) pixels = NULL;
    if (rgb || strchr(path, '/')) {
        if (layout == 1 || rgb || g_str_has_suffix(path, ".png") || g_str_has_suffix(path, ".svg") ||
            g_str_has_suffix(path, ".xpm") || g_str_has_suffix(path, ".ico") ||
            g_str_has_suffix(path, ".jpg") || g_str_has_suffix(path, ".jpeg"))
            pixels = gdk_pixbuf_new_from_file_at_scale(path, size * scale, size * scale, TRUE, NULL);
        if (!pixels && !rgb) {
            g_autoptr(GDesktopAppInfo) app = g_str_has_suffix(path, ".desktop")
                ? g_desktop_app_info_new_from_filename(path) : NULL;
            g_autoptr(GFileInfo) info = NULL;
            GIcon *icon = app ? g_app_info_get_icon(G_APP_INFO(app)) : NULL;
            if (!icon) {
                g_autoptr(GFile) file = g_file_new_for_path(path);
                info = g_file_query_info(file, G_FILE_ATTRIBUTE_STANDARD_ICON, 0, NULL, NULL);
                if (info) icon = g_file_info_get_icon(info);
            }
            if (icon) {
                gtk_image_set_from_gicon(GTK_IMAGE(image), icon, GTK_ICON_SIZE_LARGE_TOOLBAR);
                gtk_image_set_pixel_size(GTK_IMAGE(image), size);
                return image;
            }
        }
    } else if (*path) {
        pixels = gtk_icon_theme_load_icon_for_scale(icons, path, size, scale, GTK_ICON_LOOKUP_FORCE_SIZE, NULL);
    }
    if (pixels) {
        cairo_surface_t *surface = gdk_cairo_surface_create_from_pixbuf(pixels, scale, NULL);
        gtk_image_set_from_surface(GTK_IMAGE(image), surface);
        cairo_surface_destroy(surface);
    } else {
        gtk_image_set_from_icon_name(GTK_IMAGE(image), "application-x-executable", GTK_ICON_SIZE_LARGE_TOOLBAR);
        gtk_image_set_pixel_size(GTK_IMAGE(image), size);
    }
    return image;
}

void bc_row(uint32_t index, const uint8_t *group, size_t glen, const uint8_t *title, size_t tlen,
            const uint8_t *sub, size_t slen, const uint8_t *meta, size_t mlen,
            const uint8_t *icon, size_t ilen, uint32_t rgb) {
    gboolean tile = layout == 3;
    GtkWidget *row = tile ? gtk_flow_box_child_new() : gtk_list_box_row_new();
    gtk_widget_set_can_focus(row, FALSE);
    if (glen) g_object_set_data_full(G_OBJECT(row), "group", string(group, glen), g_free);
    g_object_set_data(G_OBJECT(row), "index", GUINT_TO_POINTER(index));
    GtkWidget *box = gtk_box_new(tile ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL, tile ? 9 : 8);
    gtk_container_add(GTK_CONTAINER(row), box);
    g_autofree char *path = string(icon, ilen);
    GtkWidget *image = icon_widget(path, rgb);
    pack(box, image, FALSE);
    GtkWidget *name = label("", "name");
    set_text(name, title, tlen);
    if (tile) {
        gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
        gtk_widget_set_halign(image, GTK_ALIGN_CENTER);
        gtk_label_set_xalign(GTK_LABEL(name), 0.5);
        pack(box, name, FALSE);
        gtk_widget_show_all(row);
        gtk_container_add(GTK_CONTAINER(grid), row);
        return;
    }
    GtkWidget *titles = box;
    if (layout == 1) {
        store_row = row;
        gtk_widget_set_size_request(row, -1, 54);
        titles = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
        gtk_widget_set_valign(titles, GTK_ALIGN_CENTER);
        pack(box, titles, TRUE);
    }
    pack(titles, name, !slen);
    if (slen) {
        GtkWidget *subtitle = label("", layout == 1 ? "meta" : "muted");
        set_text(subtitle, sub, slen);
        pack(titles, subtitle, TRUE);
    }
    if (mlen) {
        GtkWidget *suffix = label("", "meta");
        set_text(suffix, meta, mlen);
        pack(box, suffix, FALSE);
    }
    gtk_widget_show_all(row);
    gtk_container_add(GTK_CONTAINER(list), row);
}

void bc_accessory(uint32_t index, const uint8_t *avatar, size_t alen) {
    if (!store_row || row_index(GTK_LIST_BOX_ROW(store_row)) != index) return;
    GtkWidget *image = gtk_image_new();
    gtk_widget_set_size_request(image, 16, 16);
    gtk_widget_set_margin_start(image, 4);
    gtk_widget_set_valign(image, GTK_ALIGN_CENTER);
    pack(gtk_bin_get_child(GTK_BIN(store_row)), image, FALSE);
    gtk_widget_show(image);
    if (!alen) return;
    g_autofree char *path = string(avatar, alen);
    int scale = gtk_widget_get_scale_factor(window);
    int size = 16 * scale;
    g_autoptr(GdkPixbuf) pixels = gdk_pixbuf_new_from_file_at_scale(path, size * 2, size * 2, TRUE, NULL);
    if (!pixels) return;
    int w = gdk_pixbuf_get_width(pixels), h = gdk_pixbuf_get_height(pixels);
    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, size, size);
    cairo_t *cr = cairo_create(surface);
    cairo_arc(cr, size / 2, size / 2, size / 2, 0, 2 * G_PI);
    cairo_clip(cr);
    cairo_translate(cr, size / 2, size / 2);
    double factor = (double)size / MIN(w, h);
    cairo_scale(cr, factor, factor);
    gdk_cairo_set_source_pixbuf(cr, pixels, -w / 2.0, -h / 2.0);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_set_device_scale(surface, scale, scale);
    gtk_image_set_from_surface(GTK_IMAGE(image), surface);
    cairo_surface_destroy(surface);
}

void bc_end(uint32_t selected, const uint8_t *status, size_t slen, const uint8_t *action, size_t alen,
            const uint8_t *text, size_t dlen, uint32_t loading) {
    if (store_mark) gtk_widget_set_visible(store_mark, layout == 1);
    gtk_widget_set_visible(gtk_widget_get_parent(status_label), slen != 0);
    set_text(status_label, status, slen);
    set_text(action_label, action, alen);
    gtk_widget_set_visible(primary, alen != 0);
    gtk_widget_set_visible(actions, alen != 0);
    if (gtk_widget_get_visible(content) == compact) {
        gtk_widget_set_visible(content, !compact);
        gtk_widget_set_visible(footer, !compact);
        gtk_window_set_default_size(GTK_WINDOW(window), WIDTH, compact ? COMPACT_HEIGHT : HEIGHT);
        gtk_window_resize(GTK_WINDOW(window), WIDTH, compact ? COMPACT_HEIGHT : HEIGHT);
        place_toast();
    }
    gboolean split = has_preview && !dlen && gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), 0);
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(list), layout != 2);
    gtk_box_set_child_packing(GTK_BOX(content), results, !split, TRUE, 0, GTK_PACK_START);
    gtk_widget_set_size_request(results, split ? WIDTH * 42 / 100 : -1, -1);
    GtkStyleContext *pane = gtk_widget_get_style_context(preview_box);
    if (split) gtk_style_context_add_class(pane, "preview");
    else gtk_style_context_remove_class(pane, "preview");
    gtk_widget_set_visible(preview_title, split && *gtk_label_get_text(GTK_LABEL(preview_title)));
    gtk_widget_set_visible(preview_meta, split && *gtk_label_get_text(GTK_LABEL(preview_meta)));
    if (dlen) {
        gtk_widget_hide(thumbnail);
        gtk_widget_show(detail);
        set_reader(text, dlen);
    } else if (layout == 3) {
        updating = TRUE;
        for (int i = 0;; i++) {
            GtkFlowBoxChild *tile = gtk_flow_box_get_child_at_index(GTK_FLOW_BOX(grid), i);
            if (!tile) break;
            if (GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(tile), "index")) == selected) {
                gtk_flow_box_select_child(GTK_FLOW_BOX(grid), tile);
                break;
            }
        }
        updating = FALSE;
        scroll_pending = TRUE;
        gtk_widget_queue_resize(grid_scroll);
    } else {
        for (int i = 0;; i++) {
            GtkListBoxRow *row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), i);
            if (!row || row_index(row) == selected) {
                updating = TRUE;
                gtk_list_box_select_row(GTK_LIST_BOX(list), row);
                updating = FALSE;
                break;
            }
        }
        scroll_pending = TRUE;
        gtk_widget_queue_resize(results);
        if (gtk_widget_has_focus(reader)) gtk_entry_grab_focus_without_selecting(GTK_ENTRY(entry));
    }
    gtk_widget_set_visible(skeleton, loading);
    gtk_widget_set_visible(results, !loading && !dlen && layout != 3);
    gtk_widget_set_visible(grid_scroll, !loading && !dlen && layout == 3);
    gtk_widget_set_visible(preview_box, split || dlen != 0);
}

void bc_select(uint32_t selected, const uint8_t *status, size_t slen, const uint8_t *action, size_t alen) {
    bc_end(selected, status, slen, action, alen, NULL, 0, 0);
}

void bc_action(uint32_t index, const uint8_t *label, size_t len, uint32_t filter) {
    if (!menu) {
        menu = gtk_menu_new();
        gtk_widget_set_name(menu, "action-menu");
        gtk_style_context_add_provider(gtk_widget_get_style_context(menu), GTK_STYLE_PROVIDER(style),
                                       GTK_STYLE_PROVIDER_PRIORITY_USER + 1);
        gtk_menu_attach_to_widget(GTK_MENU(menu), window, NULL);
        g_signal_connect(menu, "selection-done", G_CALLBACK(gtk_widget_destroy), NULL);
        g_signal_connect(menu, "destroy", G_CALLBACK(gtk_widget_destroyed), &menu);
    }
    g_autofree char *text = string(label, len);
    GtkWidget *item = gtk_menu_item_new_with_label(text);
    g_signal_connect(item, "activate", G_CALLBACK(clicked), GUINT_TO_POINTER((filter ? 32 : 13) + (index << 8)));
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
}

void bc_menu(uint32_t filter) {
    if (!menu) return;
    gtk_widget_show_all(menu);
    GdkEvent *trigger = gdk_event_new(GDK_BUTTON_PRESS);
    trigger->button.window = g_object_ref(gtk_widget_get_window(window));
    trigger->button.time = gtk_get_current_event_time();
    gdk_event_set_device(trigger, gdk_seat_get_pointer(gdk_display_get_default_seat(gdk_display_get_default())));
    if (filter) gtk_menu_popup_at_widget(GTK_MENU(menu), filter_button, GDK_GRAVITY_SOUTH_EAST, GDK_GRAVITY_NORTH_EAST, trigger);
    else gtk_menu_popup_at_widget(GTK_MENU(menu), actions, GDK_GRAVITY_NORTH_EAST, GDK_GRAVITY_SOUTH_EAST, trigger);
    gdk_event_free(trigger);
}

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

static GtkWidget *secondary_window(const char *title, gboolean resizable) {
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

static GtkWidget *preferences_box(GtkWidget *parent) {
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

static void preference(GtkWidget *box, const char *title, const char *note, GtkWidget *control) {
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

static const char *shortcut_text(uint32_t flags) {
    return flags & 8 ? "Ctrl + Alt + Space" : flags & 2 ? "Alt + Space" : "Not registered";
}

static GtkWidget *appearance_control(GtkWidget *box, uint32_t light) {
    GtkWidget *combo = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo), "Dark");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo), "Light");
    gtk_combo_box_set_active(GTK_COMBO_BOX(combo), light != 0);
    preference(box, "Launcher appearance", NULL, combo);
    return combo;
}

static GtkWidget *history_control(GtkWidget *box, uint32_t history) {
    GtkWidget *toggle = gtk_switch_new();
    gtk_widget_set_name(toggle, "history");
    gtk_switch_set_active(GTK_SWITCH(toggle), history != 0);
    preference(box, "Clipboard history", "Text, images and files. In memory by default.", toggle);
    return toggle;
}

static GtkWidget *extensions_control(GtkWidget *box, uint32_t flags) {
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

uint32_t bc_confirm(const uint8_t *title, size_t tl, const uint8_t *message, size_t ml,
                    const uint8_t *verb, size_t vl, uint32_t destructive) {
    g_autofree char *heading = string(title, tl);
    g_autofree char *body = string(message, ml);
    g_autofree char *action = string(verb, vl);
    confirming = TRUE;
    g_clear_handle_id(&blur_check, g_source_remove);
    GtkWidget *dialog = gtk_message_dialog_new(GTK_WINDOW(window), GTK_DIALOG_MODAL,
        destructive ? GTK_MESSAGE_WARNING : GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "%s", heading);
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s", body);
    gtk_dialog_add_button(GTK_DIALOG(dialog), "Cancel", GTK_RESPONSE_CANCEL);
    GtkWidget *accept = gtk_dialog_add_button(GTK_DIALOG(dialog), action, GTK_RESPONSE_ACCEPT);
    gtk_style_context_add_class(gtk_widget_get_style_context(accept),
                                destructive ? GTK_STYLE_CLASS_DESTRUCTIVE_ACTION : "bc-primary");
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_CANCEL);
    int response = gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
    if (gtk_widget_get_visible(window)) gtk_window_present(GTK_WINDOW(window));
    confirming = FALSE;
    return response == GTK_RESPONSE_ACCEPT;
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
    static const char *titles[] = {"Edit Note", "New Note", "Edit Snippet", "New Snippet", "Edit Quicklink", "New Quicklink"};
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
    atk_object_set_name(gtk_widget_get_accessible(note_view), fresh >= 4 ? "Quicklink" : fresh >= 2 ? "Snippet" : "Note");
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(note_view), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(note_view), 18);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(note_view), 18);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(note_view), 16);
    gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(note_view), 16);
    gtk_container_add(GTK_CONTAINER(overlay), scroller(note_view));
    note_hint = gtk_label_new(fresh >= 4 ? "Name: …\nKeyword: …\nURL" :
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
    welcome = secondary_window("Welcome to Bloodcast", FALSE);
    g_signal_connect(welcome, "destroy", G_CALLBACK(welcome_closed), NULL);
    GtkWidget *box = preferences_box(welcome);
    g_autofree char *path = string(logo, logo_len);
    g_autoptr(GdkPixbuf) image = gdk_pixbuf_new_from_file_at_scale(path, 64, 64, TRUE, NULL);
    if (image) {
        gtk_window_set_icon(GTK_WINDOW(welcome), image);
        pack(box, gtk_image_new_from_pixbuf(image), FALSE);
    }
    GtkWidget *keys = gtk_box_new(GTK_ORIENTATION_VERTICAL, 7);
    preference(keys, "Open Bloodcast", NULL, gtk_label_new(flags & 2 ? shortcut_text(flags) : "Launch manually"));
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

static gboolean timed_out(gpointer waiting) {
    *(gboolean *)waiting = FALSE;
    return G_SOURCE_REMOVE;
}

uint32_t bc_poll(uint32_t wait_ms, uint8_t *text, size_t capacity) {
    if (g_queue_is_empty(&events)) {
        gboolean waiting = wait_ms != 0;
        guint timer = waiting ? g_timeout_add(wait_ms, timed_out, &waiting) : 0;
        do {
            if (!g_main_context_iteration(NULL, waiting) && !waiting) break;
        } while (g_queue_is_empty(&events) && (waiting || !wait_ms));
        if (waiting) g_source_remove(timer);
    }
    g_autofree Event *event = g_queue_pop_head(&events);
    if (!event) return 0;
    if (event->code != 1 && event->code != 22 && event->code != 42 && event->code != 43) return event->code;
    if (event->code == 22 && strlen(event->text) > capacity) {
        g_queue_push_head(&events, g_steal_pointer(&event));
        return 0;
    }
    size_t len = MIN(capacity, strlen(event->text));
    while (len && (event->text[len] & 0xc0) == 0x80) len--;
    if (len) memcpy(text, event->text, len);
    return event->code | ((uint32_t)len << 8);
}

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
    Atom dest = gdk_x11_get_xatom_by_name("BLOODCAST_SELECTION");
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

void bc_tidy(void) {}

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

static void offer_rich(GtkClipboard *clipboard, GtkSelectionData *selection, guint info, gpointer data) {
    (void)clipboard;
    (void)info;
    gsize len;
    const uint8_t *bytes = g_bytes_get_data(data, &len);
    gtk_selection_data_set(selection, gtk_selection_data_get_target(selection), 8, bytes, len);
}

static void release_rich(GtkClipboard *clipboard, gpointer data) {
    (void)clipboard;
    g_bytes_unref(data);
}

uint32_t bc_copy_rich(uint32_t kind, const uint8_t *data, size_t len) {
    if (!len || len > RICH_LIMIT) return 0;
    GtkTargetEntry target = {0};
    g_autoptr(GBytes) bytes = NULL;
    if (kind == 3) {
        g_autoptr(GdkPixbuf) pixels = preview_png(data, len);
        if (!pixels) return 0;
        target.target = "image/png";
        bytes = g_bytes_new(data, len);
    } else if (kind == 4) {
        if (!g_utf8_validate((const char *)data, len, NULL) || memchr(data, '\r', len)) return 0;
        g_autofree char *text = string(data, len);
        g_auto(GStrv) paths = g_strsplit(text, "\n", -1);
        g_autoptr(GString) uris = g_string_new(NULL);
        for (size_t i = 0; paths[i]; i++) {
            if (!g_path_is_absolute(paths[i])) return 0;
            g_autofree char *uri = g_filename_to_uri(paths[i], NULL, NULL);
            if (!uri || uris->len + strlen(uri) + 2 > RICH_LIMIT) return 0;
            g_string_append(uris, uri);
            g_string_append(uris, "\r\n");
        }
        target.target = "text/uri-list";
        bytes = g_string_free_to_bytes(g_steal_pointer(&uris));
    } else {
        return 0;
    }
    GtkClipboard *clipboard = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    if (!gtk_clipboard_set_with_data(clipboard, &target, 1, offer_rich, release_rich, bytes)) return 0;
    g_steal_pointer(&bytes);
    clipboard_dirty = TRUE;
    gtk_clipboard_set_can_store(clipboard, NULL, 0);
    gtk_clipboard_store(clipboard);
    return 1;
}

uint32_t bc_update(void) { return 0; }

uint32_t bc_lock(void) { return 0; }

uint32_t bc_quit(const uint8_t *path, size_t len) {
    (void)path;
    (void)len;
    return 0;
}

void bc_snippets(uint32_t on, const uint8_t *data, size_t len) {
    (void)on;
    (void)data;
    (void)len;
}

uint32_t bc_expand(const uint8_t *data, size_t len) {
    (void)data;
    (void)len;
    return 0;
}

void bc_grid(const uint8_t *data, size_t len) {
    (void)data;
    (void)len;
}

uint32_t bc_emoji_version(void) { return 150; }

uint32_t bc_helper(const uint8_t *name, size_t nlen, const uint8_t *input, size_t len, uint8_t *output, size_t cap) {
    (void)name; (void)nlen; (void)input; (void)len; (void)output; (void)cap;
    return 2;
}

uint32_t bc_related(const uint8_t *word, size_t len, uint8_t *data, size_t cap) {
    (void)word; (void)len; (void)data; (void)cap;
    return 0;
}

uint32_t bc_zone_short(const uint8_t *name, size_t len, int64_t time, uint8_t *data, size_t cap) {
    (void)name; (void)len; (void)time; (void)data; (void)cap;
    return 0;
}

void bc_card(uint32_t index, const uint8_t *left, size_t ll, const uint8_t *note, size_t nl, const uint8_t *right, size_t rl, const uint8_t *detail, size_t dl) {
    (void)index; (void)left; (void)ll; (void)note; (void)nl; (void)right; (void)rl; (void)detail; (void)dl;
}

uint32_t bc_zone(const uint8_t *name, size_t len, int64_t time) {
    g_autofree char *id = string(name, len);
    g_autoptr(GTimeZone) zone = g_time_zone_new_identifier(id);
    if (!zone) return 0;
    gint i = g_time_zone_find_interval(zone, G_TIME_TYPE_UNIVERSAL, time);
    return i < 0 ? 0 : (uint32_t)(g_time_zone_get_offset(zone, i) + 100000);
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

void bc_close(void) {
    g_clear_pointer(&paste_target, g_free);
    if (!window) return;
    if (clipboard_watch) {
        g_signal_handler_disconnect(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), clipboard_watch);
        clipboard_watch = 0;
        clipboard_dirty = TRUE;
        pending_text = GDK_NONE;
    }
#ifdef GDK_WINDOWING_X11
    if (GDK_IS_X11_DISPLAY(gdk_display_get_default())) {
        watch_focus(FALSE);
        gdk_window_remove_filter(NULL, hotkey, NULL);
        for (unsigned int i = 0; i < G_N_ELEMENTS(shortcuts); i++)
            if (shortcuts[i].keycode) set_shortcut(i, 0, 0);
        g_clear_pointer(&frames, g_hash_table_unref);
        previous_window = None;
        registered = FALSE;
    }
#endif
    g_clear_handle_id(&toast_timer, g_source_remove);
    g_clear_pointer(&toast, gtk_widget_destroy);
    if (menu) gtk_widget_destroy(menu);
    if (settings) gtk_widget_destroy(settings);
    if (editor) gtk_widget_destroy(editor);
    if (welcome) gtk_widget_destroy(welcome);
    g_clear_handle_id(&blur_check, g_source_remove);
    gtk_widget_destroy(window);
    window = NULL;
    gtk_style_context_remove_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(style));
    g_clear_object(&style);
    g_queue_clear_full(&events, g_free);
}
