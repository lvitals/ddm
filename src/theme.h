#ifndef DDM_THEME_H
#define DDM_THEME_H

#include <stdint.h>
#include "config.h"

struct ddm_images {
    uint32_t bg_tex;
    uint32_t logo_tex;
    int bg_w, bg_h;
    int logo_w, logo_h;
    int has_bg;
    int has_logo;
};

void ddm_images_free(struct ddm_images *img);
void theme_load_images(struct ddm_images *img, struct ddm_theme *theme,
                       int screen_w, int screen_h);
void theme_free_images(struct ddm_images *img);

#endif
