 

#include "mysti.h"
#include "lib/i18n/i18n.h"
#include "mysti_html.h"
#include "mysti_js.h"
#include "mysti_css.h"
#include "../app.h"
#include "../../lib/gfx/gfx.h"
#include "../../fs/fat32.h"
#include "../../lib/fsbrowse/fsbrowse.h"
#include "../../lib/console/fbcon.h"
#include "../../lib/font/font.h"
#include "../../mem/heap.h"
#include "../../lib/theme/theme.h"
#include "../../lib/clip/clip.h"
#include "../../net/net.h"
#include "../../cpu/pit.h"
#include "../../sched/thread.h"
#include "../../lib/img/img.h"
#include "../../hw/kbd.h"             
#include "../../lib/libc/string.h"
#include "../../gui/wm.h"
#include "../../gui/icons.h"
#include "../../lib/sysconfig/sysconf.h"   /* the settings sidebar persists */
#include "../../lib/rtc/rtc.h"             /* the new-tab page's clock     */

extern Fat32 *g_root_fs;

 
#define MYST_RUN_MAX 2048
typedef struct { short row; short x0, x1; short el; short off; } MystRun;

 

#define MYSTI_TAB_MAX   8
#define MYSTI_HIST_MAX 24
#define MYSTI_URL_MAX  1024
#define MYSTI_TILE_MAX  6       /* shortcuts on the new-tab page */
#define MYSTI_SIDE_MAX 16       /* rows in the settings sidebar  */

 
typedef struct {
    char  path[ED_PATH_MAX];
    char  title[80];
    char *html;
    int   html_len;
    MhEl *els;
    int   n;
    int   top;                  
    char  back[MYSTI_HIST_MAX][ED_PATH_MAX];
    char  fwd [MYSTI_HIST_MAX][ED_PATH_MAX];
    int   nback, nfwd;
} MystiTab;

typedef struct {
    char  path[ED_PATH_MAX];
    int   has_path;
     
    char *html;
    int   html_len;
    MhEl *els;
    int   n;

    /* Rendering */
    int   top;              /* first visible line                       */
    int   view_rows;
    int   lines;            /* total wrapped lines                      */
    char *line;             /* one rendered line, reused                */
    int   line_cap;

    /* Title */
    char  title[80];

     
     
    MystiTab *tab;
    int       ntab;
    int       cur;

     
    int   url_edit;
     
    int   url_cur;            /* where the caret is                            */
    int   url_a, url_f;        
    char  url[MYSTI_URL_MAX];

     
    int   caret_on;

     
    char  pending[MYSTI_URL_MAX];
    int   loading;
    char *net_buf;            
    UINTN net_cap;

     
    int   hover_btn;
    int   hover_tab;      /* -1 = none */

     
    Rect  r_back, r_fwd, r_reload, r_home, r_url, r_newtab, r_src;
    Rect  r_gear, r_max;      /* settings, and maximise/restore        */
    Rect  r_tab[MYSTI_TAB_MAX];
    Rect  r_tabx[MYSTI_TAB_MAX];
    int   chrome_h;
     
    int   anchor_go;        /* 1 = a jump is pending                           */
    int   anchor_el;        /* element to land on                              */
    int   anchor_row;        

    int   dirty;
    int   status;           /* bottom status bar */
    char  msg[96];

     
    char  cookies[512];

     
    int   dragging;
    int   drag_last_y;
    int   drag_moved;
    int   menu;              
    int   menu_sel;
    int   menu_x, menu_y;

     
    /* ON THE HEAP. THIS IS THE ONE THAT WAS ALREADY WRONG.
     *
     * MystRun is 10 bytes and MYST_RUN_MAX is 2048, so this array is 20,480
     * bytes -- five times the whole of Window.state, which is kzalloc(4096).
     * It has been written past the end of its block on every frame since the
     * run table was added, and nothing crashed only because the 8 MB heap had
     * tens of kilobytes of slack after it. Then the tab strip added ~26 KB more
     * of inline struct on top and the machine wedged on the first frame, which
     * looked like the tab strip's fault and was actually this.
     *
     * The lesson is not "watch the total". It is that kzalloc(4096) is a
     * PROMISE about this struct, and nothing was checking it -- so a field that
     * is large rather than enormous went unnoticed for many commits. The
     * _Static_assert below makes the promise checked. */
    MystRun *run;
    int      nrun;

     
    MystiJSCtx *js_ctx;
    int     content_w;           

     
    int sel_a_el, sel_a_off, sel_f_el, sel_f_off;
    int sel_dragging;

     
    int link_i;                
    int link_a;                
    int scroll_drag;            /* dragging the scrollbar thumb */

     
    int         pick;          /* the picker is up                    */
    UINT32      pick_dir;      /* directory being listed              */
    char        pick_path[ED_PATH_MAX];
    Fat32Entry *pick_ents;
    int         pick_n;
    int         pick_sel;
    int         pick_top;
    int         pick_rows;     /* rows that fit; set by the draw      */

     
    int   dev;              /* panel open                                  */
    int   dev_tab;           
    int   dev_top;          /* first visible panel line                    */
    int   dev_h;             
    int   dev_y;
    int   dev_rows;
    int   mx, my;            
    Rect  r_devtab[3];
    int   inspect_el;       /* element clicked for Inspect        */

     
    Rect  r_ntp;             
    Rect  r_ntp_tile[MYSTI_TILE_MAX];
    int   ntp_n;

    int   side;             /* the settings sidebar is open               */
    int   side_x, side_y, side_w, side_h;
    Rect  r_side[MYSTI_SIDE_MAX];
    Rect  r_side_x;         
    int   nside;

    int   maximised;
    int   sav_x, sav_y, sav_w, sav_h;

     
    int   cfg_theme;        /* index into theme_at()                      */
    int   cfg_home;          
    int   cfg_search;       /* 0 google, 1 duckduckgo, 2 bing             */
    int   cfg_devtools;      

     
    int   focus_input;      /* -1 = no control has the caret                  */
    Rect  inp_rect[12];      
    int   n_inp_rect;

     
    int   ext_phase;        /* 0 idle, 1 css, 2 js */
    int   ext_css_n, ext_css_i;
    int   ext_js_n, ext_js_i;
    char *ext_css_body[MH_EXT_CSS_MAX];
    int   ext_css_len[MH_EXT_CSS_MAX];
} MystiState;

 
_Static_assert(sizeof(MystiState) <= 8192, "MystiState too big");

 
_Static_assert(sizeof(MystiState) <= 8192,
               "MystiState must fit in Window.state's kzalloc(8192)");
static void mysti_console(MystiState *m, const char *s);

#define MYSTI_CONSOLE_MAX 24
static char g_console[MYSTI_CONSOLE_MAX][120];
static int  g_console_n;

#define MYSTI_PICK_MAX 256

 
static void mysti_pick_draw(MystiState *m, int cx, int cy, int cw, int ch);

 
static void mysti_dev_draw(MystiState *m, int cx, int cy, int cw, int ch);
static int  mysti_dev_total(MystiState *m);

 
static UINT32 mh_fg(const MhEl *e, UINT32 dflt) {
    return e->fg ? e->fg : dflt;
}

 
 
static void mh_glyph_sc(Window *w, int x, int y, char c, UINT32 col,
                        int bold, int italic, int sc) {
    if ((unsigned char)c < 32 || (unsigned char)c > 126) return;
    if (sc < 1) sc = 1;
    if (sc == 1) { gfx_draw_char(c, x, y, col); }
    else {
        const UINT8 *g = font8x8_get(c);
        for (int r = 0; r < FONT_H * sc; r++)
            for (int q = 0; q < FONT_W * sc; q++)
                if (g[r / sc] & (1 << (q / sc)))
                    gfx_fill_rect(x + q, y + r, 1, 1, col);
    }
    if (italic) mh_glyph_sc(w, x + sc, y + sc, c, col, 0, 0, sc);
    if (bold)   mh_glyph_sc(w, x + sc, y,     c, col, 0, 0, sc);
}

static void mh_glyph(Window *w, int cx, int cy, int cw, int ch,
                     int x, int y, char c, UINT32 col, int bold, int italic) {
     
    if ((unsigned char)c < 32 || (unsigned char)c > 126) return;
    gfx_draw_char(c, x, y, col);
     
    if (italic) gfx_draw_char(c, x + 1, y + 1, col);
     
    if (bold) gfx_draw_char(c, x + 1, y, col);
}

 
typedef struct {
    int top, rows, cols, cell, left, right;
} MhGeom;

 
static void mysti_msg(MystiState *m, const char *s);
static void mysti_save_page(MystiState *m);

 

 
static void mysti_go(MystiState *m, const char *target, int push);
static void mysti_js_page_key(MystiState *m, int k);

 
static void mysti_origin(MystiState *m, char *out, int cap) {
    int o = 0;
    const char *u = m->url;
    for (int i = 0; u[i] && o < cap - 1; i++) {
        out[o++] = u[i];
        if (u[i] == '/' && i >= 1 && u[i - 1] == '/') {
            for (int k = i + 1; u[k] && u[k] != '/' && o < cap - 1; k++) out[o++] = u[k];
            break;
        }
    }
    if (o < cap) out[o] = 0; else if (cap > 0) out[cap - 1] = 0;
}

 
#define MYSTI_STORE_PATH "/LSTORE.TXT"
#define MYSTI_STORE_MAX  16384

static int mysti_store_read(char *buf, int cap) {
    if (!g_root_fs) return 0;
    UINT32 dc = FSB_ROOT;
    char leaf[FAT32_NAME_MAX], dircase[256];
    if (fsb_resolve(g_root_fs, MYSTI_STORE_PATH, &dc, leaf, sizeof(leaf),
                    dircase, sizeof(dircase)) != 0) return 0;
    Fat32Entry e;
    if (fsb_find(g_root_fs, dc, leaf, &e) != 0) return 0;
    if (e.size > (UINT32)cap) return 0;
    UINTN got = 0;
    if (fat32_read_file(g_root_fs, e.first_cluster, e.size, buf, (UINTN)cap, &got) != 0) return 0;
    return (int)got;
}

static int mysti_store_write(const char *data, int len) {
    if (!g_root_fs) return -1;
    UINT32 dc = FSB_ROOT;
    char leaf[FAT32_NAME_MAX], dircase[256];
    if (fsb_resolve(g_root_fs, MYSTI_STORE_PATH, &dc, leaf, sizeof(leaf),
                    dircase, sizeof(dircase)) != 0) return -1;
    return fat32_write_file(g_root_fs, dc, leaf, data, (UINT32)len);
}

 
static int mysti_store_find(const char *buf, int len, const char *org,
                            const char *key, int *vlen) {
    char want[256];
    int w = 0;
    for (int i = 0; org[i] && w < (int)sizeof(want) - 2; i++) want[w++] = org[i];
    want[w++] = '|';
    for (int i = 0; key[i] && w < (int)sizeof(want) - 2; i++) want[w++] = key[i];
    want[w++] = '=';
    want[w] = 0;
    int wl = w - 1;

    int i = 0;
    while (i < len) {
        int line_start = i;
        while (i < len && buf[i] != '\n') i++;
        int line_len = i - line_start;
        if (i < len) i++;
        if (line_len >= wl && memcmp(buf + line_start, want, (size_t)wl) == 0) {
            if (vlen) *vlen = line_len - wl;
            return line_start + wl;
        }
    }
    return -1;
}

static const char *mysti_storage_get(void *user, const char *key) {
    MystiState *m = (MystiState *)user;
    static char buf[MYSTI_STORE_MAX];
    static char val[512];
    if (!m || !key) return 0;
    int n = mysti_store_read(buf, (int)sizeof(buf));
    if (n <= 0) return 0;
    char org[128];
    mysti_origin(m, org, sizeof(org));
    int vlen = 0;
    int at = mysti_store_find(buf, n, org, key, &vlen);
    if (at < 0) return 0;
    if (vlen > (int)sizeof(val) - 1) vlen = (int)sizeof(val) - 1;
    memcpy(val, buf + at, (size_t)vlen);
    val[vlen] = 0;
    return val;
}

static void mysti_storage_set(void *user, const char *key, const char *val) {
    MystiState *m = (MystiState *)user;
    if (!m || !key || !val) return;
    static char buf[MYSTI_STORE_MAX];
    static char out[MYSTI_STORE_MAX];
    int n = mysti_store_read(buf, (int)sizeof(buf));
    char org[128];
    mysti_origin(m, org, sizeof(org));

     
    int o = 0;
    int vlen = 0;
    int at = (n > 0) ? mysti_store_find(buf, n, org, key, &vlen) : -1;
    if (at >= 0) {
        int line_start = at;
        while (line_start > 0 && buf[line_start - 1] != '\n') line_start--;
        int line_end = at + vlen;
        while (line_end < n && buf[line_end] != '\n') line_end++;
        if (line_end < n) line_end++;
        for (int i = 0; i < n; i++) {
            if (i >= line_start && i < line_end) continue;
            if (o < (int)sizeof(out) - 1) out[o++] = buf[i];
        }
    } else {
        for (int i = 0; i < n && o < (int)sizeof(out) - 1; i++) out[o++] = buf[i];
    }

    /* And append the new one. */
    int vl = (int)strlen(val);
    int kl = (int)strlen(key);
    int ol = (int)strlen(org);
    if (o + ol + kl + vl + 4 < (int)sizeof(out)) {
        for (int i = 0; i < ol; i++) out[o++] = org[i];
        out[o++] = '|';
        for (int i = 0; i < kl; i++) out[o++] = key[i];
        out[o++] = '=';
        for (int i = 0; i < vl; i++) out[o++] = val[i];
        out[o++] = '\n';
    }
    mysti_store_write(out, o);
}

static void mysti_storage_del(void *user, const char *key) {
    MystiState *m = (MystiState *)user;
    if (!m || !key) return;
    static char buf[MYSTI_STORE_MAX];
    static char out[MYSTI_STORE_MAX];
    int n = mysti_store_read(buf, (int)sizeof(buf));
    if (n <= 0) return;
    char org[128];
    mysti_origin(m, org, sizeof(org));
    int vlen = 0;
    int at = mysti_store_find(buf, n, org, key, &vlen);
    if (at < 0) return;
    int line_start = at;
    while (line_start > 0 && buf[line_start - 1] != '\n') line_start--;
    int line_end = at + vlen;
    while (line_end < n && buf[line_end] != '\n') line_end++;
    if (line_end < n) line_end++;
    int o = 0;
    for (int i = 0; i < n; i++) {
        if (i >= line_start && i < line_end) continue;
        if (o < (int)sizeof(out) - 1) out[o++] = buf[i];
    }
    mysti_store_write(out, o);
}

static void mysti_storage_clear(void *user) {
    MystiState *m = (MystiState *)user;
    if (!m) return;
    char org[128];
    mysti_origin(m, org, sizeof(org));
     
    static char buf[MYSTI_STORE_MAX];
    static char out[MYSTI_STORE_MAX];
    int n = mysti_store_read(buf, (int)sizeof(buf));
    int o = 0;
    int i = 0;
    while (i < n) {
        int ls = i;
        while (i < n && buf[i] != '\n') i++;
        int ll = i - ls;
        if (i < n) i++;
        int ol = (int)strlen(org);
        if (ll > ol && memcmp(buf + ls, org, (size_t)ol) == 0 && buf[ls + ol] == '|') continue;
        for (int k = 0; k < ll && o < (int)sizeof(out) - 1; k++) out[o++] = buf[ls + k];
        if (o < (int)sizeof(out) - 1) out[o++] = '\n';
    }
    mysti_store_write(out, o);
}

static int mysti_storage_count(void *user) {
    MystiState *m = (MystiState *)user;
    if (!m) return 0;
    static char buf[MYSTI_STORE_MAX];
    int n = mysti_store_read(buf, (int)sizeof(buf));
    if (n <= 0) return 0;
    char org[128];
    mysti_origin(m, org, sizeof(org));
    int count = 0;
    int i = 0, ol = (int)strlen(org);
    while (i < n) {
        int ls = i;
        while (i < n && buf[i] != '\n') i++;
        if (i < n) i++;
        if (i - ls > ol && memcmp(buf + ls, org, (size_t)ol) == 0 && buf[ls + ol] == '|') count++;
    }
    return count;
}

static const char *mysti_storage_key(void *user, int i) {
    MystiState *m = (MystiState *)user;
    static char key[128];
    if (!m || i < 0) return 0;
    static char buf[MYSTI_STORE_MAX];
    int n = mysti_store_read(buf, (int)sizeof(buf));
    if (n <= 0) return 0;
    char org[128];
    mysti_origin(m, org, sizeof(org));
    int ol = (int)strlen(org);
    int seen = 0;
    int p = 0;
    while (p < n) {
        int ls = p;
        while (p < n && buf[p] != '\n') p++;
        int ll = p - ls;
        if (p < n) p++;
        if (!(ll > ol && memcmp(buf + ls, org, (size_t)ol) == 0 && buf[ls + ol] == '|')) continue;
        if (seen == i) {
            int ks = ls + ol + 1;
            int ke = ls + ll;
            while (ke > ks && buf[ke - 1] == '=') ke--;   /* not used, but keep */
            int k = 0;
            for (int q = ks; q < ke && k < (int)sizeof(key) - 1; q++) {
                if (buf[q] == '=') break;
                key[k++] = buf[q];
            }
            key[k] = 0;
            return key;
        }
        seen++;
    }
    return 0;
}

 

static const char *mysti_cookie_get(void *user, const char *name) {
    MystiState *m = (MystiState *)user;
    static char val[256];
    if (!m) return 0;
    if (!name) return m->cookies;      /* the whole jar */
    const char *p = m->cookies;
    int nl = (int)strlen(name);
    while (*p) {
        while (*p == ' ' || *p == ';') p++;
        if (!*p) break;
        const char *e = p;
        while (*e && *e != '=' && *e != ';') e++;
        int kl = (int)(e - p);
        const char *v = 0;
        if (*e == '=') { v = e + 1; while (*v && *v != ';') v++; }
        if (kl == nl && memcmp(p, name, (size_t)nl) == 0) {
            int vl = (int)(v - e - 1);
            if (vl > (int)sizeof(val) - 1) vl = (int)sizeof(val) - 1;
            memcpy(val, e + 1, (size_t)vl);
            val[vl] = 0;
            return val;
        }
        p = v ? v : e;
    }
    return 0;
}

static void mysti_cookie_set(void *user, const char *name, const char *val) {
    MystiState *m = (MystiState *)user;
    if (!m || !name || !val) return;
     
    char rebuilt[512];
    int o = 0;
    const char *p = m->cookies;
    int nl = (int)strlen(name);
    int replaced = 0;
    while (*p) {
        while (*p == ' ' || *p == ';') p++;
        if (!*p) break;
        const char *e = p;
        while (*e && *e != '=' && *e != ';') e++;
        int kl = (int)(e - p);
        const char *v = 0;
        if (*e == '=') { v = e + 1; while (*v && *v != ';') v++; }
        int same = (kl == nl && memcmp(p, name, (size_t)nl) == 0);
        if (same) {
            replaced = 1;
            p = v ? v : e;
            continue;
        }
        if (o > 0 && o < (int)sizeof(rebuilt) - 1) rebuilt[o++] = ';';
        if (o < (int)sizeof(rebuilt) - 1) rebuilt[o++] = ' ';
        for (int i = 0; i < kl && o < (int)sizeof(rebuilt) - 1; i++) rebuilt[o++] = p[i];
        if (v) {
            if (o < (int)sizeof(rebuilt) - 1) rebuilt[o++] = '=';
            for (const char *q = e + 1; q < v && o < (int)sizeof(rebuilt) - 1; q++) rebuilt[o++] = *q;
        }
        p = v ? v : e;
    }
    if (!replaced) {
        if (o > 0 && o < (int)sizeof(rebuilt) - 1) rebuilt[o++] = ';';
        if (o < (int)sizeof(rebuilt) - 1) rebuilt[o++] = ' ';
        for (int i = 0; i < nl && o < (int)sizeof(rebuilt) - 1; i++) rebuilt[o++] = name[i];
        if (o < (int)sizeof(rebuilt) - 1) rebuilt[o++] = '=';
        for (int i = 0; val[i] && o < (int)sizeof(rebuilt) - 1; i++) rebuilt[o++] = val[i];
    }
    rebuilt[o] = 0;
    for (int i = 0; i < o && i < (int)sizeof(m->cookies) - 1; i++) m->cookies[i] = rebuilt[i];
    m->cookies[o < (int)sizeof(m->cookies) - 1 ? o : (int)sizeof(m->cookies) - 1] = 0;
}

 

static const char *mysti_host_url(void *user) {
    MystiState *m = (MystiState *)user;
    return m ? m->url : "";
}

static void mysti_host_navigate(void *user, const char *url) {
    MystiState *m = (MystiState *)user;
    if (m && url) mysti_go(m, url, 1);
}

static void mysti_host_reload(void *user) {
    MystiState *m = (MystiState *)user;
    if (m) mysti_go(m, m->url, 0);
}

 
static void mysti_js_log(void *user, const char *line) {
    MystiState *m = (MystiState *)user;
    if (m) mysti_msg(m, line);
    fbcon_dbg("MYSTI: ");
    fbcon_dbg(line ? line : "");
    fbcon_dbg("\n");
}

static int mysti_host_http_get(void *user, const char *url, char *out, int out_max, int *out_len){
    (void)user;
    if(!url||!out||out_max<=0) return -1;
    if(out_len) *out_len=0;
    if(url[0]=='h'&&url[1]=='t'&&url[2]=='t'&&url[3]=='p'&&url[4]=='s'&&url[5]==':') return https_get(url,out,out_max,out_len);
    return http_get(url,out,out_max,out_len);
}

static const MystiJSHost g_mysti_host = {
    mysti_host_url,
    mysti_host_navigate,
    mysti_host_reload,
    mysti_storage_get,
    mysti_storage_set,
    mysti_storage_del,
    mysti_storage_clear,
    mysti_storage_count,
    mysti_storage_key,
    mysti_cookie_get,
    mysti_cookie_set,
    mysti_host_http_get,
};

 
static void mysti_copy(MystiState *m) {
    if (m->sel_a_el < 0 || m->sel_f_el < 0) { mysti_msg(m, "nothing selected"); return; }
    int ae = m->sel_a_el, af = m->sel_f_el, ao = m->sel_a_off, bo = m->sel_f_off;
    if (ae == af && ao == bo) { mysti_msg(m, "nothing selected"); return; }
    if (af < ae || (af == ae && bo < ao)) {
        int t; t = ae; ae = af; af = t; t = ao; ao = bo; bo = t;
    }

     
    int n = 0;
    for (int i = ae; i <= af && i < m->n; i++) {
        const MhEl *e = &m->els[i];
        if (e->tag != MH_TEXT || !e->text[0]) continue;
        int from = (i == ae) ? ao : 0;
        int to   = (i == af) ? bo : (int)strlen(e->text);
        for (int q = from; q < to && e->text[q]; q++) n++;
    }

    char *buf = (char *)kzalloc((UINTN)(n + 2));
    if (!buf) { mysti_msg(m, "out of memory"); return; }
    int w2 = 0;
    for (int i = ae; i <= af && i < m->n; i++) {
        const MhEl *e = &m->els[i];
        if (e->tag != MH_TEXT || !e->text[0]) continue;
        int from = (i == ae) ? ao : 0;
        int to   = (i == af) ? bo : (int)strlen(e->text);
        for (int q = from; q < to && e->text[q]; q++) {
             
            buf[w2++] = e->text[q];
        }
    }
    buf[w2] = 0;
    if (clip_set(buf, w2) == 0) {
         
        char m2[48];
        const char *pre = "copied ";
        int k = 0;
        for (int q = 0; pre[q] && k < 40; q++) m2[k++] = pre[q];
        char num[12]; int d = 0;
        if (w2 == 0) num[d++] = '0';
        while (w2 > 0 && d < 11) { num[d++] = (char)('0' + w2 % 10); w2 /= 10; }
        for (int q = d - 1; q >= 0; q--) m2[k++] = num[q];
        const char *post = " bytes";
        for (int q = 0; post[q] && k < 46; q++) m2[k++] = post[q];
        m2[k] = 0;
        mysti_msg(m, m2);
    } else {
        /* The clipboard has a hard limit and saying so is the whole point of
         * having one: "nothing happened" is indistinguishable from a key that
         * is not bound. */
        mysti_msg(m, "selection too big for the clipboard");
    }
    kfree(buf);
}

 
static void mysti_scrollbar(MystiState *m, int cx, int cy, int cw, int ch,
                            int *sx, int *sy, int *sw, int *sh,
                            int *tx, int *ty, int *tw, int *th) {
    *sw = 8;
    *sx = cx + cw - *sw - 2;
    *sy = cy;
    *sh = ch;
    int max = m->lines - m->view_rows;
    if (max < 0) max = 0;
    if (max == 0) {                        
        *tx = *sx; *ty = *sy; *tw = *sw; *th = *sh;
        return;
    }
    int track = *sh;
    *th = track * m->view_rows / m->lines;
    if (*th < 24) *th = 24;
    if (*th > track) *th = track;
    *tw = *sw;
    *tw -= 1;                               
    *tw += 1;
    *tx = *sx + ((*sw - *tw) / 2);
     
    int span = track - *th;
    if (span < 0) span = 0;
    int off = span * m->top / max;
    if (off > span) off = span;
    if (off < 0) off = 0;
    *ty = *sy + off;
}

 
 
static int mysti_anchor_at(MystiState *m, int i) {
    if (!m->els || i < 0 || i >= m->n) return -1;
    int want = m->els[i].depth;
    for (int j = i - 1; j >= 0; j--) {
        int dj = m->els[j].depth;
        if (dj >= want) continue;           
        want = dj;
        if (m->els[j].tag == MH_A) return j;
    }
    return -1;
}

static int mysti_run_at(MystiState *m, int x, int y) {
    for (int i = 0; i < m->nrun; i++)
        if (m->run[i].row == y && x >= m->run[i].x0 && x < m->run[i].x1)
            return i;
     
    return -1;
}

 
static void mh_note(int row, int x0, int x1, int el, int off, MystiState *m) {
    if (!m->run || m->nrun >= MYST_RUN_MAX) return;
    MystRun *r = &m->run[m->nrun++];
    r->row = (short)row; r->x0 = (short)x0; r->x1 = (short)x1;
    r->el  = (short)el;  r->off = (short)off;
}

 
static int mysti_nth_anchor(MystiState *m, int n) {
    int k = 0;
    for (int i = 0; i < m->n; i++) {
        if (m->els[i].tag != MH_A || !m->els[i].href[0]) continue;
        if (k++ == n) return i;
    }
    return -1;
}

/* How many links the page has. */
static int mysti_n_anchors(MystiState *m) {
    int k = 0;
    for (int i = 0; i < m->n; i++)
        if (m->els[i].tag == MH_A && m->els[i].href[0]) k++;
    return k;
}

 
#define MY_LINK_FG RGB(24, 88, 196)
static UINT32 mh_fg_link(MystiState *m, int el, UINT32 normal) {
    if (m->link_a >= 0 && mysti_anchor_at(m, el) == m->link_a) return MY_LINK_FG;
    return normal;
}

 
static int mh_sel_hit(const MystiState *m, int el, int off) {
    if (m->sel_a_el < 0 || m->sel_f_el < 0) return 0;
    int ae = m->sel_a_el, af = m->sel_f_el, ao = m->sel_a_off, bo = m->sel_f_off;
    if (af < ae || (af == ae && bo < ao)) {
        int t; t = ae; ae = af; af = t; t = ao; ao = bo; bo = t;
    }
    if (el < ae || el > af) return 0;
    if (el == ae && off < ao) return 0;
    if (el == af && off >= bo) return 0;
    return 1;
}

 
#define cell_min 8

 
#define MY_SEL_BG RGB(58, 96, 170)

 
static void mh_unpack4(int v, int a[4]) {
    a[0] =  v        & 0xFF; a[1] = (v >> 8)  & 0xFF;
    a[2] = (v >> 16) & 0xFF; a[3] = (v >> 24) & 0xFF;
}

 
static char mh_xform(char c, int mode) {
    if (mode == 1 && c >= 'a' && c <= 'z') return (char)(c - 'a' + 'A');
    if (mode == 2 && c >= 'A' && c <= 'Z') return (char)(c - 'A' + 'a');
    return c;
}

 
/* Paint one element's box: background, border, corners.
 *
 * This is the answer to "can it render anything that is not text". The
 * primitives have been in gfx.h the whole time -- fill_rect, draw_rect,
 * fill_rounded_rect, fill_ellipse -- and Mysti called none of them, so the
 * browser could produce no shape at all.
 *
 * A box with no explicit height is one row tall; with one it is that many
 * pixels and the rows it covers are RESERVED, because a shape that draws over
 * the paragraph below it is worse than no shape. */
 

 
