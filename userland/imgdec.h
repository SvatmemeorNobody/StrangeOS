 

#ifndef IMGDEC_H
#define IMGDEC_H

#include <stdint.h>

 

 
static unsigned long rd32(const unsigned char *p) {
    return (unsigned long)p[0] | ((unsigned long)p[1] << 8)
         | ((unsigned long)p[2] << 16) | ((unsigned long)p[3] << 24);
}
 
static unsigned rd16(const unsigned char *p) {
    return (unsigned)p[0] | ((unsigned)p[1] << 8);
}

static unsigned rd32s(const unsigned char *p) {
    return (unsigned)p[0] | ((unsigned)p[1] << 8) | ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}

 
typedef struct { int w, h; uint32_t *px; } Img;

static int bmp_decode(const unsigned char *b, unsigned long n, Img *out, const char **why) {
    if (n < 54) { *why = "file too small to be a BMP"; return -1; }
    if (b[0] != 'B' || b[1] != 'M') { *why = "not a BMP"; return -1; }

    unsigned long off    = rd32(b + 10);
    unsigned long hsz    = rd32(b + 14);
    unsigned      w      = rd32s(b + 18);
    int           h      = (int)rd32s(b + 22);      /* signed: top-down is negative */
    unsigned      planes = rd16(b + 26);
    unsigned      bpp    = rd16(b + 28);
    unsigned      comp   = rd32s(b + 30);

    if (hsz < 40) { *why = "unsupported BMP header (need BITMAPINFOHEADER)"; return -1; }
    if (planes != 1) { *why = "unsupported BMP: more than one plane"; return -1; }
    /* RLE is not "uncommon", it is what old BMP writers emit, so it is worth
     * saying which one rather than producing stripes and calling it an image. */
    if (comp != 0) { *why = "unsupported BMP: it is compressed (RLE/JPEG/PNG)"; return -1; }
    if (w == 0 || w > 8192) { *why = "unsupported BMP width"; return -1; }
    if (h == 0 || h > 8192 || h == -2147483647) { *why = "unsupported BMP height"; return -1; }
    if (bpp != 24 && bpp != 32 && bpp != 8) {
        *why = "unsupported BMP: only 8, 24 and 32 bits per pixel";
        return -1;
    }
    if (off >= n) { *why = "corrupt BMP: pixel offset past end of file"; return -1; }

    int top_down = (h < 0);
    if (top_down) h = -h;

    unsigned bpp_bytes = (bpp + 7) / 8;
     
    unsigned row = (w * bpp_bytes + 3u) & ~3u;

    if (off + row * (unsigned)h > n) { *why = "truncated BMP: pixels run past end of file"; return -1; }

    out->w = (int)w;
    out->h = h;
     
    if (!out->px) { *why = "no pixel buffer supplied"; return -1; }

     
    unsigned mask_r = 0, mask_g = 0, mask_b = 0, have_mask = 0;
    if (hsz >= 56 || comp == 3) {
        if (hsz + 14 <= n) {
            mask_r = rd32(b + 54);
            mask_g = rd32(b + 58);
            mask_b = rd32(b + 62);
            have_mask = (mask_r | mask_g | mask_b) ? 1 : 0;
        }
    }

    for (int y = 0; y < h; y++) {
         
        int sy = top_down ? y : (h - 1 - y);
        const unsigned char *rowp = b + off + row * (unsigned)sy;
        uint32_t *dst = out->px + (unsigned)y * w;
        for (int x = 0; x < (int)w; x++) {
            const unsigned char *p = rowp + (unsigned)x * bpp_bytes;
            unsigned r, g, bl, a = 255;
            if (bpp == 8) {
                unsigned idx = p[0];
                unsigned pal = off + 14 + hsz + idx * 4;
                if (pal + 3 >= n) { *why = "corrupt BMP: palette index past end"; return -1; }
                bl = p[0] && pal < n ? b[pal] : 0;
                g  = pal + 1 < n ? b[pal + 1] : 0;
                r  = pal + 2 < n ? b[pal + 2] : 0;
            } else {
                bl = p[0]; g = p[1]; r = p[2];
                if (bpp == 32) a = p[3];
            }
            if (have_mask) { r &= mask_r; g &= mask_g; bl &= mask_b; }
            uint32_t c = 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)bl;
             
            if (a == 0)      c = 0x00000000u;
            else if (a < 255) c = 0xFF000000u | (((uint32_t)r * a + 0) / 255) << 16
                                 | (((uint32_t)g * a + 0) / 255) << 8
                                 | (((uint32_t)bl * a + 0) / 255);
            dst[x] = c;
        }
    }
    return 0;
}

 
static int raw_decode(const unsigned char *b, unsigned long n,
                      int w, int h, uint32_t *px) {
    if (w <= 0 || h <= 0 || w > 8192 || h > 8192) return -1;
    unsigned long need = (unsigned long)w * (unsigned long)h * 3u;
    if (need > n) return -1;
    for (unsigned long i = 0; i < (unsigned long)w * (unsigned long)h; i++) {
        px[i] = 0xFF000000u | ((uint32_t)b[i*3+0] << 16)
                        | ((uint32_t)b[i*3+1] << 8)  | (uint32_t)b[i*3+2];
    }
    return 0;
}

#endif /* IMGDEC_H */
