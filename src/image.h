#ifndef DDM_IMAGE_H
#define DDM_IMAGE_H

unsigned char *image_load_rgba(const char *path, int *w, int *h);
void image_free(void *data);

#endif