static int svg_cos(int tenths_deg);
static int svg_sin(int tenths_deg);

 
static int mh_isqrt(int v) {
    if (v <= 0) return 0;
    int x = v, y = (v + 1) / 2;
    while (y < x) { x = y; y = (x + v / x) / 2; }
    return x;
}

 
static void mh_grad_sample(const MhGrad *g, int t, UINT32 *col, int *alpha) {
    if (t < 0) t = 0;
    if (t > 1000) t = 1000;
    int i = 0;
    while (i < g->n - 2 && g->pos[i + 1] < t) i++;
    int p0 = g->pos[i], p1 = g->pos[i + 1];
    int span = p1 - p0;
    int f = (span > 0) ? ((t - p0) * 1000 / span) : 0;
    if (f < 0) f = 0; if (f > 1000) f = 1000;
    UINT32 c0 = g->col[i], c1 = g->col[i + 1];
    int a0 = (int)((c0 >> 24) & 0xFF), a1 = (int)((c1 >> 24) & 0xFF);
    int r0 = (int)((c0 >> 16) & 0xFF), r1 = (int)((c1 >> 16) & 0xFF);
    int g0 = (int)((c0 >> 8) & 0xFF),  g1 = (int)((c1 >> 8) & 0xFF);
    int b0 = (int)(c0 & 0xFF),        b1 = (int)(c1 & 0xFF);
    *alpha = a0 + ((a1 - a0) * f) / 1000;
    *col = ((UINT32)(*alpha) << 24)
         | ((UINT32)(r0 + ((r1 - r0) * f) / 1000) << 16)
         | ((UINT32)(g0 + ((g1 - g0) * f) / 1000) << 8)
         |  (UINT32)(b0 + ((b1 - b0) * f) / 1000);
}

/* Fill a box with a gradient. */
static void mh_fill_gradient(int x, int y, int w, int h, const MhEl *e) {
    if (!e->grad || e->grad > g_mh_grad_n || w < 1 || h < 1) return;
    const MhGrad *g = &g_mh_grad[e->grad - 1];
    int dx = 0, dy = 0, len = 0;
    if (g->kind == 0) {
         
        int a = g->ang * 10;
        dx =  svg_sin(a);
        dy = -svg_cos(a);
        len = (w * (dx < 0 ? -dx : dx)) + (h * (dy < 0 ? -dy : dy));
        if (len <= 0) len = 1;
    }
    for (int j = 0; j < h; j++) {
        for (int i = 0; i < w; i++) {
            int t;
            if (g->kind == 0) {
                int proj = (i - w / 2) * dx + (j - h / 2) * dy + len / 2;
                t = (proj * 1000) / len;
            } else {
                int ex = i - (w * g->cx) / 1000;
                int ey = j - (h * g->cy) / 1000;
                int rpx = (g->r * ((w + h) / 2)) / 1000;
                if (rpx < 1) rpx = 1;
                t = (mh_isqrt(ex * ex + ey * ey) * 1000) / rpx;
            }
            UINT32 c; int a;
            mh_grad_sample(g, t, &c, &a);
            if (a > 0) gfx_blend_pixel(x + i, y + j, c, a);
        }
    }
}

 
static void mh_draw_box_shadow(int x, int y, int w, int h, const MhEl *e) {
    if (!e->sh_col) return;
    int a = (int)((e->sh_col >> 24) & 0xFF);
    if (a <= 0) return;
    UINT32 c = e->sh_col;
    int r = e->radius;
    if (e->sh_inset) {
         
        return;
    }
    int b = e->sh_blur;
    if (b > 0) {
        int steps = b > 8 ? 4 : 2;
        for (int k = steps; k >= 1; k--) {
            int grow = (b * k) / steps;
            int al = (a * k) / (steps + 1);
            if (r > 0) gfx_fill_rounded_rect(x + e->sh_dx - grow, y + e->sh_dy - grow,
                                            w + grow * 2, h + grow * 2, r + grow, c);
            else        gfx_fill_rect(x + e->sh_dx - grow, y + e->sh_dy - grow,
                                     w + grow * 2, h + grow * 2, c);
            (void)al;
        }
    } else {
        if (r > 0) gfx_fill_rounded_rect(x + e->sh_dx, y + e->sh_dy, w, h, r, c);
        else        gfx_fill_rect(x + e->sh_dx, y + e->sh_dy, w, h, c);
    }
}

static int mh_paint_box(int x, int y, int w, int h, const MhEl *e) {
    if (w < 1) return 0;
    if (h < cell_min) h = cell_min;
    /* the shadow goes UNDER the box */
    if (e->sh_col && !e->sh_inset) mh_draw_box_shadow(x, y, w, h, e);
    if (e->grad) {
        mh_fill_gradient(x, y, w, h, e);
    } else if (e->radius > 0) {
        int r = e->radius;
        if (r > w / 2) r = w / 2;
        if (r > h / 2) r = h / 2;
        if (e->bg) gfx_fill_rounded_rect(x, y, w, h, r, e->bg);
        if (e->bw > 0 && e->bc)
            gfx_draw_rect(x, y, w, h, e->bc);   /* square outline: honest */
        return h;
    }
     
    if (e->bg && !e->grad) gfx_fill_rect(x, y, w, h, e->bg);
    if (e->bw > 0 && e->bc) {
        int t = e->bw < 4 ? e->bw : 4;          /* 4 is what the line reads as */
        int st = e->bstyle;
         
        for (int i = 0; i < t; i++) {
            if (st == 1) {                      /* dashed: 2 on, 2 off */
                for (int x2 = 0; x2 < w; x2 += 4)
                    if ((x2 >> 1) & 1) gfx_fill_rect(x + x2, y + i, 2, 1, e->bc);
                for (int y2 = 0; y2 < h; y2 += 4)
                    if ((y2 >> 1) & 1) gfx_fill_rect(x + i, y + y2, 1, 2, e->bc);
            } else if (st == 2) {               /* dotted: 2 on, 2 off, offset */
                for (int x2 = 0; x2 < w; x2 += 4)
                    if (!((x2 >> 1) & 1)) gfx_fill_rect(x + x2, y + i, 2, 1, e->bc);
                for (int y2 = 0; y2 < h; y2 += 4)
                    if (!((y2 >> 1) & 1)) gfx_fill_rect(x + i, y + y2, 1, 2, e->bc);
            } else if (st == 3 && t >= 3) {     /* double: two lines and a gap */
                gfx_fill_rect(x, y, w, 1, e->bc);
                gfx_fill_rect(x, y + h - 1, w, 1, e->bc);
                gfx_fill_rect(x, y, 1, h, e->bc);
                gfx_fill_rect(x + w - 1, y, 1, h, e->bc);
                gfx_fill_rect(x + 2, y + 2, w - 4, 1, e->bc);
                gfx_fill_rect(x + 2, y + h - 3, w - 4, 1, e->bc);
                gfx_fill_rect(x + 2, y, 1, h, e->bc);
                gfx_fill_rect(x + w - 3, y, 1, h, e->bc);
            } else {
                gfx_fill_rect(x,     y + i,     w, 1, e->bc);
                gfx_fill_rect(x,     y + h - 1 - i, w, 1, e->bc);
                gfx_fill_rect(x + i, y,     1, h, e->bc);
                gfx_fill_rect(x + w - 1 - i, y, 1, h, e->bc);
            }
        }
    }
    return h;
}

static void mh_draw_aligned(Window *w, int cx, int cy, int cw, const MhEl *e,
                            UINT32 col, int y0, int rows, const MhGeom *g) {
    const char *t = e->text;
    int n = 0; while (t[n]) n++;
    int sc = e->size > 1 ? e->size : 1;

     
    int l = 0;
    while (l < 64) {                      
        int colno = 0, line = 0;
        int a = -1, b = -1;               
        int i = 0;
        while (i < n) {
            char c = t[i];
            if (c == '\n' || c == '\r') { i++; if (line == l) { colno = 0; } line++; colno = 0; continue; }
            if (c == ' ' || c == '\t') {
                colno += ((c == '\t') ? 4 : 1) * sc;
                if (line == l && a < 0) a = i;
                i++;
                continue;
            }
            int ws = i;
            while (i < n && t[i] != ' ' && t[i] != '\t' && t[i] != '\n' && t[i] != '\r') i++;
            int wl = i - ws;
            if (colno * g->cell + wl * sc * FONT_ADV > cw - g->left - g->right && colno > 0) {
                line++; colno = 0;
            }
            if (line == l) {
                if (a < 0) a = ws;
                b = i;
                colno += wl * sc;
            }
        }
        if (a < 0 || b <= a) { if (line < l) break; else break; }
        int a2 = a, b2 = b;
        while (a2 < b2 && (t[a2] == ' ' || t[a2] == '\t')) a2++;
        while (b2 > a2 && (t[b2 - 1] == ' ' || t[b2 - 1] == '\t')) b2--;
        if (b2 > a2) {
            int row = y0 + l;
            if (row >= g->top && row < g->top + rows) {
                int tw = (b2 - a2) * FONT_ADV * sc;
                int x = cx + g->left;
                if (e->align == 1)      x = cx + g->left + (cw - g->left - g->right - tw) / 2;
                else if (e->align == 2) x = cx + cw - g->right - tw;
                if (x < cx + g->left) x = cx + g->left;
                int ry = cy + (row - g->top) * g->cell + 2;
                if (e->bg) gfx_fill_rect(x - 3, ry - 2, tw + 6, g->cell, e->bg);
                 
                for (int q = 0; q < b2 - a2; q++)
                    mh_glyph_sc(w, x + q * FONT_ADV * sc, ry, t[a2 + q], col,
                                e->bold, e->italic, sc);
                if (e->underline)
                    gfx_fill_rect(x, ry + FONT_H, tw, 1, col);
            }
        }
        if (line <= l) break;            /* that was the last line */
        l++;
    }
}

 
static int mh_styled(Window *w, int cx, int cy, int cw, const MhEl *e,
                     UINT32 dflt, int *row, int col, const MhGeom *g) {
    int n = 0;
    while (e->text[n] && n < 200) n++;
    int tw = n * FONT_ADV;

     
    if (col + n > g->cols && col > 0) { (*row)++; col = 0; }
    if (*row >= g->top + g->rows) return col + n;       /* scrolled away */

    int x = cx + g->left + col * g->cell;
    if (e->align == 1)      x = cx + g->left + (cw - g->left - g->right - tw) / 2;
    else if (e->align == 2) x = cx + cw - g->right - tw;
    if (x < cx + g->left)  x = cx + g->left;

    int ry = cy + (*row - g->top) * g->cell + 2;
    if (e->bg) gfx_fill_rect(x - 3, ry - 2, tw + 6, FONT_H + 4, e->bg);
    for (int i = 0; i < n; i++)
        mh_glyph(w, cx, cy, cw, g->rows * g->cell, x + i * FONT_ADV, ry,
                 e->text[i], mh_fg(e, dflt),
                 e->bold || e->tag == MH_B || e->tag == MH_STRONG,
                 e->italic || e->tag == MH_I || e->tag == MH_EM);
    if (e->underline)
        gfx_fill_rect(x, ry + FONT_H, tw, 1, mh_fg(e, dflt));
    return col + n;
}

static void mysti_msg(MystiState *m, const char *s) {
    int i = 0;
    while (s[i] && i < 94) { m->msg[i] = s[i]; i++; }
    m->msg[i] = 0;
}

 

 
 
static int mh_word_end(const char *s, int k) {
    while (s[k] && s[k] != ' ' && s[k] != '\t' && s[k] != '\n' && s[k] != '\r') k++;
    return k;
}

 
static int mh_input_width(const MhInput *in, const char *txt) {
    if (!in) return 0;
    /* A submit button is as wide as its label. */
    if (in->type[0] == 's' && in->type[1] == 'u')
        return gfx_string_width(txt ? txt : "", 1) + 12;
     
    int chars = in->size > 0 ? in->size : 20;
    if (chars > 80) chars = 80;
    return chars * FONT_ADV + 8;
}

 
static int mh_input_is_text(const MhInput *in) {
    if (!in) return 0;
    if (in->type[0] == 't' && in->type[1] == 'e') return 1;   /* text   */
    if (in->type[0] == 'p' && in->type[1] == 'a') return 1;   /* password*/
    if (in->type[0] == 's' && in->type[1] == 'e') return 1;   /* search */
    return 0;
}

 
static int mh_input_hidden(const MhInput *in) {
    return in && in->type[0] == 'h' && in->type[1] == 'i';
}

 
static const char *mh_input_text(const MhInput *in) {
    if (!in) return "";
    if (in->value[0]) return in->value;
    return in->placeholder;
}

/* Percent-encode a string into a query parameter.
 *
 * One function, because a query string is built in two places -- a search and
 * a form submit -- and two encoders are two chances to disagree about what a
 * space is. */
static int mysti_urlenc(char *dst, int max, const char *src) {
    int o = 0;
    if (!src) { dst[0] = 0; return 0; }
    for (int i = 0; src[i] && o < max - 4; i++) {
        char c = src[i];
        if (c == ' ')            { dst[o++] = '+';  continue; }
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_' ||
            c == '~' || c == '*' || c == '(' || c == ')') {
            dst[o++] = c; continue;
        }
        dst[o++] = '%';
        dst[o++] = "0123456789ABCDEF"[(unsigned char)c >> 4];
        dst[o++] = "0123456789ABCDEF"[(unsigned char)c & 15];
    }
    dst[o] = 0;
    return o;
}

 
static void mysti_resolve(MystiState *m, const char *rel, char *out, int max) {
    int o = 0;
    if (!rel || !rel[0]) { out[0] = 0; return; }
     
    if (!strncmp(rel, "http://", 7) || !strncmp(rel, "https://", 8)) {
        for (int i = 0; rel[i] && o < max - 1; i++) out[o++] = rel[i];
        out[o] = 0;
        return;
    }
     
    char scheme[8] = "https", host[128] = "";
    int sc = 0, hc = 0;
    const char *p = m->path;
    const char *sep = 0;
    for (const char *q = p; q[0] && q[1] && q[2]; q++)
        if (q[0] == ':' && q[1] == '/' && q[2] == '/') { sep = q; break; }
    if (sep) {
        for (const char *q = p; q < sep && sc < 7; q++) scheme[sc++] = *q;
        scheme[sc] = 0;
        const char *h = sep + 3;
        while (*h && *h != '/' && *h != '?' && hc < 127) host[hc++] = *h++;
        host[hc] = 0;
    }
     
    if (rel[0] == '/' && rel[1] == '/') {
        for (int i = 0; scheme[i] && o < max - 2; i++) out[o++] = scheme[i];
        out[o++] = ':';
        for (int i = 0; rel[i] && o < max - 1; i++) out[o++] = rel[i];
        out[o] = 0;
        return;
    }
    for (int i = 0; scheme[i] && o < max - 2; i++) out[o++] = scheme[i];
    out[o++] = ':'; out[o++] = '/'; out[o++] = '/';
    for (int i = 0; host[i] && o < max - 2; i++) out[o++] = host[i];
    if (rel[0] == '/') {
        for (int i = 0; rel[i] && o < max - 1; i++) out[o++] = rel[i];
        out[o] = 0;
        return;
    }
     
    const char *last = 0;
    for (const char *q = p; *q; q++) if (*q == '/') last = q;
    if (last) for (const char *q = p; q <= last && o < max - 1; q++) out[o++] = *q;
    for (int i = 0; rel[i] && o < max - 1; i++) out[o++] = rel[i];
    out[o] = 0;
}

/* Submit the form the focused control belongs to.
 *
 * A GET form: the values go in the query string, which is what every form on
 * the web that a person submits from a page is. A POST form says so rather
 * than quietly doing the wrong thing -- a POST that arrives as a GET is a
 * request that looks like it worked and did not. */
static void mysti_submit(MystiState *m) {
    int fi = m->focus_input;
    if (fi < 0 || fi >= g_mh_input_n) { mysti_msg(m, "no form"); return; }
    MhInput *in = &g_mh_inputs[fi];
    if (in->form < 0 || in->form >= g_mh_form_n) {
        mysti_msg(m, "that control is not in a form");
        return;
    }
    MhForm *fm = &g_mh_forms[in->form];
    if (fm->method[0] && fm->method[0] != 'g') {
        mysti_msg(m, "only GET forms are supported");
        return;
    }
    char url[MYSTI_URL_MAX];
    mysti_resolve(m, fm->action, url, (int)sizeof(url));
     
    char qs[MYSTI_URL_MAX];
    int qo = 0;
    qs[0] = 0;
    for (int i = 0; i < g_mh_input_n; i++) {
        MhInput *o = &g_mh_inputs[i];
        if (o->form != in->form || !o->name[0]) continue;
        if (mh_input_hidden(o)) continue;
        if (qo) qs[qo++] = '&';
        char enc[128];
        mysti_urlenc(enc, (int)sizeof(enc), o->name);
        for (int k = 0; enc[k] && qo < (int)sizeof(qs) - 3; k++) qs[qo++] = enc[k];
        qs[qo++] = '=';
        mysti_urlenc(enc, (int)sizeof(enc), o->value);
        for (int k = 0; enc[k] && qo < (int)sizeof(qs) - 2; k++) qs[qo++] = enc[k];
    }
    qs[qo] = 0;
     
    for (int i = 0; i < g_mh_input_n; i++) {
        MhInput *o = &g_mh_inputs[i];
        if (o->form != in->form || !o->name[0]) continue;
        if (!mh_input_hidden(o)) continue;
        if (qo) qs[qo++] = '&';
        char enc[128];
        mysti_urlenc(enc, (int)sizeof(enc), o->name);
        for (int k = 0; enc[k] && qo < (int)sizeof(qs) - 3; k++) qs[qo++] = enc[k];
        qs[qo++] = '=';
        mysti_urlenc(enc, (int)sizeof(enc), o->value);
        for (int k = 0; enc[k] && qo < (int)sizeof(qs) - 2; k++) qs[qo++] = enc[k];
    }
    qs[qo] = 0;
    int uo = 0;
    while (url[uo] && uo < MYSTI_URL_MAX - 2) { }
    int base = uo;
    (void)base;
    char full[MYSTI_URL_MAX];
    int fo = 0;
    for (int i = 0; url[i] && fo < MYSTI_URL_MAX - 2; i++) full[fo++] = url[i];
    if (qs[0] && fo < MYSTI_URL_MAX - 2) {
         
        int has_q = 0;
        for (int i = 0; i < fo; i++) if (full[i] == '?') has_q = 1;
        full[fo++] = has_q ? '&' : '?';
        for (int i = 0; qs[i] && fo < MYSTI_URL_MAX - 1; i++) full[fo++] = qs[i];
    }
    full[fo] = 0;
    m->focus_input = -1;
    mysti_go(m, full, 1);
}

static void mysti_layout(MystiState *m, int win_w) {
    int cell = FONT_W + 2;
    int y0 = m->title[0] ? 2 : 0;
    int left = 12, right = 12;
    int cols = (win_w - left - right) / cell;
    if (cols < 12) cols = 12;
    int content_w = win_w - left - right;
    int y = y0, col = 0;
    int in_pre = 0;
    int anc_maxw[24]; for (int z=0; z<24; z++) anc_maxw[z] = 0;

    for (int i = 0; i < m->n; i++) {
        if (m->anchor_go && i == m->anchor_el && m->anchor_row < 0)
            m->anchor_row = y;
        MhEl *e = &m->els[i];
        {
            int d = e->depth; if (d < 0) d = 0; if (d >= 24) d = 23;
            if (e->maxw > 0) anc_maxw[d] = e->maxw;
            for (int z = d+1; z < 24; z++) anc_maxw[z] = 0;
        }
        if (e->tag == MH_TEXT) {
            int k = 0;
            int lead = (e->lh - 100) / 25;
            if (lead < 0) lead = 0;
            while (e->text[k]) {
                if (e->text[k] == '\n' || e->text[k] == '\r') {
                     
                    if (col > 0) { y += 1 + lead; col = 0; }
                    k++;
                    continue;
                }
                if (e->text[k] == ' ' || e->text[k] == '\t') {
                    if (e->text[k] == '\t') { col += 4; }
                    col++;
                    if (col >= cols) { y++; col = 0; }
                    k++;
                    continue;
                }
                /* A word: find its length. */
                if ((unsigned char)e->text[k] < 32) { k++; continue; }
                int ws = k;
                k = mh_word_end(e->text, k);
                int wl = k - ws;
                if (wl > 0) {
                     
                    int sc = e->size > 1 ? e->size : 1;
                    if ((col + wl) * (FONT_ADV * sc + e->lsp) > content_w && col > 0) {
                        y += 1 + lead;
                        col = 0;
                    }
                    col += wl;
                }
            }
             
            if (e->size > 1) y += e->size - 1;
            continue;
        }
        if (e->tag == MH_H1 || e->tag == MH_H2 || e->tag == MH_H3 ||
            e->tag == MH_H4 || e->tag == MH_H5 || e->tag == MH_H6 ||
            e->tag == MH_P || e->tag == MH_DIV || e->tag == MH_BR ||
            e->tag == MH_HR || e->tag == MH_UL || e->tag == MH_OL ||
            e->tag == MH_LI || e->tag == MH_PRE || e->tag == MH_BLOCKQUOTE ||
            e->tag == MH_TABLE || e->tag == MH_TR || e->tag == MH_TD ||
            e->tag == MH_HTML || e->tag == MH_BODY) {
            if (col > 0) { y++; col = 0; }
            if (e->tag == MH_BR) { y++; col = 0; }
            if (e->tag == MH_PRE) in_pre = 1;
             
            if (e->tag == MH_P || e->tag == MH_DIV || e->tag == MH_HTML || e->tag == MH_BODY) {
                if (e->height) y += (e->height / cell) + 1;
            }
             
            if (e->tag == MH_P || e->tag >= MH_H1 || e->tag <= MH_H6 ||
                e->tag == MH_LI || e->tag == MH_BLOCKQUOTE) y++;
            continue;
        }
        if (e->tag == MH_IMG) { if (col > 0) { y++; col = 0; } { int iw=e->width>0?e->width:160; int ih=e->height>0?e->height:80; int avail=win_w-left-right; if(avail>20 && iw>avail){ ih=ih*avail/iw; iw=avail; } int rows=(ih+cell-1)/cell; if(rows<1)rows=1; y+=rows; } continue; }
         
        if (e->tag == MH_CENTER) { if (col > 0) { y++; col = 0; } continue; }
         
        if (e->tag == MH_INPUT) {
            if (e->inp < 0 || e->inp >= g_mh_input_n) continue;
            MhInput *in = &g_mh_inputs[e->inp];
            if (mh_input_hidden(in)) continue;
            const char *txt = mh_input_text(in);
            int pw = mh_input_width(in, txt);
            int iw = (pw + FONT_ADV - 1) / FONT_ADV;   /* in pen columns */
            if ((col + iw) * FONT_ADV > content_w && col > 0) { y++; col = 0; }
            col += iw;
            continue;
        }
    }
    if (col > 0) y++;
    m->lines = y + 1;
    (void)in_pre;
}

 

 
static void fbcon_dbg_char_(int ch) { char b[2]; b[0] = (char)ch; b[1] = 0; fbcon_dbg(b); }
static const char *utoa(int v, char *b) {
    char t[16]; int n = 0;
    if (v == 0) t[n++] = '0';
    while (v > 0) { t[n++] = (char)('0' + v % 10); v /= 10; }
    for (int i = 0; i < n; i++) b[i] = t[n-1-i];
    b[n] = 0;
    return b;
}

static void mysti_run_scripts(MystiState *m);
static void mysti_ext_free(MystiState *m);
static void mysti_ext_start(MystiState *m);

 
static long long mysti_now_ms(void) {
    UINT32 sec = 0;
    rtc_epoch(&sec);
    return (long long)sec * 1000 + (long long)(pit_ticks() & 0x3FF);
}

static int mysti_load(MystiState *m, const char *path) {
    if (!g_root_fs) { mysti_msg(m, "no filesystem"); return -1; }
     
    m->n = 0;
    m->has_path = 0;
    m->title[0] = 0;
    m->top = 0;
    m->nrun = 0;
    m->link_i = -1; m->link_a = -1;
    mh_svg_clear();
    mh_grad_clear();
    static UINT8 buf[65536];
    UINTN got = 0;
    int k = 0;
    while (path[k] && k < ED_PATH_MAX - 1) { m->path[k] = path[k]; k++; }
    m->path[k] = 0;

     
     
    UINT32 dc = FSB_ROOT;
    char leaf[FAT32_NAME_MAX], dircase[ED_PATH_MAX];
    if (fsb_resolve(g_root_fs, path, &dc, leaf, sizeof(leaf),
                    dircase, sizeof(dircase)) != 0 || !leaf[0]) {
        mysti_msg(m, "bad path");
        return -1;
    }
    Fat32Entry fe;
    if (fsb_find(g_root_fs, dc, leaf, &fe) != 0) { mysti_msg(m, "no such file"); return -1; }
    if (fsb_is_dir(&fe)) { mysti_msg(m, "that is a folder"); return -1; }
    if (fat32_read_file(g_root_fs, fe.first_cluster, fe.size,
                        buf, sizeof buf, &got) != 0) {
        mysti_msg(m, "cannot open that path");
        return -1;
    }
    if (got == 0) { mysti_msg(m, "empty file"); return -1; }

    if (m->html) kfree(m->html);
    m->html = (char *)kzalloc((UINTN)got + 1);
    if (!m->html) { mysti_msg(m, "out of memory"); return -1; }
    for (UINTN i = 0; i < got; i++) m->html[i] = (char)buf[i];
    m->html[got] = 0;
    m->html_len = (int)got;

    if (!m->els) m->els = (MhEl *)kzalloc((UINTN)MH_ELEM_MAX * sizeof(MhEl));
    if (!m->els) { mysti_msg(m, "out of memory"); return -1; }

     
    mh_svg_clear();
    mh_grad_clear();
    m->title[0] = 0;
    m->n = mh_parse(m->html, m->els, MH_ELEM_MAX, m->title, (int)sizeof(m->title));
    fbcon_dbg("MYSTI: load ");
    fbcon_dbg(m->path);
    fbcon_dbg(" -> ");
    {
        char nb[16]; int nn = 0; int vv = m->n;
        if (!vv) nb[nn++] = '0';
        while (vv) { nb[nn++] = (char)('0' + vv % 10); vv /= 10; }
        while (nn) fbcon_dbg_ch(nb[--nn]);
    }
    fbcon_dbg(" elements\n");
    m->has_path = 1;
    m->top = 0;
    m->dirty = 1;
    mysti_msg(m, "loaded");

    mysti_ext_free(m);
    m->ext_css_n = mh_ext_css_count();
    if (m->ext_css_n > MH_EXT_CSS_MAX) m->ext_css_n = MH_EXT_CSS_MAX;
    m->ext_js_n = mh_ext_js_count();
    if (m->ext_js_n > MH_EXT_JS_MAX) m->ext_js_n = MH_EXT_JS_MAX;
    m->ext_css_i = 0; m->ext_js_i = 0; m->ext_phase = 0;
    if (m->ext_css_n > 0) { m->ext_phase = 1; mysti_ext_start(m); }
    else if (m->ext_js_n > 0) { m->ext_phase = 2; mysti_ext_start(m); }
    else { mysti_run_scripts(m); }
    return 0;
}

 
static const char MYSTI_JS_SHIM[] =
"if(typeof window=='undefined')window=this;"
"if(!window.console)window.console={log:function(){},warn:function(){},error:function(){},info:function(){}};"
"if(!window.navigator)window.navigator={userAgent:'Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36',language:'en-US',platform:'Win32',vendor:'Google Inc.'};"
"if(!window.matchMedia)window.matchMedia=function(){return {matches:false,addListener:function(){},removeListener:function(){}};};"
"if(!window.requestAnimationFrame)window.requestAnimationFrame=function(cb){return 0;};"
"if(!document.querySelectorAll)document.querySelectorAll=function(){return [];};"
"if(!document.querySelector)document.querySelector=function(){return null;};"
"if(!window.addEventListener)window.addEventListener=function(){};"
"if(!document.addEventListener)document.addEventListener=function(){};";

