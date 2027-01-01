#include "x11.h"

/* build-fix stubs when desktop mouse API is not wired */
#include "../input/mouse.h"
static int desktop_has_mouse(void){ return 0; }
static MouseState *desktop_mouse_state(void){ static MouseState m; return &m; }
static void desktop_pump_blocking_nopoll(void){}

#include "../console/fbcon.h"
#include "../gfx/gfx.h"
#include "../libc/string.h"
#include "../../mem/heap.h"
#include "../../gui/wm.h"
#include "../../gui/desktop.h"
#include "../../sched/thread.h"
#include "../../apps/app.h"
#include "../../gui/icons.h"
#include "../../hw/kbd.h"
#include "../input/mouse.h"
#include "../font/font.h"

#define X11_MAX_CLIENTS 4
#define X11_MAX_WINS 32
#define X11_MAX_GCS 32
#define X11_MAX_PIXMAPS 16
#define X11_MAX_ATOMS 96
#define X11_MAX_PROPS 128
#define X11_RX (512*1024)
#define X11_TX 16384

typedef struct { UINT32 id; int used; UINT32 fg; UINT32 bg; UINT16 lw; } XGC;
typedef struct { UINT32 id; int used; int w,h; UINT32 *px; } XPix;
typedef struct {
    UINT32 id; int used; int mapped;
    int x,y,w,h;
    UINT32 *px;
    Window *sw;
    char title[64];
    UINT32 event_mask;
    UINT32 bg_pixel;
} XWin;
typedef struct { UINT32 id; char name[32]; } XAtom;
typedef struct { UINT32 win, name, type; UINT8 format; UINT32 nitems; UINT8 data[256]; int used; } XProp;

typedef struct {
    int used;
    int le; /* little-endian */
    UINT8 rx[X11_RX]; int rx_len;
    UINT8 tx[X11_TX]; int tx_head, tx_tail;
    int setup_done;
    UINT16 seq;
    UINT32 res_base, res_mask;
    XWin wins[X11_MAX_WINS];
    XGC gcs[X11_MAX_GCS];
    XPix pix[X11_MAX_PIXMAPS];
    XAtom atoms[X11_MAX_ATOMS]; int atom_n;
    XProp props[X11_MAX_PROPS];
} XClient;

static XClient g_clients[X11_MAX_CLIENTS];
static int g_active = 0;
static int g_blocking = 0;
static void xlog(const char *s){ fbcon_dbg(s); }

/* forward */
static void x11_send_key(XClient *c, XWin *xw, int press, UINT16 keycode);
static void x11_send_btn(XClient *c, XWin *xw, int press, UINT8 btn, INT16 x, INT16 y);
static void x11_send_motion(XClient *c, XWin *xw, INT16 x, INT16 y);

int x11_active(void){ return g_active; }

static UINT16 rd16(const UINT8 *p,int le){ return le ? (UINT16)(p[0]|(p[1]<<8)) : (UINT16)((p[0]<<8)|p[1]); }
static UINT32 rd32(const UINT8 *p,int le){ return le ? (UINT32)p[0]|((UINT32)p[1]<<8)|((UINT32)p[2]<<16)|((UINT32)p[3]<<24)
                                                   : ((UINT32)p[0]<<24)|((UINT32)p[1]<<16)|((UINT32)p[2]<<8)|(UINT32)p[3]; }
static void wr16(UINT8 *p,int le,UINT16 v){ if(le){p[0]=v&0xFF;p[1]=v>>8;} else {p[0]=v>>8;p[1]=v&0xFF;} }
static void wr32(UINT8 *p,int le,UINT32 v){ if(le){p[0]=v;p[1]=v>>8;p[2]=v>>16;p[3]=v>>24;} else {p[0]=v>>24;p[1]=v>>16;p[2]=v>>8;p[3]=v;} }

static int tx_put(XClient *c,const void *d,int len){ const UINT8 *p=d; for(int i=0;i<len;i++){int n=(c->tx_tail+1)%X11_TX; if(n==c->tx_head) return -1; c->tx[c->tx_tail]=p[i]; c->tx_tail=n;} return 0; }
static void tx_pad(XClient *c,int len){ while(len&3){UINT8 z=0; tx_put(c,&z,1); len++;} }

int x11_client_poll(int client, void *buf, int max){
    if(client<0||client>=X11_MAX_CLIENTS||!g_clients[client].used) return -1;
    XClient *c=&g_clients[client]; UINT8 *o=buf; int n=0;
    while(n<max && c->tx_head!=c->tx_tail){ o[n++]=c->tx[c->tx_head]; c->tx_head=(c->tx_head+1)%X11_TX; }
    return n;
}
int x11_client_connect(void){
    for(int i=0;i<X11_MAX_CLIENTS;i++) if(!g_clients[i].used){
        memset(&g_clients[i],0,sizeof(g_clients[i]));
        g_clients[i].used=1; g_clients[i].le=1; g_clients[i].res_base=0x04000000u + i*0x100000u; g_clients[i].res_mask=0xFFFFFu;
        return i;
    }
    return -1;
}

static XWin *find_win(XClient *c, UINT32 id){ for(int i=0;i<X11_MAX_WINS;i++) if(c->wins[i].used && c->wins[i].id==id) return &c->wins[i]; return 0; }
static XGC  *find_gc (XClient *c, UINT32 id){ for(int i=0;i<X11_MAX_GCS;i++)  if(c->gcs[i].used  && c->gcs[i].id==id)  return &c->gcs[i]; return 0; }
static XPix *find_pix(XClient *c, UINT32 id){ for(int i=0;i<X11_MAX_PIXMAPS;i++) if(c->pix[i].used && c->pix[i].id==id) return &c->pix[i]; return 0; }

static void send_event(XClient *c, UINT8 code, const UINT8 *ev32){
    UINT8 e[32]; memset(e,0,32); e[0]=code; if(ev32) memcpy(e+1,ev32,31); wr16(e+2,c->le,c->seq); tx_put(c,e,32);
}

static void x11_blit_win(XWin *xw){
    if(!xw || !xw->used || !xw->mapped) return;
    if(xw->sw){
        /* Render through WM so it looks like an actual StrangeOS window.
         * In blocking mode (LEmu) the desktop loop is not running, so rebuild
         * a clean frame from wallpaper + WM windows. gfx_begin() restores the
         * wallpaper snapshot; wm_draw_all() paints real WM chrome/content. */
        if(g_blocking) gfx_begin();
        wm_draw_all();
        gfx_present();
        return;
    }
    /* No WM window - fallback direct blit */
    int cx=xw->x, cy=xw->y, cw=xw->w, ch=xw->h;
    if(cw<=0||ch<=0) return;
    gfx_fill_rect(cx,cy,cw,ch,0xFF000000u);
    if(xw->px){
        int dw=xw->w<cw?xw->w:cw, dh=xw->h<ch?xw->h:ch;
        for(int y=0;y<dh;y++) for(int x=0;x<dw;x++) gfx_put_pixel(cx+x,cy+y,xw->px[y*xw->w+x]);
    }
    gfx_present();
}

