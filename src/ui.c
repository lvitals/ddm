#define _GNU_SOURCE
#include "ui.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <math.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon.h>
#include <linux/input.h>
#include <GLES3/gl3.h>

#define PANEL_PAD 24
#define FIELD_PAD 16
#define FIELD_HEIGHT 48
#define SESSION_HEIGHT 36
#define FIELD_GAP 12
#define LOGO_GAP 32
#define LOGO_OFFSET_Y 8   /* nudge below panel top padding */
#define DD_PAD 6
#define DD_GAP 2
#define DD_MAX_VISIBLE 6

static struct ddm_color field_placeholder(struct ddm_color c)
{
    return (struct ddm_color){ c.r * 0.45f, c.g * 0.45f, c.b * 0.45f, c.a };
}

static void draw_text(struct ddm_renderer *r, struct ddm_font *font,
                      const char *text, float x, float y,
                      struct ddm_color color)
{
    while (*text) {
        struct glyph_info *g = font_get_glyph(font, (unsigned char)*text);
        if (!g) { text++; continue; }
        float gx = x + g->bearing_x;
        float gy = y - g->bearing_y;
        renderer_draw_glyph(r, gx, gy, g->width, g->height,
                           font->atlas_tex,
                           g->u0, g->v0, g->u1, g->v1, color);
        x += g->advance_x;
        text++;
    }
}

static void draw_text_centered(struct ddm_renderer *r, struct ddm_font *font,
                               const char *text, float cx, float y,
                               struct ddm_color color)
{
    int w = font_text_width(font, text);
    draw_text(r, font, text, cx - (float)w * 0.5f, y, color);
}

static int centered_text_x(struct ddm_font *font, const char *text, int width)
{
    int w = font_text_width(font, text);
    return (width - w) / 2;
}

static void draw_cursor_arrow(struct ddm_renderer *r, float x, float y);

void ui_init(struct ui_state *ui, struct ddm_config *cfg,
             struct ddm_images *images, struct ddm_font *font)
{
    memset(ui, 0, sizeof(*ui));
    ui->theme = &cfg->theme;
    ui->images = images;
    ui->font = font;
    ui->sessions = cfg->sessions;
    ui->session_count = cfg->session_count;
    ui->cursor_visible = 1;
    ui->pointer_visible = 1;
    ui->field_dirty = 1;

    for (int i = 0; i < cfg->session_count; i++) {
        if (strcmp(cfg->sessions[i].name, cfg->default_session) == 0) {
            ui->selected_session = i;
            break;
        }
    }

    if (cfg->autologin_user[0]) {
        strncpy(ui->username, cfg->autologin_user, sizeof(ui->username) - 1);
        ui->username_len = strlen(ui->username);
        ui->input_mode = INPUT_PASSWORD;
        if (cfg->autologin_delay > 0) {
            ui->autologin_active = 1;
            clock_gettime(CLOCK_MONOTONIC, &ui->autologin_start);
        }
    }
}

struct ui_layout {
    int px;
    int panel_y;
    int panel_h;
    int field_x;
    int field_y;
    int field_w;
    int session_y;
    int dd_y;
    int dd_h;
};

static struct ui_layout ui_get_layout(struct ui_state *ui)
{
    struct ddm_theme *t = ui->theme;
    int pw = t->panel_width;
    int px = (ui->screen_w - pw) / 2;
    int fw = pw - PANEL_PAD * 2;
    int logo_h = (ui->images && ui->images->has_logo) ? ui->images->logo_h : 0;
    int panel_h = PANEL_PAD + FIELD_HEIGHT + FIELD_GAP + SESSION_HEIGHT + PANEL_PAD;
    int total_h = panel_h;
    if (logo_h > 0)
        total_h += PANEL_PAD + LOGO_OFFSET_Y + logo_h + LOGO_GAP;

    int start_y = (ui->screen_h - total_h) / 2;
    if (start_y < 0) start_y = 0;

    int panel_y = start_y;
    if (logo_h > 0)
        panel_y = start_y + PANEL_PAD + LOGO_OFFSET_Y + logo_h + LOGO_GAP;

