#ifndef DDM_WAYLAND_H
#define DDM_WAYLAND_H

#include <stdint.h>

struct wl_display;
struct wl_compositor;
struct wl_surface;
struct wl_seat;
struct wl_keyboard;
struct wl_pointer;
struct wl_touch;
struct wl_egl_window;
struct zwlr_layer_shell_v1;
struct zwlr_layer_surface_v1;
struct xkb_state;
struct xkb_keymap;

#define WAYLAND_KEY_QUEUE_SIZE 32

struct ddm_wayland_event {
    int type; // 0=key, 1=motion/absolute, 2=button, 3=touch
    int key_sym;
    int key_pressed;
    char utf8[8];
    int button;
    int button_pressed;
    double cursor_x, cursor_y;
};

struct ddm_wayland {
    struct wl_display          *display;
    struct wl_compositor       *compositor;
    struct wl_surface          *surface;
    struct zwlr_layer_shell_v1 *layer_shell;
    struct zwlr_layer_surface_v1 *layer_surface;
    struct wl_egl_window       *egl_window;
    struct wl_seat             *seat;
    struct wl_keyboard         *keyboard;
    struct wl_pointer          *pointer;
    struct wl_touch            *touch;
    struct xkb_state           *xkb;
    struct xkb_keymap          *keymap;

    int width, height;
    int closed;
    int configured;

    struct ddm_wayland_event key_queue[WAYLAND_KEY_QUEUE_SIZE];
    int key_head;
    int key_tail;
};

int  wayland_connect(struct ddm_wayland *wl);
int  wayland_create_surface(struct ddm_wayland *wl);
void wayland_destroy(struct ddm_wayland *wl);
int  wayland_get_fd(struct ddm_wayland *wl);
int  wayland_dispatch(struct ddm_wayland *wl, struct ddm_wayland_event *ev);
void wayland_flush(struct ddm_wayland *wl);

#endif