static void x11_draw_win(Window *w, int cx, int cy, int cw, int ch){
    XWin *xw=(XWin*)w->state;
    if(!xw||!xw->used){ gfx_fill_rect(cx,cy,cw,ch,0xFF202020u); return; }
    gfx_fill_rect(cx,cy,cw,ch,0xFF000000u);
    if(xw->px){
        int dw=xw->w<cw?xw->w:cw, dh=xw->h<ch?xw->h:ch;
        for(int y=0;y<dh;y++) for(int x=0;x<dw;x++) gfx_put_pixel(cx+x,cy+y,xw->px[y*xw->w+x]);
    }
}
static XClient *x11_client_for_win(XWin *xw){
    for(int ci=0;ci<X11_MAX_CLIENTS;ci++){
        XClient *c=&g_clients[ci];
        if(!c->used) continue;
        for(int i=0;i<X11_MAX_WINS;i++) if(&c->wins[i]==xw) return c;
    }
    return 0;
}
static int x11_key(Window *w, EFI_INPUT_KEY *k){
    XWin *xw=(XWin*)w->state; if(!xw||!k) return 0;
    XClient *c=x11_client_for_win(xw); if(!c) return 0;
    UINT16 kc = 38;
    if(k->UnicodeChar >= 'a' && k->UnicodeChar <= 'z') kc = (UINT16)(38 + (k->UnicodeChar-'a'));
    else if(k->UnicodeChar >= 'A' && k->UnicodeChar <= 'Z') kc = (UINT16)(38 + (k->UnicodeChar-'A'));
    else if(k->UnicodeChar >= '0' && k->UnicodeChar <= '9') kc = (UINT16)(k->UnicodeChar=='0'?19:10+(k->UnicodeChar-'1'));
    else if(k->UnicodeChar == 13) kc = 36;
    else if(k->UnicodeChar == 27) kc = 9;
    else if(k->ScanCode == 0x01) kc = 111;
    else if(k->ScanCode == 0x02) kc = 116;
    else if(k->ScanCode == 0x03) kc = 114;
    else if(k->ScanCode == 0x04) kc = 113;
    x11_send_key(c,xw,1,kc);
    x11_send_key(c,xw,0,kc);
    return 1;
}
static void x11_tick(Window *w){ (void)w; x11_pump(); }
static void x11_close(Window *w){ XWin *xw=(XWin*)w->state; if(xw){ if(xw->px){kfree(xw->px);xw->px=0;} xw->sw=0; xw->mapped=0; xw->used=0; } w->state=0; }
static void x11_mouse(Window *w,int mx,int my,int kind){
    XWin *xw=(XWin*)w->state; if(!xw) return;
    XClient *c=x11_client_for_win(xw); if(!c) return;
    INT16 lx=(INT16)mx, ly=(INT16)my;
    if(kind==WM_MOUSE_HOVER || kind==WM_MOUSE_PRESS || kind==WM_MOUSE_RELEASE) x11_send_motion(c,xw,lx,ly);
    if(kind==WM_MOUSE_PRESS) x11_send_btn(c,xw,1,1,lx,ly);
    if(kind==WM_MOUSE_RELEASE) x11_send_btn(c,xw,0,1,lx,ly);
}
const App app_x11win = {
    .name="LEmu X11", .icon_kind=ICON_STORE, .accent_kind=3, .default_w=640,.default_h=480,
    .open=0,.draw=x11_draw_win,.key=x11_key,.tick=x11_tick,.close=x11_close,.mouse=x11_mouse
};

int x11_create_window(int x,int y,int w,int h,const char *title){
    (void)x;(void)y; /* used by protocol path; this simple API creates a standalone window */
    XClient *c=&g_clients[0]; if(!c->used) x11_client_connect();
    for(int i=0;i<X11_MAX_WINS;i++) if(!c->wins[i].used){
        XWin *xw=&c->wins[i]; memset(xw,0,sizeof(*xw)); xw->used=1; xw->mapped=1; xw->id=c->res_base+0x100+i; xw->w=w>0?w:640; xw->h=h>0?h:480;
        xw->bg_pixel=0xFF202020u;
        if(title){int j=0;while(title[j]&&j<63){xw->title[j]=title[j];j++;}xw->title[j]=0;}
        xw->px=(UINT32*)kmalloc((UINTN)xw->w*xw->h*4); if(xw->px) for(int k=0;k<xw->w*xw->h;k++) xw->px[k]=xw->bg_pixel;
        Window *sw=wm_create(&app_x11win); if(!sw){ if(xw->px)kfree(xw->px); xw->used=0; return -1; }
        sw->state=xw; sw->w=xw->w+16; sw->h=xw->h+48; xw->sw=sw; return i;
    }
    return -1;
}

static void send_reply(XClient *c, const UINT8 *data, int len){
    /* data should be 32 bytes minimum; len must be multiple of 4 */
    tx_put(c,data,len);
}

static void reply_generic(XClient *c, UINT8 data1, UINT16 seq){
    UINT8 r[32]; memset(r,0,32); r[0]=1; r[1]=data1; wr16(r+2,c->le,seq); send_reply(c,r,32);
}