    int field_y = panel_y + PANEL_PAD;
    int session_y = field_y + FIELD_HEIGHT + FIELD_GAP;
    int vis = ui->session_count < DD_MAX_VISIBLE
            ? ui->session_count : DD_MAX_VISIBLE;
    int dd_h = DD_PAD * 2;
    if (vis > 0)
        dd_h += vis * FIELD_HEIGHT + (vis - 1) * DD_GAP;
    int dd_y = session_y + SESSION_HEIGHT + 4;
    if (dd_y + dd_h > ui->screen_h - 10)
        dd_y = session_y - dd_h - 4;

    return (struct ui_layout){
        .px = px,
        .panel_y = panel_y,
        .panel_h = panel_h,
        .field_x = px + PANEL_PAD,
        .field_y = field_y,
        .field_w = fw,
        .session_y = session_y,
        .dd_y = dd_y,
        .dd_h = dd_h,
    };
}

static void ui_render_field(struct ui_state *ui, struct ddm_renderer *r)
{
    struct ddm_theme *t = ui->theme;
    int fw = t->panel_width - PANEL_PAD * 2;
    int fh = FIELD_HEIGHT;
    int font_h = ui->font->pixel_size;
    int baseline_y = (fh - font_h) / 2 + font_h;

    glBindFramebuffer(GL_FRAMEBUFFER, ui->field_cache_fbo);
    renderer_set_viewport(r, fw, fh);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);

    renderer_draw_rounded_rect(r, 0, 0, fw, fh,
                               t->corner_radius, t->field_bg);

    if (ui->input_mode == INPUT_USERNAME || ui->input_mode == INPUT_USER_PICK) {
        if (ui->username_len > 0) {
            draw_text_centered(r, ui->font, ui->username,
                               fw / 2, baseline_y, t->field_text);
        } else {
            draw_text_centered(r, ui->font, "username", fw / 2,
                               baseline_y, field_placeholder(t->field_text));
        }
    } else {
        if (ui->password_len > 0) {
            char dots[128];
            int dlen = ui->password_len < 127 ? ui->password_len : 127;
            memset(dots, '*', dlen);
            dots[dlen] = '\0';
            draw_text_centered(r, ui->font, dots, fw / 2,
                               baseline_y, t->field_text);
        } else {
            draw_text_centered(r, ui->font, "password", fw / 2,
                               baseline_y, field_placeholder(t->field_text));
        }
    }

    if (ui->input_mode == INPUT_USERNAME) {
        int tw = font_text_width(ui->font, ui->username);
        ui->cursor_x_rel = centered_text_x(ui->font, ui->username, fw) + tw;
    } else if (ui->input_mode == INPUT_USER_PICK) {
        ui->cursor_x_rel = centered_text_x(ui->font, ui->username, fw);
    } else {
        int tw = ui->password_len * (int)(font_h * 0.65f);
        int text_x = (fw - tw) / 2;
        ui->cursor_x_rel = text_x + tw;
    }
    ui->cursor_y_rel = (fh - font_h) / 2;

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    renderer_set_viewport(r, ui->screen_w, ui->screen_h);
    ui->field_dirty = 0;
}

void ui_init_fbo(struct ui_state *ui, struct ddm_renderer *r)
{
    struct ddm_theme *t = ui->theme;
    int pw = t->panel_width;

    int ph = PANEL_PAD + FIELD_HEIGHT + FIELD_GAP + SESSION_HEIGHT + PANEL_PAD;

    GLuint fbo;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);

    GLuint tex;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, pw, ph, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_2D, tex, 0);

    GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE)
        fprintf(stderr, "ui: panel FBO incomplete (0x%x)\n", status);

    ui->panel_fbo_tex = tex;
    ui->panel_fbo_w = pw;
    ui->panel_fbo_h = ph;

    renderer_set_viewport(r, pw, ph);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);

    renderer_draw_rounded_rect(r, 0, 0, pw, ph,
                               t->corner_radius, t->panel_bg);

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    renderer_set_viewport(r, ui->screen_w, ui->screen_h);
    glDeleteFramebuffers(1, &fbo);

    int fw = pw - PANEL_PAD * 2;
    glGenFramebuffers(1, &ui->field_cache_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, ui->field_cache_fbo);

    glGenTextures(1, &ui->field_cache_tex);
    glBindTexture(GL_TEXTURE_2D, ui->field_cache_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, fw, FIELD_HEIGHT, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_2D, ui->field_cache_tex, 0);

    status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE)
        fprintf(stderr, "ui: field cache FBO incomplete (0x%x)\n", status);

    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    ui_render_field(ui, r);
}