static void mysti_run_scripts(MystiState *m) {
    int ns = mh_script_count();
    if (ns == 0) return;

    static char gen[65536];        /* the document.write sink */

    for (int i = 0; i < ns; i++) {
        char nbuf[8]; int nl = 0, v = i + 1;
        gen[0] = 0;
        do { nbuf[nl++] = (char)('0' + v % 10); v /= 10; } while (v);

        int ol = 0; const char *e = 0;
         
        if (m->js_ctx) { mysti_js_ctx_destroy(m->js_ctx); m->js_ctx = 0; }
         
        {
            long long ms = mysti_now_ms();
            mysti_js_set_clock(ms, (unsigned long long)ms * 6364136223846793005ULL
                                        + 1442695040888963407ULL);
        }
         
        mysti_js_set_host(&g_mysti_host, m);
        mysti_js_set_log(mysti_js_log, m);
        int rc = mysti_js_run_n(mh_script_at(i), mh_script_len_at(i),
                                gen, (int)sizeof gen, &ol, &e, &m->js_ctx);

        fbcon_dbg("MYSTI: script ");
        while (nl) fbcon_dbg_char_(nbuf[--nl]);
        if (rc != 0) {
            fbcon_dbg(" failed: ");
            fbcon_dbg(e ? e : "?");
            fbcon_dbg("\n");
            { char cb[160]; int ci=0; const char *q="JS error: "; while(*q&&ci<140)cb[ci++]=*q++;
              const char *ee=e?e:"?"; while(*ee&&ci<155)cb[ci++]=*ee++;
              cb[ci]=0; mysti_console(m, cb); }
            continue;
        }
        if (ol > 0) {
             
            char t2[16];
             
            mh_svg_clear();
    mh_grad_clear();
            m->n = mh_parse(gen, m->els, MH_ELEM_MAX, m->title,
                            (int)sizeof(m->title));
            m->dirty = 1;
            fbcon_dbg(" wrote ");
            fbcon_dbg(utoa(ol, t2));
            fbcon_dbg(" bytes -> ");
            fbcon_dbg(utoa(m->n, t2));
            fbcon_dbg(" elements (replacing the document)\n");
        } else {
            fbcon_dbg(" ok\n");
        }
    }
    if (mh_script_dropped())
        fbcon_dbg("MYSTI: page has more scripts than the browser runs\n");
}

 
static void mysti_adopt(MystiState *m, char *body, int len) {
    if (!body || len <= 0) { if (body) kfree(body); return; }
    if (m->html) kfree(m->html);
    m->html = body;
    m->html_len = len;
    if (!m->els) m->els = (MhEl *)kzalloc((UINTN)MH_ELEM_MAX * sizeof(MhEl));
    if (!m->els) {
        fbcon_dbg("MYSTI: adopt FAILED -- no element pool\n");
        mysti_msg(m, "out of memory");
        return;
    }

    mh_svg_clear();
    mh_grad_clear();
    m->title[0] = 0;
    m->n = mh_parse(m->html, m->els, MH_ELEM_MAX, m->title, (int)sizeof(m->title));
     
    if (m->n > 0 && css_rules() > 0) {
        mh_set_restyle(1);
        m->n = mh_parse(m->html, m->els, MH_ELEM_MAX, m->title, (int)sizeof(m->title));
        mh_set_restyle(0);
    }
     
    {
        char nb[16]; int nn = 0; int vv = m->n;
        if (!vv) nb[nn++] = '0';
        while (vv) { nb[nn++] = (char)('0' + vv % 10); vv /= 10; }
        fbcon_dbg("MYSTI: adopt bytes=");
        {
            int lv = len; char lb[16]; int ln = 0;
            if (!lv) lb[ln++] = '0';
            while (lv) { lb[ln++] = (char)('0' + lv % 10); lv /= 10; }
            while (ln) fbcon_dbg_char_(lb[--ln]);
        }
        fbcon_dbg(" elements=");
        while (nn) fbcon_dbg_char_(nb[--nn]);
        fbcon_dbg(" title=");
        fbcon_dbg(m->title);
        fbcon_dbg("\n");
    }
    {
        int body_i = -1, html_i = -1;
        for (int i = 0; i < m->n; i++) {
            if (m->els[i].tag == MH_BODY && body_i < 0) body_i = i;
            if (m->els[i].tag == MH_HTML && html_i < 0) html_i = i;
        }
        fbcon_dbg("MYSTI: page bg tags body=");
        fbcon_dbg(body_i >= 0 ? "yes" : "no");
        if (body_i >= 0) {
            char hb[16]; fbcon_dbg(" bg=0x");
            { UINT32 v = m->els[body_i].bg; for (int s = 28; s >= 0; s -= 4) { int d = (v >> s) & 0xF; hb[0] = (char)(d < 10 ? '0'+d : 'a'+d-10); hb[1]=0; fbcon_dbg(hb); } }
        }
        fbcon_dbg(" html=");
        fbcon_dbg(html_i >= 0 ? "yes" : "no");
        if (html_i >= 0) {
            char hb[16]; fbcon_dbg(" bg=0x");
            { UINT32 v = m->els[html_i].bg; for (int s = 28; s >= 0; s -= 4) { int d = (v >> s) & 0xF; hb[0] = (char)(d < 10 ? '0'+d : 'a'+d-10); hb[1]=0; fbcon_dbg(hb); } }
        }
        fbcon_dbg("\n");
    }
    m->has_path = 1;
    m->top = 0;
    m->dirty = 1;
     
    m->focus_input = -1;
    m->n_inp_rect = 0;
     
    mysti_ext_free(m);
    m->ext_css_n = mh_ext_css_count();
    if (m->ext_css_n > MH_EXT_CSS_MAX) m->ext_css_n = MH_EXT_CSS_MAX;
    m->ext_js_n = mh_ext_js_count();
    if (m->ext_js_n > MH_EXT_JS_MAX) m->ext_js_n = MH_EXT_JS_MAX;
    m->ext_css_i = 0;
    m->ext_js_i = 0;
    m->ext_phase = 0;
    {
        fbcon_dbg("MYSTI: ext css=");
        char nb[16]; int nn=0,vv=m->ext_css_n; if(!vv)nb[nn++]='0'; while(vv){nb[nn++]='0'+vv%10;vv/=10;} while(nn)fbcon_dbg_char_(nb[--nn]);
        fbcon_dbg(" js=");
        nn=0;vv=m->ext_js_n; if(!vv)nb[nn++]='0'; while(vv){nb[nn++]='0'+vv%10;vv/=10;} while(nn)fbcon_dbg_char_(nb[--nn]);
        fbcon_dbg("\n");
        {
            int linkn = 0, ssn = 0, shetn = 0;
            for (int i = 0; i + 5 < len; i++) {
                char c1=body[i], c2=body[i+1], c3=body[i+2], c4=body[i+3], c5=body[i+4];
                if (c1=='<' && (c2=='l'||c2=='L') && (c3=='i'||c3=='I') && (c4=='n'||c4=='N') && (c5=='k'||c5=='K')) linkn++;
                if (c1=='s' && (c2=='r'||c2=='R') && (c3=='c'||c3=='C') && c4=='=') ssn++;
                if (i + 10 < len) {
                    if ((c1=='s'||c1=='S')&&(c2=='t'||c2=='T')&&(c3=='y'||c3=='Y')&&(c4=='l'||c4=='L')&&(c5=='e') &&
                        body[i+5]=='s'&&body[i+6]=='h'&&body[i+7]=='e'&&body[i+8]=='e'&&body[i+9]=='t') shetn++;
                }
            }
            fbcon_dbg("MYSTI: raw <link=");
            nn=0;vv=linkn; if(!vv)nb[nn++]='0'; while(vv){nb[nn++]='0'+vv%10;vv/=10;} while(nn)fbcon_dbg_char_(nb[--nn]);
            fbcon_dbg(" src==");
            nn=0;vv=ssn; if(!vv)nb[nn++]='0'; while(vv){nb[nn++]='0'+vv%10;vv/=10;} while(nn)fbcon_dbg_char_(nb[--nn]);
            fbcon_dbg(" stylesheet=");
            nn=0;vv=shetn; if(!vv)nb[nn++]='0'; while(vv){nb[nn++]='0'+vv%10;vv/=10;} while(nn)fbcon_dbg_char_(nb[--nn]);
            fbcon_dbg("\n");
        }
        {
            /* dump body/html tag snippets */
            for (int i = 0; i + 6 < len; i++) {
                if (body[i]=='<' && (body[i+1]=='b'||body[i+1]=='B') && (body[i+2]=='o'||body[i+2]=='O') && (body[i+3]=='d'||body[i+3]=='D') && (body[i+4]=='y'||body[i+4]=='Y') && (body[i+5]==' '||body[i+5]=='>'||body[i+5]=='\t'||body[i+5]=='\n')) {
                    fbcon_dbg("MYSTI: bodytag: ");
                    for (int k=0; k<120 && i+k < len && body[i+k] != '>'; k++) { char c=body[i+k]; if(c=='\n'||c=='\r') c=' '; char b[2]={c,0}; fbcon_dbg(b); }
                    fbcon_dbg("\n");
                    break;
                }
            }
            for (int i = 0; i + 6 < len; i++) {
                if (body[i]=='<' && (body[i+1]=='h'||body[i+1]=='H') && (body[i+2]=='t'||body[i+2]=='T') && (body[i+3]=='m'||body[i+3]=='M') && (body[i+4]=='l'||body[i+4]=='L') && (body[i+5]==' '||body[i+5]=='>'||body[i+5]=='\t'||body[i+5]=='\n')) {
                    fbcon_dbg("MYSTI: htmltag: ");
                    for (int k=0; k<120 && i+k < len && body[i+k] != '>'; k++) { char c=body[i+k]; if(c=='\n'||c=='\r') c=' '; char b[2]={c,0}; fbcon_dbg(b); }
                    fbcon_dbg("\n");
                    break;
                }
            }
        }
        {
            MHColor bc = css_lookup(MH_BODY, "", "background-color");
            MHColor hc = css_lookup(MH_HTML, "", "background-color");
            fbcon_dbg("MYSTI: css rules=");
            { char nb[16]; int nn=0,vv=css_rules(); if(!vv)nb[nn++]='0'; while(vv){nb[nn++]='0'+vv%10;vv/=10;} while(nn)fbcon_dbg_char_(nb[--nn]); }
            fbcon_dbg(" body-bg=0x");
            { char hb[2]; UINT32 v=bc; for(int s=28;s>=0;s-=4){int d=(v>>s)&0xF; hb[0]=(char)(d<10?'0'+d:'a'+d-10); hb[1]=0; fbcon_dbg(hb);} }
            fbcon_dbg(" html-bg=0x");
            { char hb[2]; UINT32 v=hc; for(int s=28;s>=0;s-=4){int d=(v>>s)&0xF; hb[0]=(char)(d<10?'0'+d:'a'+d-10); hb[1]=0; fbcon_dbg(hb);} }
            fbcon_dbg("\n");
        }
        for (int i = 0; i < m->ext_css_n && i < 4; i++) { fbcon_dbg("MYSTI: extcss "); fbcon_dbg(mh_ext_css_url(i)); fbcon_dbg("\n"); }
        for (int i = 0; i < m->ext_js_n && i < 4; i++) { fbcon_dbg("MYSTI: extjs "); fbcon_dbg(mh_ext_js_url(i)); fbcon_dbg("\n"); }
    }

    if (m->ext_css_n > 0) {
        m->ext_phase = 1;
        mysti_ext_start(m);
    } else if (m->ext_js_n > 0) {
        m->ext_phase = 2;
        mysti_ext_start(m);
    } else {
        mysti_run_scripts(m);
    }
    fbcon_dbg("MYSTI: after ext start phase=");
    { char nb[16]; int nn=0,vv=m->ext_phase; if(!vv)nb[nn++]='0'; while(vv){nb[nn++]='0'+vv%10;vv/=10;} while(nn)fbcon_dbg_char_(nb[--nn]); }
    fbcon_dbg(" loading=");
    { char nb[16]; int nn=0,vv=m->loading; if(!vv)nb[nn++]='0'; while(vv){nb[nn++]='0'+vv%10;vv/=10;} while(nn)fbcon_dbg_char_(nb[--nn]); }
    fbcon_dbg("\n");
}

static void mysti_ext_start(MystiState *m) {
    if (m->ext_phase == 1) {
        while (m->ext_css_i < m->ext_css_n) {
            const char *u = mh_ext_css_url(m->ext_css_i);
            if (u && u[0]) {
                char resolved[MYSTI_URL_MAX];
                mysti_resolve(m, u, resolved, (int)sizeof(resolved));
                fbcon_dbg("MYSTI: ext fetch css ");
                fbcon_dbg(resolved);
                fbcon_dbg("\n");
                if (resolved[0]) {
                    int n = 0;
                    while (resolved[n] && n < MYSTI_URL_MAX - 1) { m->pending[n] = resolved[n]; n++; }
                    m->pending[n] = 0;
                    m->loading = 1;
                    return;
                }
            }
            m->ext_css_i++;
        }
         
        mh_set_restyle(1);
        m->n = mh_parse(m->html, m->els, MH_ELEM_MAX, m->title, (int)sizeof(m->title));
        mh_set_restyle(0);
        m->dirty = 1;
        m->ext_phase = 0;
        m->ext_js_i = 0;
        if (m->ext_js_n > 0) { m->ext_phase = 2; mysti_ext_start(m); return; }
        mysti_run_scripts(m);
        return;
    }
    if (m->ext_phase == 2) {
        while (m->ext_js_i < m->ext_js_n) {
            const char *u = mh_ext_js_url(m->ext_js_i);
            if (u && u[0]) {
                char resolved[MYSTI_URL_MAX];
                mysti_resolve(m, u, resolved, (int)sizeof(resolved));
                if (resolved[0]) {
                    int n = 0;
                    while (resolved[n] && n < MYSTI_URL_MAX - 1) { m->pending[n] = resolved[n]; n++; }
                    m->pending[n] = 0;
                    m->loading = 1;
                    return;
                }
            }
            m->ext_js_i++;
        }
        m->ext_phase = 0;
        mysti_run_scripts(m);
        return;
    }
}

 
/* ---- image cache / async image fetch ---- */
#define MYSTI_IMG_MAX 12
typedef struct { char url[MYSTI_URL_MAX]; uint32_t *px; int w,h; int used,failed; } MystiImgCache;
static MystiImgCache g_mysti_imgs[MYSTI_IMG_MAX];
static volatile int g_mysti_img_busy = 0;
static volatile int g_mysti_img_done = 0;
static char g_mysti_img_url[MYSTI_URL_MAX];
static char *g_mysti_img_buf = 0;
static int g_mysti_img_len = 0;
static int g_mysti_img_rc = 0;
static uint32_t *g_mysti_img_px = 0;
static int g_mysti_img_w = 0, g_mysti_img_h = 0;

static MystiImgCache *mysti_img_find(const char *url){
    for(int i=0;i<MYSTI_IMG_MAX;i++) if(g_mysti_imgs[i].used && strcmp(g_mysti_imgs[i].url,url)==0) return &g_mysti_imgs[i];
    return 0;
}
static MystiImgCache *mysti_img_alloc_slot(const char *url){
    MystiImgCache *e=0;
    for(int i=0;i<MYSTI_IMG_MAX;i++) if(!g_mysti_imgs[i].used){ e=&g_mysti_imgs[i]; break; }
    if(!e) e=&g_mysti_imgs[0];
    if(e->px){ kfree(e->px); e->px=0; }
    memset(e,0,sizeof(*e));
    int n=0; while(url[n] && n<MYSTI_URL_MAX-1){ e->url[n]=url[n]; n++; } e->url[n]=0;
    e->used=1; return e;
}
static void mysti_img_thread(void *arg){
    (void)arg;
    char *buf=(char*)kzalloc(1024*1024);
    int len=0, rc=-1; uint32_t *px=0; int w=0,h=0;
    if(!buf){ g_mysti_img_rc=-99; g_mysti_img_done=1; g_mysti_img_busy=0; return; }
    if (g_mysti_img_url[0]=='h'&&g_mysti_img_url[1]=='t'&&g_mysti_img_url[2]=='t'&&g_mysti_img_url[3]=='p'&&g_mysti_img_url[4]=='s'&&g_mysti_img_url[5]==':')
        rc=https_get(g_mysti_img_url,buf,1024*1024,&len);
    else
        rc=http_get(g_mysti_img_url,buf,1024*1024,&len);
    if(rc==0 && len>0){
        Img im; if(img_decode(buf,len,&im)==0){ px=im.px; w=im.w; h=im.h; }
        else rc=-2;
    }
    kfree(buf);
    g_mysti_img_px=px; g_mysti_img_w=w; g_mysti_img_h=h; g_mysti_img_rc=rc; g_mysti_img_len=len;
    g_mysti_img_done=1; g_mysti_img_busy=0;
}
static void mysti_img_pump(MystiState *m){
    if(g_mysti_img_done){
        g_mysti_img_done=0;
        MystiImgCache *e=mysti_img_find(g_mysti_img_url);
        if(!e) e=mysti_img_alloc_slot(g_mysti_img_url);
        if(g_mysti_img_px && g_mysti_img_rc==0){ e->px=g_mysti_img_px; e->w=g_mysti_img_w; e->h=g_mysti_img_h; e->failed=0; }
        else { e->failed=1; if(g_mysti_img_px) kfree(g_mysti_img_px); }
        g_mysti_img_px=0;
        if(m) m->dirty=1;
    }
    if(g_mysti_img_busy) return;
    /* find first missing image */
    if(!m || !m->els) return;
    for(int i=0;i<m->n;i++){
        MhEl *e=&m->els[i];
        if(e->tag!=MH_IMG) continue;
        if(!e->src[0]) continue;
        char resolved[MYSTI_URL_MAX]; resolved[0]=0;
        mysti_resolve(m, e->src, resolved, (int)sizeof(resolved));
        if(!resolved[0]) continue;
        if(!(resolved[0]=='h'&&resolved[1]=='t'&&resolved[2]=='t'&&resolved[3]=='p')) continue;
        MystiImgCache *c=mysti_img_find(resolved);
        if(c && (c->px || c->failed)) continue;
        /* start fetch */
        int n=0; while(resolved[n] && n<MYSTI_URL_MAX-1){ g_mysti_img_url[n]=resolved[n]; n++; } g_mysti_img_url[n]=0;
        g_mysti_img_done=0; g_mysti_img_rc=0; g_mysti_img_px=0; g_mysti_img_w=g_mysti_img_h=0;
        g_mysti_img_busy=1;
        thread_create("mysti-img", mysti_img_thread, 0);
        return;
    }
}

/* Async page fetch: network I/O runs in a worker thread so the WM/UI never freezes. */
static volatile int g_mysti_fetch_busy = 0;
static volatile int g_mysti_fetch_done = 0;
static volatile int g_mysti_fetch_rc = 0;
static volatile int g_mysti_fetch_len = 0;
static volatile UINTN g_mysti_fetch_cap = 0;
static char g_mysti_fetch_url[MYSTI_URL_MAX];
static char g_mysti_fetch_url_out[MYSTI_URL_MAX];
static char *g_mysti_fetch_buf = 0;
static MystiState *g_mysti_fetch_owner = 0;

static void mysti_fetch_thread(void *arg) {
    (void)arg;
    char *buf = 0;
    UINTN cap = g_mysti_fetch_cap;
    if (cap == 0) cap = 256 * 1024;
    int rc = -1;
    int len = 0;
    /* view-source: prefix support */
    if (g_mysti_fetch_url[0]=='v'&&g_mysti_fetch_url[1]=='i'&&g_mysti_fetch_url[2]=='e'&&g_mysti_fetch_url[3]=='w'&&g_mysti_fetch_url[4]=='-'&&g_mysti_fetch_url[5]=='s'&&g_mysti_fetch_url[6]=='o'&&g_mysti_fetch_url[7]=='u'&&g_mysti_fetch_url[8]=='r'&&g_mysti_fetch_url[9]=='c'&&g_mysti_fetch_url[10]=='e'&&g_mysti_fetch_url[11]==':') {
        int i=0; const char *r=g_mysti_fetch_url+12; while(*r && i<MYSTI_URL_MAX-1) g_mysti_fetch_url[i++]=*r++; g_mysti_fetch_url[i]=0;
    }
    for (int attempt = 0; attempt < 2; attempt++) {
        buf = (char *)kzalloc(cap);
        if (!buf) { rc = -99; len = 0; break; }
        len = 0;
        if (g_mysti_fetch_url[0]=='h' && g_mysti_fetch_url[1]=='t' && g_mysti_fetch_url[2]=='t' && g_mysti_fetch_url[3]=='p' && g_mysti_fetch_url[4]=='s' && g_mysti_fetch_url[5]==':')
            rc = https_get(g_mysti_fetch_url, buf, (int)cap, &len);
        else
            rc = http_get(g_mysti_fetch_url, buf, (int)cap, &len);
        /* transient network failures: retry after a short pause */
        if (rc != 0 && rc != -99) {
            kfree(buf); buf = 0;
            thread_sleep_ms(150);
            continue;
        }
        /* Fallback: if HTTPS fails, try HTTP. */
        if (rc != 0 && g_mysti_fetch_url[0]=='h' && g_mysti_fetch_url[1]=='t' && g_mysti_fetch_url[2]=='t' && g_mysti_fetch_url[3]=='p' && g_mysti_fetch_url[4]=='s' && g_mysti_fetch_url[5]==':') {
            char httpu[MYSTI_URL_MAX]; int hi=0;
            httpu[hi++]='h'; httpu[hi++]='t'; httpu[hi++]='t'; httpu[hi++]='p'; httpu[hi++]=':';
            const char *rest = g_mysti_fetch_url + 6;
            while (*rest && hi < MYSTI_URL_MAX-1) httpu[hi++] = *rest++;
            httpu[hi]=0;
            len = 0;
            rc = http_get(httpu, buf, (int)cap, &len);
            if (rc == 0) {
                int n=0; while(httpu[n] && n<MYSTI_URL_MAX-1){ g_mysti_fetch_url_out[n]=httpu[n]; n++; } g_mysti_fetch_url_out[n]=0;
            }
        }
        if (rc == 0 && len > 0 && (UINTN)len >= cap - 2 && cap < 4 * 1024 * 1024) {
            kfree(buf); buf = 0; cap *= 2; continue;
        }
        break;
    }
    g_mysti_fetch_buf = buf;
    g_mysti_fetch_cap = cap;
    g_mysti_fetch_rc = rc;
    g_mysti_fetch_len = len;
    g_mysti_fetch_done = 1;
    g_mysti_fetch_busy = 0;
}

static void mysti_tick(Window *w) {
    MystiState *m = (MystiState *)w->state;
    if (!m) return;
    mysti_img_pump(m);

    if (m->url_edit) m->caret_on = (int)((pit_ticks() / 530) & 1);

    if (m->js_ctx && mysti_js_has_timers(m->js_ctx)) {
        mysti_js_set_now(mysti_now_ms());
        mysti_js_page_key(m, -1);
    }

    /* complete async fetch */
    if (g_mysti_fetch_done && g_mysti_fetch_owner == m) {
        g_mysti_fetch_done = 0;
        int rc = g_mysti_fetch_rc;
        int len = g_mysti_fetch_len;
        char *buf = g_mysti_fetch_buf;
        g_mysti_fetch_buf = 0;
        if (m->ext_phase == 0) m->net_cap = g_mysti_fetch_cap;
        /* if fallback changed URL, reflect it */
        if (g_mysti_fetch_url_out[0]) {
            int n=0; while(g_mysti_fetch_url_out[n] && n<MYSTI_URL_MAX-1){ m->pending[n]=g_mysti_fetch_url_out[n]; n++; } m->pending[n]=0;
            g_mysti_fetch_url_out[0]=0;
        }

        m->loading = 0;
        if (!buf && rc != 0) { mysti_msg(m, "out of memory"); return; }
        if (!buf) { mysti_msg(m, "out of memory"); return; }

        fbcon_dbg("MYSTI: fetch done rc="); {
            char rb[16]; int rn=0, rv=rc, neg=0; if(rv<0){neg=1;rv=-rv;} if(!rv)rb[rn++]='0'; while(rv){rb[rn++]='0'+rv%10;rv/=10;} if(neg) fbcon_dbg("-"); while(rn) fbcon_dbg_char_(rb[--rn]);
        }
        fbcon_dbg(" bytes="); {
            char nb[16]; int nn=0, vv=len<0?0:len; if(!vv)nb[nn++]='0'; while(vv){nb[nn++]='0'+vv%10;vv/=10;} while(nn) fbcon_dbg_char_(nb[--nn]);
        }
        fbcon_dbg("\n");

        if (m->ext_phase == 1) {
            if (rc == 0 && len > 0) css_parse(buf, len);
            kfree(buf);
            m->ext_css_i++;
            mysti_ext_start(m);
            return;
        }
        if (m->ext_phase == 2) {
            if (rc == 0 && len > 0) {
                static char gen[65536];
                int ol = 0; const char *e = 0;
                if (m->js_ctx) { mysti_js_ctx_destroy(m->js_ctx); m->js_ctx = 0; }
                long long ms = mysti_now_ms();
                mysti_js_set_clock(ms, (unsigned long long)ms * 6364136223846793005ULL + 1442695040888963407ULL);
                mysti_js_set_host(&g_mysti_host, m);
                mysti_js_set_log(mysti_js_log, m);
                int jrc = mysti_js_run_n(buf, len, gen, (int)sizeof gen, &ol, &e, &m->js_ctx);
                fbcon_dbg("MYSTI: ext script ");
                if (jrc != 0) { fbcon_dbg("failed: "); fbcon_dbg(e ? e : "?"); }
                else fbcon_dbg("ok");
                fbcon_dbg("\n");
                if (ol > 0) {
                    mh_svg_clear(); mh_grad_clear();
                    m->n = mh_parse(gen, m->els, MH_ELEM_MAX, m->title, (int)sizeof(m->title));
                    m->dirty = 1;
                }
            }
            kfree(buf);
            m->ext_js_i++;
            mysti_ext_start(m);
            return;
        }

        if (rc != 0 || len <= 0) {
            kfree(buf);
            if (rc == 0) { mysti_msg(m, "the server sent nothing"); }
            else {
                char msg[64]; int mi=0; const char *pfx="fetch failed ("; while(*pfx) msg[mi++]=*pfx++;
                int rv=rc; if(rv<0){ msg[mi++]='-'; rv=-rv; } char tmp[16]; int ti=0; if(rv==0) tmp[ti++]='0'; while(rv>0){ tmp[ti++]=('0'+(rv%10)); rv/=10; }
                while(ti--) msg[mi++]=tmp[ti]; msg[mi++]=')'; msg[mi]=0;
                mysti_msg(m, msg);
            }
            return;
        }

        { int n = 0; while (m->pending[n] && n < ED_PATH_MAX - 1) { m->path[n] = m->pending[n]; n++; }
          m->path[n] = 0; m->has_path = 1; }
        mysti_adopt(m, buf, len);
        mysti_msg(m, "loaded");
        return;
    }

    if (!m->loading) return;
    if (g_mysti_fetch_busy) return; /* already fetching */

    /* start async fetch */
    int n = 0; while (m->pending[n] && n < MYSTI_URL_MAX-1) { g_mysti_fetch_url[n]=m->pending[n]; n++; } g_mysti_fetch_url[n]=0;
    g_mysti_fetch_url_out[0] = 0;
    g_mysti_fetch_cap = (m->ext_phase == 0) ? m->net_cap : 512 * 1024;
    if (g_mysti_fetch_cap == 0) g_mysti_fetch_cap = 256 * 1024;
    g_mysti_fetch_owner = m;
    g_mysti_fetch_done = 0;
    g_mysti_fetch_rc = 0;
    g_mysti_fetch_len = 0;
    g_mysti_fetch_buf = 0;
    g_mysti_fetch_busy = 1;
    fbcon_dbg("MYSTI: fetch start "); fbcon_dbg(g_mysti_fetch_url); fbcon_dbg("\n");
    thread_create("mysti-net", mysti_fetch_thread, 0);
}

 
static void mysti_go(MystiState *m, const char *target, int push);

 
static int my_len(const char *s) { int n = 0; while (s[n]) n++; return n; }

 
static void my_sel(MystiState *m, int *a, int *f) {
    if (m->url_a <= m->url_f) { *a = m->url_a; *f = m->url_f; }
    else                     { *a = m->url_f; *f = m->url_a; }
}
static void my_del(MystiState *m, int from, int to) {
    if (from < 0) from = 0;
    if (to > my_len(m->url)) to = my_len(m->url);
    if (to <= from) return;
    for (int i = to; m->url[i]; i++) m->url[i] = m->url[i - (to - from)];
    m->url[from] = 0;
}
 
