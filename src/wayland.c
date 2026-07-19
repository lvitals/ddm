#define _GNU_SOURCE
#include "wayland.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wayland-client.h>
#include <wayland-egl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon.h>
#include <linux/input.h>
#include "wlr-layer-shell-unstable-v1.h"

/* Stub for xdg_popup — we don't call get_popup at runtime */
const struct wl_interface xdg_popup_interface = { "xdg_popup", 1, 0, NULL, 0, NULL };

static void handle_configure(void *data, struct zwlr_layer_surface_v1 *lsurf,
                             uint32_t serial, uint32_t w, uint32_t h)
{
    struct ddm_wayland *wl = data;
    zwlr_layer_surface_v1_ack_configure(lsurf, serial);
    wl->configured = 1;
    if (w > 0 && h > 0 && (w != (uint32_t)wl->width || h != (uint32_t)wl->height)) {
        wl->width = w;
        wl->height = h;
        if (wl->egl_window)
            wl_egl_window_resize(wl->egl_window, w, h, 0, 0);
    }
}

static void handle_closed(void *data, struct zwlr_layer_surface_v1 *lsurf)
{
    (void)lsurf;
    struct ddm_wayland *wl = data;
    wl->closed = 1;
}

static const struct zwlr_layer_surface_v1_listener layer_surface_listener = {
    .configure = handle_configure,
    .closed = handle_closed,
};

static void keyboard_keymap(void *data, struct wl_keyboard *kb,
                             uint32_t fmt, int32_t fd, uint32_t size)
{
    struct ddm_wayland *wl = data;
    (void)kb;

    if (fmt != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
        close(fd);
        return;
    }

    char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
    if (map == MAP_FAILED) {
        close(fd);
        return;
    }

    struct xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    if (ctx) {
        if (wl->keymap) xkb_keymap_unref(wl->keymap);
        if (wl->xkb) xkb_state_unref(wl->xkb);
        wl->keymap = xkb_keymap_new_from_string(ctx, map,
                        XKB_KEYMAP_FORMAT_TEXT_V1, 0);
        if (wl->keymap)
            wl->xkb = xkb_state_new(wl->keymap);
        xkb_context_unref(ctx);
    }

    munmap(map, size);
    close(fd);
}

static void keyboard_enter(void *data, struct wl_keyboard *kb,
                            uint32_t serial, struct wl_surface *surf,
                            struct wl_array *keys)
{
    (void)data; (void)kb; (void)serial; (void)surf; (void)keys;
}

static void keyboard_leave(void *data, struct wl_keyboard *kb,
                            uint32_t serial, struct wl_surface *surf)
{
    (void)data; (void)kb; (void)serial; (void)surf;
}

static void keyboard_key(void *data, struct wl_keyboard *kb,
                          uint32_t serial, uint32_t time,
                          uint32_t key, uint32_t state)
{
    struct ddm_wayland *wl = data;
    (void)kb; (void)serial; (void)time;

    uint32_t keycode = key + 8;
    int pressed = state == WL_KEYBOARD_KEY_STATE_PRESSED;

    if (!wl->xkb || !wl->keymap) return;

    xkb_keysym_t sym = xkb_state_key_get_one_sym(wl->xkb, keycode);
    char utf[8] = {0};
    xkb_state_key_get_utf8(wl->xkb, keycode, utf, sizeof(utf));
    xkb_state_update_key(wl->xkb, keycode,
                         pressed ? XKB_KEY_DOWN : XKB_KEY_UP);

    int next = (wl->key_head + 1) % WAYLAND_KEY_QUEUE_SIZE;
    if (next != wl->key_tail) {
        struct ddm_wayland_event *ev = &wl->key_queue[wl->key_head];
        memset(ev, 0, sizeof(*ev));
        ev->type = 0;
        ev->key_sym = sym;
        ev->key_pressed = pressed;
        memcpy(ev->utf8, utf, 7);
        wl->key_head = next;
    }
}

static void keyboard_modifiers(void *data, struct wl_keyboard *kb,
                                uint32_t serial, uint32_t mods_depressed,
                                uint32_t mods_latched, uint32_t mods_locked,
                                uint32_t group)
{
    struct ddm_wayland *wl = data;
    (void)kb; (void)serial;
    if (!wl->xkb) return;
    xkb_state_update_mask(wl->xkb, mods_depressed, mods_latched,
                          mods_locked, group, 0, 0);
}

static void keyboard_repeat_info(void *data, struct wl_keyboard *kb,
                                  int32_t rate, int32_t delay)
{
    (void)data; (void)kb; (void)rate; (void)delay;
}

