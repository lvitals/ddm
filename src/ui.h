#ifndef DDM_UI_H
#define DDM_UI_H

#include <time.h>
#include "config.h"
#include "font.h"
#include "theme.h"
#include "renderer.h"
#include "cursor.h"

enum ui_action {
    UI_NONE = 0,
    UI_LOGIN,
    UI_POWEROFF,
    UI_REBOOT,
    UI_SUSPEND,
};

enum input_mode {
    INPUT_USERNAME = 0,
    INPUT_USER_PICK,
    INPUT_PASSWORD,
};

struct ui_state {
    int input_mode;
    char username[64];
    char password[64];
    int username_len;
    int password_len;
    int cursor_visible;
    int cursor_toggle;

    int screen_w, screen_h;

    int selected_session;
    int session_count;
    struct session_entry *sessions;
    int dropdown_open;
    int dropdown_hover;
    int dropdown_scroll;
    double pointer_x;
    double pointer_y;
    int pointer_visible;
    struct ddm_cursor *mouse_cursor;

    int autologin_active;
    struct timespec autologin_start;
    int autologin_delay;

    char message[128];
    struct ddm_theme *theme;
    struct ddm_images *images;

    struct ddm_font *font;

    uint32_t panel_fbo_tex;
    int panel_fbo_w, panel_fbo_h;

    uint32_t field_cache_tex;
    uint32_t field_cache_fbo;
    int field_dirty;
    int cursor_x_rel;
    int cursor_y_rel;
};

void ui_init(struct ui_state *ui, struct ddm_config *cfg,
             struct ddm_images *images, struct ddm_font *font);
void ui_init_fbo(struct ui_state *ui, struct ddm_renderer *r);
void ui_render(struct ui_state *ui, struct ddm_renderer *r);
void ui_destroy_fbo(struct ui_state *ui);
enum ui_action ui_key(struct ui_state *ui, int sym, int pressed, const char *utf8);
enum ui_action ui_pointer_motion(struct ui_state *ui, double dx, double dy);
enum ui_action ui_pointer_absolute(struct ui_state *ui, double x, double y);
enum ui_action ui_pointer_button(struct ui_state *ui, int button, int pressed);

#endif
