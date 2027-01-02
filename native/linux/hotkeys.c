#include "launcher.h"

#ifdef GDK_WINDOWING_X11
Hotkey shortcuts[257];
static const unsigned int locks[] = {0, LockMask, Mod2Mask, LockMask | Mod2Mask};

GdkFilterReturn hotkey(GdkXEvent *native, GdkEvent *event, gpointer data) {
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

gboolean set_shortcut(unsigned int slot, unsigned int mask, KeySym key) {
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

uint32_t register_hotkey(void) {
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
    if (mods > 15 || !((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9') || key == ' ')) return 0;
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
