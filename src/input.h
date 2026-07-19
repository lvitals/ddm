#ifndef DDM_INPUT_H
#define DDM_INPUT_H

#include <stdint.h>

struct libinput;
struct xkb_state;
struct xkb_keymap;

enum ddm_input_event_type {
    DDM_INPUT_KEY = 0,
    DDM_INPUT_POINTER_MOTION = 1,
    DDM_INPUT_POINTER_BUTTON = 2,
    DDM_INPUT_TOUCH_BUTTON = 3,
    DDM_INPUT_TOUCH_MOTION = 4,
    DDM_INPUT_VT_SWITCH = 5,
};

struct ddm_input {
    struct libinput *li;
    int fd;
    struct xkb_state *xkb;
    struct xkb_keymap *keymap;
    int ctrl_down;
    int alt_down;
};

struct ddm_input_event {
    int type;
    int key_sym;
    int key_pressed;
    int vt_nr;
    char utf8[8];
    int button;
    int button_pressed;
    double cursor_x, cursor_y;
    double delta_x, delta_y;
};

int input_init(struct ddm_input *inp, int enable_numlock);
int input_get_fd(struct ddm_input *inp);
int input_dispatch(struct ddm_input *inp, struct ddm_input_event *ev);
void input_destroy(struct ddm_input *inp);

#endif