static void my_ins_n(MystiState *m, int at, const char *s, int sl) {
    int n = my_len(m->url);
    if (at < 0) at = 0;
    if (at > n) at = n;
    if (n + sl >= MYSTI_URL_MAX) return;          /* never write past the end */
    for (int i = n; i >= at + sl; i--) m->url[i] = m->url[i - sl];
    for (int i = 0; i < sl; i++) m->url[at + i] = s[i];
    m->url[n + sl] = 0;
}
static void my_ins(MystiState *m, int at, const char *s) {
    my_ins_n(m, at, s, my_len(s));
}
 
static void my_drop_sel(MystiState *m) { m->url_a = m->url_f = m->url_cur; }

 
static int mysti_is_url(const char *t) {
    if (!t) return 0;
    int i = 0;
    const char *a = "http://", *b = "https://";
    while (a[i] && t[i] && t[i] == a[i]) i++;
    if (a[i] == 0) return 1;
    i = 0;
    while (b[i] && t[i] && t[i] == b[i]) i++;
    return b[i] == 0;
}

 
static int mysti_looks_like_site(const char *t) {
    for (int i = 0; t[i]; i++) if (t[i] == ' ') return 0;

    int last_dot = -1, ndots = 0;
    for (int i = 0; t[i]; i++) {
        if (t[i] == '.') { last_dot = i; ndots++; }
    }
     
    if (ndots == 0) {
        int c = -1;
        for (int i = 0; t[i]; i++) if (t[i] == ':') c = i;
        if (c <= 0 || c < 2) return 0;
        if (!t[c+1]) return 0;
        for (int i = c + 1; t[i]; i++)
            if (t[i] < '0' || t[i] > '9') return 0;
        for (int i = 0; i < c; i++) {
            char ch = t[i];
            if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                  (ch >= '0' && ch <= '9') || ch == '.' || ch == '-')) return 0;
        }
        return 1;
    }

    if (last_dot <= 0 || ndots == 0) return 0;

     
    int seg = 0;
    for (int i = last_dot + 1; t[i]; i++) {
        char c = t[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if (c < 'a' || c > 'z') return 0;
        seg++;
    }
    if (seg < 2) return 0;

     
    if (last_dot < 2) return 0;
    for (int i = 0; i < last_dot; i++) {
        char c = t[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '/' ||
              c == ':' || c == '_' || c == '~')) return 0;
    }
    return 1;
}

 
static void mysti_search(MystiState *m, const char *q) {
    char url[MYSTI_URL_MAX];
    int o = 0;
     
    const char *pre = m->cfg_search == 1 ? "https://duckduckgo.com/?q="
                    : m->cfg_search == 2 ? "https://www.bing.com/search?q="
                    :                     "https://www.google.com/search?q=";
    while (pre[o] && o < (int)sizeof(url) - 2) { url[o] = pre[o]; o++; }
     
    for (int i = 0; q[i] && o < (int)sizeof(url) - 4; i++) {
        char c = q[i];
        if (c == ' ')            { url[o++] = '+';  continue; }
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_' || c == '~') {
            url[o++] = c; continue;
        }
        url[o++] = '%';
        url[o++] = "0123456789ABCDEF"[(unsigned char)c >> 4];
        url[o++] = "0123456789ABCDEF"[(unsigned char)c & 15];
    }
    url[o] = 0;
    mysti_go(m, url, 1);
}

 
 
static void mysti_fragment(MystiState *m, const char *frag, int push) {
    int e = mh_id_find(frag + 1);
    if (e < 0) {
         
        mysti_msg(m, "no such anchor");
        return;
    }
     
    m->anchor_go = 1;
    m->anchor_el = e;
    m->anchor_row = -1;
    mysti_msg(m, "anchor");

     
    int i = 0;
    while (m->path[i] && i < MYSTI_URL_MAX - 1) { m->url[i] = m->path[i]; i++; }
    for (int k = 0; frag[k] && i < MYSTI_URL_MAX - 1; k++, i++) m->url[i] = frag[k];
    m->url[i] = 0;
    (void)push;
}

static void mysti_go(MystiState *m, const char *raw, int push) {
    if (!raw || !raw[0]) return;
    char target[MYSTI_URL_MAX];
    {   int n = 0;
        while (raw[n] && n < MYSTI_URL_MAX - 1) { target[n] = raw[n]; n++; }
        target[n] = 0; }

    if (target[0] == '#') { mysti_fragment(m, target, push); return; }

     
    if (!mysti_is_url(target) && target[0] != '/' && mysti_looks_like_site(target)) {
        char full[MYSTI_URL_MAX];
        int o = 0;
        const char *pre = "https://";
        while (pre[o] && o < (int)sizeof(full) - 2) { full[o] = pre[o]; o++; }
        int k = 0;
        while (target[k] && o < (int)sizeof(full) - 1) { full[o] = target[k]; o++; k++; }
        full[o] = 0;
        int j = 0;
        while (full[j] && j < MYSTI_URL_MAX - 1) { target[j] = full[j]; j++; }
        target[j] = 0;
    }
     
    if (!mysti_is_url(target) && target[0] != '/') {
        char q[MYSTI_URL_MAX];
        { int n = 0;
          while (target[n] && n < MYSTI_URL_MAX - 1) { q[n] = target[n]; n++; }
          q[n] = 0; }
        mysti_search(m, q);
        return;
    }

    if (push && m->has_path && m->path[0] && strcmp(m->path, target) != 0) {
        if (m->cur >= 0 && m->cur < MYSTI_TAB_MAX) {
            MystiTab *t = &m->tab[m->cur];
             
            if (t->nback >= MYSTI_HIST_MAX) {
                for (int i = 1; i < t->nback; i++)
                    memcpy(t->back[i-1], t->back[i], ED_PATH_MAX);
                t->nback--;
            }
            int k = 0;
            while (m->path[k] && k < ED_PATH_MAX - 1) { t->back[t->nback][k] = m->path[k]; k++; }
            t->back[t->nback][k] = 0;
            t->nback++;
            t->nfwd = 0;           
        }
    }
    int i = 0;
    while (target[i] && i < MYSTI_URL_MAX - 1) { m->url[i] = target[i]; i++; }
    m->url[i] = 0;

    if (mysti_is_url(target)) {
         
        mysti_ext_free(m);
        { int n = 0;
          while (target[n] && n < MYSTI_URL_MAX - 1) { m->pending[n] = target[n]; n++; }
          m->pending[n] = 0; }
        m->loading = 1;
        return;
    }
    mysti_load(m, target);
}

 
static void mysti_tab_out(MystiState *m) {
    if (!m->tab || m->cur < 0 || m->cur >= MYSTI_TAB_MAX) return;
    MystiTab *t = &m->tab[m->cur];
    int i = 0;
    while (m->path[i] && i < ED_PATH_MAX - 1) { t->path[i] = m->path[i]; i++; }
    t->path[i] = 0;
    i = 0;
    while (m->title[i] && i < 79) { t->title[i] = m->title[i]; i++; }
    t->title[i] = 0;
    t->html = m->html;      m->html = 0;
    t->html_len = m->html_len;
    t->els  = m->els;       m->els  = 0;
    t->n    = m->n;
    t->top  = m->top;
}

static void mysti_tab_in(MystiState *m) {
    if (!m->tab || m->cur < 0 || m->cur >= MYSTI_TAB_MAX) return;
    MystiTab *t = &m->tab[m->cur];
    int i = 0;
    while (t->path[i] && i < ED_PATH_MAX - 1) { m->path[i] = t->path[i]; i++; }
    m->path[i] = 0;
    i = 0;
    while (t->title[i] && i < 79) { m->title[i] = t->title[i]; i++; }
    m->title[i] = 0;
    m->html = t->html;      t->html = 0;
    m->html_len = t->html_len;
    m->els  = t->els;       t->els  = 0;
    m->n    = t->n;
    m->top  = t->top;
    m->dirty = 1;
}

static void mysti_tab_select(MystiState *m, int idx) {
    if (idx < 0 || idx >= m->ntab || idx == m->cur) return;
    mysti_tab_out(m);
    m->cur = idx;
    mysti_tab_in(m);
     
    int i = 0;
    while (m->path[i] && i < MYSTI_URL_MAX - 1) { m->url[i] = m->path[i]; i++; }
    m->url[i] = 0;
    m->url_edit = 0;
}

static void mysti_tab_new(MystiState *m) {
    if (m->ntab >= MYSTI_TAB_MAX) { mysti_msg(m, "too many tabs"); return; }
    mysti_tab_out(m);

     
    m->has_path  = 0;
    m->path[0]   = 0;
    m->title[0]  = 0;
    m->top       = 0;
    m->n         = 0;
    m->html_len  = 0;
    m->nrun      = 0;
    m->link_i = -1; m->link_a = -1;   /* the link cursor is per page */
    m->link_i    = -1;
    m->link_a    = -1;
    m->anchor_go = 0; m->anchor_el = -1; m->anchor_row = -1;

    m->ntab++;
    m->cur = m->ntab - 1;
    m->url[0] = 0;
     
    m->url_edit = 1;
    m->url_cur = 0;
    m->url_a = 0; m->url_f = 0;
    mysti_msg(m, "type a path or URL in the bar above");
}

static void mysti_tab_close(MystiState *m, int idx) {
    if (idx < 0 || idx >= m->ntab) return;
    if (m->ntab == 1) { mysti_msg(m, "the last tab stays open"); return; }
    if (idx == m->cur) mysti_tab_out(m);

    MystiTab *t = &m->tab[idx];
    if (t->html) kfree(t->html);
    if (t->els)  kfree(t->els);
    for (int k = idx + 1; k < m->ntab; k++) m->tab[k-1] = m->tab[k];
    m->ntab--;

    if (m->cur == idx) {
        m->cur = m->ntab - 1;
        if (m->cur < 0) m->cur = 0;
        mysti_tab_in(m);
    } else if (m->cur > idx) {
        m->cur--;
    }
    int i = 0;
    while (m->path[i] && i < MYSTI_URL_MAX - 1) { m->url[i] = m->path[i]; i++; }
    m->url[i] = 0;
    m->dirty = 1;
}

static void mysti_back(MystiState *m) {
    if (m->cur < 0 || m->cur >= MYSTI_TAB_MAX) return;
    MystiTab *t = &m->tab[m->cur];
    if (!t->nback) { mysti_msg(m, "no history"); return; }
     
    if (t->nfwd < MYSTI_HIST_MAX) {
        int k = 0;
        while (m->path[k] && k < ED_PATH_MAX - 1) { t->fwd[t->nfwd][k] = m->path[k]; k++; }
        t->fwd[t->nfwd][k] = 0;
        t->nfwd++;
    }
    t->nback--;
    mysti_go(m, t->back[t->nback], 0);
}

static void mysti_fwd(MystiState *m) {
    if (m->cur < 0 || m->cur >= MYSTI_TAB_MAX) return;
    MystiTab *t = &m->tab[m->cur];
    if (!t->nfwd) { mysti_msg(m, "nothing ahead"); return; }
    if (t->nback < MYSTI_HIST_MAX) {
        int k = 0;
        while (m->path[k] && k < ED_PATH_MAX - 1) { t->back[t->nback][k] = m->path[k]; k++; }
        t->back[t->nback][k] = 0;
        t->nback++;
    }
    t->nfwd--;
    mysti_go(m, t->fwd[t->nfwd], 0);
}

static int mysti_can_back(MystiState *m) {
    return m->tab && m->cur >= 0 && m->cur < MYSTI_TAB_MAX && m->tab[m->cur].nback > 0;
}
static int mysti_can_fwd(MystiState *m) {
    return m->tab && m->cur >= 0 && m->cur < MYSTI_TAB_MAX && m->tab[m->cur].nfwd > 0;
}

 

 
 
#define MY_MENU_SEP  (-1)           
#define MY_MENU_BACK 0
#define MY_MENU_FWD  1
#define MY_MENU_RELOAD 2
#define MY_MENU_NEWTAB 3
#define MY_MENU_CLOSETAB 4
#define MY_MENU_OPEN 5
#define MY_MENU_SOURCE 6
#define MY_MENU_TOP 7
#define MY_MENU_SETTINGS 10
#define MY_MENU_SAVE 11
#define MY_MENU_INSPECT 12
#define MY_MENU_N    15            /* ROWS, separators included */

#define MY_MENU_NEWTAB_LNK 8
#define MY_MENU_COPYADDR   9      /* link menu: copy the target               */
#define MY_MENU_INSPECT_LNK 13

typedef struct { const char *label, *hint; int id; } MyMenuRow;

 
typedef struct { int n; const MyMenuRow *row; } MyMenu;
static const MyMenuRow MENU_PAGE[MY_MENU_N] = {
    { "Back",            "Alt+Left",  MY_MENU_BACK      },
    { "Forward",         "Alt+Right", MY_MENU_FWD       },
    { "Reload",          "F5",        MY_MENU_RELOAD    },
    { 0,                 0,          MY_MENU_SEP       },
    { "New tab",         "Ctrl+T",    MY_MENU_NEWTAB    },
    { "Close tab",       "Ctrl+W",    MY_MENU_CLOSETAB  },
    { 0,                 0,          MY_MENU_SEP       },
    { "Open a file...",  "Ctrl+O",    MY_MENU_OPEN      },
    { "Save page...",    "Ctrl+S",    MY_MENU_SAVE      },
    { "View the source", "",          MY_MENU_SOURCE    },
    { 0,                 0,          MY_MENU_SEP       },
    { "Back to the top", "Home",      MY_MENU_TOP       },
    { 0,                 0,          MY_MENU_SEP       },
    { "Settings",        "",          MY_MENU_SETTINGS },
};
#define MY_MENU_LINK_N 5
static const MyMenuRow MENU_LINK[MY_MENU_LINK_N] = {
    { "Open in new tab", "Ctrl+Click", MY_MENU_NEWTAB_LNK },
    { 0,                 0,            MY_MENU_SEP        },
    { "Copy the address","",           MY_MENU_COPYADDR   },
    { "Open a file...",  "Ctrl+O",     MY_MENU_OPEN       },
};
static const MyMenu MY_MENUS[3] = {
    { 0, 0 },
    { MY_MENU_N,      MENU_PAGE },
    { MY_MENU_LINK_N, MENU_LINK },
};
 
static const MyMenu *my_menu(MystiState *m) {
    return (m->menu >= 1 && m->menu <= 2) ? &MY_MENUS[m->menu] : 0;
}

 
static int my_menu_enabled(MystiState *m, int row) {
    const MyMenu *M = my_menu(m);
    if (!M || row < 0 || row >= M->n) return 0;
    switch (M->row[row].id) {
        case MY_MENU_BACK:     return mysti_can_back(m);
        case MY_MENU_FWD:      return mysti_can_fwd(m);
        case MY_MENU_CLOSETAB: return m->ntab > 1;
        default:               return 1;
    }
}
 
static int my_menu_step(MystiState *m, int from, int dir) {
    const MyMenu *M = my_menu(m);
    if (!M) return from;
    for (int k = 1; k <= M->n; k++) {
        int i = from + dir * k;
        if (i < 0 || i >= M->n) return from;
        if (M->row[i].id != MY_MENU_SEP) return i;
    }
    return from;
}
#define MY_MENU_ITEM_H 15
#define MY_MENU_SEP_H  7

 
static int my_menu_h(const MyMenu *M) {
    int h = 8;
    for (int i = 0; i < M->n; i++)
        h += (M->row[i].id == MY_MENU_SEP) ? MY_MENU_SEP_H : MY_MENU_ITEM_H;
    return h;
}
static int my_menu_w(const MyMenu *M) {
    int w = 0;
    for (int i = 0; i < M->n; i++) {
        if (M->row[i].id == MY_MENU_SEP) continue;
        int lw = gfx_string_width(M->row[i].label, 1);
        int hw = M->row[i].hint[0] ? gfx_string_width(M->row[i].hint, 1) + 18 : 0;
        if (lw + hw > w) w = lw + hw;
    }
    return w + 28;
}
 
static int my_menu_rowy(const MyMenu *M, int i, int top) {
    int y = top + 4;
    for (int k = 0; k < i; k++)
        y += (M->row[k].id == MY_MENU_SEP) ? MY_MENU_SEP_H : MY_MENU_ITEM_H;
    return y;
}
static void mysti_menu_draw(MystiState *m, int cx, int cy, int cw, int ch);
static void mysti_menu_run(Window *w, int pick);

 

 
static int svg_cos(int tenths_deg) {
     
    int x = tenths_deg % 36000;
    if (x < 0) x += 36000;
    /* reduce to 0..9000 */
    int sign = 1;
    if (x > 27000) { x = 36000 - x; }
    else if (x > 18000) { x = x - 18000; sign = -1; }
    else if (x > 9000)  { x = 18000 - x; sign = -1; }
     
    long xx = (long)x * x;
    long r = 65536 - xx / 2 + xx * xx / (24 * 65536 * 65536 / 65536);
    return (int)(sign * r / 65536 * 65536 / 65536);
}

static int svg_sin(int tenths_deg) {
    return svg_cos(tenths_deg - 9000);
}

 
static void svg_circle_outline(int cx, int cy, int r, UINT32 c) {
    if (r < 0) return;
    int x = r, y = 0, err = 1 - r;
    while (x >= y) {
        gfx_put_pixel(cx + x, cy + y, c); gfx_put_pixel(cx + y, cy + x, c);
        gfx_put_pixel(cx - y, cy + x, c); gfx_put_pixel(cx - x, cy + y, c);
        gfx_put_pixel(cx - x, cy - y, c); gfx_put_pixel(cx - y, cy - x, c);
        gfx_put_pixel(cx + y, cy - x, c); gfx_put_pixel(cx + x, cy - y, c);
        y++;
        if (err < 0) err += 2 * y + 1;
        else { x--; err += 2 * (y - x) + 1; }
    }
}

 
static void svg_ellipse_outline(int cx, int cy, int rx, int ry, UINT32 c) {
    if (rx <= 0 || ry <= 0) return;
    int steps = rx > ry ? rx * 4 : ry * 4;
    for (int i = 0; i <= steps; i++) {
        int t = i * 360 / steps;
        int rad = t * 31416 / 18000;
        int ex = (int)((long)rx * svg_cos(rad / 100));
        int ey = (int)((long)ry * svg_sin(rad / 100));
        gfx_put_pixel(cx + ex, cy + ey, c);
    }
}

static void svg_draw_shape(const MhSvgShape *sh, int ox, int oy,
                           int scx, int scy, int vbx, int vby) {
    int x0 = ox + (((sh->x - vbx) * scx) >> 16);
    int y0 = oy + (((sh->y - vby) * scy) >> 16);
    int w  = (sh->w  * scx) >> 16;
    int h  = (sh->h  * scy) >> 16;
    int cx = ox + (((sh->cx - vbx) * scx) >> 16);
    int cy = oy + (((sh->cy - vby) * scy) >> 16);
    int r  = (sh->r  * scx) >> 16;
    int rx = (sh->rx * scx) >> 16;
    int ry = (sh->ry * scy) >> 16;
    int sw = sh->sw ? sh->sw : 1;
    int alpha = sh->opacity;

    switch (sh->type) {
    case MH_SVG_RECT:
        if (sh->fill) gfx_fill_rect(x0, y0, w, h, sh->fill);
        if (sh->stroke) {
            for (int i = 0; i < sw; i++) {
                gfx_fill_rect(x0, y0 + i, w, 1, sh->stroke);
                gfx_fill_rect(x0, y0 + h - 1 - i, w, 1, sh->stroke);
                gfx_fill_rect(x0 + i, y0, 1, h, sh->stroke);
                gfx_fill_rect(x0 + w - 1 - i, y0, 1, h, sh->stroke);
            }
        }
        break;
    case MH_SVG_CIRCLE:
        if (sh->fill) gfx_fill_circle(cx, cy, r, sh->fill);
        if (sh->stroke) {
            for (int i = 0; i < sw && r - i > 0; i++)
                svg_circle_outline(cx, cy, r - i, sh->stroke);
        }
        break;
    case MH_SVG_ELLIPSE:
        if (sh->fill) gfx_fill_ellipse(cx, cy, rx, ry, sh->fill);
        if (sh->stroke) {
            for (int i = 0; i < sw; i++)
                svg_ellipse_outline(cx, cy, rx, ry, sh->stroke);
        }
        break;
    case MH_SVG_LINE: {
        int x1 = ox + (((sh->x1 - vbx) * scx) >> 16);
        int y1 = oy + (((sh->y1 - vby) * scy) >> 16);
        int dx = x1 - x0, dy = y1 - y0;
        int ix = dx < 0 ? -1 : 1, iy = dy < 0 ? -1 : 1;
        dx = dx < 0 ? -dx : dx; dy = dy < 0 ? -dy : dy;
        int err = dx - dy;
        int x = x0, y = y0;
        if (sh->stroke) {
            for (;;) {
                for (int sy2 = 0; sy2 < sw; sy2++)
                    for (int sx2 = 0; sx2 < sw; sx2++)
                        gfx_put_pixel(x + sx2, y + sy2, sh->stroke);
                if (x == x1 && y == y1) break;
                int e2 = 2 * err;
                if (e2 > -dy) { err -= dy; x += ix; }
                if (e2 <  dx) { err += dx; y += iy; }
            }
        }
        break;
    }
    case MH_SVG_TEXT: {
        if (!sh->text) break;
        int fs = sh->fs > 0 ? sh->fs : 16;
        int sc = fs / 8; if (sc < 1) sc = 1;
        gfx_draw_string_scaled(sh->text, x0, y0, sc, sh->fill ? sh->fill : RGB(0,0,0));
        break;
    }
    default:
        break;
    }
}

static void mysti_draw_svg(MystiState *m, int cx, int cy, int cw, int ch) {
    for (int i = 0; i < mh_svg_count(); i++) {
        const MhSvgDoc *d = &g_mh_svg[i];
        if (!d->n) continue;
         
        int scx, scy, ox, oy;
        if (d->vbw > 0 && d->vbh > 0) {
            int sx = (cw << 16) / d->vbw;
            int sy = (ch << 16) / d->vbh;
            scx = sy < sx ? sy : sx;
            scy = scx;
            ox = (cw  - ((d->vbw * scx) >> 16)) / 2;
            oy = (ch  - ((d->vbh * scy) >> 16)) / 2;
        } else {
            scx = 1 << 16;
            scy = 1 << 16;
            ox = 0; oy = 0;
        }
        for (int j = 0; j < d->n; j++) {
            const MhSvgShape *sh = &d->sh[j];
             
            svg_draw_shape(sh, cx + ox + ((sh->tx * scx) >> 16),
                           cy + oy + ((sh->ty * scy) >> 16),
                           scx, scy, d->vbx, d->vby);
        }
    }
}

 
#define MYSTI_TAB_H  32
#define MYSTI_TOOL_H 44
#define MYSTI_BTN_W  32

 
static UINT32 ui_shade(UINT32 c, int amt) {
    int r = (int)((c >> 16) & 255), g = (int)((c >> 8) & 255), b = (int)(c & 255);
    r += amt; g += amt; b += amt;
    if (r < 0) r = 0; else if (r > 255) r = 255;
    if (g < 0) g = 0; else if (g > 255) g = 255;
    if (b < 0) b = 0; else if (b > 255) b = 255;
    return RGB(r, g, b);
}

 
static void ui_round_outline(int x, int y, int w, int h, int r,
                             UINT32 edge, UINT32 fill) {
    gfx_fill_rounded_rect(x, y, w, h, r, edge);
    gfx_fill_rounded_rect(x + 1, y + 1, w - 2, h - 2, r > 1 ? r - 1 : 1, fill);
}

 
static void ui_btn(int x, int y, int s, int hover, UINT32 bg, UINT32 plate) {
    (void)bg;
    if (hover) gfx_fill_rounded_rect(x, y, s, s, s / 2, plate);
}

 

 
static void ic_poly(const int *px, const int *py, int n, UINT32 col) {
    int miny = 1 << 30, maxy = -(1 << 30);
    for (int i = 0; i < n; i++) {
        if (py[i] < miny) miny = py[i];
        if (py[i] > maxy) maxy = py[i];
    }
    for (int y = miny; y <= maxy; y++) {
        int xs[40], nx = 0;
        for (int i = 0; i < n; i++) {
            int a = i, b = (i + 1) % n;
            int ya = py[a], yb = py[b];
            if ((ya <= y && yb > y) || (yb <= y && ya > y)) {
                if (nx < 40)
                    xs[nx++] = px[a] + (int)((long long)(px[b] - px[a]) * (y - ya) / (yb - ya));
            }
        }
        for (int i = 1; i < nx; i++) {
            int k = xs[i], j = i - 1;
            while (j >= 0 && xs[j] > k) { xs[j + 1] = xs[j]; j--; }
            xs[j + 1] = k;
        }
        for (int i = 0; i + 1 < nx; i += 2)
            if (xs[i + 1] > xs[i]) gfx_fill_rect(xs[i], y, xs[i + 1] - xs[i], 1, col);
    }
}

 
static void ic_line(int x0, int y0, int x1, int y1, int th, UINT32 col) {
    int ax = x1 - x0, ay = y1 - y0;
    int steps = (ax < 0 ? -ax : ax) > (ay < 0 ? -ay : ay) ? (ax < 0 ? -ax : ax)
                                                          : (ay < 0 ? -ay : ay);
    if (steps < 1) steps = 1;
    int half = th / 2;
    for (int i = 0; i <= steps; i++) {
        int x = x0 + ax * i / steps, y = y0 + ay * i / steps;
        gfx_fill_rect(x - half, y - half, th, th, col);
    }
}