static UINT32 atom_intern(XClient *c, const char *name, int only){
    for(int i=0;i<c->atom_n;i++){
        const char *a=c->atoms[i].name,*b=name;
        while(*a&&*b&&*a==*b){a++;b++;}
        if(!*a && !*b) return c->atoms[i].id;
    }
    if(only || c->atom_n>=X11_MAX_ATOMS) return 0;
    UINT32 id=100u + (UINT32)c->atom_n;
    XAtom *at=&c->atoms[c->atom_n++]; at->id=id;
    int j=0; while(name[j]&&j<31){at->name[j]=name[j];j++;} at->name[j]=0;
    return id;
}
static const char *atom_name(XClient *c, UINT32 id){
    for(int i=0;i<c->atom_n;i++) if(c->atoms[i].id==id) return c->atoms[i].name;
    return 0;
}
static void prop_set(XClient *c, UINT32 win, UINT32 name, UINT32 type, UINT8 fmt, const UINT8 *data, UINT32 nitems){
    XProp *p=0;
    for(int i=0;i<X11_MAX_PROPS;i++) if(c->props[i].used && c->props[i].win==win && c->props[i].name==name){ p=&c->props[i]; break; }
    if(!p){ for(int i=0;i<X11_MAX_PROPS;i++) if(!c->props[i].used){ p=&c->props[i]; break; } }
    if(!p) return;
    memset(p,0,sizeof(*p)); p->used=1; p->win=win; p->name=name; p->type=type; p->format=fmt; p->nitems=nitems;
    UINT32 bpi = (fmt==32)?4:(fmt==16)?2:1;
    UINT32 bytes = nitems*bpi; if(bytes>sizeof(p->data)) bytes=sizeof(p->data);
    if(data && bytes) memcpy(p->data,data,bytes);
}
static XProp *prop_find(XClient *c, UINT32 win, UINT32 name){
    for(int i=0;i<X11_MAX_PROPS;i++) if(c->props[i].used && c->props[i].win==win && c->props[i].name==name) return &c->props[i];
    return 0;
}
static void ensure_win_px(XWin *xw){
    if(!xw) return;
    if(!xw->px){ xw->px=(UINT32*)kmalloc((UINTN)xw->w*xw->h*4); if(xw->px) for(int i=0;i<xw->w*xw->h;i++) xw->px[i]=xw->bg_pixel; }
}
static void x11_put_px(XWin *xw,int x,int y,UINT32 px){
    if(!xw||!xw->px) return;
    if(x<0||y<0||x>=xw->w||y>=xw->h) return;
    xw->px[y*xw->w+x]=px;
}
static void x11_fill_rect(XWin *xw,int x,int y,int w,int h,UINT32 px){
    if(!xw) return; ensure_win_px(xw); if(!xw->px) return;
    for(int yy=0;yy<h;yy++){ int py=y+yy; if(py<0||py>=xw->h) continue;
        for(int xx=0;xx<w;xx++){ int ppx=x+xx; if(ppx<0||ppx>=xw->w) continue; xw->px[py*xw->w+ppx]=px; }
    }
}
static void x11_draw_text_buf(XWin *xw, int x, int y, const UINT8 *str, int n, UINT32 fg, UINT32 bg, int use_bg){
    if(!xw) return; ensure_win_px(xw); if(!xw->px) return;
    for(int i=0;i<n;i++){
        UINT8 ch=str[i]; const UINT8 *g = font8x8_get((char)ch);
        int cx=x + i*FONT_ADV;
        int cy=y - (FONT_H-1); /* X11 ImageText: y is baseline-ish; approximate */
        for(int row=0;row<FONT_H;row++){
            UINT8 bits=g[row];
            for(int col=0;col<FONT_W;col++){
                int px=cx+col, py=cy+row;
                if(px<0||py<0||px>=xw->w||py>=xw->h) continue;
                if(bits & (1u<<(7-col))) xw->px[py*xw->w+px]=fg;
                else if(use_bg) xw->px[py*xw->w+px]=bg;
            }
        }
        if(use_bg){
            /* fill advance gap */
            for(int row=0;row<FONT_H;row++) for(int col=FONT_W;col<FONT_ADV;col++){
                int px=cx+col, py=cy+row; if(px<0||py<0||px>=xw->w||py>=xw->h) continue; xw->px[py*xw->w+px]=bg;
            }
        }
    }
}
static void send_map_notify(XClient *c, XWin *xw){
    UINT8 ev[32]; memset(ev,0,32); ev[0]=19; wr16(ev+2,c->le,c->seq);
    wr32(ev+4,c->le,xw->id); wr32(ev+8,c->le,xw->id); ev[12]=0; /* override-redirect */
    tx_put(c,ev,32);
}
static void send_configure_notify(XClient *c, XWin *xw){
    UINT8 ev[32]; memset(ev,0,32); ev[0]=22; wr16(ev+2,c->le,c->seq);
    wr32(ev+4,c->le,xw->id); wr32(ev+8,c->le,xw->id); wr32(ev+12,c->le,0);
    wr16(ev+16,c->le,(UINT16)xw->x); wr16(ev+18,c->le,(UINT16)xw->y);
    wr16(ev+20,c->le,(UINT16)xw->w); wr16(ev+22,c->le,(UINT16)xw->h);
    wr16(ev+24,c->le,0); ev[26]=0;
    tx_put(c,ev,32);
}

static void handle_setup(XClient *c){
    UINT8 *rx=c->rx; c->le = (rx[0]=='l');
    UINT16 name_len=rd16(rx+6,c->le), data_len=rd16(rx+8,c->le);
    int need = 12 + ((name_len+3)&~3) + ((data_len+3)&~3);
    if(c->rx_len < need) return;
    /* Build minimal success reply */
    /* Fixed part: 8 bytes + rest */
    UINT8 hdr[8]; memset(hdr,0,8);
    hdr[0]=1; /* success */ hdr[1]=0; wr16(hdr+2,c->le,11); wr16(hdr+4,c->le,0);
    /* Additional data: 8 (length in 4-byte units) will be filled later; we build a block */
    /* We'll construct a minimal server info: release, res base/mask, motion buf, vendor len, max req, num screens, num formats, image byte order, bitmap bit order, scanline unit/pad, min/max keycode, 4 pad, vendor, formats, screen */
    const char *vendor="StrangeOS X11";
    int vlen=0; while(vendor[vlen]) vlen++;
    int vpad=((vlen+3)&~3);
    int fmt_n=1; int fmt_bytes=fmt_n*8;
    /* screen: 40 bytes root visual + depths... minimal 1 depth 1 visual */
    int depth_bytes=8 + 24; /* depth header + 1 visualtype */
    int screen_bytes=40 + depth_bytes;
    int extra = 32 + vpad + fmt_bytes + screen_bytes; /* 32 bytes of fixed fields after length */
    int extra4 = extra/4;
    wr16(hdr+6,c->le,(UINT16)extra4);
    tx_put(c,hdr,8);
    UINT8 fixed[32]; memset(fixed,0,32);
    wr32(fixed+0,c->le,1); /* release */
    wr32(fixed+4,c->le,c->res_base);
    wr32(fixed+8,c->le,c->res_mask);
    wr32(fixed+12,c->le,256); /* motion buffer */
    wr16(fixed+16,c->le,(UINT16)vlen);
    wr16(fixed+18,c->le,4096); /* max request len */
    fixed[20]=1; /* num screens */
    fixed[21]=fmt_n;
    fixed[22]=0; /* image byte order LSBFirst */
    fixed[23]=0; /* bitmap bit order LSBFirst */
    fixed[24]=32; fixed[25]=32; /* scanline unit/pad */
    fixed[26]=8; fixed[27]=255; /* min/max keycode */
    tx_put(c,fixed,32);
    tx_put(c,vendor,vlen); tx_pad(c,vlen);
    /* format */
    UINT8 fmt[8]; memset(fmt,0,8); fmt[0]=32; fmt[1]=8; /* depth, bpp */ tx_put(c,fmt,8);
    /* screen */
    UINT8 scr[40]; memset(scr,0,40);
    wr32(scr+0,c->le,0x00000200u); /* root window id */
    wr32(scr+4,c->le,0x00000020u); /* default colormap */
    wr32(scr+8,c->le,0xFFFFFFFFu); /* white */
    wr32(scr+12,c->le,0xFF000000u); /* black */
    wr32(scr+16,c->le,0); /* input mask */
    wr16(scr+20,c->le,(UINT16)gfx_width()); wr16(scr+22,c->le,(UINT16)gfx_height());
    wr16(scr+24,c->le,(UINT16)(gfx_width()/4)); wr16(scr+26,c->le,(UINT16)(gfx_height()/4));
    wr16(scr+28,c->le,1); /* min/max installed maps */
    wr32(scr+32,c->le,0x00000021u); /* root visual */
    scr[36]=0; /* backing stores */
    scr[37]=0; scr[38]=1; /* save unders, root depth */
    scr[39]=1; /* num depths */
    tx_put(c,scr,40);
    /* depth 32 */
    UINT8 dep[8]; memset(dep,0,8); dep[0]=32; wr16(dep+2,c->le,1); tx_put(c,dep,8);
    UINT8 vis[24]; memset(vis,0,24);
    wr32(vis+0,c->le,0x00000021u); vis[4]=4; /* TrueColor */ vis[5]=8; /* bits/rgb */
    wr16(vis+6,c->le,256);
    wr32(vis+8,c->le,0x00FF0000u); wr32(vis+12,c->le,0x0000FF00u); wr32(vis+16,c->le,0x000000FFu);
    tx_put(c,vis,24);

    c->setup_done=1;
    /* consume setup bytes */
    int remain=c->rx_len - need;
    if(remain>0) memmove(c->rx,c->rx+need,remain);
    c->rx_len = remain<0?0:remain;
    xlog("x11: setup complete\n");
}