void ui_destroy_fbo(struct ui_state *ui)
{
    if (ui->panel_fbo_tex) {
        glDeleteTextures(1, &ui->panel_fbo_tex);
        ui->panel_fbo_tex = 0;
    }
    if (ui->field_cache_tex) {
        glDeleteTextures(1, &ui->field_cache_tex);
        ui->field_cache_tex = 0;
    }
    if (ui->field_cache_fbo) {
        glDeleteFramebuffers(1, &ui->field_cache_fbo);
        ui->field_cache_fbo = 0;
    }
}

void ui_render(struct ui_state *ui, struct ddm_renderer *r)
{
    struct ddm_theme *t = ui->theme;
    int pw = t->panel_width;
    int fw = pw - PANEL_PAD * 2;
    struct ui_layout layout = ui_get_layout(ui);
    int px = layout.px;

    int logo_h = (ui->images && ui->images->has_logo) ? ui->images->logo_h : 0;
    int panel_h = layout.panel_h;
    int total_h = panel_h;
    if (logo_h > 0)
        total_h += PANEL_PAD + LOGO_OFFSET_Y + logo_h + LOGO_GAP;

    int start_y = (ui->screen_h - total_h) / 2;
    if (start_y < 0) start_y = 0;

    int panel_y = start_y;
    int logo_y = start_y + PANEL_PAD + LOGO_OFFSET_Y;
    if (logo_h > 0)
        panel_y = logo_y + logo_h + LOGO_GAP;

    int field_y = layout.field_y;
    int session_y = layout.session_y;

    if (ui->field_dirty)
        ui_render_field(ui, r);

    if (ui->images && ui->images->has_bg) {
        renderer_draw_texture(r, 0, 0, ui->screen_w, ui->screen_h,
                              ui->images->bg_tex, (struct ddm_color){1,1,1,1});
    } else {
        renderer_clear(r, t->bg);
    }

    if (ui->images && ui->images->has_logo) {
        float lx = px + (pw - ui->images->logo_w) / 2.0f;
        renderer_draw_texture(r, lx, (float)logo_y,
                              ui->images->logo_w, ui->images->logo_h,
                              ui->images->logo_tex, (struct ddm_color){1,1,1,1});
    }

    renderer_draw_texture_rt(r, px, panel_y, pw, panel_h,
                             ui->panel_fbo_tex, (struct ddm_color){1,1,1,1});

    renderer_draw_texture_rt(r, px + PANEL_PAD, field_y, fw, FIELD_HEIGHT,
                             ui->field_cache_tex, (struct ddm_color){1,1,1,1});

    int font_h = ui->font->pixel_size;
    int session_baseline_y = session_y + (SESSION_HEIGHT - font_h) / 2 + font_h;

    renderer_draw_rounded_rect(r, px + PANEL_PAD, session_y, fw, SESSION_HEIGHT,
                               t->corner_radius,
                               (struct ddm_color){0.13f, 0.13f, 0.15f, 0.96f});

    {
        char sess_label[128];
        if (ui->session_count == 0)
            snprintf(sess_label, sizeof(sess_label), "No session found");
        else if (ui->selected_session < ui->session_count)
            snprintf(sess_label, sizeof(sess_label), "%s",
                     ui->sessions[ui->selected_session].name);
        else
            snprintf(sess_label, sizeof(sess_label), "%s",
                     ui->sessions[0].name);
        draw_text_centered(r, ui->font, sess_label,
                           px + PANEL_PAD + fw / 2,
                           session_baseline_y,
                           (struct ddm_color){0.7, 0.7, 0.7, 1});

        float ax = px + PANEL_PAD + fw - 22.0f;
        float ay = session_y + SESSION_HEIGHT * 0.5f - 2.0f;
        renderer_draw_triangle(r,
                               ax - 6.0f, ay,
                               ax + 6.0f, ay,
                               ax, ay + 7.0f,
                               (struct ddm_color){0.7f, 0.7f, 0.7f, 1.0f});
    }

    if (ui->cursor_visible) {
        int cw = 2;
        int cx_pos = px + PANEL_PAD + ui->cursor_x_rel;
        int cy_pos = field_y + ui->cursor_y_rel;
        if ((ui->input_mode == INPUT_USERNAME && ui->username_len < 63) ||
            (ui->input_mode == INPUT_PASSWORD && ui->password_len < 63)) {
            renderer_draw_rect(r, cx_pos, cy_pos, cw, font_h,
                               (struct ddm_color){1,1,1,0.7});
        }
    }

    if (ui->message[0]) {
        draw_text_centered(r, ui->font, ui->message,
                           ui->screen_w / 2,
                           session_y + SESSION_HEIGHT + 12,
                           (struct ddm_color){1, 0.3, 0.3, 1});
    }

    if (ui->autologin_active) {
        char buf[64];
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        long elapsed = now.tv_sec - ui->autologin_start.tv_sec;
        int remain = ui->autologin_delay - (int)elapsed;
        if (remain < 0) remain = 0;
        snprintf(buf, sizeof(buf), "Autologin in %d...", remain);
        draw_text(r, ui->font, buf,
                  px + PANEL_PAD + FIELD_PAD,
                  session_y + SESSION_HEIGHT + 36,
                  (struct ddm_color){0.45, 0.45, 0.45, 1});
    }

    if (ui->dropdown_open) {
        int dd_h = layout.dd_h;
        int dd_y = layout.dd_y;

        float dd_rad = (float)t->corner_radius;
        if (dd_rad > fw * 0.5f)
            dd_rad = fw * 0.5f;
        if (dd_rad > dd_h * 0.5f)
            dd_rad = dd_h * 0.5f;

        renderer_draw_rounded_rect(r, px + PANEL_PAD, dd_y, fw, dd_h,
                                   dd_rad,
                                   (struct ddm_color){0.2, 0.2, 0.22, 0.98});

        float item_rad = (float)(FIELD_HEIGHT - 4) * 0.5f;
        if (item_rad > 12.0f)
            item_rad = 12.0f;

        for (int i = ui->dropdown_scroll;
             i < ui->session_count && i < ui->dropdown_scroll + DD_MAX_VISIBLE;
             i++) {
            int row = i - ui->dropdown_scroll;
            int item_y = dd_y + DD_PAD + row * (FIELD_HEIGHT + DD_GAP);

            if (i == ui->dropdown_hover) {
                renderer_draw_rounded_rect(r,
                    px + PANEL_PAD + DD_PAD, (float)item_y,
                    fw - 2 * DD_PAD, (float)FIELD_HEIGHT,
                    item_rad,
                    (struct ddm_color){0.3, 0.34, 0.44, 1});
            }
            draw_text_centered(r, ui->font, ui->sessions[i].name,
                               px + PANEL_PAD + fw / 2,
                               item_y + (FIELD_HEIGHT - font_h) / 2 + font_h,
                               i == ui->selected_session
                                   ? (struct ddm_color){1,1,1,1}
                                   : (struct ddm_color){0.7,0.7,0.7,1});
        }
    }

    if (ui->pointer_visible && ui->mouse_cursor && ui->mouse_cursor->loaded) {
        struct ddm_cursor *c = ui->mouse_cursor;
        float x = (float)ui->pointer_x - c->hot_x;
        float y = (float)ui->pointer_y - c->hot_y;
        renderer_draw_texture(r, x, y, (float)c->w, (float)c->h, c->tex,
                              (struct ddm_color){1, 1, 1, 1});
    } else if (ui->pointer_visible) {
        draw_cursor_arrow(r, (float)ui->pointer_x, (float)ui->pointer_y);
    }

}

