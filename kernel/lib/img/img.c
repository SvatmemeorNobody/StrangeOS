#include "img.h"
#include "../console/fbcon.h"
#include "../../mem/heap.h"
#include "tinf.h"

static uint32_t rd32be(const uint8_t *p){ return ((uint32_t)p[0]<<24)|((uint32_t)p[1]<<16)|((uint32_t)p[2]<<8)|p[3]; }
static uint16_t rd16le(const uint8_t *p){ return (uint16_t)(p[0] | (p[1]<<8)); }
static uint32_t rd32le(const uint8_t *p){ return (uint32_t)p[0] | ((uint32_t)p[1]<<8) | ((uint32_t)p[2]<<16) | ((uint32_t)p[3]<<24); }

void img_free(Img *img){ if(img && img->px){ kfree(img->px); img->px=0; } img->w=img->h=0; }

static int decode_bmp(const uint8_t *d, int len, Img *out){
    if(len < 54) return -1;
    if(d[0]!='B' || d[1]!='M') return -1;
    uint32_t off = rd32le(d+10);
    uint32_t dib = rd32le(d+14);
    if(dib < 40 || off >= (uint32_t)len) return -1;
    int w = (int)(int32_t)rd32le(d+18);
    int h = (int)(int32_t)rd32le(d+22);
    int bpp = rd16le(d+28);
    uint32_t comp = rd32le(d+30);
    int flip = 1;
    if(h < 0){ h = -h; flip = 0; }
    if(w <= 0 || h <= 0 || w > 4096 || h > 4096) return -1;
    if(comp != 0 || (bpp != 24 && bpp != 32)) return -1;
    uint32_t *px = (uint32_t*)kmalloc((uint32_t)w * (uint32_t)h * 4);
    if(!px) return -1;
    int rowbytes = ((w * bpp + 31) / 32) * 4;
    for(int y=0;y<h;y++){
        int sy = flip ? (h-1-y) : y;
        const uint8_t *row = d + off + sy*rowbytes;
        if((uint32_t)(off + sy*rowbytes + w*(bpp/8)) > (uint32_t)len) { kfree(px); return -1; }
        for(int x=0;x<w;x++){
            uint8_t b=row[x*bpp/8+0], g=row[x*bpp/8+1], r=row[x*bpp/8+2], a=255;
            if(bpp==32) a=row[x*4+3];
            px[y*w+x] = ((uint32_t)a<<24)|((uint32_t)r<<16)|((uint32_t)g<<8)|b;
        }
    }
    out->w=w; out->h=h; out->px=px; return 0;
}

/* ---- PNG (minimal) ---- */
static uint32_t paeth(int a,int b,int c){ int p=a+b-c,pa=p>a?p-a:a-p,pb=p>b?p-b:b-p,pc=p>c?p-c:c-p; return (pa<=pb&&pa<=pc)?a:(pb<=pc)?b:c; }