static void send_error(XClient *c, UINT8 code, UINT16 minor, UINT16 seq, UINT32 bad){
    UINT8 e[32]; memset(e,0,32); e[0]=0; e[1]=code; wr16(e+2,c->le,seq); wr32(e+4,c->le,bad); wr16(e+8,c->le,minor); e[10]=0; tx_put(c,e,32);
}
static void send_expose(XClient *c, XWin *xw){
    UINT8 ev[32]; memset(ev,0,32); ev[0]=12; wr16(ev+2,c->le,c->seq); wr32(ev+4,c->le,xw->id);
    wr16(ev+8,c->le,0); wr16(ev+10,c->le,0); wr16(ev+12,c->le,(UINT16)xw->w); wr16(ev+14,c->le,(UINT16)xw->h); wr16(ev+16,c->le,0);
    tx_put(c,ev,32);
}

static XWin *x11_first_mapped(XClient **out_c){
    for(int ci=0;ci<X11_MAX_CLIENTS;ci++){
        XClient *c=&g_clients[ci];
        if(!c->used || !c->setup_done) continue;
        for(int i=0;i<X11_MAX_WINS;i++){
            if(c->wins[i].used && c->wins[i].mapped){ if(out_c) *out_c=c; return &c->wins[i]; }
        }
    }
    return 0;
}

static void x11_send_key(XClient *c, XWin *xw, int press, UINT16 keycode){
    UINT8 ev[32]; memset(ev,0,32);
    ev[0]=press?2:3; ev[1]=(UINT8)keycode;
    wr16(ev+2,c->le,c->seq); wr32(ev+4,c->le,0);
    wr32(ev+8,c->le,0x00000200u); wr32(ev+12,c->le,xw->id); wr32(ev+16,c->le,0);
    wr16(ev+20,c->le,0); wr16(ev+22,c->le,0); wr16(ev+24,c->le,0); wr16(ev+26,c->le,0);
    wr16(ev+28,c->le,0); ev[30]=1;
    tx_put(c,ev,32);
}

static void x11_send_btn(XClient *c, XWin *xw, int press, UINT8 btn, INT16 x, INT16 y){
    UINT8 ev[32]; memset(ev,0,32);
    ev[0]=press?4:5; ev[1]=btn;
    wr16(ev+2,c->le,c->seq); wr32(ev+4,c->le,0);
    wr32(ev+8,c->le,0x00000200u); wr32(ev+12,c->le,xw->id); wr32(ev+16,c->le,0);
    wr16(ev+20,c->le,(UINT16)x); wr16(ev+22,c->le,(UINT16)y); wr16(ev+24,c->le,(UINT16)x); wr16(ev+26,c->le,(UINT16)y);
    wr16(ev+28,c->le,0); ev[30]=1;
    tx_put(c,ev,32);
}

static void x11_send_motion(XClient *c, XWin *xw, INT16 x, INT16 y){
    UINT8 ev[32]; memset(ev,0,32);
    ev[0]=6; ev[1]=0;
    wr16(ev+2,c->le,c->seq); wr32(ev+4,c->le,0);
    wr32(ev+8,c->le,0x00000200u); wr32(ev+12,c->le,xw->id); wr32(ev+16,c->le,0);
    wr16(ev+20,c->le,(UINT16)x); wr16(ev+22,c->le,(UINT16)y); wr16(ev+24,c->le,(UINT16)x); wr16(ev+26,c->le,(UINT16)y);
    wr16(ev+28,c->le,0); ev[30]=1;
    tx_put(c,ev,32);
}

void x11_set_blocking(int on){ g_blocking = on ? 1 : 0; }

void x11_pump(void){
    static int inited = 0;
    static MouseState prev;
    static MouseState ms;
    if(!g_active) return;
    if(!inited){ memset(&prev,0,sizeof(prev)); memset(&ms,0,sizeof(ms)); mouse_poll(&prev); inited=1; }
    /* Only poll hardware when LEmu/X11 client is blocking the desktop loop.
     * In normal desktop mode, WM dispatches input through app callbacks. */
    if(!g_blocking){ thread_yield(); return; }

    XClient *c=0; XWin *xw=x11_first_mapped(&c);
    /* Keyboard */
    EFI_INPUT_KEY k;
    for(int ki=0; ki<32 && kbd_read_key(&k); ki++){
        if(!xw) continue;
        UINT16 kc = 38;
        if(k.UnicodeChar >= 'a' && k.UnicodeChar <= 'z') kc = (UINT16)(38 + (k.UnicodeChar-'a'));
        else if(k.UnicodeChar >= 'A' && k.UnicodeChar <= 'Z') kc = (UINT16)(38 + (k.UnicodeChar-'A'));
        else if(k.UnicodeChar >= '0' && k.UnicodeChar <= '9') kc = (UINT16)(k.UnicodeChar=='0'?19:10+(k.UnicodeChar-'1'));
        else if(k.UnicodeChar == 13) kc = 36;
        else if(k.UnicodeChar == 27) kc = 9;
        else if(k.UnicodeChar == ' ') kc = 65;
        else if(k.ScanCode == 0x01) kc = 111;
        else if(k.ScanCode == 0x02) kc = 116;
        else if(k.ScanCode == 0x03) kc = 114;
        else if(k.ScanCode == 0x04) kc = 113;
        x11_send_key(c,xw,1,kc);
        x11_send_key(c,xw,0,kc);
    }

    /* Mouse: poll once, let desktop/WM dispatch handle X11 callbacks to avoid
     * double events. desktop_pump_blocking_nopoll will redraw cursor/WM. */
    mouse_poll(&ms);
    prev=ms;
    if(desktop_has_mouse()){
        MouseState *dm = desktop_mouse_state();
        if(dm) *dm = ms;
    }
    desktop_pump_blocking_nopoll();
}
static void ensure_sw(XClient *c, XWin *xw){
    if(xw->sw) return;
    if(!xw->px) { xw->px=(UINT32*)kmalloc((UINTN)xw->w*xw->h*4); if(xw->px) for(int i=0;i<xw->w*xw->h;i++) xw->px[i]=xw->bg_pixel; }
    Window *sw=wm_create(&app_x11win); if(!sw) return;
    sw->state=xw;
    sw->w=xw->w+16; sw->h=xw->h+48;
    /* place nicely if coordinates are default-ish */
    if(xw->x <= 0 && xw->y <= 0) { sw->x = 120 + (int)(xw->id & 0x7F); sw->y = 80 + (int)((xw->id>>4) & 0x7F); }
    else { sw->x = xw->x; sw->y = xw->y; }
    /* sw->title not in wm Window; skip */
    xw->sw=sw;
    wm_bring_to_front(sw);
    x11_blit_win(xw);
    (void)c;
}