static const struct wl_keyboard_listener keyboard_listener = {
    .keymap = keyboard_keymap,
    .enter = keyboard_enter,
    .leave = keyboard_leave,
    .key = keyboard_key,
    .modifiers = keyboard_modifiers,
    .repeat_info = keyboard_repeat_info,
};

static void pointer_enter(void *data, struct wl_pointer *pointer,
                          uint32_t serial, struct wl_surface *surface,
                          wl_fixed_t sx, wl_fixed_t sy)
{
    struct ddm_wayland *wl = data;
    (void)surface;
    wl_pointer_set_cursor(pointer, serial, NULL, 0, 0);

    int next = (wl->key_head + 1) % WAYLAND_KEY_QUEUE_SIZE;
    if (next != wl->key_tail) {
        struct ddm_wayland_event *ev = &wl->key_queue[wl->key_head];
        memset(ev, 0, sizeof(*ev));
        ev->type = 1;
        ev->cursor_x = wl_fixed_to_double(sx);
        ev->cursor_y = wl_fixed_to_double(sy);
        wl->key_head = next;
    }
}

static void pointer_leave(void *data, struct wl_pointer *pointer,
                          uint32_t serial, struct wl_surface *surface)
{
    (void)data; (void)pointer; (void)serial; (void)surface;
}

static void pointer_motion(void *data, struct wl_pointer *pointer,
                           uint32_t time, wl_fixed_t sx, wl_fixed_t sy)
{
    struct ddm_wayland *wl = data;
    (void)pointer; (void)time;

    int next = (wl->key_head + 1) % WAYLAND_KEY_QUEUE_SIZE;
    if (next != wl->key_tail) {
        struct ddm_wayland_event *ev = &wl->key_queue[wl->key_head];
        memset(ev, 0, sizeof(*ev));
        ev->type = 1;
        ev->cursor_x = wl_fixed_to_double(sx);
        ev->cursor_y = wl_fixed_to_double(sy);
        wl->key_head = next;
    }
}

static void pointer_button(void *data, struct wl_pointer *pointer,
                           uint32_t serial, uint32_t time,
                           uint32_t button, uint32_t state)
{
    struct ddm_wayland *wl = data;
    (void)pointer; (void)serial; (void)time;

    int next = (wl->key_head + 1) % WAYLAND_KEY_QUEUE_SIZE;
    if (next != wl->key_tail) {
        struct ddm_wayland_event *ev = &wl->key_queue[wl->key_head];
        memset(ev, 0, sizeof(*ev));
        ev->type = 2;
        ev->button = button;
        ev->button_pressed = state == WL_POINTER_BUTTON_STATE_PRESSED;
        wl->key_head = next;
    }
}

static void pointer_axis(void *data, struct wl_pointer *pointer,
                         uint32_t time, uint32_t axis, wl_fixed_t value)
{
    (void)data; (void)pointer; (void)time; (void)axis; (void)value;
}

static void pointer_frame(void *data, struct wl_pointer *pointer)
{
    (void)data; (void)pointer;
}

static void pointer_axis_source(void *data, struct wl_pointer *pointer,
                                uint32_t axis_source)
{
    (void)data; (void)pointer; (void)axis_source;
}

static void pointer_axis_stop(void *data, struct wl_pointer *pointer,
                              uint32_t time, uint32_t axis)
{
    (void)data; (void)pointer; (void)time; (void)axis;
}

static void pointer_axis_discrete(void *data, struct wl_pointer *pointer,
                                  uint32_t axis, int32_t discrete)
{
    (void)data; (void)pointer; (void)axis; (void)discrete;
}

/* wl_seat is bound at version 7 (see handle_global), so the compositor is
 * free to send every callback up through v7 — frame/axis_source/axis_stop/
 * axis_discrete included, all added in v5. Leaving any of them unset means
 * a NULL entry in the listener vtable; the first wl_pointer.frame a
 * wlroots compositor sends (right after every motion/button/axis event)
 * then calls through a NULL pointer and segfaults the greeter. That crash
 * loop, restarted by systemd on every mouse move, is what "mouse is
 * horrible / resets everything" looked like. */
static const struct wl_pointer_listener pointer_listener = {
    .enter = pointer_enter,
    .leave = pointer_leave,
    .motion = pointer_motion,
    .button = pointer_button,
    .axis = pointer_axis,
    .frame = pointer_frame,
    .axis_source = pointer_axis_source,
    .axis_stop = pointer_axis_stop,
    .axis_discrete = pointer_axis_discrete,
};