static int decode_png(const uint8_t *d, int len, Img *out){
    static const uint8_t sig[8] = {137,80,78,71,13,10,26,10};
    if(len < 33) return -1;
    for(int i=0;i<8;i++) if(d[i]!=sig[i]) return -1;
    int w=0,h=0,bit=0,ct=0,inter=0,comp=0,filter=0;
    /* find IHDR */
    int p=8;
    if(p+8 > len) return -1;
    uint32_t ihlen=rd32be(d+p); p+=4;
    if(p+ihlen+8 > (uint32_t)len) return -1;
    if(!(d[p]=='I'&&d[p+1]=='H'&&d[p+2]=='D'&&d[p+3]=='R')) return -1; p+=4;
    w=(int)rd32be(d+p); h=(int)rd32be(d+p+4); bit=d[p+8]; ct=d[p+9]; comp=d[p+10]; filter=d[p+11]; inter=d[p+12];
    if(w<=0||h<=0||w>4096||h>4096||bit!=8||inter!=0||comp!=0||filter!=0) return -1;
    int channels = (ct==2)?3:(ct==6)?4:(ct==0)?1:(ct==4)?2:0;
    if(!channels) return -1;

    /* collect IDAT */
    uint32_t idat_size=0;
    p=8;
    while(p+8 <= len){
        uint32_t clen=rd32be(d+p); uint32_t typepos=p+4;
        if(typepos+4+clen+4 > (uint32_t)len) break;
        if(d[typepos]=='I'&&d[typepos+1]=='D'&&d[typepos+2]=='A'&&d[typepos+3]=='T') idat_size += clen;
        if(d[typepos]=='I'&&d[typepos+1]=='E'&&d[typepos+2]=='N'&&d[typepos+3]=='D') break;
        p = (int)(typepos+4+clen+4);
    }
    if(idat_size==0 || idat_size > (uint32_t)len*4u) return -1;
    uint8_t *idat = (uint8_t*)kmalloc(idat_size);
    if(!idat) return -1;
    uint32_t off=0; p=8;
    while(p+8 <= len){
        uint32_t clen=rd32be(d+p); uint32_t typepos=p+4;
        if(typepos+4+clen+4 > (uint32_t)len) break;
        if(d[typepos]=='I'&&d[typepos+1]=='D'&&d[typepos+2]=='A'&&d[typepos+3]=='T'){
            for(uint32_t i=0;i<clen;i++) idat[off+i]=d[typepos+4+i];
            off += clen;
        }
        if(d[typepos]=='I'&&d[typepos+1]=='E'&&d[typepos+2]=='N'&&d[typepos+3]=='D') break;
        p = (int)(typepos+4+clen+4);
    }

    /* zlib header present? tinf_uncompress wants raw/deflate wrapper depending impl; try as-is */
    uint32_t raw_stride = (uint32_t)w * (uint32_t)channels;
    uint32_t raw_size = (raw_stride + 1) * (uint32_t)h;
    uint8_t *raw = (uint8_t*)kmalloc(raw_size);
    uint32_t *px = (uint32_t*)kmalloc((uint32_t)w * (uint32_t)h * 4);
    if(!raw || !px){ if(raw)kfree(raw); if(px)kfree(px); kfree(idat); return -1; }
    unsigned int outlen = raw_size;
    int rc = tinf_uncompress(raw, &outlen, idat, idat_size);
    if(rc != TINF_OK || outlen < raw_size){
        /* try skipping zlib header (2 bytes) and checksum */
        if(idat_size > 6){
            outlen = raw_size;
            rc = tinf_uncompress(raw, &outlen, idat+2, idat_size-6);
        }
    }
    kfree(idat);
    if(rc != TINF_OK || outlen < raw_size){ kfree(raw); kfree(px); return -1; }

    uint8_t *prev = (uint8_t*)kzalloc(raw_stride);
    uint8_t *cur  = (uint8_t*)kzalloc(raw_stride);
    if(!prev||!cur){ if(prev)kfree(prev); if(cur)kfree(cur); kfree(raw); kfree(px); return -1; }
    for(int y=0;y<h;y++){
        uint8_t ft = raw[y*(raw_stride+1)];
        const uint8_t *scan = raw + y*(raw_stride+1) + 1;
        for(uint32_t x=0;x<raw_stride;x++){
            uint8_t a = (x>= (uint32_t)channels)?cur[x-channels]:0;
            uint8_t b = prev[x];
            uint8_t c = (x>= (uint32_t)channels)?prev[x-channels]:0;
            uint8_t v = scan[x];
            uint8_t r=0;
            switch(ft){
                case 0: r=v; break;
                case 1: r=(uint8_t)(v+a); break;
                case 2: r=(uint8_t)(v+b); break;
                case 3: r=(uint8_t)(v+((a+b)/2)); break;
                case 4: r=(uint8_t)(v+paeth(a,b,c)); break;
                default: r=v; break;
            }
            cur[x]=r;
        }
        for(int x=0;x<w;x++){
            uint8_t r=0,g=0,b=0,a=255;
            if(ct==2){ r=cur[x*3]; g=cur[x*3+1]; b=cur[x*3+2]; }
            else if(ct==6){ r=cur[x*4]; g=cur[x*4+1]; b=cur[x*4+2]; a=cur[x*4+3]; }
            else if(ct==0){ r=g=b=cur[x]; }
            else if(ct==4){ r=g=b=cur[x*2]; a=cur[x*2+1]; }
            px[y*w+x]=((uint32_t)a<<24)|((uint32_t)r<<16)|((uint32_t)g<<8)|b;
        }
        uint8_t *tmp=prev; prev=cur; cur=tmp;
    }
    kfree(prev); kfree(cur); kfree(raw);
    out->w=w; out->h=h; out->px=px; return 0;
}

int img_decode(const void *data, int len, Img *out){
    if(!data||!out||len<4) return -1;
    out->w=out->h=0; out->px=0;
    const uint8_t *d=(const uint8_t*)data;
    if(d[0]=='B'&&d[1]=='M') return decode_bmp(d,len,out);
    if(len>=8 && d[0]==137 && d[1]==80 && d[2]==78 && d[3]==71) return decode_png(d,len,out);
    /* JPEG/WebP not yet decoded here */
    return -1;
}
