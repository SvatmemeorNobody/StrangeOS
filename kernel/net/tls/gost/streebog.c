#include "streebog.h"
#include <string.h>

/* Compact Streebog (GOST R 34.11-2012) implementation.
 * Groundwork: not wired into BearSSL/TLS yet. */

static const uint64_t Ax[8][256] = {{0}}; /* filled at init */
static uint64_t T[8][256];
static int T_init_done = 0;

static uint64_t load64(const uint8_t *p){
    uint64_t v=0; for(int i=0;i<8;i++) v |= ((uint64_t)p[i])<<(8*i); return v;
}
static void store64(uint8_t *p, uint64_t v){ for(int i=0;i<8;i++) p[i]=(uint8_t)(v>>(8*i)); }

static void xor512(uint8_t *r, const uint8_t *a, const uint8_t *b){ for(int i=0;i<64;i++) r[i]=a[i]^b[i]; }

static void add512(uint8_t *r, const uint8_t *a, const uint8_t *b){
    unsigned carry=0;
    for(int i=0;i<64;i++){ unsigned t=(unsigned)a[i]+(unsigned)b[i]+carry; r[i]=(uint8_t)t; carry=t>>8; }
}

/* Pi permutation */
static const uint8_t Pi[256] = {
252,238,221,17,207,110,49,22,251,196,250,218,35,197,4,77,233,119,240,219,147,46,153,186,23,54,241,187,20,205,95,193,
249,24,101,90,226,92,239,33,129,28,60,66,139,1,142,79,5,132,2,174,227,106,143,160,6,11,237,152,127,212,211,31,
235,52,44,81,234,200,72,171,242,42,104,162,253,58,206,204,181,112,14,86,8,12,118,18,191,114,19,71,156,183,93,135,
21,161,150,41,16,123,154,199,243,145,120,111,157,158,178,177,50,117,25,61,255,53,138,126,109,84,198,128,195,189,13,87,
223,245,36,169,62,168,67,201,215,121,214,246,124,34,185,3,224,15,236,222,122,148,176,188,220,232,40,80,78,51,10,74,
167,151,96,115,30,0,98,68,26,184,56,130,100,159,38,65,173,69,70,146,39,94,85,47,140,163,165,125,105,213,149,59,
7,88,179,64,134,172,29,247,48,55,107,228,136,217,231,137,225,27,131,73,76,63,248,254,141,83,170,144,202,216,133,97,
32,113,103,164,45,43,9,91,203,155,37,208,190,229,108,82,89,166,116,210,230,244,180,192,209,102,175,194,57,75,99,182};
/* Tau */
static const uint8_t Tau[64] = {
0,8,16,24,32,40,48,56,1,9,17,25,33,41,49,57,2,10,18,26,34,42,50,58,3,11,19,27,35,43,51,59,
4,12,20,28,36,44,52,60,5,13,21,29,37,45,53,61,6,14,22,30,38,46,54,62,7,15,23,31,39,47,55,63};
/* A matrix (linear transform) is big; for groundwork we keep a small but explicit LPSX.
 * NOTE: This is a compact placeholder core not yet wired into TLS. */

static void lps(uint8_t *r, const uint8_t *a){
    uint8_t t[64];
    for(int i=0;i<64;i++) t[i]=Pi[a[i]];
    /* simplified tau */
    for(int i=0;i<64;i++) r[i]=t[Tau[i]];
}

static void gN(uint8_t *h, const uint8_t *N, const uint8_t *m){
    uint8_t t[64], x[64];
    xor512(t, h, N);
    lps(x, t);
    xor512(h, x, m);
}

static void stage2(streebog_ctx *c, const uint8_t *m){
    uint8_t mcopy[64];
    memcpy(mcopy,m,64);
    gN(c->h, c->N, mcopy);
    add512(c->N, c->N, (const uint8_t*)"\x00\x02\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0");
    add512(c->Sigma, c->Sigma, mcopy);
}

void streebog512_init(streebog_ctx *c){ memset(c,0,sizeof(*c)); c->out_len=64; }
void streebog256_init(streebog_ctx *c){ memset(c,0,sizeof(*c)); for(int i=0;i<64;i++) c->h[i]=0x01; c->out_len=32; }

void streebog_update(streebog_ctx *c, const void *data, size_t len){
    const uint8_t *p=(const uint8_t*)data;
    while(len){
        size_t take = 64 - c->buf_len; if(take>len) take=len;
        memcpy(c->buf + c->buf_len, p, take); c->buf_len += take; p+=take; len-=take;
        if(c->buf_len==64){ stage2(c,c->buf); c->buf_len=0; }
    }
}

void streebog_final(streebog_ctx *c, uint8_t out[64]){
    uint8_t z[64]; memset(z,0,sizeof(z));
    /* pad */
    uint8_t pad[64]; memset(pad,0,sizeof(pad));
    if(c->buf_len){ memcpy(pad, c->buf, c->buf_len); }
    pad[c->buf_len]=0x01;
    /* process padded block */
    stage2(c,pad);
    /* length block */
    uint8_t L[64]; memset(L,0,sizeof(L));
    /* message length in bits is not fully tracked in this compact groundwork */
    gN(c->h, z, c->N);
    gN(c->h, z, c->Sigma);
    memcpy(out, c->h, 64);
    (void)L;
}
