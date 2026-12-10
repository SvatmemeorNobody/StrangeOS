#include "lemumgr.h"
#include "../../kernel.h"
#include "../../lib/gfx/gfx.h"
#include "../../lib/theme/theme.h"
#include "../../gui/icons.h"
#include "../../gui/wm.h"
#include "../../lib/sysconfig/sysconf.h"
#include "../../lib/libc/string.h"
#include "../../fs/fat32.h"
#include "../../net/net.h"
#include "../../mem/heap.h"
#include "../../sched/thread.h"

extern Fat32 *g_root_fs;

typedef struct { const char *url_name; const char *dst_dir; const char *dst_name; const char *label; } DlItem;
static const DlItem g_items[] = {
    {"ld-musl-x86_64.so.1",  "lib",   "ld-musl-x86_64.so.1", "musl loader"},
    {"ld-linux-x86-64.so.2", "lib64", "ld-linux-x86-64.so.2", "glibc ld-linux"},
    {"libc.so.6",            "lib64", "libc.so.6",            "glibc libc"},
    {"libm.so.6",            "lib64", "libm.so.6",            "glibc libm"},
    {"libdl.so.2",           "lib64", "libdl.so.2",           "glibc libdl"},
    {"libpthread.so.0",      "lib64", "libpthread.so.0",      "glibc libpthread"},
    {"librt.so.1",           "lib64", "librt.so.1",           "glibc librt"},
};
#define N_ITEMS (sizeof(g_items)/sizeof(g_items[0]))

typedef struct {
    int sel;
    int ox, oy;
    volatile int busy;
    volatile int done;
    volatile int ok_count;
    volatile int fail_count;
    char status[128];
    char detail[128];
    Rect btn_dl;
    Rect btn_refresh;
} LMState;

static void set_status(LMState *s, const char *a){ int i=0; if(!a)a=""; while(a[i]&&i<127){s->status[i]=a[i];i++;} s->status[i]=0; }
static void set_detail(LMState *s, const char *a){ int i=0; if(!a)a=""; while(a[i]&&i<127){s->detail[i]=a[i];i++;} s->detail[i]=0; }
static void s_copy(char *d, const char *s, int n){ int i=0; if(!s)s=""; while(s[i]&&i<n-1){d[i]=s[i];i++;} d[i]=0; }
static void s_cat(char *d, const char *s, int n){ int i=(int)strlen(d),j=0; if(!s)return; while(s[j]&&i+j<n-1){d[i+j]=s[j];j++;} d[i+j]=0; }

static UINT32 ensure_dir(UINT32 parent, const char *name){
    if (!g_root_fs) return 0;
    UINT32 c = fat32_lookup(g_root_fs, parent, name);
    if (c) return c;
    if (fat32_mkdir(g_root_fs, parent, name) != 0) return 0;
    return fat32_lookup(g_root_fs, parent, name);
}

static int ensure_layers_path(UINT32 *out_lemu, UINT32 *out_lib, UINT32 *out_lib64){
    if (!g_root_fs) return -1;
    UINT32 layers = ensure_dir(g_root_fs->root_cluster, "LAYERS");
    if (!layers) return -2;
    UINT32 lemu = ensure_dir(layers, "LEMU");
    if (!lemu) return -3;
    UINT32 lib = ensure_dir(lemu, "lib");
    UINT32 lib64 = ensure_dir(lemu, "lib64");
    if (!lib || !lib64) return -4;
    if (out_lemu) *out_lemu = lemu;
    if (out_lib) *out_lib = lib;
    if (out_lib64) *out_lib64 = lib64;
    return 0;
}

