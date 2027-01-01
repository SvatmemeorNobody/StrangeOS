#ifndef GOST_STREEBOG_H
#define GOST_STREEBOG_H
#include <stdint.h>
#include <stddef.h>
/* GOST R 34.11-2012 (Streebog) - 256/512. Groundwork for GOST TLS. */
typedef struct {
    uint8_t h[64];
    uint8_t N[64];
    uint8_t Sigma[64];
    uint8_t buf[64];
    size_t buf_len;
    int out_len; /* 32 or 64 */
} streebog_ctx;
void streebog256_init(streebog_ctx *c);
void streebog512_init(streebog_ctx *c);
void streebog_update(streebog_ctx *c, const void *data, size_t len);
void streebog_final(streebog_ctx *c, uint8_t out[64]); /* writes 64, caller uses first 32 for 256 */
#endif
