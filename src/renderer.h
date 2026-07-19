#ifndef DDM_RENDERER_H
#define DDM_RENDERER_H

#include <stdint.h>
#include <gbm.h>
#include "config.h"

struct wl_display;
struct wl_egl_window;

struct ddm_renderer;

struct ddm_renderer *renderer_create(struct gbm_device *dev,
                                      struct gbm_surface *surface,
                                      int width, int height);
struct ddm_renderer *renderer_create_wl(struct wl_display *wl_disp,
                                         struct wl_egl_window *win,
                                         int width, int height);
void renderer_destroy(struct ddm_renderer *r);

void renderer_clear(struct ddm_renderer *r, struct ddm_color color);

void renderer_draw_rect(struct ddm_renderer *r,
                        float x, float y, float w, float h,
                        struct ddm_color color);

void renderer_draw_triangle(struct ddm_renderer *r,
                            float x1, float y1, float x2, float y2,
                            float x3, float y3, struct ddm_color color);

void renderer_draw_rounded_rect(struct ddm_renderer *r,
                                float x, float y, float w, float h,
                                float radius, struct ddm_color color);

void renderer_draw_texture(struct ddm_renderer *r,
                           float x, float y, float w, float h,
                           uint32_t tex_id, struct ddm_color tint);

/* Blit a render-target texture (top-down ortho FBO) right-side up */
void renderer_draw_texture_rt(struct ddm_renderer *r,
                              float x, float y, float w, float h,
                              uint32_t tex_id, struct ddm_color tint);

void renderer_draw_glyph(struct ddm_renderer *r,
                         float x, float y, float w, float h,
                         uint32_t atlas_tex, float u0, float v0,
                         float u1, float v1, struct ddm_color color);

int renderer_swap(struct ddm_renderer *r);
struct gbm_bo *renderer_lock_front(struct ddm_renderer *r);
void renderer_rebind(struct ddm_renderer *r);

void renderer_set_viewport(struct ddm_renderer *r, int width, int height);

#endif