static void handle_request(XClient *c, UINT8 *r, int len){
    UINT8 op=r[0]; UINT16 req_len=rd16(r+2,c->le)*4; if(req_len<4) req_len=len;
    c->seq++;
    switch(op){
    case 1: /* CreateWindow */ {
        if(len<32) break;
        UINT32 wid=rd32(r+4,c->le); /* parent=r+8 */ INT16 x=(INT16)rd16(r+12,c->le), y=(INT16)rd16(r+14,c->le);
        UINT16 w=rd16(r+16,c->le), h=rd16(r+18,c->le); UINT16 cls=rd16(r+22,c->le);
        UINT32 mask=rd32(r+28,c->le);
        XWin *xw=0; for(int i=0;i<X11_MAX_WINS;i++) if(!c->wins[i].used){xw=&c->wins[i]; break;}
        if(!xw){ send_error(c,11,0,c->seq,wid); break; }
        memset(xw,0,sizeof(*xw)); xw->used=1; xw->id=wid; xw->x=x; xw->y=y; xw->w=w?w:1; xw->h=h?h:1; xw->bg_pixel=0xFF202020u;
        int off=32; for(int b=0;b<32;b++) if(mask&(1u<<b)){ if(off+4<=len){ UINT32 v=rd32(r+off,c->le); if(b==1) xw->bg_pixel=0xFF000000u|v; if(b==11) xw->event_mask=v; } off+=4; }
        (void)cls; break;
    }
    case 2: /* ChangeWindowAttributes */ {
        if(len<12) break; UINT32 wid=rd32(r+4,c->le); UINT32 mask=rd32(r+8,c->le); XWin *xw=find_win(c,wid); if(!xw) break;
        int off=12; for(int b=0;b<32;b++) if(mask&(1u<<b)){ if(off+4<=len){ UINT32 v=rd32(r+off,c->le); if(b==1) xw->bg_pixel=0xFF000000u|v; if(b==11) xw->event_mask=v; } off+=4; }
        break;
    }
    case 3: /* GetWindowAttributes */ {
        if(len<8) break; UINT32 wid=rd32(r+4,c->le); XWin *xw=find_win(c,wid);
        UINT8 rep[44]; memset(rep,0,sizeof(rep)); rep[0]=1; wr16(rep+2,c->le,c->seq); wr32(rep+4,c->le,3);
        rep[8]=0; /* backing store */ wr16(rep+10,c->le,1); /* visual */ wr16(rep+12,c->le,2); /* class InputOutput */
        rep[14]=0; rep[15]=32; wr32(rep+20,c->le,0x00000200u); wr32(rep+24,c->le,0);
        wr32(rep+28,c->le,xw?xw->bg_pixel:0xFF000000u); wr32(rep+32,c->le,0);
        if(xw){ wr32(rep+40,c->le,xw->event_mask); }
        send_reply(c,rep,44); break;
    }
    case 8: /* MapWindow */ {
        if(len<8) break; UINT32 wid=rd32(r+4,c->le); XWin *xw=find_win(c,wid); if(!xw) break;
        xw->mapped=1; ensure_sw(c,xw); send_expose(c,xw); send_map_notify(c,xw); x11_blit_win(xw); break;
    }
    case 10: /* UnmapWindow */ { if(len>=8){ XWin *xw=find_win(c,rd32(r+4,c->le)); if(xw){ xw->mapped=0; } } break; }
    case 12: /* ConfigureWindow */ {
        if(len<12) break; UINT32 wid=rd32(r+4,c->le); UINT16 mask=rd16(r+8,c->le); XWin *xw=find_win(c,wid); if(!xw) break;
        int off=12; for(int b=0;b<16;b++) if(mask&(1u<<b)){ if(off+4<=len){ UINT32 v=rd32(r+off,c->le);
            if(b==0)xw->x=(INT16)v; if(b==1)xw->y=(INT16)v;
            if(b==2){xw->w=v?v:1; if(xw->px){kfree(xw->px);xw->px=0;}}
            if(b==3){xw->h=v?v:1; if(xw->px){kfree(xw->px);xw->px=0;}}
        } off+=4; }
        if(xw->sw){ xw->sw->w=xw->w+16; xw->sw->h=xw->h+48; }
        send_configure_notify(c,xw);
        break;
    }
    case 14: /* GetGeometry */ {
        if(len<8) break; UINT32 d=rd32(r+4,c->le); XWin *xw=find_win(c,d);
        UINT8 rep[32]; memset(rep,0,32); rep[0]=1; rep[1]=32; wr16(rep+2,c->le,c->seq); wr32(rep+4,c->le,0);
        wr32(rep+8,c->le,0x00000200u);
        if(xw){ wr16(rep+12,c->le,(UINT16)xw->x); wr16(rep+14,c->le,(UINT16)xw->y); wr16(rep+16,c->le,(UINT16)xw->w); wr16(rep+18,c->le,(UINT16)xw->h); }
        wr16(rep+20,c->le,0); rep[21]=32;
        send_reply(c,rep,32); break;
    }
    case 15: /* QueryTree */ {
        if(len<8) break; UINT32 wid=rd32(r+4,c->le);
        UINT8 rep[32]; memset(rep,0,32); rep[0]=1; wr16(rep+2,c->le,c->seq);
        wr32(rep+8,c->le,0x00000200u); wr32(rep+12,c->le,wid==0x00000200u?0:0x00000200u); wr16(rep+16,c->le,0);
        send_reply(c,rep,32); break;
    }
    case 16: /* InternAtom */ {
        if(len<8) break; int only=(r[1]!=0); UINT16 nlen=rd16(r+4,c->le); char name[64]; int nl=nlen<63?nlen:63;
        for(int i=0;i<nl && 8+i<len;i++) name[i]=r[8+i]; name[nl]=0;
        UINT32 aid = atom_intern(c,name,only);
        UINT8 rep[32]; memset(rep,0,32); rep[0]=1; wr16(rep+2,c->le,c->seq); wr32(rep+8,c->le,aid);
        send_reply(c,rep,32); break;
    }
    case 17: /* GetAtomName */ {
        if(len<8) break; UINT32 aid=rd32(r+4,c->le); const char *nm=atom_name(c,aid);
        int nl=0; if(nm) while(nm[nl]) nl++;
        int pad=(4-(nl%4))%4; int rlen=32+nl+pad;
        UINT8 *rep=(UINT8*)kmalloc(rlen); if(!rep){ send_error(c,5,0,c->seq,aid); break; }
        memset(rep,0,rlen); rep[0]=1; wr16(rep+2,c->le,c->seq); wr32(rep+4,c->le,(UINT32)((nl+pad)/4)); wr16(rep+8,c->le,(UINT16)nl);
        for(int i=0;i<nl;i++) rep[32+i]=nm[i];
        send_reply(c,rep,rlen); kfree(rep); break;
    }
    case 18: /* ChangeProperty */ {
        if(len<24) break; UINT32 wid=rd32(r+4,c->le); UINT32 prop=rd32(r+8,c->le); UINT32 type=rd32(r+12,c->le);
        UINT8 fmt=r[16]; UINT32 nitems=rd32(r+20,c->le);
        prop_set(c,wid,prop,type,fmt,r+24,nitems);
        /* if WM_NAME, update title */
        const char *pn=atom_name(c,prop);
        if(pn && fmt==8){ /* WM_NAME or _NET_WM_NAME */
            int same=1; const char *wn="WM_NAME"; for(int i=0;wn[i]||pn[i];i++) if(wn[i]!=pn[i]){same=0;break;}
            int same2=1; const char *wn2="_NET_WM_NAME"; for(int i=0;wn2[i]||pn[i];i++) if(wn2[i]!=pn[i]){same2=0;break;}
            if(same||same2){ XWin *xw=find_win(c,wid); if(xw){ int n=(int)nitems; if(n>63)n=63; for(int i=0;i<n && 24+i<len;i++) xw->title[i]=(char)r[24+i]; xw->title[n<63?n:63]=0; if(xw->sw){ wm_draw_all(); gfx_present(); } } }
        }
        break;
    }
    case 20: /* GetProperty */ {
        if(len<24) break; UINT32 wid=rd32(r+4,c->le); UINT32 prop=rd32(r+8,c->le);
        XProp *p=prop_find(c,wid,prop);
        if(!p){ UINT8 rep[32]; memset(rep,0,32); rep[0]=1; wr16(rep+2,c->le,c->seq); send_reply(c,rep,32); break; }
        UINT32 bpi=(p->format==32)?4:(p->format==16)?2:1;
        UINT32 bytes=p->nitems*bpi; if(bytes>256) bytes=256;
        int pad=(4-(bytes%4))%4; int rlen=32+(int)bytes+pad;
        UINT8 *rep=(UINT8*)kmalloc(rlen); if(!rep){ UINT8 r0[32]; memset(r0,0,32); r0[0]=1; wr16(r0+2,c->le,c->seq); send_reply(c,r0,32); break; }
        memset(rep,0,rlen); rep[0]=1; rep[1]=p->format; wr16(rep+2,c->le,c->seq); wr32(rep+4,c->le,(UINT32)((bytes+pad)/4));
        wr32(rep+8,c->le,p->type); wr32(rep+12,c->le,0); wr32(rep+16,c->le,p->nitems);
        memcpy(rep+32,p->data,bytes);
        send_reply(c,rep,rlen); kfree(rep); break;
    }
    case 23: /* GetSelectionOwner */ {
        if(len<8) break; UINT8 rep[32]; memset(rep,0,32); rep[0]=1; wr16(rep+2,c->le,c->seq); wr32(rep+8,c->le,0); send_reply(c,rep,32); break;
    }
    case 38: /* QueryPointer */ {
        UINT8 rep[32]; memset(rep,0,32); rep[0]=1; rep[1]=1; wr16(rep+2,c->le,c->seq); wr32(rep+8,c->le,0x00000200u); wr32(rep+12,c->le,0x00000200u);
        send_reply(c,rep,32); break;
    }
    case 43: /* GetInputFocus */ { UINT8 rep[32]; memset(rep,0,32); rep[0]=1; rep[1]=0; wr16(rep+2,c->le,c->seq); wr32(rep+8,c->le,0x00000200u); send_reply(c,rep,32); break; }
    case 45: /* OpenFont - stub accept */ { break; }
    case 46: /* CloseFont */ { break; }
    case 47: /* QueryFont */ {
        /* Minimal fixed-metrics font reply. Many apps need this. */
        UINT8 rep[60+32]; memset(rep,0,sizeof(rep)); rep[0]=1; wr16(rep+2,c->le,c->seq); wr32(rep+4,c->le,(sizeof(rep)-32)/4);
        /* min/max bounds: left, right, width, ascent, descent, attr (12 bytes) */
        wr16(rep+8,c->le,0); wr16(rep+10,c->le,8); wr16(rep+12,c->le,9); wr16(rep+14,c->le,8); wr16(rep+16,c->le,2); wr16(rep+18,c->le,0);
        /* 4 bytes pad */
        wr16(rep+24,c->le,0); wr16(rep+26,c->le,8); wr16(rep+28,c->le,9); wr16(rep+30,c->le,8); wr16(rep+32,c->le,2); wr16(rep+34,c->le,0);
        wr16(rep+40,c->le,32); wr16(rep+42,c->le,126); wr16(rep+44,c->le,32); wr16(rep+46,c->le,126);
        rep[48]=0; /* default char */ rep[49]=0; wr16(rep+50,c->le,0); rep[52]=0; rep[53]=0; rep[54]=8; rep[55]=2;
        send_reply(c,rep,sizeof(rep)); break;
    }
    case 49: /* ListFonts */ {
        UINT8 rep[32]; memset(rep,0,32); rep[0]=1; wr16(rep+2,c->le,c->seq); wr16(rep+8,c->le,0); send_reply(c,rep,32); break;
    }
    case 52: /* GetFontPath */ {
        UINT8 rep[32]; memset(rep,0,32); rep[0]=1; wr16(rep+2,c->le,c->seq); wr16(rep+8,c->le,0); send_reply(c,rep,32); break;
    }
    case 53: /* CreatePixmap */ {
        if(len<16) break; UINT32 pid=rd32(r+4,c->le); UINT16 w=rd16(r+12,c->le), h=rd16(r+14,c->le);
        XPix *p=0; for(int i=0;i<X11_MAX_PIXMAPS;i++) if(!c->pix[i].used){p=&c->pix[i]; break;}
        if(!p) break; memset(p,0,sizeof(*p)); p->used=1; p->id=pid; p->w=w?w:1; p->h=h?h:1;
        p->px=(UINT32*)kmalloc((UINTN)p->w*p->h*4); if(p->px) for(int i=0;i<p->w*p->h;i++) p->px[i]=0xFF000000u;
        break;
    }
    case 54: /* FreePixmap */ { if(len>=8){ XPix *p=find_pix(c,rd32(r+4,c->le)); if(p){ if(p->px) kfree(p->px); memset(p,0,sizeof(*p)); } } break; }
    case 55: /* CreateGC */ {
        if(len<12) break; UINT32 cid=rd32(r+4,c->le); UINT32 mask=rd32(r+12,c->le);
        XGC *g=0; for(int i=0;i<X11_MAX_GCS;i++) if(!c->gcs[i].used){g=&c->gcs[i]; break;}
        if(!g){ send_error(c,11,0,c->seq,cid); break; }
        memset(g,0,sizeof(*g)); g->used=1; g->id=cid; g->fg=0xFFFFFFFFu; g->bg=0xFF000000u; g->lw=1;
        int off=16; for(int b=0;b<32;b++) if(mask&(1u<<b)){ if(off+4<=len){ UINT32 v=rd32(r+off,c->le); if(b==2) g->fg=0xFF000000u|v; if(b==3) g->bg=0xFF000000u|v; if(b==16) g->lw=(UINT16)v; } off+=4; }
        break;
    }
    case 56: /* ChangeGC */ {
        if(len<12) break; XGC *g=find_gc(c,rd32(r+4,c->le)); UINT32 mask=rd32(r+8,c->le); if(!g) break;
        int off=12; for(int b=0;b<32;b++) if(mask&(1u<<b)){ if(off+4<=len){ UINT32 v=rd32(r+off,c->le); if(b==2) g->fg=0xFF000000u|v; if(b==3) g->bg=0xFF000000u|v; if(b==16) g->lw=(UINT16)v; } off+=4; }
        break;
    }
    case 59: /* SetClipRectangles - accept */ { break; }
    case 60: /* FreeGC */ { if(len>=8){ XGC *g=find_gc(c,rd32(r+4,c->le)); if(g) g->used=0; } break; }
    case 61: /* ClearArea */ {
        if(len<16) break; UINT32 wid=rd32(r+4,c->le); INT16 x=(INT16)rd16(r+8,c->le), y=(INT16)rd16(r+10,c->le); UINT16 w=rd16(r+12,c->le), h=rd16(r+14,c->le);
        int exposures=r[1]; XWin *xw=find_win(c,wid); if(!xw) break;
        if(!w) w=xw->w - (x<0?0:x); if(!h) h=xw->h - (y<0?0:y);
        x11_fill_rect(xw,x,y,w,h,xw->bg_pixel);
        if(exposures) send_expose(c,xw);
        x11_blit_win(xw); break;
    }
    case 62: /* CopyArea */ {
        if(len<28) break; UINT32 src=rd32(r+4,c->le), dst=rd32(r+8,c->le); /* gc */ INT16 sx=(INT16)rd16(r+12,c->le), sy=(INT16)rd16(r+14,c->le);
        INT16 dx=(INT16)rd16(r+16,c->le), dy=(INT16)rd16(r+18,c->le); UINT16 w=rd16(r+20,c->le), h=rd16(r+22,c->le);
        XWin *sw=find_win(c,src), *dw=find_win(c,dst); if(!sw||!dw) break;
        ensure_win_px(sw); ensure_win_px(dw); if(!sw->px||!dw->px) break;
        UINT32 *tmp=(UINT32*)kmalloc((UINTN)w*h*4); if(!tmp) break;
        for(int yy=0;yy<h;yy++) for(int xx=0;xx<w;xx++){ int px=sx+xx,py=sy+yy; tmp[yy*w+xx]=(px>=0&&py>=0&&px<sw->w&&py<sw->h)?sw->px[py*sw->w+px]:sw->bg_pixel; }
        for(int yy=0;yy<h;yy++) for(int xx=0;xx<w;xx++){ int px=dx+xx,py=dy+yy; if(px>=0&&py>=0&&px<dw->w&&py<dw->h) dw->px[py*dw->w+px]=tmp[yy*w+xx]; }
        kfree(tmp); x11_blit_win(dw); break;
    }
    case 65: /* PolyLine - simple */ {
        if(len<12) break; UINT32 did=rd32(r+4,c->le); UINT32 gcid=rd32(r+8,c->le); XWin *xw=find_win(c,did); XGC *g=find_gc(c,gcid); if(!xw||!g) break;
        ensure_win_px(xw); if(!xw->px) break; int n=(len-12)/4; if(n<2) break;
        INT16 px=(INT16)rd16(r+12,c->le), py=(INT16)rd16(r+14,c->le);
        for(int i=1;i<n;i++){ INT16 nx=(INT16)rd16(r+12+i*4,c->le), ny=(INT16)rd16(r+14+i*4,c->le);
            /* bresenham */
            int x0=px,y0=py,x1=nx,y1=ny,dx=x1-x0; if(dx<0)dx=-dx; int sx=x0<x1?1:-1,dy=y1-y0; if(dy<0)dy=-dy; dy=-dy; int sy=y0<y1?1:-1,err=dx+dy;
            for(;;){ x11_put_px(xw,x0,y0,g->fg); if(x0==x1&&y0==y1) break; int e2=2*err; if(e2>=dy){err+=dy;x0+=sx;} if(e2<=dx){err+=dx;y0+=sy;} }
            px=nx; py=ny;
        }
        x11_blit_win(xw); break;
    }
    case 66: /* PolySegment */ {
        if(len<12) break; UINT32 did=rd32(r+4,c->le); UINT32 gcid=rd32(r+8,c->le); XWin *xw=find_win(c,did); XGC *g=find_gc(c,gcid); if(!xw||!g) break;
        ensure_win_px(xw); if(!xw->px) break; int n=(len-12)/8;
        for(int i=0;i<n;i++){ int off=12+i*8; int x0=(INT16)rd16(r+off,c->le), y0=(INT16)rd16(r+off+2,c->le), x1=(INT16)rd16(r+off+4,c->le), y1=(INT16)rd16(r+off+6,c->le);
            int dx=x1-x0; if(dx<0)dx=-dx; int sx=x0<x1?1:-1,dy=y1-y0; if(dy<0)dy=-dy; dy=-dy; int sy=y0<y1?1:-1,err=dx+dy;
            for(;;){ x11_put_px(xw,x0,y0,g->fg); if(x0==x1&&y0==y1) break; int e2=2*err; if(e2>=dy){err+=dy;x0+=sx;} if(e2<=dx){err+=dx;y0+=sy;} }
        }
        x11_blit_win(xw); break;
    }
    case 70: /* PolyFillRectangle */ {
        if(len<12) break; UINT32 did=rd32(r+4,c->le); UINT32 gcid=rd32(r+8,c->le); XWin *xw=find_win(c,did); XGC *g=find_gc(c,gcid); if(!xw||!g) break;
        ensure_win_px(xw); if(!xw->px) break;
        int n=(len-12)/8; for(int i=0;i<n;i++){ int off=12+i*8; INT16 rx=(INT16)rd16(r+off,c->le), ry=(INT16)rd16(r+off+2,c->le); UINT16 rw=rd16(r+off+4,c->le), rh=rd16(r+off+6,c->le);
            x11_fill_rect(xw,rx,ry,rw,rh,g->fg);
        }
        x11_blit_win(xw); break;
    }
    case 72: /* PutImage */ {
        if(len<24) break; UINT32 did=rd32(r+4,c->le); UINT32 gcid=rd32(r+8,c->le); UINT16 w=rd16(r+12,c->le), h=rd16(r+14,c->le);
        INT16 dx=(INT16)rd16(r+16,c->le), dy=(INT16)rd16(r+18,c->le);
        XWin *xw=find_win(c,did); (void)gcid; if(!xw) break;
        ensure_win_px(xw); if(!xw->px) break;
        int src=24; for(int yy=0;yy<h;yy++) for(int xx=0;xx<w;xx++){ if(src+4>len) break; UINT32 pxv=rd32(r+src,c->le); src+=4; int px=dx+xx, py=dy+yy; if(px>=0&&px<xw->w&&py>=0&&py<xw->h) xw->px[py*xw->w+px]=0xFF000000u|pxv; }
        x11_blit_win(xw); break;
    }
    case 76: /* ImageText8 */ {
        if(len<16) break; UINT32 did=rd32(r+4,c->le); UINT32 gcid=rd32(r+8,c->le); XWin *xw=find_win(c,did); XGC *g=find_gc(c,gcid); if(!xw||!g) break;
        int n=r[1]; INT16 x=(INT16)rd16(r+12,c->le), y=(INT16)rd16(r+14,c->le);
        if(16+n > len) n=len-16; if(n<0) n=0;
        x11_draw_text_buf(xw,x,y,r+16,n,g->fg,g->bg,1);
        x11_blit_win(xw); break;
    }
    case 84: /* AllocColor */ {
        if(len<16) break; UINT16 red=rd16(r+8,c->le), green=rd16(r+10,c->le), blue=rd16(r+12,c->le);
        UINT8 rep[32]; memset(rep,0,32); rep[0]=1; wr16(rep+2,c->le,c->seq);
        wr16(rep+8,c->le,red); wr16(rep+10,c->le,green); wr16(rep+12,c->le,blue);
        UINT32 px=((UINT32)(red>>8)<<16)|((UINT32)(green>>8)<<8)|((UINT32)(blue>>8)); wr32(rep+16,c->le,px);
        send_reply(c,rep,32); break;
    }
    case 85: /* AllocNamedColor */ {
        if(len<12) break; UINT16 nlen=rd16(r+8,c->le);
        UINT8 rep[32]; memset(rep,0,32); rep[0]=1; wr16(rep+2,c->le,c->seq);
        /* default white */
        wr32(rep+8,c->le,0x00FFFFFFu); wr16(rep+12,c->le,0xFFFF); wr16(rep+14,c->le,0xFFFF); wr16(rep+16,c->le,0xFFFF);
        wr16(rep+18,c->le,0xFFFF); wr16(rep+20,c->le,0xFFFF); wr16(rep+22,c->le,0xFFFF);
        (void)nlen; send_reply(c,rep,32); break;
    }
    case 91: /* QueryColors */ {
        /* reply with same number of colors, all white */
        int ncolors=(len-8)/4; if(ncolors<0) ncolors=0;
        int rlen=32 + ncolors*8;
        UINT8 *rep=(UINT8*)kmalloc(rlen); if(!rep){ send_error(c,11,0,c->seq,0); break; }
        memset(rep,0,rlen); rep[0]=1; wr16(rep+2,c->le,c->seq); wr32(rep+4,c->le,(UINT32)(ncolors*2)); wr16(rep+8,c->le,(UINT16)ncolors);
        for(int i=0;i<ncolors;i++){ wr16(rep+32+i*8+2,c->le,0xFFFF); wr16(rep+32+i*8+4,c->le,0xFFFF); wr16(rep+32+i*8+6,c->le,0xFFFF); }
        send_reply(c,rep,rlen); kfree(rep); break;
    }
    case 36: /* GrabServer */ case 37: /* UngrabServer */ break;
    case 42: /* SetInputFocus */ break;
    case 44: { /* QueryKeymap */ UINT8 rep[40]; memset(rep,0,sizeof(rep)); rep[0]=1; wr16(rep+2,c->le,c->seq); wr32(rep+4,c->le,2); send_reply(c,rep,32+8); break; }
    case 73: { /* GetImage - stub black image */ UINT8 rep[32]; memset(rep,0,32); rep[0]=1; rep[1]=2; wr16(rep+2,c->le,c->seq); wr32(rep+4,c->le,0); wr32(rep+8,c->le,0); send_reply(c,rep,32); break; }
    case 97: /* QueryBestSize */ { UINT8 rep[32]; memset(rep,0,32); rep[0]=1; wr16(rep+2,c->le,c->seq); if(len>=12){ wr16(rep+8,c->le,rd16(r+8,c->le)); wr16(rep+10,c->le,rd16(r+10,c->le)); } send_reply(c,rep,32); break; }
    case 98: { /* QueryExtension */ /* return not present */
        if(len<8) break; UINT16 nlen=rd16(r+4,c->le);
        UINT8 rep[32]; memset(rep,0,32); rep[0]=1; wr16(rep+2,c->le,c->seq); rep[8]=0; rep[9]=0; rep[10]=0;
        send_reply(c,rep,32); (void)nlen; break;
    }
    case 99: { /* ListExtensions */ UINT8 rep[32]; memset(rep,0,32); rep[0]=1; wr16(rep+2,c->le,c->seq); send_reply(c,rep,32); break; }
    case 101: { /* GetKeyboardMapping */ UINT8 rep[32]; memset(rep,0,32); rep[0]=1; rep[1]=1; wr16(rep+2,c->le,c->seq); send_reply(c,rep,32); break; }
    case 104: /* Bell */ break;
    case 107: /* SetScreenSaver */ case 108: { /* GetScreenSaver */ UINT8 rep[32]; memset(rep,0,32); rep[0]=1; wr16(rep+2,c->le,c->seq); send_reply(c,rep,32); break; }
    case 115: /* ForceScreenSaver */ break;
    case 119: { /* GetModifierMapping */ UINT8 rep[32]; memset(rep,0,32); rep[0]=1; rep[1]=1; wr16(rep+2,c->le,c->seq); wr32(rep+4,c->le,2); send_reply(c,rep,32+8); break; }
    case 127: /* NoOperation */ break;
    default:
        /* ignore unknown requests */
        break;
    }
}