static void ic_ring(int cx, int cy, int r, int th, UINT32 col) {
    int outer = (r + th / 2) * (r + th / 2);
    int inner = (r - th / 2) * (r - th / 2);
    if (inner < 0) inner = 0;
    for (int y = -r - th; y <= r + th; y++)
        for (int x = -r - th; x <= r + th; x++) {
            int d = x * x + y * y;
            if (d <= outer && d >= inner) gfx_fill_rect(cx + x, cy + y, 1, 1, col);
        }
}

 
static void ic_chev(int cx, int cy, int sz, int dir, UINT32 col) {
    int h = sz / 2;
    if (h < 2) h = 2;
    if (dir == 0 || dir == 1) {
        int s = dir ? 1 : -1;
        ic_line(cx + s * h, cy - h, cx, cy, 2, col);
        ic_line(cx, cy, cx + s * h, cy + h, 2, col);
    } else {
        int s = (dir == 3) ? 1 : -1;
        ic_line(cx - h, cy + s * h, cx, cy, 2, col);
        ic_line(cx, cy, cx + h, cy + s * h, 2, col);
    }
}

 
static void ic_reload(int cx, int cy, int sz, UINT32 col) {
    int r = sz / 2 - 2;
    if (r < 3) r = 3;
    int outer = (r + 1) * (r + 1), inner = (r - 2) * (r - 2);
    if (inner < 0) inner = 0;
    for (int y = -r - 2; y <= r + 2; y++)
        for (int x = -r - 2; x <= r + 2; x++) {
            int d = x * x + y * y;
            if (d > outer || d < inner) continue;
            if (x >= 0 && y <= -1) continue;            /* the gap */
            gfx_fill_rect(cx + x, cy + y, 1, 1, col);
        }
    {
        int p[3], q[3];
        p[0] = cx + r + 2; q[0] = cy - r + 1;           /* the point */
        p[1] = cx + r - 5; q[1] = cy - r - 4;           /* above     */
        p[2] = cx + r - 5; q[2] = cy - r + 4;           /* below     */
        ic_poly(p, q, 3, col);
    }
}

static void ic_home(int cx, int cy, int sz, UINT32 col, UINT32 cut) {
    int w = sz / 2, roof = sz / 2 - 1;
    int p[3], q[3];
    p[0] = cx;         q[0] = cy - roof;
    p[1] = cx - w - 1; q[1] = cy - 1;
    p[2] = cx + w + 1; q[2] = cy - 1;
    ic_poly(p, q, 3, col);
    gfx_fill_rect(cx - w, cy - 1, sz, roof, col);
    gfx_fill_rect(cx - 2, cy + roof - 4, 4, 5, cut);    /* the door */
}

static void ic_search(int cx, int cy, int sz, UINT32 col) {
    int r = sz / 2 - 3;
    if (r < 2) r = 2;
    ic_ring(cx, cy, r, 2, col);
    ic_line(cx + r - 1, cy + r - 1, cx + r + 3, cy + r + 3, 2, col);
}

static void ic_close(int cx, int cy, int sz, UINT32 col) {
    int h = sz / 2;
    if (h < 2) h = 2;
    ic_line(cx - h, cy - h, cx + h, cy + h, 2, col);
    ic_line(cx + h, cy - h, cx - h, cy + h, 2, col);
}

static void ic_plus(int cx, int cy, int sz, UINT32 col) {
    int h = sz / 2;
    if (h < 2) h = 2;
    ic_line(cx - h, cy, cx + h, cy, 2, col);
    ic_line(cx, cy - h, cx, cy + h, 2, col);
}

 
static void ic_lock(int cx, int cy, int sz, UINT32 col) {
    int bw = sz - 6, bh = sz / 2;
    if (bw < 5) bw = 5;
    ic_ring(cx, cy - 3, sz / 2 - 3, 2, col);
    gfx_fill_rect(cx - sz / 2 + 1, cy - 3, sz - 2, 5, col);   /* knock out the lower half */
    gfx_fill_rounded_rect(cx - bw / 2, cy - 2, bw, bh, 2, col);
}

 
static void ic_globe(int cx, int cy, int sz, UINT32 col) {
    int r = sz / 2 - 1;
    if (r < 3) r = 3;
    ic_ring(cx, cy, r, 2, col);
    gfx_fill_rect(cx - r, cy - 1, r * 2 + 1, 2, col);
    for (int y = -r; y <= r; y++) {
        int half = r * r - y * y;
        if (half < 0) continue;
        int x = 0;
        while (x * x * 9 < half && x < r) x++;     /* 9 = (1/0.333)^2 */
        gfx_fill_rect(cx - x, cy + y, 1, 1, col);
        gfx_fill_rect(cx + x, cy + y, 1, 1, col);
    }
}

static void ic_star(int cx, int cy, int sz, UINT32 col) {
     
    static const int OUT[5][2] = { {0,-100},{95,-31},{59,81},{-59,81},{-95,-31} };
    static const int INN[5][2] = { {22,-31},{36,12},{0,38},{-36,12},{-22,-31} };
    int px[10], py[10], r = sz / 2;
    if (r < 3) r = 3;
    for (int i = 0; i < 5; i++) {
        px[i * 2]     = cx + OUT[i][0] * r / 100;
        py[i * 2]     = cy + OUT[i][1] * r / 100;
        px[i * 2 + 1] = cx + INN[i][0] * r / 100;
        py[i * 2 + 1] = cy + INN[i][1] * r / 100;
    }
    ic_poly(px, py, 10, col);
}

 
static void ic_gear(int cx, int cy, int sz, UINT32 col, UINT32 cut) {
    int r = sz / 2 - 2;
    if (r < 3) r = 3;
    ic_ring(cx, cy, r, 2, col);
    gfx_fill_circle(cx, cy, r - 3, col);
    gfx_fill_circle(cx, cy, r / 3, cut);         /* the bore */
    static const int T[8][2] = { {100,0},{71,71},{0,100},{-71,71},
                                 {-100,0},{-71,-71},{0,-100},{71,-71} };
    for (int i = 0; i < 8; i++) {
        int x = cx + T[i][0] * (r + 2) / 100, y = cy + T[i][1] * (r + 2) / 100;
        gfx_fill_rect(x - 2, y - 2, 4, 4, col);
    }
}

 
static int mysti_theme_index(void) {
    const Theme *c = theme_current();
    int n = theme_count();
    if (n < 1) n = 1;
    for (int i = 0; i < n; i++) if (theme_at(i) == c) return i;
    return 0;
}

 
static void mysti_home(MystiState *m) {
     
    {
        char u[MYSTI_URL_MAX];
         
        if (sysconf_get("mysti_url", u, (int)sizeof(u)) > 0 && u[0]) {
            mysti_go(m, u, 1);
            return;
        }
    }
    if (m->cfg_home == 1) { mysti_go(m, "/MYSTI/WELCOME.HTML", 1); return; }
    m->has_path = 0;
    m->path[0]  = 0;
    m->url[0]   = 0;
    m->title[0] = 0;
    m->top      = 0;
    m->nrun     = 0;
    m->link_i = -1; m->link_a = -1;   /* the link cursor is per page */
    m->anchor_go = 0; m->anchor_el = -1; m->anchor_row = -1;
     
    m->url_edit = 1;
    m->url_cur = 0;
    m->url_a = 0; m->url_f = 0;
}

 
static void mysti_set_win(Window *w, MystiState *m, int on) {
    const Theme *T = theme_current();
    int sw = gfx_width(), sh = gfx_height();
    if (on && !m->maximised) {
        m->sav_x = w->x; m->sav_y = w->y;
        m->sav_w = w->w; m->sav_h = w->h;
        w->x = 0;
        w->y = T->titlebar_height;
        w->w = sw;
        w->h = sh - w->y;
        if (w->h < 160) w->h = 160;
        m->maximised = 1;
    } else if (!on && m->maximised) {
        w->x = m->sav_x; w->y = m->sav_y;
        w->w = m->sav_w; w->h = m->sav_h;
        if (w->x + w->w > sw) w->w = sw - w->x;
        if (w->y + w->h > sh) w->h = sh - w->y;
        if (w->w < 220) w->w = 220;
        if (w->h < 120) w->h = 120;
        m->maximised = 0;
    }
}

 

static void mysti_chrome(MystiState *m, int cx, int cy, int cw, int ch) {
    const Theme *T = theme_current();
    (void)ch;
    m->chrome_h = MYSTI_TAB_H + MYSTI_TOOL_H;

     
    m->r_back = m->r_fwd = m->r_reload = m->r_home = (Rect){0,0,0,0,0};
    m->r_url  = m->r_newtab = m->r_src = (Rect){0,0,0,0,0};
    m->r_max  = m->r_gear   = (Rect){0,0,0,0,0};

    UINT32 strip  = ui_shade(T->panel_bg, -30);
    UINT32 tool   = T->panel_bg;
    UINT32 tab_on = ui_shade(T->panel_bg, 10);
    UINT32 tab_off= ui_shade(T->panel_bg, -46);
    UINT32 bd     = T->panel_bd;
    UINT32 fg     = T->panel_text;
    UINT32 dim    = T->panel_text_dim;
    UINT32 page   = T->win_bg;
    UINT32 accent = T->accent;
    UINT32 plate  = ui_shade(T->panel_bg, -32);

    int lx = m->mx - cx, ly = m->my - cy;   /* the pointer, client-relative */

     
    gfx_fill_rect(cx, cy, cw, MYSTI_TAB_H, strip);

     
    int right_room = 3 * (MYSTI_BTN_W + 2) + 24;
    int ntab = m->ntab;
    if (ntab < 1) ntab = 1;
    if (ntab > MYSTI_TAB_MAX) ntab = MYSTI_TAB_MAX;
    int tw = 208;
    {   int avail = cw - 16 - right_room - 26;
        if (avail < 80) avail = 80;
        int fit = avail / ntab - 4;
        if (fit < tw) tw = fit;
    }
    if (tw < 68) tw = 68;

    for (int i = 0; i < m->ntab && i < MYSTI_TAB_MAX; i++) {
        int tx = cx + 6 + i * (tw + 4);
        int ty = cy + 3;
        int th = MYSTI_TAB_H - 3;
        int active = (i == m->cur);
        int hov = (!active && m->hover_tab == i);
        UINT32 fill = active ? tab_on : (hov ? ui_shade(tab_off, 26) : tab_off);

        m->r_tab[i]  = (Rect){tx - cx, ty - cy, tw, th, i};
        m->r_tabx[i] = (Rect){tx - cx + tw - 22, ty - cy + (th - 16) / 2, 18, 18, i};

         
        gfx_fill_rounded_rect(tx, ty, tw, th, 8, fill);
        gfx_fill_rect(tx, ty + th - 8, tw, 8, fill);

         
        if (active) gfx_fill_rect(tx + 8, ty + th - 3, tw - 16, 2, accent);

         
        ic_globe(tx + 13, ty + th / 2 - 1, 12, active ? ui_shade(fg, -30) : dim);

        {
            const char *t = m->tab[i].title[0] ? m->tab[i].title : "(new tab)";
            int room = (tw - 50) / FONT_ADV;
            if (room < 3) room = 3;
            int n = 0;
            while (t[n] && n < room) n++;
            char label[64];
            if (n > 63) n = 63;
            for (int k = 0; k < n; k++) label[k] = t[k];
            label[n] = 0;
            gfx_draw_string(label, tx + 24, ty + th / 2 - 4, active ? fg : dim);
        }

         
        if ((active || hov) && m->ntab > 1) {
            int hcx = rect_hit(m->r_tabx[i], lx, ly);
            if (hcx) gfx_fill_rounded_rect(tx + tw - 23, ty + (th - 18) / 2, 18, 18, 4,
                                           ui_shade(tab_off, 40));
            ic_close(tx + tw - 14, ty + th / 2 - 1, 10, dim);
        }
    }

     
    {
        int bx = cx + 6 + m->ntab * (tw + 4) + 4;
        int by = cy + 5, bs = MYSTI_TAB_H - 10;
        if (bx + bs < cx + cw - right_room) {
            ui_btn(bx, by, bs, rect_hit(m->r_newtab, lx, ly), strip, plate);
            ic_plus(bx + bs / 2, by + bs / 2, 11, fg);
            m->r_newtab = (Rect){bx - cx, by - cy, bs, bs, 0};
        }
    }

     
    {
        int s = MYSTI_TAB_H - 10, by = cy + 5;
        int bx = cx + cw - s - 4;
        ui_btn(bx, by, s, rect_hit(m->r_max, lx, ly), strip, plate);
        int ix = bx + s / 2, iy = by + s / 2;
        if (m->maximised) {                     /* restore: an inset frame */
            gfx_draw_rect(ix - 5, iy - 5, 11, 11, fg);
            gfx_fill_rect(ix - 5, iy - 5, 11, 1, strip);
            gfx_draw_rect(ix - 2, iy - 2, 11, 11, fg);
        } else {                                /* maximise: a filled frame */
            gfx_draw_rect(ix - 5, iy - 5, 11, 11, fg);
            gfx_fill_rect(ix - 5, iy - 2, 11, 7, fg);
        }
        m->r_max = (Rect){bx - cx, by - cy, s, s, 0};
    }

     
     
    int ty0 = cy + MYSTI_TAB_H;
    gfx_fill_rect(cx, ty0, cw, MYSTI_TOOL_H, tool);
    gfx_fill_rect(cx, ty0 + MYSTI_TOOL_H - 1, cw, 1, bd);

    int by0 = ty0 + (MYSTI_TOOL_H - MYSTI_BTN_W) / 2;
    int bxx = cx + 6;
    UINT32 on  = fg;
    UINT32 off = dim;

    ui_btn(bxx, by0, MYSTI_BTN_W, m->hover_btn == 1, tool, plate);
    ic_chev(bxx + MYSTI_BTN_W / 2 - 1, by0 + MYSTI_BTN_W / 2, 12, 0,
            mysti_can_back(m) ? on : off);
    m->r_back = (Rect){bxx - cx, by0 - cy, MYSTI_BTN_W, MYSTI_BTN_W, 0};
    bxx += MYSTI_BTN_W + 2;

    ui_btn(bxx, by0, MYSTI_BTN_W, m->hover_btn == 2, tool, plate);
    ic_chev(bxx + MYSTI_BTN_W / 2 + 1, by0 + MYSTI_BTN_W / 2, 12, 1,
            mysti_can_fwd(m) ? on : off);
    m->r_fwd = (Rect){bxx - cx, by0 - cy, MYSTI_BTN_W, MYSTI_BTN_W, 0};
    bxx += MYSTI_BTN_W + 2;

    ui_btn(bxx, by0, MYSTI_BTN_W, m->hover_btn == 3, tool, plate);
    ic_reload(bxx + MYSTI_BTN_W / 2, by0 + MYSTI_BTN_W / 2, 17, on);
    m->r_reload = (Rect){bxx - cx, by0 - cy, MYSTI_BTN_W, MYSTI_BTN_W, 0};
    bxx += MYSTI_BTN_W + 2;

    ui_btn(bxx, by0, MYSTI_BTN_W, m->hover_btn == 4, tool, plate);
    ic_home(bxx + MYSTI_BTN_W / 2, by0 + MYSTI_BTN_W / 2 + 1, 17, on, tool);
    m->r_home = (Rect){bxx - cx, by0 - cy, MYSTI_BTN_W, MYSTI_BTN_W, 0};
    bxx += MYSTI_BTN_W + 8;

     
    {
        int ux = bxx;
        int uw = cw - (bxx - cx) - right_room;
        int uh = 30;
        int uy = ty0 + (MYSTI_TOOL_H - uh) / 2;
        if (uw < 80) uw = 80;

        ui_round_outline(ux, uy, uw, uh, uh / 2,
                         m->url_edit ? accent : ui_shade(bd, 0), page);
        m->r_url = (Rect){ux - cx, uy - cy, uw, uh, 0};

        int markx = ux + 17, marky = uy + uh / 2;
        int is_https = (m->url[0]=='h' && m->url[1]=='t' && m->url[2]=='t'
                        && m->url[3]=='p' && m->url[4]=='s');
        int is_http  = (m->url[0]=='h' && m->url[1]=='t' && m->url[2]=='t'
                        && m->url[3]=='p' && m->url[4]==':');
        if (!m->url[0])      ic_search(markx, marky, 15, dim);
        else if (is_https)   ic_lock (markx, marky, 15, ui_shade(accent, 40));
        else if (is_http)    ic_globe(markx, marky, 15, dim);
        else                 ic_search(markx, marky, 15, dim);

        int tx2 = ux + 34, room = (uw - 48) / FONT_ADV;
        const char *u = m->url;

        if (m->url_edit) {
             
            int len = 0;
            while (u[len] && len < MYSTI_URL_MAX - 1) len++;
            int start = len - room;
            if (start < 0) start = 0;
            int sa, sf;
            my_sel(m, &sa, &sf);
            int show_a = (sf > sa) ? sa - start : -1;
            int show_b = (sf > sa) ? sf - start : -1;
            if (show_a < 0 || show_b > room) {
                int want = (sf > sa ? sf : sa) - room + 2;
                if (want < 0) want = 0;
                if (want != start) {
                    start = want;
                    len = 0; while (u[len] && len < MYSTI_URL_MAX - 1) len++;
                    show_a = (sf > sa) ? sa - start : -1;
                    show_b = (sf > sa) ? sf - start : -1;
                }
            }
            if (show_a >= 0) {
                int hx = tx2 + show_a * FONT_ADV, hw = (show_b - show_a) * FONT_ADV;
                gfx_fill_rect(hx - 1, uy + 5, hw + 2, uh - 10, accent);
            }
            {
                int ccx2 = tx2 + (m->url_cur - start) * FONT_ADV;
                int cvis = (m->url_cur - start >= 0 && m->url_cur - start <= room);
                if (m->caret_on && cvis)
                    gfx_fill_rect(ccx2, uy + 6, 2, uh - 12,
                                  (sf > sa) ? RGB(255,255,255) : fg);
            }
             
            gfx_draw_string(u + start, tx2, uy + uh / 2 - 4,
                            (sf > sa) ? RGB(255,255,255) : fg);
        } else if (m->loading) {
             
            gfx_draw_string(i18n_t("Loading...","Загрузка..."), tx2, uy + uh / 2 - 4, accent);
        } else {
            int n = 0;
            while (u[n] && n < room) n++;
            gfx_draw_string(u, tx2, uy + uh / 2 - 4, u[0] ? fg : dim);
        }

         
        ic_star(ux + uw - 18, uy + uh / 2, 15, dim);
    }

     
    {
        int s = MYSTI_TAB_H - 10, by = cy + 5;
        int bx = cx + cw - s - 4 - (s + 2);
        ui_btn(bx, by, s, rect_hit(m->r_gear, lx, ly), strip, plate);
        ic_gear(bx + s / 2, by + s / 2, 15, m->side ? accent : fg, strip);
        m->r_gear = (Rect){bx - cx, by - cy, s, s, 0};
    }
}

 
static const char *const NTP_TILE[MYSTI_TILE_MAX][2] = {
    { "Welcome",  "/MYSTI/WELCOME.HTML" },
    { "Guide",    "/MYSTI/GUIDE.HTML"   },
    { "Visual",   "/MYSTI/VISUAL.HTML"  },
    { "Boxes",    "/MYSTI/BOXES.HTML"   },
    { "Example",  "example.com"         },
    { "Settings", "@settings"           },
};

static void mysti_ntp_draw(MystiState *m, int cx, int cy, int cw, int ch) {
    const Theme *T = theme_current();
    m->ntp_n = 0;
    m->r_ntp = (Rect){0,0,0,0,0};
    if (ch < 220) return;

    UINT32 fg  = T->panel_text;
    UINT32 dim = T->panel_text_dim;
    UINT32 bd  = T->panel_bd;
    UINT32 acc = T->accent;
    int ccx = cx + cw / 2;

     
    {
        const char *w = "Mysti";
        gfx_draw_string_scaled(w, ccx - gfx_string_width(w, 2) / 2, cy + 26, 2, fg);
    }

     
    {
        RtcTime t;
        rtc_read(&t);
        char hh[32];
        if (t.valid) rtc_format_time(&t, hh);
        else { hh[0] = '?'; hh[1] = 0; }
        gfx_draw_string_scaled(hh, ccx - gfx_string_width(hh, 3) / 2, cy + 62, 3, acc);
        if (t.valid) {
            char d[24], day[16], both[48];
            int n = 0;
            rtc_format_day(&t, day); rtc_format_date(&t, d);
            while (day[n]  && n < 20) { both[n] = day[n];  n++; }
            both[n++] = ' ';
            for (int k = 0; d[k] && n < 46; k++) both[n++] = d[k];
            both[n] = 0;
            gfx_draw_string(both, ccx - gfx_string_width(both, 1) / 2, cy + 96, dim);
        }
    }

     
    int sh = 38;
    int sw = 520;
    if (sw > cw - 60) sw = cw - 60;
    if (sw < 160) sw = cw - 40;
    int sx = ccx - sw / 2, sy = cy + 136;
    ui_round_outline(sx, sy, sw, sh, sh / 2,
                     m->url_edit ? acc : ui_shade(bd, 0), T->win_bg);
    m->r_ntp = (Rect){sx - cx, sy - cy, sw, sh, 0};
    ic_search(sx + 20, sy + sh / 2, 15, dim);
    gfx_draw_string(m->url[0] ? m->url : "Search the web, or type an address",
                    sx + 38, sy + sh / 2 - 4, m->url[0] ? fg : dim);

    /* The tiles. */
    {
        int n = MYSTI_TILE_MAX;
        int gap = 14, tw = 116, th = 84;
        int total = n * tw + (n - 1) * gap;
        if (total > cw - 40) { tw = (cw - 40 - (n - 1) * gap) / n; total = cw - 40; }
        int x0 = ccx - total / 2, ty = sy + sh + 34;
        if (ty + th > cy + ch) ty = cy + ch - th - 4;
        for (int i = 0; i < n; i++) {
            int x = x0 + i * (tw + gap);
            if (x < cx + 4 || x + tw > cx + cw - 4) continue;
            m->r_ntp_tile[i] = (Rect){x - cx, ty - cy, tw, th, i};
            int hov = rect_hit(m->r_ntp_tile[i], m->mx - cx, m->my - cy);
            gfx_fill_rounded_rect(x, ty, tw, th, 10,
                                  hov ? ui_shade(T->panel_bg, 14) : T->panel_bg);
            gfx_draw_rect(x, ty, tw, th, ui_shade(bd, hov ? 20 : 0));
            ic_globe(x + tw / 2, ty + 26, 20, hov ? acc : ui_shade(acc, -40));
            {
                const char *lab = NTP_TILE[i][0];
                int lw = gfx_string_width(lab, 1);
                gfx_draw_string(lab, x + (tw - lw) / 2, ty + th - 24, fg);
            }
            m->ntp_n = i + 1;
        }
    }
}

 
static int mysti_ntp_at(MystiState *m, int lx, int ly) {
    if (rect_hit(m->r_ntp, lx, ly)) return -1;
    for (int i = 0; i < m->ntp_n; i++)
        if (rect_hit(m->r_ntp_tile[i], lx, ly)) return i + 1;
    return 0;
}

static void mysti_ntp_go(MystiState *m, int i) {
    if (i < 1 || i > m->ntp_n) return;
    const char *t = NTP_TILE[i - 1][1];
    if (t[0] == '@') {                     
        if (t[1] == 's') m->side = 1;
        return;
    }
    mysti_go(m, t, 1);
}

 
 
enum { MKEY_NONE = 0, MKEY_THEME, MKEY_HOME, MKEY_SEARCH, MKEY_DEVTOOLS };

typedef struct {
    int         key;          
    int         kind;         
    const char *label;
    const char *opt[3];
    int         nopt, sel;
    int         y, h;
} MystSideRow;

static int srow(MystSideRow *r, int n, int max, int kind, int key,
                const char *label, int y, int h) {
    if (n >= max) return n;
    r[n].key = key;
    r[n].kind = kind;
    r[n].label = label;
    r[n].opt[0] = r[n].opt[1] = r[n].opt[2] = 0;
    r[n].nopt = 0;
    r[n].sel = 0;
    r[n].y = y;
    r[n].h = h;
    return n + 1;
}
static void sopt(MystSideRow *r, int i, int nopt,
                 const char *a, const char *b, const char *c, int sel) {
    if (i < 0) return;
    r[i].opt[0] = a; r[i].opt[1] = b; r[i].opt[2] = c;
    r[i].nopt = nopt;
    r[i].sel = sel;
}

static int mysti_side_rows(MystiState *m, MystSideRow *r, int max) {
    int n = 0, y = 8;

    n = srow(r, n, max, 0, MKEY_NONE, "Appearance", y, 26); y += 26;
    n = srow(r, n, max, 1, MKEY_THEME, i18n_t("Theme","Тема"), y, 44);
    sopt(r, n - 1, 3, "Win 11", "Ubuntu", i18n_t("Dark","Тёмная"), m->cfg_theme); y += 44;

    n = srow(r, n, max, 0, MKEY_NONE, "Startup", y, 26); y += 26;
    n = srow(r, n, max, 1, MKEY_HOME, "On start, open", y, 44);
    sopt(r, n - 1, 2, "New tab", "Welcome", 0, m->cfg_home); y += 44;

    n = srow(r, n, max, 0, MKEY_NONE, i18n_t("Search","Поиск"), y, 26); y += 26;
    n = srow(r, n, max, 1, MKEY_SEARCH, "Search engine", y, 44);
    sopt(r, n - 1, 3, "Google", "DuckDuckGo", "Bing", m->cfg_search); y += 44;

    n = srow(r, n, max, 0, MKEY_NONE, "Advanced", y, 26); y += 26;
    n = srow(r, n, max, 2, MKEY_DEVTOOLS, "Devtools open on load", y, 32);
    if (n > 0) r[n - 1].sel = m->cfg_devtools; y += 32;

    n = srow(r, n, max, 0, MKEY_NONE, i18n_t("About","О системе"), y, 26); y += 26;
    n = srow(r, n, max, 3, MKEY_NONE, NET_UA, y, 22); y += 22;
    return n;
}

 
static int mysti_side_chip(MystiState *m, const MystSideRow *r, int i, int *x0) {
    int pw = m->side_w - 28;
    int cw2 = (r[i].nopt > 0) ? (pw - (r[i].nopt - 1) * 6) / r[i].nopt : 0;
    *x0 = m->side_x + 14;
    return cw2;
}

