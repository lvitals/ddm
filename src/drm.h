#ifndef DDM_DRM_H
#define DDM_DRM_H

#include <stdint.h>
#include <xf86drmMode.h>

struct ddm_output {
    int drm_fd;
    uint32_t connector_id;
    uint32_t crtc_id;
    uint32_t crtc_index;
    int width, height;
    uint32_t format;
    int refresh_rate;
    drmModeModeInfo mode;
};

struct ddm_gbm {
    int drm_fd;
    struct gbm_device *dev;
    struct gbm_surface *surface;
    struct ddm_output *output;
    struct gbm_bo *previous_bo;
    int flip_pending;
    int need_modeset;
};

int drm_open(const char *path);
int drm_find_device(void);
int drm_find_device_with_output(struct ddm_output **output);
struct ddm_output *drm_find_output(int drm_fd);
struct ddm_gbm *drm_init_gbm(struct ddm_output *output);
void drm_flip(struct ddm_gbm *gbm, struct gbm_bo *bo);
void drm_handle_events(struct ddm_gbm *gbm);
void drm_destroy(struct ddm_gbm *gbm);

#endif
