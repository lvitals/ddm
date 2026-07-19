#include "cursor.h"
#include <string.h>
#include <GLES3/gl3.h>

void cursor_load(struct ddm_cursor *cursor)
{
    memset(cursor, 0, sizeof(*cursor));

    static const char *shape[] = {
        "X.......................",
        "XX......................",
        "XoX.....................",
        "XooX....................",
        "XoooX...................",
        "XooooX..................",
        "XoooooX.................",
        "XooooooX................",
        "XoooooooX...............",
        "XooooooooX..............",
        "XoooooooooX.............",
        "XoooooXXXXXX............",
        "XooXooX.................",
        "XoX.XooX................",
        "XX..XooX................",
        "X....XooX...............",
        ".....XooX...............",
        "......XX................",
        "........................",
        "........................",
        "........................",
        "........................",
        "........................",
        "........................",
    };

    unsigned char rgba[24 * 24 * 4];
    for (int y = 0; y < 24; y++) {
        for (int x = 0; x < 24; x++) {
            unsigned char *p = &rgba[(y * 24 + x) * 4];
            if (shape[y][x] == 'X') {
                p[0] = 0; p[1] = 0; p[2] = 0; p[3] = 238;
            } else if (shape[y][x] == 'o') {
                p[0] = 255; p[1] = 255; p[2] = 255; p[3] = 255;
            } else {
                p[0] = 0; p[1] = 0; p[2] = 0; p[3] = 0;
            }
        }
    }

    GLuint tex;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 24, 24, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    cursor->loaded = 1;
    cursor->w = 24;
    cursor->h = 24;
    cursor->hot_x = 0;
    cursor->hot_y = 0;
    cursor->tex = tex;
}