static void mysti_side_draw(MystiState *m, int cx, int cy, int cw, int ch) {
    const Theme *T = theme_current();
    MystSideRow r[MYSTI_SIDE_MAX];
    int nr = mysti_side_rows(m, r, MYSTI_SIDE_MAX);
    int x = m->side_x, w = m->side_w;

    gfx_fill_rect(x, cy, w, ch, ui_shade(T->panel_bg, 8));
    gfx_fill_rect(x, cy, 1, ch, T->panel_bd);
    gfx_fill_rect(x + 1, cy + 34, w - 1, 1, T->panel_bd);
    gfx_draw_string(i18n_t("Settings","Настройки"), x + 16, cy + 12, T->panel_text);
    ic_close(x + w - 18, cy + 17, 10, T->panel_text_dim);
    m->r_side[0]   = (Rect){x - cx, 0, w, 34, -1};   /* the header bar */
    m->r_side_x    = (Rect){x - cx + w - 26, 6, 24, 22, -1};

    m->nside = 1;
    for (int i = 0; i < nr; i++) {
        int ry = cy + 38 + r[i].y;
        if (ry + r[i].h > cy + ch) break;
        int idx = m->nside;
        if (idx >= MYSTI_SIDE_MAX) break;
        m->r_side[idx] = (Rect){x - cx, ry - cy, w, r[i].h, i};
        m->nside = idx + 1;

        int hov = rect_hit(m->r_side[idx], m->mx - cx, m->my - cy);

        if (r[i].kind == 0) {
            gfx_draw_string(r[i].label, x + 16, ry + 8, T->accent);
        } else if (r[i].kind == 3) {
            gfx_draw_string(r[i].label, x + 16, ry + 6, T->panel_text_dim);
        } else {
            gfx_draw_string(r[i].label, x + 16, ry + 4, T->panel_text);
            if (r[i].nopt > 0) {
                int x0, cwid = mysti_side_chip(m, r, i, &x0);
                for (int k = 0; k < r[i].nopt; k++) {
                    int bx = x0 + k * (cwid + 6), by = ry + 22, bh = 18;
                    int on = (r[i].sel == k);
                    gfx_fill_rounded_rect(bx, by, cwid, bh, 9,
                                          on ? T->accent : ui_shade(T->panel_bg, -20));
                    {
                        const char *s = r[i].opt[k];
                        int sw = gfx_string_width(s, 1);
                        int sx = bx + (cwid - sw) / 2;
                        if (sx < bx + 2) sx = bx + 2;
                        gfx_draw_string(s, sx, by + 5,
                                        on ? RGB(255,255,255) : T->panel_text);
                    }
                }
            } else if (r[i].kind == 2) {
                 
                int sw = 40, sh = 20;
                int bx = x + w - sw - 16, by = ry + 6;
                gfx_fill_rounded_rect(bx, by, sw, sh, sh / 2,
                                      r[i].sel ? T->accent : ui_shade(T->panel_bg, -24));
                gfx_fill_circle(r[i].sel ? bx + sw - 10 : bx + 10, by + sh / 2, 7,
                                RGB(255,255,255));
            }
        }
        (void)hov;
    }
    (void)nr;
}

 
static int mysti_side_at(MystiState *m, int lx, int ly) {
    if (!m->side || m->side_w <= 0) return 0;
    if (rect_hit(m->r_side_x, lx, ly)) return -1;
    for (int i = 1; i < m->nside; i++)
        if (rect_hit(m->r_side[i], lx, ly)) return m->r_side[i].id;
    return 0;
}

 
static void mysti_side_run(MystiState *m, int row) {
    MystSideRow r[MYSTI_SIDE_MAX];
    int nr = mysti_side_rows(m, r, MYSTI_SIDE_MAX);
    if (row < 0 || row >= nr) return;

    if (r[row].kind == 2) {                     /* the switch */
        m->cfg_devtools = !m->cfg_devtools;
        m->dev = m->cfg_devtools;
        sysconf_set_int("mysti_devtools", m->cfg_devtools);
        return;
    }
    if (r[row].kind != 1 || r[row].nopt <= 0) return;

    int x0, cw2 = mysti_side_chip(m, r, row, &x0);
    if (cw2 <= 0) return;
    int k = (m->mx - x0) / (cw2 + 6);
    if (k < 0 || k >= r[row].nopt) return;
    if (r[row].sel == k) return;                /* clicking the one already on */

    switch (r[row].key) {
        case MKEY_THEME:
            m->cfg_theme = k;
            theme_set(theme_at(k));
            sysconf_set("theme", theme_at(k)->name);
            break;
        case MKEY_HOME:
            m->cfg_home = k;
            sysconf_set_int("mysti_home", k);
            break;
        case MKEY_SEARCH:
            m->cfg_search = k;
            sysconf_set_int("mysti_search", k);
            mysti_msg(m, k == 0 ? "Google" : k == 1 ? "DuckDuckGo" : "Bing");
            break;
        default: break;
    }
}

 

 
static void mysti_console(MystiState *m, const char *s) {
    if (!m) return;
    if (g_console_n >= MYSTI_CONSOLE_MAX) {
        for (int i=1;i<MYSTI_CONSOLE_MAX;i++) memcpy(g_console[i-1], g_console[i], 120);
        g_console_n = MYSTI_CONSOLE_MAX - 1;
    }
    int i=0; if(s) while(s[i] && i<119) { g_console[g_console_n][i]=s[i]; i++; }
    g_console[g_console_n][i]=0;
    g_console_n++;
}

static void my_cat(char *out, int *k, int max, const char *s) {
    while (*s && *k < max - 1) out[(*k)++] = *s++;
}