static void download_thread(void *arg){
    LMState *st = (LMState*)arg;
    st->busy = 1; st->done = 0; st->ok_count = 0; st->fail_count = 0;
    set_status(st, "Checking internet...");
    set_detail(st, "ONLY when internet is available. Download once.");

    if (!net_ready()) {
        /* try a quick wake; net_ready means stack up */
        set_status(st, "No internet / network not ready.");
        set_detail(st, "Connect network, then try again.");
        st->busy = 0; st->done = 1; return;
    }

    UINT32 lib=0, lib64=0;
    if (ensure_layers_path(0, &lib, &lib64) != 0) {
        set_status(st, "Failed to create /LAYERS/LEMU dirs.");
        st->busy = 0; st->done = 1; return;
    }

    for (UINTN i=0;i<N_ITEMS;i++){
        char url[256];
        s_copy(url, "https://raw.githubusercontent.com/SvatmemeorNobody/StrangeOS/main/layers/pull/runtime/", sizeof(url));
        s_cat(url, g_items[i].url_name, sizeof(url));
        char msg[128]; s_copy(msg, "Downloading ", sizeof(msg)); s_cat(msg, g_items[i].label, sizeof(msg)); s_cat(msg, "...", sizeof(msg));
        set_status(st, msg);
        set_detail(st, url);

        /* allocate download buffer (max 3MB) */
        int cap = 3*1024*1024;
        char *buf = (char*)kmalloc((UINTN)cap);
        if (!buf) { st->fail_count++; set_detail(st, "Out of memory"); continue; }
        int got = 0;
        int rc = http_get(url, buf, cap, &got);
        if (rc != 0 || got <= 0) {
            char e[128]; s_copy(e, "Download failed: ", sizeof(e)); s_cat(e, g_items[i].url_name, sizeof(e));
            set_status(st, e);
            set_detail(st, "No internet or repo file missing.");
            kfree(buf); st->fail_count++;
            continue;
        }
        UINT32 dir = (g_items[i].dst_dir[0]=='l' && g_items[i].dst_dir[3]=='6') ? lib64 : lib; /* lib64 */
        if (strcmp(g_items[i].dst_dir, "lib") == 0) dir = lib;
        else dir = lib64;
        int wrc = fat32_write_file(g_root_fs, dir, g_items[i].dst_name, buf, (UINT32)got);
        kfree(buf);
        if (wrc != 0) {
            char e[128]; s_copy(e, "Write failed: ", sizeof(e)); s_cat(e, g_items[i].dst_name, sizeof(e));
            set_status(st, e); st->fail_count++;
        } else {
            st->ok_count++;
            char okm[128]; s_copy(okm, "Saved ", sizeof(okm)); s_cat(okm, g_items[i].dst_name, sizeof(okm));
            set_detail(st, okm);
        }
    }

    if (st->fail_count == 0) set_status(st, "Done. Dynamic libraries installed to /LAYERS/LEMU.");
    else set_status(st, "Finished with some failures (see detail).");
    st->busy = 0; st->done = 1;
}

static void start_download(LMState *st){
    if (st->busy) return;
    static LMState *g_arg; g_arg = st; /* single window use */
    thread_create("lemu-dl", download_thread, g_arg);
}

static void lm_open(Window *w){
    LMState *st = (LMState*)w->state;
    memset(st, 0, sizeof(*st));
    set_status(st, "Ready. Download libs only when internet is available.");
    set_detail(st, "Files are stored once in /LAYERS/LEMU.");
}

static void lm_close(Window *w){ (void)w; }