static void touch_down(void *data, struct wl_touch *touch,
                       uint32_t serial, uint32_t time,
                       struct wl_surface *surface, int32_t id,
                       wl_fixed_t x, wl_fixed_t y)
{
    struct ddm_wayland *wl = data;
    (void)touch; (void)serial; (void)time; (void)surface; (void)id;

    int next = (wl->key_head + 1) % WAYLAND_KEY_QUEUE_SIZE;
    if (next != wl->key_tail) {
        struct ddm_wayland_event *ev = &wl->key_queue[wl->key_head];
        memset(ev, 0, sizeof(*ev));
        ev->type = 3;
        ev->cursor_x = wl_fixed_to_double(x);
        ev->cursor_y = wl_fixed_to_double(y);
        ev->button = BTN_LEFT;
        ev->button_pressed = 1;
        wl->key_head = next;
    }
}

static void touch_up(void *data, struct wl_touch *touch,
                     uint32_t serial, uint32_t time, int32_t id)
{
    struct ddm_wayland *wl = data;
    (void)touch; (void)serial; (void)time; (void)id;

    int next = (wl->key_head + 1) % WAYLAND_KEY_QUEUE_SIZE;
    if (next != wl->key_tail) {
        struct ddm_wayland_event *ev = &wl->key_queue[wl->key_head];
        memset(ev, 0, sizeof(*ev));
        ev->type = 3;
        ev->button = BTN_LEFT;
        ev->button_pressed = 0;
        wl->key_head = next;
    }
}

static void touch_motion(void *data, struct wl_touch *touch,
                         uint32_t time, int32_t id,
                         wl_fixed_t x, wl_fixed_t y)
{
    struct ddm_wayland *wl = data;
    (void)touch; (void)time; (void)id;

    int next = (wl->key_head + 1) % WAYLAND_KEY_QUEUE_SIZE;
    if (next != wl->key_tail) {
        struct ddm_wayland_event *ev = &wl->key_queue[wl->key_head];
        memset(ev, 0, sizeof(*ev));
        ev->type = 1;
        ev->cursor_x = wl_fixed_to_double(x);
        ev->cursor_y = wl_fixed_to_double(y);
        wl->key_head = next;
    }
}

static void touch_frame(void *data, struct wl_touch *touch)
{
    (void)data; (void)touch;
}

static void touch_cancel(void *data, struct wl_touch *touch)
{
    (void)data; (void)touch;
}

static void touch_shape(void *data, struct wl_touch *touch, int32_t id,
                        wl_fixed_t major, wl_fixed_t minor)
{
    (void)data; (void)touch; (void)id; (void)major; (void)minor;
}

static void touch_orientation(void *data, struct wl_touch *touch, int32_t id,
                              wl_fixed_t orientation)
{
    (void)data; (void)touch; (void)id; (void)orientation;
}

/* Same reasoning as pointer_listener above: wl_seat v7 means shape/
 * orientation (added in v6) can be sent, so they must not be NULL. */
static const struct wl_touch_listener touch_listener = {
    .down = touch_down,
    .up = touch_up,
    .motion = touch_motion,
    .frame = touch_frame,
    .cancel = touch_cancel,
    .shape = touch_shape,
    .orientation = touch_orientation,
};

static void seat_capabilities(void *data, struct wl_seat *seat,
                               uint32_t caps)
{
    struct ddm_wayland *wl = data;
    if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !wl->keyboard) {
        wl->keyboard = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(wl->keyboard, &keyboard_listener, wl);
    } else if (!(caps & WL_SEAT_CAPABILITY_KEYBOARD) && wl->keyboard) {
        wl_keyboard_destroy(wl->keyboard);
        wl->keyboard = NULL;
    }

    if ((caps & WL_SEAT_CAPABILITY_POINTER) && !wl->pointer) {
        wl->pointer = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(wl->pointer, &pointer_listener, wl);
    } else if (!(caps & WL_SEAT_CAPABILITY_POINTER) && wl->pointer) {
        wl_pointer_destroy(wl->pointer);
        wl->pointer = NULL;
    }

    if ((caps & WL_SEAT_CAPABILITY_TOUCH) && !wl->touch) {
        wl->touch = wl_seat_get_touch(seat);
        wl_touch_add_listener(wl->touch, &touch_listener, wl);
    } else if (!(caps & WL_SEAT_CAPABILITY_TOUCH) && wl->touch) {
        wl_touch_destroy(wl->touch);
        wl->touch = NULL;
    }
}

static void seat_name(void *data, struct wl_seat *seat, const char *name)
{
    (void)data; (void)seat; (void)name;
}

static const struct wl_seat_listener seat_listener = {
    .capabilities = seat_capabilities,
    .name = seat_name,
};