static void my_num(char *out, int v) {
    char rev[12];
    int  n = 0;
    if (v < 0) { *out++ = '-'; v = -v; }
    if (v == 0) { out[0] = '0'; out[1] = 0; return; }
    do { rev[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    for (int i = 0; i < n; i++) out[i] = rev[n - 1 - i];
    out[n] = 0;
}

static int mysti_dev_total(MystiState *m) {
    if (m->dev_tab == 1) return m->n + 1;          /* summary + one per element */
    if (m->dev_tab == 2) return g_console_n + 3;  /* console lines + capability summary */
    int n = 2;                                     /* summary + the request     */
    const char *h = http_last_headers();
    if (h[0]) { n = 3; for (const char *p = h; *p; p++) if (*p == '\n') n++; }
    return n;
}

static int mysti_dev_line(MystiState *m, int i, char *out, int max) {
    int  k = 0;
    char num[16];
    out[0] = 0;

    if (m->dev_tab == 2) {
        if (i == 0) { my_cat(out,&k,max,"Console - JS/CSS diagnostics"); out[k]=0; return 1; }
        if (i == 1) {
            my_cat(out,&k,max,"JS engine: ");
            my_cat(out,&k,max, "active (partial ES5+)");
            my_cat(out,&k,max,"   CSS rules ");
            { char q[16]; my_num(q, css_rules()); my_cat(out,&k,max,q); }
            out[k]=0; return 1;
        }
        if (i == 2) { my_cat(out,&k,max,"--- messages ---"); out[k]=0; return 1; }
        int li = i - 3;
        if (li < 0 || li >= g_console_n) return 0;
        my_cat(out,&k,max,g_console[li]); out[k]=0; return 1;
    }

    if (m->dev_tab == 1) {
        if (i == 0) {
            my_cat(out, &k, max, "elements ");
            my_num(num, m->n);              my_cat(out, &k, max, num);
            my_cat(out, &k, max, "   document lines ");
            my_num(num, m->lines);          my_cat(out, &k, max, num);
            my_cat(out, &k, max, "   viewing ");
            my_num(num, m->top);            my_cat(out, &k, max, num);
            out[k] = 0;
            return 1;
        }
        int e = i - 1;
        if (e < 0 || e >= m->n || !m->els) return 0;
        const MhEl *el = &m->els[e];
         
        int d = el->depth;
        if (d > 14) d = 14;
        for (; d > 0 && k < max - 3; d--) { out[k++] = ' '; out[k++] = ' '; }

        if (el->tag) {
            out[k++] = '<';
            my_cat(out, &k, max, mh_tag_name(el->tag));
            if (k < max - 2) { out[k++] = '>'; out[k++] = ' '; }
            if (el->href[0])      { my_cat(out, &k, max, "-> ");  my_cat(out, &k, max, el->href); }
            else if (el->src[0])  { my_cat(out, &k, max, "src "); my_cat(out, &k, max, el->src); }
            else if (el->display == 0) my_cat(out, &k, max, "[display:none]");
        } else {
             
            if (k < max - 1) out[k++] = '"';
            int shown = 0;
            for (const char *p = el->text; *p && k < max - 2 && shown < 160; p++, shown++) {
                unsigned char c = (unsigned char)*p;
                out[k++] = (c >= 32 && c < 127) ? (char)c : ' ';
            }
            if (k < max - 2) { out[k++] = '"'; out[k++] = ' '; }
        }
        out[k] = 0;
        return 1;
    }

    /* ---- Network ---- */
    if (i == 0) {
        int st = http_last_status();
        if (st) {
            my_num(num, st); my_cat(out, &k, max, num);
            my_cat(out, &k, max, (st >= 200 && st < 300) ? " OK" :
                                 (st >= 300 && st < 400) ? " redirect" : " error");
        } else {
            my_cat(out, &k, max, "no fetch recorded");
        }
        my_cat(out, &k, max, "   body ");
        my_num(num, m->html_len); my_cat(out, &k, max, num);
        my_cat(out, &k, max, " bytes   elements ");
        my_num(num, m->n);        my_cat(out, &k, max, num);
        out[k] = 0;
        return 1;
    }
    if (i == 1) { my_cat(out, &k, max, "GET "); my_cat(out, &k, max, m->path); out[k] = 0; return 1; }

    {
        const char *h = http_last_headers();
        int want = i - 2, seen = 0;
        const char *p = h;
        while (*p && seen < want) { if (*p == '\n') seen++; p++; }
        if (seen < want) return 0;
        while (*p && *p != '\n' && k < max - 1) { if (*p != '\r') out[k++] = *p; p++; }
        out[k] = 0;
    }
    return 1;
}

 
static void my_clamp(char *s, int maxw) {
    int adv = gfx_string_width("M", 1);
    if (adv <= 0 || gfx_string_width(s, 1) <= maxw) return;
    int n = maxw / adv;
    if (n < 1) n = 1;
    int len = 0; while (s[len]) len++;
    if (n < len) s[n] = 0;
}

static void mysti_dev_draw(MystiState *m, int cx, int cy, int cw, int ch) {
    int cell = FONT_W + 2;
    int strip = 20;
    static const char *const TAB[3] = { "Network", "Elements", "Console" };

    gfx_fill_rect(cx, cy, cw, ch, RGB(30, 32, 38));
    gfx_fill_rect(cx, cy, cw, strip, RGB(46, 49, 58));
    gfx_fill_rect(cx, cy, cw, 1, RGB(74, 78, 92));

    int x = cx + 6;
    for (int i = 0; i < 3; i++) {
        int w  = gfx_string_width(TAB[i], 1) + 22;
        int on = (m->dev_tab == i);
        if (on) {
            gfx_fill_rect(x, cy + 1, w, strip - 2, RGB(30, 32, 38));
            gfx_fill_rect(x, cy + strip - 2, w, 2, RGB(120, 164, 255));
        }
        gfx_draw_string(TAB[i], x + 11, cy + 6,
                        on ? RGB(242, 244, 250) : RGB(148, 154, 168));
        m->r_devtab[i] = (Rect){ x - cx, 0, w, strip, i };
        x += w + 2;
    }
    {
        const char *hint = "F12 close";
        int hw = gfx_string_width(hint, 1);
        if (cx + cw - 10 - hw > x) gfx_draw_string(hint, cx + cw - 10 - hw, cy + 6,
                                                   RGB(120, 126, 140));
    }

    int rows = (ch - strip - 4) / cell;
    if (rows < 1) rows = 1;
    m->dev_rows = rows;

    int total = mysti_dev_total(m);
    int max = total - rows;
    if (max < 0) max = 0;
    if (m->dev_top > max) m->dev_top = max;
    if (m->dev_top < 0) m->dev_top = 0;

    int maxw = cw - 26;
    char line[256];
    for (int r = 0; r < rows; r++) {
        int idx = m->dev_top + r;
        if (idx >= total) break;
        line[0] = 0;
        if (!mysti_dev_line(m, idx, line, (int)sizeof line)) break;
        my_clamp(line, maxw);
        gfx_draw_string(line, cx + 13, cy + strip + 3 + r * cell,
                        r == 0 ? RGB(255, 216, 122) : RGB(212, 216, 226));
    }
}

static void mysti_draw(Window *w, int cx, int cy, int cw, int ch) {
    MystiState *m = (MystiState *)w->state;
    if (!m) return;
    const Theme *T = theme_current();

     
    UINT32 page_bg = RGB(250, 250, 252);
    for (int i = 0; i < m->n; i++) {
        if (m->els[i].tag == MH_BODY && m->els[i].bg) { page_bg = m->els[i].bg; break; }
    }
    if (page_bg == RGB(250, 250, 252)) {
        for (int i = 0; i < m->n; i++) {
            if (m->els[i].tag == MH_HTML && m->els[i].bg) { page_bg = m->els[i].bg; break; }
        }
    }
    if (page_bg == RGB(250, 250, 252)) {
        MHColor c = css_lookup(MH_BODY, "", "background-color");
        if (c) page_bg = c;
    }
    if (page_bg == RGB(250, 250, 252)) {
        MHColor c = css_lookup(MH_HTML, "", "background-color");
        if (c) page_bg = c;
    }

    gfx_fill_rect(cx, cy, cw, ch, page_bg);

     
    mysti_chrome(m, cx, cy, cw, ch);
    cy += m->chrome_h;
    ch -= m->chrome_h;
    if (ch < 40) ch = 40;
     
    gfx_fill_rect(cx, cy, cw, ch, page_bg);

     
    if (m->dev) {
        int h = (ch * 45) / 100;
        if (h > ch - 160) h = ch - 160;
        if (h < 120) h = 0;
        m->dev_h = h;
        ch -= h;
    } else {
        m->dev_h = 0;
    }
    m->dev_y = cy + ch;

     
    if (m->side) {
        int sw = cw * 3 / 10;
        if (sw < 240) sw = 240;
        if (sw > 360) sw = 360;
        if (sw > cw - 80) sw = cw - 80;
        if (sw < 120) { m->side = 0; m->side_w = 0; }
        else {
            m->side_w = sw;
            m->side_x = cx + cw - sw;
            m->side_y = cy;
            m->side_h = ch;
        }
    }

    int cell = FONT_W + 2;
    int left = 12, right = 12;
    int cols = (cw - left - right) / cell;
    if (cols < 12) cols = 12;

     

     
    int rows = (ch - (m->status ? 20 : 0)) / cell;
    if (rows < 1) rows = 1;
    m->view_rows = rows;

     
    /* The line COUNT, and therefore the scroll range, come from a function that
     * used to be DEAD CODE. `mysti_layout()` was written to count the wrapped
     * lines and nothing ever called it -- the compiler had been warning
     * "unused function" about it for several commits, and I read past the
     * warning because nothing visible was wrong.
     *
     * With m->lines stuck at 0 there was no thumb to move, no PageDown, and
     * nothing that knew how long the document was. Adding a scrollbar is what
     * finally made the missing call visible: a thumb that is permanently
     * full-height is the symptom and m->lines == 0 is the cause.
     *
     * Called BEFORE the draw loop and with the same cell and column count, so
     * the two agree by construction rather than by luck. */
    mysti_layout(m, cw);

     
    if (m->anchor_go) {
        if (m->anchor_row >= 0) {
            int max = m->lines - m->view_rows;
            int t = m->anchor_row - 2;
            if (t < 0) t = 0;
            if (max <= 0) t = 0;
            else if (t > max) t = max;
            m->top = t;
        }
        m->anchor_go = 0;
        m->anchor_el = -1;
        m->anchor_row = -1;
    }

    MhGeom g = { m->top, rows, cols, cell, left, right };
    m->nrun = 0;                            

    if (!m->has_path) {
         
        mysti_ntp_draw(m, cx, cy, cw, ch);
        if (m->status) {
            gfx_fill_rect(cx, cy + ch - 20, cw, 20, T->taskbar_bg);
            gfx_draw_string(m->msg, cx + 10, cy + ch - 14, RGB(255,255,255));
        }
         
        if (m->side) mysti_side_draw(m, cx, cy, cw, ch);
        if (m->pick) mysti_pick_draw(m, cx, cy, cw, ch);
        if (m->menu) mysti_menu_draw(m, cx, cy, cw, ch);
        return;
    }

    int y = 0, col = 0;
    int printed = 0;
    int hpad = 8;
    int in_bq = 0;
    int dmaxw[24]; for (int z=0; z<24; z++) dmaxw[z] = 0;
     
    m->n_inp_rect = 0;
    int center_depth = -1;
    int flex_depth = -1;
    int flex_row_y = 0;
    (void)flex_row_y;

     
    if (m->title[0]) {
        int tsc = 2;
        int tw = gfx_string_width(m->title, 1) * tsc;
        int tx = cx + left + (cw - left - right - tw) / 2;
        if (tx < cx + left) tx = cx + left;
        gfx_draw_string_scaled(m->title, tx, cy + 2, tsc, RGB(20,20,24));
        y += 2;
    }

    for (int i = 0; i < m->n && printed < m->top + rows; i++) {
        MhEl *e = &m->els[i];
        { int d = e->depth; if (d<0) d=0; if (d>=24) d=23;
          if (e->maxw > 0) dmaxw[d] = e->maxw;
          for (int z=d+1; z<24; z++) dmaxw[z] = 0; }
        if (e->tag == MH_TEXT) {
             
            if (e->align) {
                mh_draw_aligned(w, cx, cy, cw, e,
                                mh_fg(e, in_bq ? RGB(60,60,70) : RGB(20,20,24)),
                                y, rows, &g);
                 
                int ln = 0, c2 = 0;
                const char *t2 = e->text;
                while (t2[ln]) {
                    if (t2[ln] == '\n' || t2[ln] == '\r') { y++; c2 = 0; ln++; continue; }
                    if (t2[ln] == ' ' || t2[ln] == '\t') { c2++; ln++; continue; }
                    int ws2 = ln;
                    while (t2[ln] && t2[ln] != ' ' && t2[ln] != '\t' &&
                           t2[ln] != '\n' && t2[ln] != '\r') ln++;
                    if (c2 + (ln - ws2) > cols && c2 > 0) { y++; c2 = 0; }
                    c2 += ln - ws2;
                }
                col = c2;
                continue;
            }
             
            int lead = (e->lh - 100) / 25;
            if (lead < 0) lead = 0;
            int k = 0;
            while (e->text[k]) {
                char c = e->text[k];
                 
                if (c == '\n' || c == '\r') {
                    if (col > 0) { y += 1 + lead; col = 0; }
                    k++;
                    if (y >= m->top + rows) goto done;
                    continue;
                }
                if (c == ' ' || c == '\t') {
                    if (c == '\t') { col += 4; }
                    col++;
                    if (col >= cols) { y++; col = 0; if (y >= m->top + rows) goto done; }
                    k++;
                    continue;
                }
                 
                if ((unsigned char)c < 32) { k++; continue; }
                int ws = k;
                k = mh_word_end(e->text, k);
                int wl = k - ws;
                 
                int sc = e->size > 1 ? e->size : 1;
                 
                 
                if ((col + wl) * (FONT_ADV * sc + e->lsp) > cw - left - right && col > 0) {
                    y += 1 + lead; col = 0;
                    if (y >= m->top + rows) goto done;
                }
                if (y >= m->top) {
                     
                     
                    int line_w = wl * FONT_ADV * sc;
                     
                     
                    int tx = cx + left + col * (FONT_ADV * sc + e->lsp);
                    int content = cw - left - right;
                    if (e->align == 1) tx = cx + left + (content - line_w) / 2;
                    else if (e->align == 2) tx = cx + left + (content - line_w);
                    if (tx < cx + left) tx = cx + left;

                     
                    if (e->bg) {
                        int pad = 3;
                        gfx_fill_rect(tx - pad,
                                      cy + (y - m->top) * cell - 1,
                                      line_w + pad * 2, cell + 2, e->bg);
                    }
                     
                    if (mh_sel_hit(m, i, ws))
                        gfx_fill_rect(tx - 1, cy + (y - m->top) * cell + 1,
                                      line_w + 2, cell, MY_SEL_BG);
                     
                    if (e->tsh_col) {
                        UINT32 tc = e->tsh_col;
                        for (int q = 0; q < wl; q++)
                            mh_glyph_sc(w, tx + q * (FONT_ADV * sc + e->lsp) + e->tsh_dx,
                                        cy + (y - m->top) * cell + 2 + e->tsh_dy,
                                        mh_xform(e->text[ws + q], e->xform),
                                        tc, e->bold, e->italic, sc);
                    }
                    for (int q = 0; q < wl; q++)
                        mh_glyph_sc(w, tx + q * (FONT_ADV * sc + e->lsp),
                                    cy + (y - m->top) * cell + 2,
                                    mh_xform(e->text[ws + q], e->xform),
                                    mh_fg_link(m, i, mh_fg(e, in_bq ? RGB(60,60,70) : RGB(20,20,24))),
                                    e->bold, e->italic, sc);
                     
                    if (e->underline)
                        gfx_fill_rect(tx, cy + (y - m->top) * cell + 2 + FONT_H,
                                      line_w, 1,
                                      mh_fg_link(m, i, mh_fg(e, in_bq ? RGB(60,60,70) : RGB(20,20,24))));
                    mh_note(y - m->top, tx, tx + line_w, i, ws, m);
                    col += wl;
                } else col += wl;
                if (e->size > 1) y += e->size - 1;
            }
            continue;
        }
        if (e->tag == MH_H1) { if (col > 0) { y++; col = 0; } if (y >= m->top) {
             
            int sc = (e->size == 1) ? 2 : e->size;
            if (sc < 1) sc = 1; if (sc > 3) sc = 3;
            int hw = gfx_string_width(e->text, 1) * sc;
            int hx = cx + left;
            if (e->align == 1) hx = cx + left + (cw - left - right - hw) / 2;
            else if (e->align == 2) hx = cx + cw - right - hw;
            if (hx < cx + left) hx = cx + left;
            if (e->bg) gfx_fill_rect(hx - 3, cy + (y - m->top)*cell - 1, hw + 6, cell*sc, e->bg);
             
            gfx_draw_string_scaled(e->text, hx, cy + (y - m->top)*cell + 2, sc, mh_fg(e, RGB(20,20,24)));
             
            y += 1; } else y += 1; continue; }
        if (e->tag == MH_H2 || e->tag == MH_H3) { if (col > 0) { y++; col = 0; } if (y >= m->top) { gfx_draw_string(e->text, cx + left, cy + (y - m->top)*cell + 2, mh_fg(e, RGB(20,20,24))); y++; } else y++; continue; }
        if (e->tag == MH_H4 || e->tag == MH_H5 || e->tag == MH_H6) { if (col > 0) { y++; col = 0; } if (y >= m->top) { gfx_draw_string(e->text, cx + left, cy + (y - m->top)*cell + 2, mh_fg(e, RGB(20,20,24))); y++; } else y++; continue; }
        if (e->tag == MH_B || e->tag == MH_STRONG) { if (y >= m->top) col = mh_styled(w, cx, cy, cw, e, RGB(20,20,24), &y, col, &g); continue; }
        if (e->tag == MH_I || e->tag == MH_EM) { if (y >= m->top) col = mh_styled(w, cx, cy, cw, e, RGB(40,40,50), &y, col, &g); continue; }
        if (e->tag == MH_A) { if (y >= m->top) col = mh_styled(w, cx, cy, cw, e, RGB(0,80,200), &y, col, &g); continue; }
         
        if (e->tag == MH_SPAN) { if (y >= m->top) col = mh_styled(w, cx, cy, cw, e, RGB(20,20,24), &y, col, &g); continue; }
        if (e->tag == MH_BLOCKQUOTE) { in_bq = 1; if (col > 0) { y++; col = 0; } if (y >= m->top) y++; continue; }
        if (e->tag == MH_P || e->tag == MH_DIV || e->tag == MH_HTML || e->tag == MH_BODY) {
            if (e->display == 0) continue;
            if (center_depth >= 0 && e->depth < center_depth) center_depth = -1;
            if (flex_depth >= 0 && e->depth < flex_depth) flex_depth = -1;

            /* absolute/fixed: draw box at position, do not consume normal flow */
            if ((e->pos == 2 || e->pos == 3) && (e->width || e->height || e->bg || e->bw)) {
                int bw_ = e->width ? e->width : (cw - left - right);
                int bh_ = e->height ? e->height : cell_min;
                int px = cx + left + e->left_px;
                int py = cy + e->top_px;
                if (e->pos == 2) py = cy + (y - m->top) * cell + e->top_px;
                mh_paint_box(px, py, bw_, bh_, e);
                continue;
            }

            /* basic flex row / grid: lay out direct children horizontally (wrap) */
            if (((e->display == 3 || e->display == 4) && e->flexdir == 0) || e->display == 6) {
                int pad[4], mar[4]; mh_unpack4(e->pad,pad); mh_unpack4(e->mar,mar);
                int bw_ = e->width ? e->width : (cw - left - right);
                if (e->maxw > 0 && bw_ > e->maxw) bw_ = e->maxw;
                if (e->minw > 0 && bw_ < e->minw) bw_ = e->minw;
                if (bw_ > cw - left - right) bw_ = cw - left - right;
                int bh_ = e->height ? e->height : (cell * 2);
                int px0 = (e->align == 1 || e->justify==1) ? cx + left + (cw-left-right-bw_)/2 : cx + left;
                px0 += mar[3];
                int py0 = cy + (y - m->top) * cell + 2 + mar[0];
                if (e->bg || e->bw) mh_paint_box(px0, py0, bw_ + pad[1]+pad[3], bh_ + pad[0]+pad[2], e);
                /* collect direct child items */
                int child_idx[48]; int child_n=0;
                for (int j=i+1; j<m->n && child_n<48; j++) {
                    if (m->els[j].depth <= e->depth) break;
                    if (m->els[j].depth == e->depth+1) child_idx[child_n++] = j;
                }
                int rowgap = e->rowgap > 0 ? e->rowgap : (e->gap > 0 ? e->gap : 8);
                int colgap = e->colgap > 0 ? e->colgap : (e->gap > 0 ? e->gap : 8);
                int gap = colgap;
                int curx = px0 + pad[3];
                int cury = py0 + pad[0];
                int line_h = cell * 2;
                int cols_n = (e->display == 6) ? (e->grid_cols > 0 ? e->grid_cols : (child_n > 0 ? (bw_ / 220 > 0 ? bw_ / 220 : 1) : 1)) : 0;
                if (cols_n > 12) cols_n = 12;
                for (int cci=0; cci<child_n; cci++) {
                    MhEl *ce = &m->els[child_idx[cci]];
                    const char *txt = ce->text[0]?ce->text:"";
                    int iw = ce->basis > 0 ? ce->basis : (ce->width > 0 ? ce->width : (int)gfx_string_width(txt, ce->size>1?ce->size:1) + 12);
                    int ih = ce->height > 0 ? ce->height : (cell * (ce->size>1?ce->size:1)) + 6;
                    if (cols_n > 0) iw = (bw_ - pad[1]-pad[3] - gap*(cols_n-1)) / cols_n;
                    else if (ce->grow > 0 && child_n > 0) iw = (bw_ - pad[1]-pad[3] - gap*(child_n-1)) * ce->grow / (100 * child_n);
                    if (ce->minw > 0 && iw < ce->minw) iw = ce->minw;
                    if (ce->maxw > 0 && iw > ce->maxw) iw = ce->maxw;
                    if (iw < 40) iw = 40;
                    if (curx + iw > px0 + bw_ - pad[1] && curx > px0 + pad[3]) { curx = px0 + pad[3]; cury += line_h + rowgap; }
                    if (ce->bg || ce->bw) mh_paint_box(curx, cury, iw, ih, ce);
                    if (txt[0]) gfx_draw_string(txt, curx + 4, cury + 4, mh_fg(ce, RGB(20,20,24)));
                    if (ih + 6 > line_h) line_h = ih + 6;
                    curx += iw + gap;
                }
                /* skip over children of this flex container */
                while (i+1 < m->n && m->els[i+1].depth > e->depth) i++;
                if (col > 0) { y++; col = 0; }
                int used_h = (cury - (py0 + pad[0])) + line_h;
                if (used_h < bh_) used_h = bh_;
                y += (used_h + pad[0]+pad[2] + mar[0]+mar[2]) / cell + 1;
                continue;
            }

            if (e->display == 3 || e->display == 4 || e->display == 6) { /* flex/grid */
                flex_depth = e->depth;
                if (e->justify == 1 || e->align == 1) center_depth = e->depth;
            }
            /* inline/inline-block/flex: keep flow compact */
            if (e->display == 2 /*inline*/) { /* no forced break */ }
            else { if (col > 0) { y++; col = 0; } }
            if (y >= m->top) {
                if (e->width || e->height || e->bw || e->bg) {
                    int bw_ = e->width ? e->width : cw - left - right;
                    int mw = e->maxw > 0 ? e->maxw : dmaxw[e->depth > 23 ? 23 : e->depth];
                    if (mw > 0 && bw_ > mw) bw_ = mw;
                    if (e->minw > 0 && bw_ < e->minw) bw_ = e->minw;
                    if (bw_ > cw - left - right) bw_ = cw - left - right;
                    if (y >= m->top + rows) { y++; continue; }
                    int bh_ = e->height ? e->height : (e->minh ? e->minh : cell_min);
                    int pad[4], mar[4];
                    mh_unpack4(e->pad, pad);
                    mh_unpack4(e->mar, mar);
                    bw_ += pad[1] + pad[3];
                    bh_ += pad[0] + pad[2];
                    if (bw_ > cw - left - right) bw_ = cw - left - right;
                    int px  = e->align == 1 ? cx + left + (cw - left - right - bw_) / 2
                            : e->align == 2 ? cx + cw - right - bw_
                            : cx + left;
                    if (mar[1] == 127 && mar[3] == 127)
                        px = cx + left + (cw - left - right - bw_) / 2;   /* margin: auto */
                    else px += mar[3];
                    int py = cy + (y - m->top) * cell + 2 + mar[0];
                    mh_paint_box(px, py, bw_, bh_, e);
                    y += (bh_ + mar[0] + mar[2]) / cell + 1;
                } else y++;
            } else {
                if (e->height) y += (e->height / cell) + 1; else y++;
            }
            continue;
        }
        if (e->tag == MH_BR) { y++; col = 0; continue; }
         
        if (e->tag == MH_HR) {
            if (col > 0) { y++; col = 0; }
            if (y >= m->top) {
                int rw = e->width ? e->width : cw - left - right;
                if (rw > cw - left - right) rw = cw - left - right;
                UINT32 rc = e->bc ? e->bc : RGB(180,180,190);
                gfx_fill_rect(cx + left, cy + (y - m->top) * cell + 5, rw, 2, rc);
                y++;
            } else y++;
            continue;
        }
        if (e->tag == MH_UL || e->tag == MH_OL || e->tag == MH_LI) { if (col > 0) { y++; col = 0; } if (y >= m->top) { gfx_draw_char('*', cx + left, cy + (y - m->top)*cell + 2, RGB(20,20,24)); y++; } else y++; continue; }
        if (e->tag == MH_PRE) { if (col > 0) { y++; col = 0; } if (y >= m->top) y++; continue; }
        if (e->tag == MH_TABLE || e->tag == MH_TR || e->tag == MH_TD) { if (col > 0) { y++; col = 0; } if (y >= m->top) y++; continue; }
        if (e->tag == MH_IMG) {
            if (col > 0) { y++; col = 0; }
            char resolved[MYSTI_URL_MAX]; resolved[0]=0;
            if (e->src[0]) mysti_resolve(m, e->src, resolved, (int)sizeof(resolved));
            MystiImgCache *ic = resolved[0] ? mysti_img_find(resolved) : 0;
            int iw = (e->width > 0 ? e->width : (ic && ic->px ? ic->w : 0));
            int ih = (e->height > 0 ? e->height : (ic && ic->px ? ic->h : 0));
            if (iw <= 0) iw = 160;
            if (ih <= 0) ih = 80;
            if (iw > cw - left - right) { int nw = cw-left-right; if(nw>20){ ih = ih * nw / iw; iw = nw; } }
            int rows = (ih + cell - 1) / cell; if (rows < 1) rows = 1;
            if (y + rows >= m->top && y < m->top + m->view_rows) {
                int py = cy + (y - m->top) * cell + 2;
                int ialign = e->align; if (center_depth >= 0 && ialign == 0) ialign = 1;
                int ix = cx + left;
                if (ialign == 1) ix = cx + left + (cw - left - right - iw) / 2;
                else if (ialign == 2) ix = cx + cw - right - iw;
                if (ix < cx + left) ix = cx + left;
                if (ic && ic->px) {
                    /* simple nearest-neighbor draw */
                    for (int yy=0; yy<ih; yy++) {
                        int sy = yy * ic->h / ih;
                        for (int xx=0; xx<iw; xx++) {
                            int sx = xx * ic->w / iw;
                            uint32_t pxp = ic->px[sy*ic->w + sx];
                            int a = (pxp>>24)&0xFF;
                            if (a < 16) continue;
                            gfx_put_pixel(ix + xx, py + yy, (pxp & 0x00FFFFFF));
                        }
                    }
                } else {
                    const char *lab = e->alt[0] ? e->alt : "[image]";
                    gfx_draw_string(lab, ix, py, RGB(120,120,140));
                }
            }
            y += rows;
            continue;
        }

         
        if (e->tag == MH_CENTER) { if (col > 0) { y++; col = 0; } continue; }
         
        if (e->tag == MH_FORM || e->tag == MH_LABEL || e->tag == MH_SELECT ||
            e->tag == MH_OPTION || e->tag == MH_BUTTON) continue;

        /* A FORM CONTROL, drawn as a box on the current line.
         *
         * google.com's search box is an <input type="text" name="q" size="57">,
         * and its two buttons are <input type="submit">. The parser now keeps
         * them; drawing them is what makes the page DO something instead of
         * being a page with a hole in the middle where the thing you came for
         * should be. */
        if (e->tag == MH_INPUT) {
            if (e->inp < 0 || e->inp >= g_mh_input_n) continue;
            MhInput *in = &g_mh_inputs[e->inp];
            if (mh_input_hidden(in)) continue;
            int is_submit = (in->type[0] == 's' && in->type[1] == 'u');
            const char *txt = mh_input_text(in);
            int pw = mh_input_width(in, txt);
             
            if ((col * FONT_ADV + pw) > (cw - left - right) && col > 0) {
                y++;
                col = 0;
            }
            if (y >= m->top && y < m->top + rows) {
                int ialign = e->align; if (center_depth >= 0 && ialign == 0) ialign = 1;
                int px = cx + left + col * FONT_ADV;
                if (ialign == 1) px = cx + left + (cw - left - right - pw) / 2;
                int py = cy + (y - m->top) * cell + 2;
                int ph = cell - 2;
                if (pw < 10) pw = 10;
                if (is_submit) {
                     
                    gfx_fill_rect(px, py, pw, ph, RGB(238, 240, 246));
                    gfx_draw_rect(px, py, pw, ph, RGB(170, 175, 190));
                    int lw = gfx_string_width(in->value[0] ? in->value : "Submit", 1);
                    int lx = px + (pw - lw) / 2;
                    if (lx < px + 2) lx = px + 2;
                    gfx_draw_string(in->value[0] ? in->value : "Submit",
                                    lx, py + 2, RGB(30, 35, 50));
                } else {
                     
                    int focused = (m->focus_input == e->inp);
                    gfx_fill_rect(px, py, pw, ph, RGB(255, 255, 255));
                    gfx_draw_rect(px, py, pw, ph,
                                  focused ? RGB(90, 130, 220) : RGB(170, 175, 190));
                    if (in->value[0]) {
                        gfx_draw_string(in->value, px + 4, py + 2, RGB(20, 20, 24));
                    } else if (in->placeholder[0]) {
                         
                        gfx_draw_string(in->placeholder, px + 4, py + 2,
                                        RGB(150, 150, 160));
                    }
                    if (focused) {
                        int tw = gfx_string_width(in->value, 1);
                        int caret_x = px + 4 + tw;
                        if (caret_x < px + pw - 2)
                            gfx_fill_rect(caret_x, py + 2, 1, ph - 4, RGB(20, 20, 24));
                    }
                     
                    if (m->n_inp_rect < (int)(sizeof(m->inp_rect) / sizeof(m->inp_rect[0]))) {
                        m->inp_rect[m->n_inp_rect] = (Rect){ px, py, pw, ph, e->inp };
                        m->n_inp_rect++;
                    }
                }
            } else if (y >= m->top + rows) {
                 
            } else {
                 
            }
             
            if (!(y >= m->top && y < m->top + rows) && !is_submit) {
                /* The visible branch recorded the rect for text fields; submit
                 * buttons do not take focus. */
            }
            col += (pw + FONT_ADV - 1) / FONT_ADV;
            continue;
        }
    }
done:;

     
     
    mysti_draw_svg(m, cx, cy, cw, ch - (m->status ? 20 : 0));

     
    {
        int sx, sy, sw, sh, tx, ty, tw, th;
        mysti_scrollbar(m, cx, cy, cw, ch - (m->status ? 20 : 0),
                        &sx, &sy, &sw, &sh, &tx, &ty, &tw, &th);
        gfx_fill_rect(sx, sy, sw, sh, RGB(236, 236, 242));
        int max = m->lines - m->view_rows;
        if (max > 0)
            gfx_fill_rect(tx, ty, tw, th,
                          m->scroll_drag ? RGB(120, 120, 200) : RGB(170, 170, 186));
    }

    if (m->status) {
        gfx_fill_rect(cx, cy + ch - 20, cw, 20, T->taskbar_bg);
         
        gfx_draw_string(m->msg[0] ? m->msg : m->title,
                        cx + 10, cy + ch - 14,
                        m->msg[0] ? RGB(255,255,255) : RGB(190,196,212));
        if (m->has_path) {
            char ln[16];
            int v = m->lines, n2 = 0;
            char rev[12];
            do { rev[n2++] = (char)('0' + v % 10); v /= 10; } while (v);
            for (int i = 0; i < n2; i++) ln[i] = rev[n2 - 1 - i];
            ln[n2] = 0;
            gfx_draw_string(ln, cx + cw - 10 - gfx_string_width(ln, 1), cy + ch - 14, RGB(200,200,210));
        }
    }

     
    if (m->dev && m->dev_h > 0) mysti_dev_draw(m, cx, m->dev_y, cw, m->dev_h);

     
    if (m->side) mysti_side_draw(m, cx, cy, cw, ch);

     
    if (m->pick) mysti_pick_draw(m, cx, cy, cw, ch);

     
    if (m->menu) mysti_menu_draw(m, cx, cy, cw, ch);
}

 

 
static void mysti_pick_reload(MystiState *m) {
    m->pick_n = fsb_list(g_root_fs, m->pick_dir, m->pick_ents, MYSTI_PICK_MAX);
    if (m->pick_n < 0) m->pick_n = 0;
    m->pick_sel = 0;
    m->pick_top = 0;
}

static void mysti_pick_open(MystiState *m) {
    UINT32 dir = FSB_ROOT;
    char leaf[FAT32_NAME_MAX], dircase[ED_PATH_MAX];
    if (m->has_path && m->path[0] &&
        fsb_resolve(g_root_fs, m->path, &dir, leaf, sizeof(leaf),
                    dircase, sizeof(dircase)) == 0) {
        m->pick_dir = dir;
        int k = 0;
        while (dircase[k] && k < ED_PATH_MAX - 1) { m->pick_path[k] = dircase[k]; k++; }
        m->pick_path[k] = 0;
    } else {
        m->pick_dir = FSB_ROOT;
        m->pick_path[0] = 0;
    }
    if (!m->pick_ents) {
        m->pick_ents = (Fat32Entry *)kzalloc((UINTN)MYSTI_PICK_MAX * sizeof(Fat32Entry));
        if (!m->pick_ents) { mysti_msg(m, "out of memory"); return; }
    }
    mysti_pick_reload(m);
    m->pick = 1;
}

 
static void mysti_pick_up(MystiState *m) {
    if (!m->pick_path[0]) return;
    char cut[ED_PATH_MAX];
    int n = 0;
    while (m->pick_path[n] && n < ED_PATH_MAX - 1) { cut[n] = m->pick_path[n]; n++; }
    cut[n] = 0;
    while (n > 0 && cut[n - 1] != '/') n--;
    cut[n ? n - 1 : 0] = 0;                 /* drop the separator too */

    UINT32 d = FSB_ROOT;
    char l2[FAT32_NAME_MAX], d2[ED_PATH_MAX];
    if (cut[0] && fsb_resolve(g_root_fs, cut, &d, l2, sizeof(l2), d2, sizeof(d2)) != 0)
        return;                              /* a path we cannot get back from */
    m->pick_dir = d;
    int j = 0;
    while (d2[j] && j < ED_PATH_MAX - 1) { m->pick_path[j] = d2[j]; j++; }
    m->pick_path[j] = 0;
    mysti_pick_reload(m);
}

 
static void mysti_pick_commit(MystiState *m) {
    if (m->pick_n <= 0 || m->pick_sel < 0 || m->pick_sel >= m->pick_n) return;
    Fat32Entry *e = &m->pick_ents[m->pick_sel];
    if (fsb_is_dir(e)) {
        m->pick_dir = e->first_cluster;
        fsb_join(m->pick_path, ED_PATH_MAX, m->pick_path, e->name);
        mysti_pick_reload(m);
        return;
    }
    char path[ED_PATH_MAX];
    fsb_join(path, ED_PATH_MAX, m->pick_path, e->name);
    m->pick = 0;
    mysti_load(m, path);
}

static void mysti_pick_move(MystiState *m, int d) {
    if (m->pick_n <= 0) return;
    int i = m->pick_sel + d;
    if (i < 0) i = 0;
    if (i > m->pick_n - 1) i = m->pick_n - 1;
    m->pick_sel = i;
    if (i < m->pick_top) m->pick_top = i;
    if (m->pick_rows > 0 && i >= m->pick_top + m->pick_rows)
        m->pick_top = i - m->pick_rows + 1;
    int max = m->pick_n - m->pick_rows;
    if (max < 0) max = 0;
    if (m->pick_top > max) m->pick_top = max;
    if (m->pick_top < 0) m->pick_top = 0;
}

 
static void mysti_pick_draw(MystiState *m, int cx, int cy, int cw, int ch) {
    const UINT32 PANEL   = RGB(26, 30, 40);
    const UINT32 ROW_SEL = RGB(72, 52, 128);      /* Mysti purple, not blue */
    const UINT32 DIR_C   = RGB(190, 130, 255);
    const UINT32 TEXT    = RGB(220, 226, 236);
    const UINT32 MUTED   = RGB(130, 138, 155);

    int ph = (ch * 2) / 3;
    if (ph < 140) ph = ch - 40;
    int py = cy + ch - ph;
    gfx_fill_rect(cx, py, cw, ph, PANEL);

    int cell = FONT_W + 2;
    int rows = (ph - 46) / cell;
    if (rows < 1) rows = 1;
    m->pick_rows = rows;

     
    char loc[ED_PATH_MAX + 8];
    int k = 0;
    loc[k++] = '/';
    for (int j = 0; m->pick_path[j] && k < ED_PATH_MAX + 6; j++) loc[k++] = m->pick_path[j];
    loc[k] = 0;
    gfx_draw_string(loc, cx + 10, py + 8, DIR_C);
    gfx_draw_string("Enter open    Bksp up    Esc cancel",
                    cx + 10, py + 8 + cell + 2, MUTED);
    gfx_fill_rect(cx + 10, py + 8 + cell * 2 + 2, cw - 20, 1, RGB(60, 48, 84));

    if (m->pick_n == 0) {
        gfx_draw_string("empty folder", cx + 10, py + 8 + cell * 3 + 8, MUTED);
        return;
    }
    for (int r = 0; r < rows; r++) {
        int i = m->pick_top + r;
        if (i >= m->pick_n) break;
        Fat32Entry *e = &m->pick_ents[i];
        int ry = py + 8 + cell * 3 + 8 + r * cell;
        int on = (i == m->pick_sel);
        if (on) gfx_fill_rect(cx + 4, ry - 1, cw - 8, cell, ROW_SEL);
        /* A folder is a folded square, a file a filled page. At eight pixels a
         * real folder glyph turns to mush, and a shape that admits being a
         * shape beats a drawing that fails at this size. */
        if (fsb_is_dir(e)) gfx_draw_rect(cx + 12, ry + 2, 7, 6, on ? RGB(10,12,18) : DIR_C);
        else             gfx_fill_rect(cx + 14, ry + 1, 4, 8, on ? RGB(10,12,18) : MUTED);
        gfx_draw_string(e->name, cx + 26, ry, on ? RGB(255,255,255) : TEXT);
    }
}

 
static int mysti_page_key(EFI_INPUT_KEY *key) {
    if (key->UnicodeChar >= 32 && key->UnicodeChar < 127) return (int)key->UnicodeChar;
    switch (key->ScanCode) {
    case 0x01: case 0x02: case 0x03: case 0x04:   /* up down right left */
    case 0x05: case 0x06:                          /* home end */
    case 0x07: case 0x08:                          /* pgup pgdn */
    case 0x09: case 0x0A:                          /* insert delete */
        return (int)key->ScanCode;
    case 0x1B: return 0x17;                        /* Escape */
    case 0x39: return ' ';                        /* space */
    case 0x1C: return 13;                         /* enter */
    case 0x1E: return 27;                         /* enter, keypad */
    default: return -1;
    }
}

 
static void mysti_js_page_key(MystiState *m, int k) {
    if (!m->js_ctx) return;
    static char gen[65536];
    int ol = 0; const char *e = 0;
    gen[0] = 0;
    if (mysti_js_tick(m->js_ctx, k, gen, (int)sizeof gen, &ol, &e) != 0) {
        fbcon_dbg("MYSTI: js key failed: ");
        fbcon_dbg(e ? e : "?");
        fbcon_dbg("\n");
        return;
    }
    fbcon_dbg("MYSTI: key ");
    { char b[16]; int n = 0, v = k;
      if (v < 0) v = 0;
      if (!v) b[n++] = '0';
      while (v) { b[n++] = (char)('0' + v % 10); v /= 10; }
      while (n) fbcon_dbg_ch(b[--n]); }
    fbcon_dbg(" -> ");
    { char b[16]; int n = 0, v = ol;
      if (!v) b[n++] = '0';
      while (v) { b[n++] = (char)('0' + v % 10); v /= 10; }
      while (n) fbcon_dbg_ch(b[--n]); }
    fbcon_dbg(" bytes\n");
    if (ol <= 0) return;
    mh_svg_clear();
    mh_grad_clear();
    m->title[0] = 0;
    m->n = mh_parse(gen, m->els, MH_ELEM_MAX, m->title, (int)sizeof(m->title));
    m->dirty = 1;
}

static int mysti_key(Window *w, EFI_INPUT_KEY *key) {
    MystiState *m = (MystiState *)w->state;
    if (!m) return 0;

     
    if (key->ScanCode == 0x58 ||
        (kbd_mod_ctrl() && kbd_mod_alt() && key->UnicodeChar == '9')) {
        m->dev = !m->dev;
        if (m->dev) m->dev_top = 0;
        return 1;
    }

     
    if (kbd_mod_ctrl() &&
        (key->UnicodeChar == ',' || key->UnicodeChar == '<')) {
        m->side = !m->side;
        return 1;
    }

    /* Ctrl+S — save/download current page */
    if (kbd_mod_ctrl() && (key->UnicodeChar == 19 || key->UnicodeChar == 's' || key->UnicodeChar == 'S')) {
        mysti_save_page(m);
        return 1;
    }

     
    if (m->url_edit) {
        int len = my_len(m->url);
        int sa, sf;
        my_sel(m, &sa, &sf);
        int has_sel = (sf > sa);

         
        int ch = (int)key->UnicodeChar;
        if (ch >= 1 && ch <= 26 && ch != 8 && ch != 13) {
            switch (key->UnicodeChar) {
                case 1:                                   /* Ctrl+A */
                    m->url_a = 0; m->url_f = len; m->url_cur = len;
                    return 1;
                case 3: {                                 /* Ctrl+C */
                    if (!has_sel) return 1;              /* nothing selected: no-op */
                    char tmp[MYSTI_URL_MAX];
                    int n = sf - sa;
                    for (int i = 0; i < n && i < MYSTI_URL_MAX - 1; i++)
                        tmp[i] = m->url[sa + i];
                    tmp[n] = 0;
                    clip_set(tmp, n);
                    return 1;
                }
                case 22: {                                /* Ctrl+V */
                    int cn = 0;
                    const char *src = clip_get(&cn);
                    if (!src || cn <= 0) return 1;
                    if (has_sel) { my_del(m, sa, sf); m->url_cur = sa; }
                    my_ins(m, m->url_cur, src);
                    m->url_cur += cn;
                    if (m->url_cur > my_len(m->url)) m->url_cur = my_len(m->url);
                    my_drop_sel(m);
                    return 1;
                }
                case 4:                                  /* Ctrl+D: nothing */
                default: return 1;
            }
        }

        if (KEY_IS_ESC(key)) {
             
            int i = 0;
            while (m->path[i] && i < MYSTI_URL_MAX - 1) { m->url[i] = m->path[i]; i++; }
            m->url[i] = 0;
            m->url_edit = 0;
            m->url_cur = m->url_a = m->url_f = i;
            return 1;
        }
        if (key->UnicodeChar == 13) {                    /* Enter navigates */
            m->url_edit = 0;
            my_drop_sel(m);
            if (m->url[0]) mysti_go(m, m->url, 1);
            return 1;
        }

         
        if (key->UnicodeChar == 0) {
            int shift = kbd_mod_shift();
            switch (key->ScanCode) {
                case 0x01: case 0x02: case 0x03: case 0x04:      /* arrows */
                    if (key->ScanCode == 0x01 || key->ScanCode == 0x04)
                        m->url_cur--;
                    else
                        m->url_cur++;
                    if (m->url_cur < 0) m->url_cur = 0;
                    if (m->url_cur > len) m->url_cur = len;
                     
                    if (shift) { if (m->url_a == m->url_f) m->url_a = m->url_cur;
                                 m->url_f = m->url_cur; }
                    else        my_drop_sel(m);
                    return 1;
                case 0x05:                                        /* Home */
                    m->url_cur = 0;
                    if (shift) { m->url_a = 0; m->url_f = 0; } else my_drop_sel(m);
                    return 1;
                case 0x06:                                        /* End  */
                    m->url_cur = len;
                    if (shift) { m->url_a = len; m->url_f = len; } else my_drop_sel(m);
                    return 1;
                case 0x07: case 0x08:                            /* PgUp/PgDn */
                    return 1;
            }
        }

        /* ---- deletion ---- */
        if (key->UnicodeChar == 8 || key->ScanCode == 0x0E) {   /* Bksp */
            if (has_sel) { my_del(m, sa, sf); m->url_cur = sa; my_drop_sel(m); return 1; }
            if (m->url_cur > 0) { my_del(m, m->url_cur - 1, m->url_cur);
                                  m->url_cur--; my_drop_sel(m); }
            return 1;
        }
        if (key->ScanCode == 0x2A || key->UnicodeChar == 0x7F) { /* Del */
            if (has_sel) { my_del(m, sa, sf); m->url_cur = sa; my_drop_sel(m); return 1; }
            if (m->url_cur < my_len(m->url)) { my_del(m, m->url_cur, m->url_cur + 1);
                                               my_drop_sel(m); }
            return 1;
        }

         
        if (key->UnicodeChar >= 32 && key->UnicodeChar < 127) {
            char c = (char)key->UnicodeChar;
            if (has_sel) { my_del(m, sa, sf); m->url_cur = sa; }
            my_ins_n(m, m->url_cur, &c, 1);      /* one char, and ONE char only */
            m->url_cur++;
            my_drop_sel(m);
            return 1;
        }
        return 1;                       /* swallowed: function keys, etc. */
    }

    /* A FORM CONTROL owns the keyboard while it has the caret.
     *
     * Typing into a search box is the whole point of a search page, and it is
     * the thing that was missing: the box was parsed and drawn, but a keystroke
     * with nowhere to go is a keystroke that the browser eats, so "type and
     * press Enter" was indistinguishable from "the page did nothing".
     *
     * This comes before the link cursor, because Tab in a form moves between
     * the form's controls and not between the page's links, and Enter submits
     * the form rather than following whatever link happens to be highlighted.
     * Printable characters are taken here and nowhere else, so the browser's
     * bare-letter shortcuts (there are none that are not Ctrl-bound below) do
     * not steal them. */
    if (!m->url_edit && !m->pick && !m->menu &&
        m->focus_input >= 0 && m->focus_input < g_mh_input_n) {
        MhInput *fin = &g_mh_inputs[m->focus_input];
        if (mh_input_is_text(fin)) {
            int len = (int)strlen(fin->value);
            if (key->UnicodeChar == 13) {               /* Enter: submit */
                mysti_submit(m);
                return 1;
            }
            if (key->UnicodeChar == 8 || key->ScanCode == 0x0E) {  /* Backspace */
                if (len > 0) fin->value[len - 1] = 0;
                return 1;
            }
            if (key->UnicodeChar == 27) {               /* Esc: unfocus */
                m->focus_input = -1;
                return 1;
            }
            if (key->UnicodeChar == 9 || key->UnicodeChar == 0x16) {
                 
                int dir = (key->UnicodeChar == 0x16) ? -1 : 1;
                int start = m->focus_input;
                int j = start;
                for (int step = 0; step < g_mh_input_n; step++) {
                    j = (j + dir + g_mh_input_n) % g_mh_input_n;
                    if (j == start) break;
                    if (mh_input_is_text(&g_mh_inputs[j])) {
                        m->focus_input = j;
                        return 1;
                    }
                }
                 
            } else if (key->UnicodeChar >= 32 && key->UnicodeChar < 127) {
                 
                if (len < (int)sizeof(fin->value) - 1) {
                    fin->value[len] = (char)key->UnicodeChar;
                    fin->value[len + 1] = 0;
                }
                return 1;
            } else {
                return 1;    
            }
        } else {
            /* A focused submit button: Enter submits, anything else unfocuses
             * it so the page's own shortcuts still work. */
            if (key->UnicodeChar == 13) { mysti_submit(m); return 1; }
        }
    }

     
    if (!m->url_edit && !m->pick && !m->menu && m->has_path) {
        int nl = mysti_n_anchors(m);
        if (nl > 0) {
            if (key->UnicodeChar == 9 || key->UnicodeChar == 0x16) {
                int d = (key->UnicodeChar == 0x16) ? -1 : 1;
                if (m->link_i < 0) m->link_i = d > 0 ? 0 : nl - 1;
                else m->link_i = (m->link_i + d + nl) % nl;
                m->link_a = mysti_nth_anchor(m, m->link_i);
                m->url_edit = 0;
                return 1;
            }
             
            if (key->UnicodeChar == 13 && m->link_a >= 0) {
                int a = m->link_a;
                char href[MYSTI_URL_MAX];
                int k = 0;
                while (m->els[a].href[k] && k < MYSTI_URL_MAX - 1) {
                    href[k] = m->els[a].href[k]; k++;
                }
                href[k] = 0;
                m->link_i = -1; m->link_a = -1;
                mysti_go(m, href, 1);
                return 1;
            }
        }
    }

     
    if (m->pick) {
        if (key->UnicodeChar == 27) { m->pick = 0; return 1; }          /* Esc  */
        if (key->UnicodeChar == 13) { mysti_pick_commit(m); return 1; } /* Enter*/
        if (key->UnicodeChar == 8)  { mysti_pick_up(m); return 1; }    /* Bksp */
        if (key->UnicodeChar == 0) {
            int page = (m->pick_rows > 1) ? m->pick_rows - 1 : 1;
            switch (key->ScanCode) {
                case 0x01: mysti_pick_move(m, -1);   return 1;
                case 0x02: mysti_pick_move(m,  1);   return 1;
                case 0x05: mysti_pick_move(m, -m->pick_n); return 1;
                case 0x06: mysti_pick_move(m,  m->pick_n); return 1;
                case 0x07: mysti_pick_move(m, -page); return 1;
                case 0x08: mysti_pick_move(m,  page); return 1;
            }
        }
        return 1;
    }

    if (m->menu) {
        if (key->UnicodeChar == 27) { m->menu = 0; return 1; }
        if (key->UnicodeChar == 0) {
            switch (key->ScanCode) {
                case 0x01: m->menu_sel = my_menu_step(m, m->menu_sel, -1); return 1;
                case 0x02: m->menu_sel = my_menu_step(m, m->menu_sel, +1); return 1;
                default: return 1;
            }
        }
        if (key->UnicodeChar == 13) { mysti_menu_run(w, m->menu_sel); return 1; }
        return 1;
    }

     
    if (m->js_ctx && !m->url_edit && !m->pick && !m->menu) {
        int k = mysti_page_key(key);
        if (k >= 0) {
            mysti_js_page_key(m, k);
            return 1;
        }
    }

     
    if (key->UnicodeChar == 15) { mysti_pick_open(m); return 1; }
     
    if (key->UnicodeChar == 20) { mysti_tab_new(m); return 1; }
    if (key->UnicodeChar == 23) { mysti_tab_close(m, m->cur); return 1; }
     
    if (key->UnicodeChar == 12) {
        int i = 0;
        while (m->path[i] && i < MYSTI_URL_MAX - 1) { m->url[i] = m->path[i]; i++; }
        m->url[i] = 0;
        m->url_edit = 1;
        m->url_cur = i;
        m->url_a = 0; m->url_f = i;      /* Ctrl+L selects it all */
        return 1;
    }
     
    if (key->UnicodeChar == 3) { mysti_copy(m); return 1; }

     
    if (key->UnicodeChar == 0) {
        int max = m->lines - m->view_rows;
        if (max < 0) max = 0;
        switch (key->ScanCode) {
            case 0x05: m->top = 0; return 1;                       /* Home    */
            case 0x06: m->top = max; return 1;                     /* End     */
            case 0x07: m->top -= m->view_rows;                     /* PageUp  */
                       if (m->top < 0) m->top = 0; return 1;
            case 0x08: m->top += m->view_rows;                     /* PageDn  */
                       if (m->top > max) m->top = max; return 1;
            default: break;
        }
    }

    if (key->UnicodeChar == 27) { wm_close(w); return 1; }
    if (key->UnicodeChar == 0 && key->ScanCode == 0x02) {   /* Down */
        if (m->top < m->lines - m->view_rows) m->top++;
        return 1;
    }
    if (key->UnicodeChar == 0 && key->ScanCode == 0x01) {   /* Up */
        if (m->top > 0) m->top--;
        return 1;
    }
    if (key->UnicodeChar == 0 && key->ScanCode == 0x08) {   /* PgUp */
        if (m->top > m->view_rows) m->top -= m->view_rows; else m->top = 0;
        return 1;
    }
    if (key->UnicodeChar == 0 && key->ScanCode == 0x07) {   /* PgDn */
        if (m->top < m->lines - m->view_rows) m->top += m->view_rows;
        return 1;
    }
    if (key->UnicodeChar == 0 && key->ScanCode == 0x06) {   /* End */
        m->top = m->lines - m->view_rows; if (m->top < 0) m->top = 0; return 1;
    }
    if (key->UnicodeChar == 0 && key->ScanCode == 0x05) {   /* Home */
        m->top = 0; return 1;
    }
     
    if (key->UnicodeChar == 'r' || key->UnicodeChar == 'R') {
        if (m->has_path && m->path[0]) {
            char p[ED_PATH_MAX];
            int i = 0;
            while (m->path[i] && i < ED_PATH_MAX - 1) { p[i] = m->path[i]; i++; }
            p[i] = 0;
            mysti_load(m, p);
        } else mysti_msg(m, "nothing open");
        return 1;
    }
    return 0;
}

static void mysti_menu_draw(MystiState *m, int cx, int cy, int cw, int ch) {
    const MyMenu *M = my_menu(m);
    if (!M) return;
    int w = my_menu_w(M), h = my_menu_h(M);
     
    if (m->menu_x + w > cw) m->menu_x = cw - w;
    if (m->menu_y + h > ch) m->menu_y = ch - h;
    if (m->menu_x < 0) m->menu_x = 0;
    if (m->menu_y < 0) m->menu_y = 0;

    int mx = cx + m->menu_x, my = cy + m->menu_y;
    const UINT32 BG   = RGB(46, 50, 60);
    const UINT32 BD   = RGB(74, 80, 96);
    const UINT32 HI   = RGB(96, 60, 150);
    const UINT32 FG   = RGB(226, 230, 238);
    const UINT32 DIM  = RGB(128, 134, 150);
    const UINT32 DEAD = RGB(96, 100, 112);

    gfx_fill_rect(mx + 3, my + 3, w, h, RGB(0,0,0));       /* drop shadow */
    gfx_fill_rect(mx, my, w, h, BG);
    gfx_draw_rect(mx, my, w, h, BD);

    for (int i = 0; i < M->n; i++) {
        int ry = my_menu_rowy(M, i, my);
        if (M->row[i].id == MY_MENU_SEP) {
             
            gfx_fill_rect(mx + 8, ry + MY_MENU_SEP_H / 2, w - 16, 1, RGB(70, 76, 92));
            continue;
        }
        int on  = (i == m->menu_sel);
        int live = my_menu_enabled(m, i);
        if (on && live) gfx_fill_rect(mx + 2, ry - 1, w - 4, MY_MENU_ITEM_H, HI);
        gfx_draw_string(M->row[i].label, mx + 12, ry, on && live ? RGB(255,255,255)
                                            : live ? FG : DEAD);
        if (M->row[i].hint[0]) {
            int hw = gfx_string_width(M->row[i].hint, 1);
            gfx_draw_string(M->row[i].hint, mx + w - 10 - hw, ry, live ? DIM : DEAD);
        }
    }
}

 
static int mysti_menu_at(MystiState *m, int cx, int cy, int mx, int my) {
    const MyMenu *M = my_menu(m);
    if (!M) return -1;
    int w = my_menu_w(M), h = my_menu_h(M);
    int lx = mx - cx - m->menu_x, ly = my - cy - m->menu_y;
    if (lx < 0 || lx > w || ly < 0 || ly > h) return -1;
    for (int i = M->n - 1; i >= 0; i--) {
        if (M->row[i].id == MY_MENU_SEP) continue;
        int ry = my_menu_rowy(M, i, 0);
        if (ly >= ry && ly < ry + MY_MENU_ITEM_H) return i;
    }
    return -1;
}

static void mysti_save_page(MystiState *m) {
    if (!m->html || m->html_len <= 0) { mysti_msg(m, "nothing to save"); return; }
    if (!g_root_fs) { mysti_msg(m, "no disk"); return; }

    /* ensure /DOWNLOADS exists */
    {   UINT32 dc = FSB_ROOT; char leaf[FAT32_NAME_MAX], dircase[256];
        if (fsb_resolve(g_root_fs, "/DOWNLOADS", &dc, leaf, sizeof(leaf), dircase, sizeof(dircase)) == 0) {
            Fat32Entry e; if (fsb_find(g_root_fs, dc, leaf, &e) != 0) fat32_mkdir(g_root_fs, dc, leaf);
        } else {
            fat32_mkdir(g_root_fs, FSB_ROOT, "DOWNLOADS");
        }
    }

    /* pick a name from URL */
    char name[64]; int ni = 0;
    const char *src = m->url[0] ? m->url : (m->path[0] ? m->path : "page.html");
    const char *last = src;
    /* skip scheme://host */
    const char *p = src;
    while (*p && *p != ':') p++;
    if (p[0]==':' && p[1]=='/' && p[2]=='/') { p += 3; while (*p && *p != '/') p++; last = (*p=='/') ? p+1 : p; }
    for (const char *q = last; *q; q++) if (*q == '/' && q[1]) last = q + 1;
    for (int i = 0; last[i] && last[i] != '?' && last[i] != '#' && ni < 48; i++) {
        char c = last[i];
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '"' || c == '<' || c == '>' || c == '|' || c < 32) c = '_';
        name[ni++] = c;
    }
    if (ni == 0 || (ni==1 && name[0]=='_')) { const char *d="page.html"; ni=0; while(d[ni]) { name[ni]=d[ni]; ni++; } }
    /* add extension if missing */
    int hasdot = 0; for (int i = 0; i < ni; i++) if (name[i] == '.') hasdot = 1;
    if (!hasdot && ni < 56) { name[ni++]='.'; name[ni++]='h'; name[ni++]='t'; name[ni++]='m'; name[ni++]='l'; }
    name[ni] = 0;

    char full[128]; int pi = 0;
    const char *pfx = "/DOWNLOADS/"; while (*pfx) full[pi++] = *pfx++;
    for (int i = 0; name[i] && pi < 120; i++) full[pi++] = name[i];
    full[pi] = 0;

    UINT32 dc = FSB_ROOT; char leaf[FAT32_NAME_MAX], dircase[256];
    if (fsb_resolve(g_root_fs, full, &dc, leaf, sizeof(leaf), dircase, sizeof(dircase)) != 0) { mysti_msg(m, "save failed (path)"); return; }
    { Fat32Entry e; if (fsb_find(g_root_fs, dc, leaf, &e) == 0) fat32_delete(g_root_fs, dc, leaf); }
    int rc = fat32_write_file(g_root_fs, dc, leaf, m->html, (UINT32)m->html_len);
    if (rc == 0) {
        mysti_msg(m, "saved to /DOWNLOADS");
        fbcon_puts("mysti: saved "); fbcon_puts(full); fbcon_puts("\n");
    } else {
        mysti_msg(m, "save failed");
    }
}

static void mysti_menu_run(Window *w, int pick) {
    MystiState *m = (MystiState *)w->state;
    m->menu = 0;
    const MyMenu *M = my_menu(m);
    if (!M || pick < 0 || pick >= M->n) return;
     
    if (!my_menu_enabled(m, pick)) { mysti_msg(m, "not available"); return; }

    switch (M->row[pick].id) {
        case MY_MENU_NEWTAB_LNK:
             
            mysti_tab_new(m);
            mysti_go(m, m->pending, 0);
            break;
        case MY_MENU_COPYADDR:
            if (clip_set(m->pending, -1) == 0) mysti_msg(m, "address copied");
            else                                 mysti_msg(m, "could not copy");
            break;
        case MY_MENU_BACK:   mysti_back(m);  break;
        case MY_MENU_FWD:    mysti_fwd(m);   break;
        case MY_MENU_RELOAD: mysti_go(m, m->path, 0); break;
        case MY_MENU_NEWTAB: mysti_tab_new(m);    break;
        case MY_MENU_CLOSETAB: mysti_tab_close(m, m->cur); break;
        case MY_MENU_OPEN:   mysti_pick_open(m);  break;
        case MY_MENU_SAVE:   mysti_save_page(m);  break;
        case MY_MENU_SOURCE: {
             
            if (!m->has_path || !m->path[0]) { mysti_msg(m, "nothing open"); break; }
            extern void app_handoff_set(const char *p);
            app_handoff_set(m->path);
            const App *ed = app_find("Editor");
            if (!ed) { mysti_msg(m, "no Editor"); break; }
            wm_create(ed);
            break;
        }
        case MY_MENU_TOP:    m->top = 0; break;
        case MY_MENU_SETTINGS: m->side = 1; break;
        case MY_MENU_INSPECT:
        case MY_MENU_INSPECT_LNK: {
            /* open devtools on the Elements tab, scrolled to the right-clicked element */
            m->dev = 1; m->dev_tab = 1; m->dev_top = 0;
            if (m->inspect_el >= 0 && m->inspect_el < m->n) {
                m->dev_top = m->inspect_el;
                int maxt = mysti_dev_total(m) - m->dev_rows; if (maxt < 0) maxt = 0;
                if (m->dev_top > maxt) m->dev_top = maxt;
            }
            mysti_msg(m, "inspecting element");
            break;
        }
        default: break;
    }
}

 
#define MYSTI_WHEEL_LINES 3
static void mysti_wheel(Window *w, int dy, int dx) {
    MystiState *m = w->state;
    if (dx) return;               
    m->dragging    = 0;
    m->scroll_drag = 0;

     
    if (m->dev && m->dev_h > 0 && m->my >= m->dev_y && m->my < m->dev_y + m->dev_h) {
        int total = mysti_dev_total(m);
        int dmax = total - m->dev_rows;
        if (dmax < 0) dmax = 0;
        m->dev_top += dy * 3;
        if (m->dev_top < 0)  m->dev_top = 0;
        if (m->dev_top > dmax) m->dev_top = dmax;
        return;
    }

    int max = m->lines - m->view_rows;
    if (max < 0) max = 0;
    m->top += dy * MYSTI_WHEEL_LINES;
    if (m->top < 0)   m->top = 0;
    if (m->top > max) m->top = max;
}

static void mysti_mouse(Window *w, int mx, int my, int kind) {
    MystiState *m = (MystiState *)w->state;
    if (!m) return;

     
     
    const Theme *T = theme_current();
    const int cx = w->x + 1;
    const int cy = w->y + T->titlebar_height + 1;
    const int cw = w->w - 2;
    const int ch = w->h - T->titlebar_height - 2;
    mx += cx;
    my += cy;

     
    m->mx = mx;
    m->my = my;

     
    if (m->menu) {
        if (kind == WM_MOUSE_PRESS) {
            int hit = mysti_menu_at(m, cx, cy, mx, my);
            if (hit >= 0) mysti_menu_run(w, hit); else m->menu = 0;
        } else if (kind == WM_MOUSE_HOVER) {
            int hit = mysti_menu_at(m, cx, cy, mx, my);
            if (hit >= 0) m->menu_sel = hit;
        }
        return;
    }
     
    if (m->dev && m->dev_h > 0 && my >= m->dev_y && my < m->dev_y + m->dev_h) {
        if (kind == WM_MOUSE_PRESS) {
            int lx = mx - cx, ly = my - m->dev_y;
            for (int i = 0; i < 3; i++)
                if (rect_hit(m->r_devtab[i], lx, ly)) {
                    if (m->dev_tab != i) { m->dev_tab = i; m->dev_top = 0; }
                    return;
                }
        }
        if (kind != WM_MOUSE_RIGHT) return;
    }

     
    if (kind == WM_MOUSE_RIGHT) {
        int rr = mysti_run_at(m, mx, (my - cy - m->chrome_h) / (FONT_W + 2));
        m->inspect_el = (rr >= 0) ? m->run[rr].el : -1;
        if (rr >= 0) {
            MhEl *he = &m->els[m->run[rr].el];
            if (he->tag == MH_A && he->href[0]) {
                int k = 0;
                while (he->href[k] && k < MYSTI_URL_MAX - 1) { m->pending[k] = he->href[k]; k++; }
                m->pending[k] = 0;
                m->menu = 2;                 /* 2 = the link menu */
                m->menu_x = mx - cx; m->menu_y = my - cy;
                m->menu_sel = 0;
                return;
            }
        }
         
        m->menu = 1; m->menu_x = mx - cx; m->menu_y = my - cy;
        int best = -1, bd = 1 << 30;
        const MyMenu *M = my_menu(m);
        if (M) for (int i = 0; i < M->n; i++) {
            if (M->row[i].id == MY_MENU_SEP) continue;
            int ry = my_menu_rowy(M, i, m->menu_y), d = my - cy - ry;
            if (d < 0) d = -d;
            if (d < bd) { bd = d; best = i; }
        }
        m->menu_sel = best >= 0 ? best : 0;
        return;
    }

     
    if (kind == WM_MOUSE_HOVER) {
        int r = mysti_run_at(m, mx, (my - cy - m->chrome_h) / (FONT_W + 2));
        if (r >= 0) {
            int a = mysti_anchor_at(m, m->run[r].el);
             
            if (a >= 0 && m->els[a].href[0]) mysti_msg(m, m->els[a].href);
            else if (!m->url_edit) m->msg[0] = 0;
        }
    }

     
    if (my < cy + m->chrome_h) {
        if (kind == WM_MOUSE_HOVER) {
             
            int lx = mx - cx, ly = my - cy;
            m->hover_btn = 0;
            m->hover_tab = -1;
            if      (rect_hit(m->r_back,   lx, ly)) m->hover_btn = 1;
            else if (rect_hit(m->r_fwd,    lx, ly)) m->hover_btn = 2;
            else if (rect_hit(m->r_reload, lx, ly)) m->hover_btn = 3;
            else if (rect_hit(m->r_home,   lx, ly)) m->hover_btn = 4;
            else if (rect_hit(m->r_newtab, lx, ly)) m->hover_btn = 5;
            else if (rect_hit(m->r_gear,   lx, ly)) m->hover_btn = 6;
            else if (rect_hit(m->r_max,    lx, ly)) m->hover_btn = 7;
            else {
                for (int i = 0; i < m->ntab && i < MYSTI_TAB_MAX; i++)
                    if (rect_hit(m->r_tab[i], lx, ly)) { m->hover_tab = i; break; }
            }
            return;
        }
        if (kind != WM_MOUSE_PRESS) return;

        int lx = mx - cx, ly = my - cy;
        if (rect_hit(m->r_newtab, lx, ly))          { mysti_tab_new(m);    return; }
        if (rect_hit(m->r_back,   lx, ly))          { mysti_back(m);       return; }
        if (rect_hit(m->r_fwd,    lx, ly))          { mysti_fwd(m);        return; }
        if (rect_hit(m->r_reload, lx, ly))          { mysti_go(m, m->path, 0); return; }
        if (rect_hit(m->r_home,   lx, ly))          { mysti_home(m);       return; }
        if (rect_hit(m->r_gear,   lx, ly))          { m->side = !m->side;  return; }
        if (rect_hit(m->r_max,    lx, ly))          { mysti_set_win(w, m, !m->maximised); return; }
        if (rect_hit(m->r_url,    lx, ly)) {
             
            m->url_edit = 1;
            {   int n = my_len(m->url);
                m->url_cur = n;
                m->url_a = 0; m->url_f = n;   /* first thing typed replaces it */
            }
            return;
        }
        for (int i = 0; i < m->ntab && i < MYSTI_TAB_MAX; i++) {
            if (rect_hit(m->r_tabx[i], lx, ly)) { mysti_tab_close(m, i); return; }
            if (rect_hit(m->r_tab[i],  lx, ly)) { mysti_tab_select(m, i); return; }
        }
        return;
    }

     
    if (m->side && m->side_w > 0 &&
        mx >= m->side_x && mx < m->side_x + m->side_w &&
        my >= m->side_y && my < m->side_y + m->side_h) {
        if (kind == WM_MOUSE_PRESS) {
             
            int hit = mysti_side_at(m, mx - cx, my - cy - m->chrome_h);
            if (hit == -1) m->side = 0;
            else if (hit > 0) mysti_side_run(m, hit);
        }
        return;
    }

     
    if (!m->has_path) {
        if (kind == WM_MOUSE_PRESS) {
            int hit = mysti_ntp_at(m, mx - cx, my - cy - m->chrome_h);
            if (hit == -1) {                    /* the field: focus the bar */
                m->url_edit = 1;
                {   int n = my_len(m->url);
                    m->url_cur = n; m->url_a = 0; m->url_f = n; }
                return;
            }
            if (hit > 0) { mysti_ntp_go(m, hit); return; }
        }
         
        if (kind == WM_MOUSE_RIGHT) { m->menu = 1; m->menu_x = mx - cx;
                                      m->menu_y = my - cy; m->menu_sel = 0; return; }
        if (kind != WM_MOUSE_PRESS && kind != WM_MOUSE_HOVER) return;
    }

    /* ---- form controls: focus and submit ----
     *
     * A click on a text field puts the caret in it; a click on a submit button
     * sends the form. A click that lands on NEITHER unfocuses whatever field
     * had the caret, because a field that stays focused after you have clicked
     * away is a field that steals the keyboard from the page.
     *
     * This is before the link-following path: an <input type="submit"> inside a
     * form submits the form, it does not navigate to the form's action as a
     * plain link -- and a text field must take focus before the drag-to-select
     * path below decides the press was the start of a selection. */
    if (kind == WM_MOUSE_PRESS) {
        int hit_inp = -1;
        for (int i = 0; i < m->n_inp_rect; i++) {
            Rect *r = &m->inp_rect[i];
            if (mx >= r->x && mx < r->x + r->w &&
                my >= r->y && my < r->y + r->h) { hit_inp = r->id; break; }
        }
        if (hit_inp >= 0 && hit_inp < g_mh_input_n) {
            MhInput *in = &g_mh_inputs[hit_inp];
            if (in->type[0] == 's' && in->type[1] == 'u') {
                /* A submit button: focus it for the form association, submit,
                 * and do not start a drag. */
                m->focus_input = hit_inp;
                m->dragging = 0;
                mysti_submit(m);
                return;
            }
            m->focus_input = hit_inp;
            m->url_edit = 0;         
            m->dragging = 0;
            return;
        }
         
        if (m->focus_input >= 0) m->focus_input = -1;
    }

     
    if (kind == WM_MOUSE_PRESS && !m->drag_moved) {
        int r = mysti_run_at(m, mx, (my - cy - m->chrome_h) / (FONT_W + 2));
        if (r >= 0) {
             
            int a = mysti_anchor_at(m, m->run[r].el);
            if (a >= 0 && m->els[a].href[0]) {
                m->dragging = 0;
                mysti_go(m, m->els[a].href, 1);
                return;
            }
        }
    }

     
    {
        int sx, sy, sw, sh, tx, ty, tw, th;
        int body_h = ch - m->chrome_h - (m->status ? 20 : 0);
        if (body_h < 20) body_h = 20;
        mysti_scrollbar(m, cx, cy + m->chrome_h, cw, body_h,
                        &sx, &sy, &sw, &sh, &tx, &ty, &tw, &th);
        if (kind == WM_MOUSE_HOVER || kind == WM_MOUSE_PRESS ||
            kind == WM_MOUSE_RELEASE || kind == WM_MOUSE_LEAVE) {
            int on_thumb = (mx >= tx && mx < tx + tw && my >= ty && my < ty + th);
            int on_track = (mx >= sx && mx < sx + sw && my >= sy && my < sy + sh);
            if (m->scroll_drag) {
                if (kind == WM_MOUSE_RELEASE || kind == WM_MOUSE_LEAVE) {
                    m->scroll_drag = 0;
                } else {
                    int max = m->lines - m->view_rows;
                    int track = sh - th;
                    if (max > 0 && track > 0)
                        m->top = (my - ty - th / 2) * max / track;
                    if (m->top < 0) m->top = 0;
                    if (m->top > max) m->top = max;
                    return;
                }
            }
            if (kind == WM_MOUSE_PRESS && on_track) {
                m->scroll_drag = 1;
                m->drag_moved = 1;
                 
                int max = m->lines - m->view_rows;
                if (!on_thumb) {
                    m->top += (my < ty) ? -m->view_rows : m->view_rows;
                    if (m->top < 0) m->top = 0;
                    if (max > 0 && m->top > max) m->top = max;
                }
                return;
            }
            if (on_thumb) return;          /* not a drag-to-scroll either */
        }
    }

    switch (kind) {
        case WM_MOUSE_PRESS:
            m->dragging = 1;
            m->drag_last_y = my;
            m->drag_moved = 0;
            {    
                int r = mysti_run_at(m, mx, (my - cy - m->chrome_h) / (FONT_W + 2));
                if (r >= 0) {
                    m->sel_a_el = m->run[r].el; m->sel_a_off = m->run[r].off;
                    m->sel_f_el = m->run[r].el; m->sel_f_off = m->run[r].off;
                    m->sel_dragging = 1;
                } else {
                    m->sel_a_el = m->sel_f_el = -1;
                }
            }
            return;
        case WM_MOUSE_RELEASE:
            m->dragging = 0;
            m->sel_dragging = 0;
            return;
        case WM_MOUSE_LEAVE:
            m->dragging = 0;
            return;
        default: break;
    }

     
    if (m->sel_dragging) {
        int r = mysti_run_at(m, mx, (my - cy - m->chrome_h) / (FONT_W + 2));
        if (r >= 0) { m->sel_f_el = m->run[r].el; m->sel_f_off = m->run[r].off; }
        return;
    }

     
    if (m->dragging) {
        int d = m->drag_last_y - my;
        if (d) {
             
            int nt = m->top + d / (FONT_W + 2);
            int max = m->lines - m->view_rows;
            if (max < 0) max = 0;
            if (nt < 0) nt = 0;
            if (nt > max) nt = max;
            if (nt != m->top) m->drag_moved = 1;
            m->top = nt;
            m->drag_last_y = my;
        }
        return;
    }
    (void)mx;
}

 
static char g_pending[ED_PATH_MAX];

void mysti_load_path(const char *p) {
    int i = 0;
    if (!p) { g_pending[0] = 0; return; }
    while (p[i] && i < ED_PATH_MAX - 1) { g_pending[i] = p[i]; i++; }
    g_pending[i] = 0;
}


static void mysti_open(Window *w) {
    MystiState *m = (MystiState *)w->state;
    if (!m) return;
     
    fbcon_dbg("MYSTI: open\n");
    m->status = 1;
    m->msg[0] = 0;
     
     
     
    if (!m->tab) {
        m->tab = (MystiTab *)kzalloc((UINTN)MYSTI_TAB_MAX * sizeof(MystiTab));
        if (!m->tab) { mysti_msg(m, "out of memory"); return; }
    }
    if (!m->run) {
        m->run = (MystRun *)kzalloc((UINTN)MYST_RUN_MAX * sizeof(MystRun));
        if (!m->run) { mysti_msg(m, "out of memory"); return; }
    }
    m->ntab = 1;
    m->cur  = 0;
    m->url_edit = 0;
     
    m->hover_tab = -1;
    m->hover_btn = 0;
    m->focus_input = -1;
    m->n_inp_rect = 0;

     
    m->cfg_home     = sysconf_get_int("mysti_home", 1);
    m->cfg_search   = sysconf_get_int("mysti_search", 0);
    m->cfg_devtools = sysconf_get_int("mysti_devtools", 0);
    m->cfg_theme    = mysti_theme_index();
    {
        char tn[32];
        if (sysconf_get("theme", tn, (int)sizeof(tn)) == 0 && tn[0]) {
            for (int i = 0; i < theme_count(); i++) {
                const char *a = theme_at(i)->name, *b = tn;
                int ok = 1;
                while (*a && *b) { if (*a != *b) { ok = 0; break; } a++; b++; }
                if (ok && !*b) { theme_set(theme_at(i)); m->cfg_theme = i; break; }
            }
        }
    }
    m->dev = m->cfg_devtools;
    g_console_n = 0;
    mysti_console(m, "Mysti devtools ready - F12 toggles, right-click for Inspect");
    mysti_console(m, "UA: Chrome/131 (HTTP + navigator.userAgent)");

     
    if (g_pending[0]) {
        mysti_load(m, g_pending);
        g_pending[0] = 0;
    } else if (m->cfg_home == 1) {
         
        mysti_home(m);
    } else {
        m->has_path = 0;
        m->path[0]  = 0;
    }

    int i = 0;
    while (m->path[i] && i < MYSTI_URL_MAX - 1) { m->url[i] = m->path[i]; i++; }
    m->url[i] = 0;
     
    if (!m->has_path && !m->loading) {
        m->url_edit = 1;
        m->url_cur = 0;
        m->url_a = 0; m->url_f = 0;
    }
}

static void mysti_ext_free(MystiState *m) {
    if (!m) return;
    m->ext_css_n = 0;
    m->ext_css_i = 0;
    m->ext_js_n = 0;
    m->ext_js_i = 0;
    m->ext_phase = 0;
}

static void mysti_close(Window *w) {
    MystiState *m = (MystiState *)w->state;
    if (!m) return;
    mysti_ext_free(m);
    if (m->html) kfree(m->html);
    if (m->els)  kfree(m->els);
    if (m->pick_ents) kfree(m->pick_ents);
    if (m->run) kfree(m->run);
     
    if (m->tab) {
        for (int i = 0; i < MYSTI_TAB_MAX; i++) {
            if (m->tab[i].html) kfree(m->tab[i].html);
            if (m->tab[i].els)  kfree(m->tab[i].els);
        }
        kfree(m->tab);
    }
}

static void mysti_context_menu(Window *w, int mx, int my) {
    mysti_mouse(w, mx, my, WM_MOUSE_RIGHT);
}

const App app_mysti = {
    .name = "Mysti",
    .icon_kind = ICON_STORE,
    .accent_kind = 1,
    .default_w = 900,
    .default_h = 600,
    .open = mysti_open,
    .draw = mysti_draw,
    .key = mysti_key,
    .tick = mysti_tick,
    .close = mysti_close,
    .mouse = mysti_mouse,
    .context_menu = mysti_context_menu,
    .wheel = mysti_wheel,
};