int x11_client_feed(int client, const void *buf, int len){
    if(client<0||client>=X11_MAX_CLIENTS) return -1;
    XClient *c=&g_clients[client];
    if(!c->used) x11_client_connect();
    const UINT8 *p=(const UINT8*)buf;
    for(int i=0;i<len && c->rx_len<X11_RX;i++) c->rx[c->rx_len++]=p[i];
    if(!c->setup_done){
        if(c->rx_len>=12) handle_setup(c);
        return len;
    }

    while(c->rx_len >= 4){
        UINT16 rlen = rd16(c->rx+2,c->le) * 4;
        if(rlen < 4) rlen = 4;
        if(c->rx_len < (int)rlen) break;
        handle_request(c, c->rx, (int)rlen);
        int remain = c->rx_len - (int)rlen;
        if(remain>0) memmove(c->rx, c->rx+rlen, remain);
        c->rx_len = remain;
    }
    return len;
}

void x11_reset(void){
    for(int ci=0;ci<X11_MAX_CLIENTS;ci++){
        XClient *c=&g_clients[ci];
        if(!c->used) continue;
        for(int i=0;i<X11_MAX_WINS;i++){
            XWin *xw=&c->wins[i];
            if(xw->sw){ wm_close(xw->sw); xw->sw=0; }
            if(xw->px){ kfree(xw->px); xw->px=0; }
        }
        memset(c,0,sizeof(*c));
    }
}

void x11_init(void){
    memset(g_clients,0,sizeof(g_clients));
    g_active=1;
    xlog("x11: invisible server initialized (StrangeOS WE bridge)\n");
}