static void handle_global(void *data, struct wl_registry *registry,
                          uint32_t name, const char *iface, uint32_t ver)
{
    struct ddm_wayland *wl = data;
    (void)ver;

    if (strcmp(iface, "wl_compositor") == 0) {
        wl->compositor = wl_registry_bind(registry, name, &wl_compositor_interface, 4);
    } else if (strcmp(iface, "zwlr_layer_shell_v1") == 0) {
        wl->layer_shell = wl_registry_bind(registry, name,
                                           &zwlr_layer_shell_v1_interface, 1);
    } else if (strcmp(iface, "wl_seat") == 0) {
        wl->seat = wl_registry_bind(registry, name, &wl_seat_interface, 7);
        wl_seat_add_listener(wl->seat, &seat_listener, wl);
    }
}

static void handle_global_remove(void *data, struct wl_registry *registry,
                                 uint32_t name)
{
    (void)data;
    (void)registry;
    (void)name;
}

static const struct wl_registry_listener registry_listener = {
    .global = handle_global,
    .global_remove = handle_global_remove,
};

int wayland_connect(struct ddm_wayland *wl)
{
    memset(wl, 0, sizeof(*wl));

    wl->display = wl_display_connect(NULL);
    if (!wl->display) {
        fprintf(stderr, "wayland: wl_display_connect failed\n");
        return -1;
    }

    struct wl_registry *registry = wl_display_get_registry(wl->display);
    wl_registry_add_listener(registry, &registry_listener, wl);
    wl_display_roundtrip(wl->display);
    wl_display_roundtrip(wl->display);
    wl_registry_destroy(registry);

    if (!wl->compositor) {
        fprintf(stderr, "wayland: no wl_compositor\n");
        wayland_destroy(wl);
        return -1;
    }
    if (!wl->layer_shell) {
        fprintf(stderr, "wayland: no zwlr_layer_shell_v1\n");
        wayland_destroy(wl);
        return -1;
    }

    return 0;
}

int wayland_create_surface(struct ddm_wayland *wl)
{
    wl->surface = wl_compositor_create_surface(wl->compositor);
    if (!wl->surface) {
        fprintf(stderr, "wayland: wl_compositor_create_surface failed\n");
        return -1;
    }

    wl->layer_surface = zwlr_layer_shell_v1_get_layer_surface(
        wl->layer_shell, wl->surface, NULL,
        ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "ddm");
    if (!wl->layer_surface) {
        fprintf(stderr, "wayland: get_layer_surface failed\n");
        return -1;
    }

    zwlr_layer_surface_v1_set_anchor(wl->layer_surface,
        ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
        ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
        ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
        ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_exclusive_zone(wl->layer_surface, -1);
    zwlr_layer_surface_v1_set_keyboard_interactivity(
        wl->layer_surface, true);
    zwlr_layer_surface_v1_add_listener(wl->layer_surface,
                                       &layer_surface_listener, wl);

    wl_surface_commit(wl->surface);
    wl_display_roundtrip(wl->display);

    if (!wl->configured) {
        fprintf(stderr, "wayland: surface not configured\n");
        return -1;
    }

    wl->egl_window = wl_egl_window_create(wl->surface, wl->width, wl->height);
    if (!wl->egl_window) {
        fprintf(stderr, "wayland: wl_egl_window_create failed\n");
        return -1;
    }

    return 0;
}

void wayland_destroy(struct ddm_wayland *wl)
{
    if (wl->touch) wl_touch_destroy(wl->touch);
    if (wl->pointer) wl_pointer_destroy(wl->pointer);
    if (wl->keyboard) wl_keyboard_destroy(wl->keyboard);
    if (wl->seat) wl_seat_destroy(wl->seat);
    if (wl->egl_window) wl_egl_window_destroy(wl->egl_window);
    if (wl->layer_surface) zwlr_layer_surface_v1_destroy(wl->layer_surface);
    if (wl->surface) wl_surface_destroy(wl->surface);
    if (wl->layer_shell) zwlr_layer_shell_v1_destroy(wl->layer_shell);
    if (wl->compositor) wl_compositor_destroy(wl->compositor);
    if (wl->xkb) xkb_state_unref(wl->xkb);
    if (wl->keymap) xkb_keymap_unref(wl->keymap);
    if (wl->display) wl_display_disconnect(wl->display);
    memset(wl, 0, sizeof(*wl));
}

int wayland_get_fd(struct ddm_wayland *wl)
{
    return wl_display_get_fd(wl->display);
}

int wayland_dispatch(struct ddm_wayland *wl, struct ddm_wayland_event *ev)
{
    if (wl->key_tail != wl->key_head) {
        *ev = wl->key_queue[wl->key_tail];
        wl->key_tail = (wl->key_tail + 1) % WAYLAND_KEY_QUEUE_SIZE;
        return 1;
    }
    return 0;
}

void wayland_flush(struct ddm_wayland *wl)
{
    wl_display_flush(wl->display);
}
