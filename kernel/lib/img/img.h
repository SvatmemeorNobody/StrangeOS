#ifndef STRANGE_IMG_H
#define STRANGE_IMG_H

#include <stdint.h>

typedef struct {
    int w;
    int h;
    uint32_t *px; /* RGBA packed as 0xAARRGGBB */
} Img;

/* Decode image bytes (PNG/JPEG/BMP). Returns 0 on success. */
int img_decode(const void *data, int len, Img *out);
void img_free(Img *img);

#endif