static void lm_draw(Window *w, int x, int y, int ww, int hh){
    LMState *st = (LMState*)w->state;
    const Theme *T = theme_current();
    st->ox = x; st->oy = y;
    gfx_fill_rect(x,y,ww,hh,T->win_bg);
    gfx_draw_string_scaled("LEmu Manager", x+16, y+14, 2, T->win_text);
    gfx_draw_string("Linux ELF layer for StrangeOS", x+16, y+42, T->win_text_dim);

    int yy = y + 72;
    gfx_fill_rounded_rect(x+16, yy, ww-32, 110, 10, T->tile_bg);
    gfx_draw_string("Mode", x+28, yy+12, T->win_text_dim);
    int mode = sysconf_lemu_mode();
    const char *m = (mode==LEMU_MODE_FULL)?"FULL (default) - Linux FS inside /LAYERS/LEMU":(mode==LEMU_MODE_SANDBOX)?"SANDBOX - confined to /LAYERS/LEMU":"OFF - password required, protected paths blocked";
    gfx_draw_string(m, x+120, yy+12, T->win_text);
    gfx_draw_string("Layer", x+28, yy+34, T->win_text_dim);
    gfx_draw_string("/LAYERS/LEMU", x+120, yy+34, T->win_text);
    gfx_draw_string("Dyn libs", x+28, yy+56, T->win_text_dim);
    gfx_draw_string("Download once from GitHub repo (internet only)", x+120, yy+56, T->win_text);
    gfx_draw_string("Status", x+28, yy+78, T->win_text_dim);
    gfx_draw_string(st->status[0]?st->status:"Ready", x+120, yy+78, st->busy?T->accent:T->win_text);

    yy += 126;
    st->btn_dl = (Rect){x+16, yy, 260, 36, 0};
    st->btn_refresh = (Rect){x+286, yy, 120, 36, 0};
    gfx_fill_rounded_rect(st->btn_dl.x, st->btn_dl.y, st->btn_dl.w, st->btn_dl.h, 8, st->busy?T->win_border:T->accent);
    gfx_draw_string("Download Dynamic Libraries", st->btn_dl.x+18, st->btn_dl.y+11, st->busy?T->win_text_dim:T->panel_bg);
    gfx_fill_rounded_rect(st->btn_refresh.x, st->btn_refresh.y, st->btn_refresh.w, st->btn_refresh.h, 8, T->tile_bg);
    gfx_draw_rect(st->btn_refresh.x, st->btn_refresh.y, st->btn_refresh.w, st->btn_refresh.h, T->win_border);
    gfx_draw_string("Refresh", st->btn_refresh.x+34, st->btn_refresh.y+11, T->win_text);

    yy += 52;
    gfx_draw_string(st->detail, x+16, yy, T->win_text_dim);
    yy += 24;
    gfx_draw_string("Files (saved to /LAYERS/LEMU, kept on disk):", x+16, yy, T->win_text_dim);
    yy += 18;
    for (UINTN i=0;i<N_ITEMS;i++){
        char line[160]; s_copy(line, "- ", sizeof(line)); s_cat(line, g_items[i].dst_dir, sizeof(line)); s_cat(line, "/", sizeof(line)); s_cat(line, g_items[i].dst_name, sizeof(line));
        gfx_draw_string(line, x+24, yy, T->win_text);
        yy += 16;
        if (yy > y + hh - 20) break;
    }
}

static void lm_mouse(Window *w, int mx, int my, int kind){
    if (kind != WM_MOUSE_PRESS) return;
    LMState *st = (LMState*)w->state;
    mx += st->ox; my += st->oy;
    if (rect_hit(st->btn_dl, mx, my)) { start_download(st); return; }
    if (rect_hit(st->btn_refresh, mx, my)) { if(!st->busy) { set_status(st, "Ready."); set_detail(st, "Files are stored once in /LAYERS/LEMU."); } return; }
}

static int lm_key(Window *w, EFI_INPUT_KEY *key){
    if (KEY_IS_ESC(key) || key->ScanCode == 0x17) { wm_close(w); return 1; }
    if (key->UnicodeChar == '\r') { start_download((LMState*)w->state); return 1; }
    return 0;
}

const App app_lemumgr = {
    .name = "LEmu Manager",
    .icon_kind = ICON_SETTINGS,
    .accent_kind = 1,
    .default_w = 760,
    .default_h = 460,
    .open = lm_open,
    .draw = lm_draw,
    .key = lm_key,
    .close = lm_close,
    .mouse = lm_mouse,
};
