#define _GNU_SOURCE
#include "image.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STB_IMAGE_IMPLEMENTATION
#include "../third_party/stb_image.h"

/* No SVG/cairo/librsvg support here on purpose: DDM is a Wayland/DRM client
 * only. Logos are PNG (see logos/), loaded via stb_image below. */

unsigned char *image_load_rgba(const char *path, int *w, int *h)
{
    int n = 0;
    unsigned char *data = stbi_load(path, w, h, &n, 4);
    if (!data)
        fprintf(stderr, "image: could not load '%s': %s\n",
                path, stbi_failure_reason());
    return data;
}

void image_free(void *data)
{
    stbi_image_free(data);
}
