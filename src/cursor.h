#ifndef DDM_CURSOR_H
#define DDM_CURSOR_H

#include <stdint.h>

struct ddm_cursor {
    int loaded;
    int w, h;
    int hot_x, hot_y;
    uint32_t tex;
};

/* DDM does not load external cursor formats. The UI draws its built-in
 * Wayland/DRM pointer when cursor->loaded is 0. */
void cursor_load(struct ddm_cursor *cursor);

#endif