static int point_in(int x, int y, int rx, int ry, int rw, int rh)
{
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

static void draw_cursor_arrow(struct ddm_renderer *r, float x, float y)
{
    struct ddm_color outline = {0.0f, 0.0f, 0.0f, 0.88f};
    struct ddm_color fill = {1.0f, 1.0f, 1.0f, 0.98f};

    float ox0 = x,       oy0 = y;
    float ox1 = x,       oy1 = y + 25.0f;
    float ox2 = x + 6.0f, oy2 = y + 18.0f;
    float ox3 = x + 10.0f, oy3 = y + 27.0f;
    float ox4 = x + 15.0f, oy4 = y + 25.0f;
    float ox5 = x + 11.0f, oy5 = y + 16.0f;
    float ox6 = x + 20.0f, oy6 = y + 16.0f;

    renderer_draw_triangle(r, ox0, oy0, ox1, oy1, ox2, oy2, outline);
    renderer_draw_triangle(r, ox0, oy0, ox2, oy2, ox5, oy5, outline);
    renderer_draw_triangle(r, ox0, oy0, ox5, oy5, ox6, oy6, outline);
    renderer_draw_triangle(r, ox2, oy2, ox3, oy3, ox4, oy4, outline);
    renderer_draw_triangle(r, ox2, oy2, ox4, oy4, ox5, oy5, outline);

    float ix0 = x + 2.5f,  iy0 = y + 4.0f;
    float ix1 = x + 2.5f,  iy1 = y + 19.0f;
    float ix2 = x + 6.5f,  iy2 = y + 14.5f;
    float ix3 = x + 10.5f, iy3 = y + 23.5f;
    float ix4 = x + 12.7f, iy4 = y + 22.5f;
    float ix5 = x + 8.7f,  iy5 = y + 13.2f;
    float ix6 = x + 15.6f, iy6 = y + 13.2f;

    renderer_draw_triangle(r, ix0, iy0, ix1, iy1, ix2, iy2, fill);
    renderer_draw_triangle(r, ix0, iy0, ix2, iy2, ix5, iy5, fill);
    renderer_draw_triangle(r, ix0, iy0, ix5, iy5, ix6, iy6, fill);
    renderer_draw_triangle(r, ix2, iy2, ix3, iy3, ix4, iy4, fill);
    renderer_draw_triangle(r, ix2, iy2, ix4, iy4, ix5, iy5, fill);
}

enum ui_action ui_pointer_motion(struct ui_state *ui, double dx, double dy)
{
    ui->pointer_visible = 1;
    ui->pointer_x += dx;
    ui->pointer_y += dy;
    if (ui->pointer_x < 0) ui->pointer_x = 0;
    if (ui->pointer_y < 0) ui->pointer_y = 0;
    if (ui->pointer_x > ui->screen_w - 1) ui->pointer_x = ui->screen_w - 1;
    if (ui->pointer_y > ui->screen_h - 1) ui->pointer_y = ui->screen_h - 1;

    if (ui->dropdown_open) {
        struct ui_layout l = ui_get_layout(ui);
        ui->dropdown_hover = ui->selected_session;
        if (point_in((int)ui->pointer_x, (int)ui->pointer_y,
                     l.field_x, l.dd_y, l.field_w, l.dd_h)) {
            int rel = (int)ui->pointer_y - l.dd_y - DD_PAD;
            if (rel >= 0) {
                int row = rel / (FIELD_HEIGHT + DD_GAP);
                int idx = ui->dropdown_scroll + row;
                if (row < DD_MAX_VISIBLE && idx < ui->session_count)
                    ui->dropdown_hover = idx;
            }
        }
    }
    return UI_NONE;
}

enum ui_action ui_pointer_absolute(struct ui_state *ui, double x, double y)
{
    ui->pointer_x = x;
    ui->pointer_y = y;
    return ui_pointer_motion(ui, 0, 0);
}

enum ui_action ui_pointer_button(struct ui_state *ui, int button, int pressed)
{
    if (!pressed || button != BTN_LEFT)
        return UI_NONE;

    ui->autologin_active = 0;
    ui->message[0] = '\0';

    struct ui_layout l = ui_get_layout(ui);
    int x = (int)ui->pointer_x;
    int y = (int)ui->pointer_y;

    if (ui->dropdown_open) {
        if (point_in(x, y, l.field_x, l.dd_y, l.field_w, l.dd_h)) {
            int rel = y - l.dd_y - DD_PAD;
            if (rel >= 0) {
                int row = rel / (FIELD_HEIGHT + DD_GAP);
                int idx = ui->dropdown_scroll + row;
                if (row < DD_MAX_VISIBLE && idx < ui->session_count) {
                    ui->selected_session = idx;
                    ui->dropdown_open = 0;
                    return UI_NONE;
                }
            }
        }
        ui->dropdown_open = 0;
        return UI_NONE;
    }

    if (point_in(x, y, l.field_x, l.field_y, l.field_w, FIELD_HEIGHT)) {
        if (ui->input_mode == INPUT_USER_PICK && ui->username_len > 0)
            ui->input_mode = INPUT_PASSWORD;
        else
            ui->input_mode = ui->username_len > 0 ? INPUT_PASSWORD : INPUT_USERNAME;
        ui->field_dirty = 1;
        return UI_NONE;
    }

    if (point_in(x, y, l.field_x, l.session_y, l.field_w, SESSION_HEIGHT)) {
        if (ui->session_count > 0) {
            ui->dropdown_open = 1;
            ui->dropdown_hover = ui->selected_session;
            ui->dropdown_scroll = 0;
        }
        return UI_NONE;
    }

    return UI_NONE;
}

enum ui_action ui_key(struct ui_state *ui, int sym, int pressed, const char *utf8)
{
    if (!pressed) return UI_NONE;
    ui->message[0] = '\0';

    if (ui->dropdown_open) {
        switch (sym) {
        case XKB_KEY_Up:
            if (ui->dropdown_hover > 0) {
                ui->dropdown_hover--;
                if (ui->dropdown_hover < ui->dropdown_scroll)
                    ui->dropdown_scroll--;
            }
            return UI_NONE;
        case XKB_KEY_Down:
            if (ui->dropdown_hover < ui->session_count - 1) {
                ui->dropdown_hover++;
                if (ui->dropdown_hover >= ui->dropdown_scroll + DD_MAX_VISIBLE)
                    ui->dropdown_scroll++;
            }
            return UI_NONE;
        case XKB_KEY_Return:
        case XKB_KEY_KP_Enter:
            ui->selected_session = ui->dropdown_hover;
            ui->dropdown_open = 0;
            return UI_NONE;
        case XKB_KEY_Tab:
            if (ui->session_count > 1) {
                ui->dropdown_hover = (ui->dropdown_hover + 1) % ui->session_count;
                ui->selected_session = ui->dropdown_hover;
                if (ui->dropdown_hover < ui->dropdown_scroll)
                    ui->dropdown_scroll = ui->dropdown_hover;
                if (ui->dropdown_hover >= ui->dropdown_scroll + DD_MAX_VISIBLE)
                    ui->dropdown_scroll = ui->dropdown_hover - DD_MAX_VISIBLE + 1;
            }
            return UI_NONE;
        case XKB_KEY_Escape:
            ui->dropdown_open = 0;
            return UI_NONE;
        default:
            return UI_NONE;
        }
    }

    switch (sym) {
    case XKB_KEY_Tab:
        ui->autologin_active = 0;
        if (ui->session_count > 1)
            ui->selected_session = (ui->selected_session + 1) % ui->session_count;
        return UI_NONE;

    case XKB_KEY_Escape:
        ui->autologin_active = 0;
        if (ui->input_mode == INPUT_USER_PICK) {
            ui->input_mode = INPUT_USERNAME;
            ui->field_dirty = 1;
            return UI_NONE;
        }
        if (ui->input_mode == INPUT_PASSWORD && ui->password_len == 0) {
            ui->input_mode = INPUT_USERNAME;
            ui->field_dirty = 1;
            return UI_NONE;
        }
        if (ui->input_mode == INPUT_USERNAME && ui->username_len > 0) {
            memset(ui->username, 0, sizeof(ui->username));
            ui->username_len = 0;
            ui->field_dirty = 1;
            return UI_NONE;
        }
        return UI_NONE;

    case XKB_KEY_F10:
        return UI_POWEROFF;
    case XKB_KEY_F11:
        return UI_REBOOT;
    case XKB_KEY_F12:
        return UI_SUSPEND;

    case XKB_KEY_Left:
        ui->autologin_active = 0;
        if (ui->session_count > 1)
            ui->selected_session = (ui->selected_session - 1 + ui->session_count) % ui->session_count;
        return UI_NONE;

    case XKB_KEY_Right:
        ui->autologin_active = 0;
        if (ui->session_count > 1)
            ui->selected_session = (ui->selected_session + 1) % ui->session_count;
        return UI_NONE;

    case XKB_KEY_Down:
        ui->autologin_active = 0;
        if (ui->session_count > 0) {
            ui->dropdown_open = 1;
            ui->dropdown_hover = ui->selected_session;
            ui->dropdown_scroll = 0;
        }
        return UI_NONE;

    case XKB_KEY_Return:
    case XKB_KEY_KP_Enter:
        ui->autologin_active = 0;
        if (ui->input_mode == INPUT_USER_PICK) {
            if (ui->username_len > 0) {
                ui->input_mode = INPUT_PASSWORD;
                ui->field_dirty = 1;
            } else {
                ui->input_mode = INPUT_USERNAME;
                ui->field_dirty = 1;
            }
            return UI_NONE;
        }
        if (ui->input_mode == INPUT_USERNAME) {
            if (ui->username_len > 0) {
                ui->input_mode = INPUT_PASSWORD;
                ui->field_dirty = 1;
            } else {
                snprintf(ui->message, sizeof(ui->message), "Enter username");
                ui->field_dirty = 1;
            }
            return UI_NONE;
        }
        if (ui->input_mode == INPUT_PASSWORD) {
            if (ui->password_len > 0 && ui->username_len > 0)
                return UI_LOGIN;
            snprintf(ui->message, sizeof(ui->message),
                     ui->password_len > 0 ? "Enter username" : "Enter password");
            ui->field_dirty = 1;
            return UI_NONE;
        }
        return UI_NONE;

    case XKB_KEY_BackSpace:
        ui->autologin_active = 0;
        if (ui->input_mode == INPUT_USER_PICK) {
            ui->input_mode = INPUT_USERNAME;
            ui->field_dirty = 1;
        } else if (ui->input_mode == INPUT_USERNAME && ui->username_len > 0) {
            ui->username[--ui->username_len] = '\0';
            ui->field_dirty = 1;
        } else if (ui->input_mode == INPUT_PASSWORD) {
            if (ui->password_len > 0) {
                ui->password[--ui->password_len] = '\0';
                ui->field_dirty = 1;
            }
        }
        return UI_NONE;

    default:;
        char c = (utf8 && utf8[0] && (unsigned char)utf8[0] >= 0x20 && !utf8[1]) ? utf8[0] : 0;
        if (c) {
            ui->autologin_active = 0;
            if (ui->input_mode == INPUT_USER_PICK) {
                memset(ui->username, 0, sizeof(ui->username));
                ui->username_len = 0;
                ui->input_mode = INPUT_USERNAME;
            }
            if (ui->input_mode == INPUT_USERNAME && ui->username_len < 63) {
                ui->username[ui->username_len++] = c;
                ui->username[ui->username_len] = '\0';
                ui->field_dirty = 1;
            } else if (ui->input_mode == INPUT_PASSWORD && ui->password_len < 63) {
                ui->password[ui->password_len++] = c;
                ui->password[ui->password_len] = '\0';
                ui->field_dirty = 1;
            }
        }
        return UI_NONE;
    }
}
