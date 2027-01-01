#include "settings.h"
#include "../../kernel.h"
#include "../../lib/gfx/gfx.h"
#include "../../lib/theme/theme.h"
#include "lib/i18n/i18n.h"
#include "../../lib/sysconfig/sysconf.h"
#include "../../hw/kbd.h"
#include "../../lib/driver/driver.h"
#include "../../gui/icons.h"
#include "../../gui/logo.h"
#include "../../gui/wm.h"
#include "../../hw/ata.h"
#include "../../lib/rtc/rtc.h"
#include "../../lib/version.h"
#include "../app.h"
#include "../../net/net.h"
#include "../../mem/heap.h"
#include "../../sched/thread.h"
#include "../../fs/fat32.h"

extern Fat32 *g_root_fs;

enum { TAB_PERSONALIZE = 0, TAB_SYSTEM, TAB_LEMU, TAB_ABOUT, TAB_N };

#define SC_UP    0x01
#define SC_DOWN  0x02
#define SC_RIGHT 0x03
#define SC_LEFT  0x04
#define SC_HOME  0x05
#define SC_END   0x06
#define SC_PGUP  0x07
#define SC_PGDN  0x08
#define SC_ESC   0x17

#define SYS_ROWS 5

static const char *g_tab_name[TAB_N] = { "Personalization", "System", "LEmu", "About" };
static void settings_localize(void){ g_tab_name[0]=i18n_t("Personalization","Персонализация"); g_tab_name[1]=i18n_t("System","Система"); g_tab_name[2]="LEmu"; g_tab_name[3]=i18n_t("About","О системе"); }

typedef struct {
    int tab;
    int sel_theme;
    int sel_row;
    int ox, oy;
    Rect tab_hit[TAB_N];
    Rect toggle_hit[SYS_ROWS];
    Rect theme_hit[16];
    Rect lemu_btn_dl;
    Rect lemu_btn_full;
    Rect lemu_btn_sandbox;
    Rect lemu_btn_off;
    volatile int lemu_busy;
    volatile int lemu_done;
    volatile int lemu_ok;
    volatile int lemu_fail;
    char lemu_status[128];
    char lemu_detail[128];
    int  pw_mode;        /* 1 = entering password to disable LEmu sandbox */
    char pw[32];
    int  pw_len;
    char pw_msg[64];
} SettingsState;

static int g_want_tab = SETTINGS_TAB_PERSONALIZE;
void settings_want_tab(int tab) { g_want_tab = tab; }
int  settings_want_tab_get(void) { return g_want_tab; }

static ThemeApplyFn g_theme_apply = 0;
void settings_set_theme_apply(ThemeApplyFn fn) { g_theme_apply = fn; }

static int clampi(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static int utoa_buf(UINT32 v, char *out) {
    char t[16];
    int k = 0;
    if (v == 0) t[k++] = '0';
    while (v > 0 && k < 15) { t[k++] = (char)('0' + (v % 10)); v /= 10; }
    int n = 0;
    while (k > 0) out[n++] = t[--k];
    out[n] = 0;
    return n;
}

static void cat(char *dst, int *n, int cap, const char *s) {
    while (*s && *n < cap - 1) dst[(*n)++] = *s++;
    dst[*n] = 0;
}

static void cat_u(char *dst, int *n, int cap, UINT32 v) {
    char t[16];
    utoa_buf(v, t);
    cat(dst, n, cap, t);
}

static void draw_section_title(const Theme *T, int x, int y, const char *s) {
    gfx_draw_string(s, x, y, T->win_text_dim);
}

static void draw_info_row(const Theme *T, int x, int y, int w, const char *k, const char *v) {
    gfx_draw_string(k, x, y, T->win_text_dim);
    int vx = x + 170;
    int maxw = x + w - vx;
    if (maxw < 40) maxw = 40;
    (void)maxw;
    gfx_draw_string(v, vx, y, T->win_text);
}

static void toggle_row(const Theme *T, Rect r, const char *label, int on,
                       const char *explain, int sel) {
    UINT32 bg = sel ? T->tile_focus : T->tile_bg;
    gfx_fill_rounded_rect(r.x, r.y, r.w, r.h, 8, bg);
    if (sel)
        gfx_draw_rect(r.x, r.y, r.w, r.h, T->accent);

    gfx_draw_string(label, r.x + 14, r.y + 8, T->win_text);
    if (explain)
        gfx_draw_string(explain, r.x + 14, r.y + 24, T->win_text_dim);

    int sw = 44;
    int sh = 24;
    int sx = r.x + r.w - sw - 14;
    int sy = r.y + (r.h - sh) / 2;
    UINT32 track = on ? T->accent : T->win_border;
    gfx_fill_rounded_rect(sx, sy, sw, sh, sh / 2, track);
    int knob_r = sh / 2 - 4;
    int kx = on ? (sx + sw - sh / 2) : (sx + sh / 2);
    gfx_fill_circle(kx, sy + sh / 2, knob_r, RGB(255, 255, 255));
}

static void draw_about(const Theme *T, int x, int y, int w, int h) {
    int pad = 0;
    (void)h;

    /* Header card */
    int card_h = 92;
    gfx_fill_rounded_rect(x, y, w, card_h, 10, T->tile_bg);
    logo_draw_tile(x + 20, y + 20, 52, T->panel_bg, T->win_text, T->accent);

    char ver[64];
    int vn = 0;
    cat(ver, &vn, sizeof(ver), "StrangeOS ");
    cat(ver, &vn, sizeof(ver), STRANGEOS_VERSION_STRING);
    gfx_draw_string_scaled(ver, x + 88, y + 20, 2, T->win_text);
    gfx_draw_string("x86_64 UEFI standalone operating system", x + 88, y + 50, T->win_text_dim);
    if (!sysconf_show_version())
        gfx_draw_string("Version label is hidden by System setting", x + 88, y + 66, T->accent);
    else
        gfx_draw_string("Built from source - no telemetry by default", x + 88, y + 66, T->win_text_dim);

    y += card_h + 18;

    /* Info card */
    int info_h = 170;
    gfx_fill_rounded_rect(x, y, w, info_h, 10, T->tile_bg);
    draw_section_title(T, x + 16, y + 14, "System information");
    int iy = y + 38;
    int ix = x + 16;
    int iw = w - 32;

    char b[64];
    int n;

    n = 0;
    cat_u(b, &n, sizeof(b), (UINT32)gfx_width());
    cat(b, &n, sizeof(b), " x ");
    cat_u(b, &n, sizeof(b), (UINT32)gfx_height());
    cat(b, &n, sizeof(b), " px");
    draw_info_row(T, ix, iy, iw, "Display", b); iy += 22;

    AtaDevice *d = ata_get(0);
    if (d && d->present) {
        char model[48];
        int k = 0;
        for (int i = 0; d->model[i] && i < 40 && k < 46; i++) {
            char c = d->model[i];
            model[k++] = c;
        }
        while (k > 0 && model[k - 1] == ' ') k--;
        model[k] = 0;
        draw_info_row(T, ix, iy, iw, "Disk", k ? model : "Detected");
    } else {
        draw_info_row(T, ix, iy, iw, "Disk", "No ATA/AHCI disk detected");
    }
    iy += 22;

    n = 0; cat_u(b, &n, sizeof(b), (UINT32)drv_count());
    draw_info_row(T, ix, iy, iw, "Drivers loaded", b); iy += 22;

    draw_info_row(T, ix, iy, iw, "Theme", theme_current()->name); iy += 22;

    draw_info_row(T, ix, iy, iw, "Kernel apps", sysconf_allow_kernel_apps() ? "Allowed (ring 0 opt-in)" : "Off (sandboxed)"); iy += 22;
    draw_info_row(T, ix, iy, iw, "LEmu mode", sysconf_lemu_mode()==LEMU_MODE_FULL?"FULL (/LAYERS/LEMU)":sysconf_lemu_mode()==LEMU_MODE_SANDBOX?"Sandbox (/LAYERS/LEMU)":"Off (password-gated)"); iy += 22;

    n = 0;
    cat(b, &n, sizeof(b), "StrangeOS ");
    cat(b, &n, sizeof(b), STRANGEOS_VERSION_STRING);
    cat(b, &n, sizeof(b), " (x86_64)");
    draw_info_row(T, ix, iy, iw, "Version", b);

    y += info_h + 14;
    gfx_draw_string("Tip: Left/Right or click tabs to navigate. ESC closes Settings.", x, y, T->win_text_dim);
    (void)pad;
}

typedef struct { const char *url_name; const char *dst_dir; const char *dst_name; const char *label; } LemuDlItem;
static const LemuDlItem g_lemu_items[] = {
    {"ld-musl-x86_64.so.1",  "lib",   "ld-musl-x86_64.so.1", "musl loader"},
    {"ld-linux-x86-64.so.2", "lib64", "ld-linux-x86-64.so.2", "glibc ld-linux"},
    {"libc.so.6",            "lib64", "libc.so.6",            "glibc libc"},
    {"libm.so.6",            "lib64", "libm.so.6",            "glibc libm"},
    {"libdl.so.2",           "lib64", "libdl.so.2",           "glibc libdl"},
    {"libpthread.so.0",      "lib64", "libpthread.so.0",      "glibc libpthread"},
    {"librt.so.1",           "lib64", "librt.so.1",           "glibc librt"},
};
#define N_LEMU_ITEMS (sizeof(g_lemu_items)/sizeof(g_lemu_items[0]))

static void lemu_set_status(SettingsState *s, const char *a){ int i=0; if(!a)a=""; while(a[i]&&i<127){s->lemu_status[i]=a[i];i++;} s->lemu_status[i]=0; }
static void lemu_set_detail(SettingsState *s, const char *a){ int i=0; if(!a)a=""; while(a[i]&&i<127){s->lemu_detail[i]=a[i];i++;} s->lemu_detail[i]=0; }
static void s_copy2(char *d, const char *s, int n){ int i=0; if(!s)s=""; while(s[i]&&i<n-1){d[i]=s[i];i++;} d[i]=0; }
static void s_cat2(char *d, const char *s, int n){ int i=0; while(d[i])i++; int j=0; if(!s)return; while(s[j]&&i+j<n-1){d[i+j]=s[j];j++;} d[i+j]=0; }
static UINT32 lemu_ensure_dir(UINT32 parent, const char *name){
    if (!g_root_fs) return 0;
    UINT32 c = fat32_lookup(g_root_fs, parent, name);
    if (c) return c;
    if (fat32_mkdir(g_root_fs, parent, name) != 0) return 0;
    return fat32_lookup(g_root_fs, parent, name);
}
static void lemu_download_thread(void *arg){
    SettingsState *st = (SettingsState*)arg;
    st->lemu_busy = 1; st->lemu_done = 0; st->lemu_ok = 0; st->lemu_fail = 0;
    lemu_set_status(st, "Checking internet...");
    lemu_set_detail(st, i18n_t("ONLY when internet is available. Download once.","ТОЛЬКО при наличии интернета. Скачивание один раз."));
    if (!net_ready()) { lemu_set_status(st, "No internet / network not ready."); lemu_set_detail(st, "Connect network, then try again."); st->lemu_busy=0; st->lemu_done=1; return; }
    if (!g_root_fs) { lemu_set_status(st, "No filesystem."); st->lemu_busy=0; st->lemu_done=1; return; }
    UINT32 layers = lemu_ensure_dir(g_root_fs->root_cluster, "LAYERS");
    UINT32 lemu = layers ? lemu_ensure_dir(layers, "LEMU") : 0;
    UINT32 lib = lemu ? lemu_ensure_dir(lemu, "lib") : 0;
    UINT32 lib64 = lemu ? lemu_ensure_dir(lemu, "lib64") : 0;
    if (!lib || !lib64) { lemu_set_status(st, "Failed to create /LAYERS/LEMU dirs."); st->lemu_busy=0; st->lemu_done=1; return; }
    for (UINTN i=0;i<N_LEMU_ITEMS;i++){
        char url[256]; s_copy2(url, "https://raw.githubusercontent.com/SvatmemeorNobody/StrangeOS/main/layers/pull/runtime/", sizeof(url)); s_cat2(url, g_lemu_items[i].url_name, sizeof(url));
        char msg[128]; s_copy2(msg, "Downloading ", sizeof(msg)); s_cat2(msg, g_lemu_items[i].label, sizeof(msg)); s_cat2(msg, "...", sizeof(msg));
        lemu_set_status(st, msg); lemu_set_detail(st, url);
        int cap = 3*1024*1024;
        char *buf = (char*)kmalloc((UINTN)cap);
        if (!buf) { st->lemu_fail++; lemu_set_detail(st, "Out of memory"); continue; }
        int got = 0;
        int rc = http_get(url, buf, cap, &got);
        if (rc != 0 || got <= 0) { kfree(buf); st->lemu_fail++; lemu_set_status(st, "Download failed (no internet / missing file)."); lemu_set_detail(st, g_lemu_items[i].url_name); continue; }
        UINT32 dir = (g_lemu_items[i].dst_dir[0]=='l' && g_lemu_items[i].dst_dir[3]=='6') ? lib64 : lib;
        if (g_lemu_items[i].dst_dir[0]=='l' && g_lemu_items[i].dst_dir[1]=='i' && g_lemu_items[i].dst_dir[2]=='b' && g_lemu_items[i].dst_dir[3]==0) dir = lib;
        int wrc = fat32_write_file(g_root_fs, dir, g_lemu_items[i].dst_name, buf, (UINT32)got);
        kfree(buf);
        if (wrc != 0) { st->lemu_fail++; lemu_set_status(st, "Write failed."); lemu_set_detail(st, g_lemu_items[i].dst_name); }
        else { st->lemu_ok++; char okm[128]; s_copy2(okm, "Saved ", sizeof(okm)); s_cat2(okm, g_lemu_items[i].dst_name, sizeof(okm)); lemu_set_detail(st, okm); }
    }
    if (st->lemu_fail == 0) lemu_set_status(st, "Done. Dynamic libraries installed to /LAYERS/LEMU.");
    else lemu_set_status(st, "Finished with some failures.");
    st->lemu_busy = 0; st->lemu_done = 1;
}
static void lemu_start_download(SettingsState *st){ if(st->lemu_busy) return; thread_create("lemu-dl", lemu_download_thread, st); }

static void settings_draw(Window *w, int cx, int cy, int cw, int ch) {
    const Theme *T = theme_current();
    SettingsState *st = (SettingsState *)w->state;
    st->ox = cx; st->oy = cy;

    gfx_fill_rect(cx, cy, cw, ch, T->win_bg);

    int pad = 20;
    int content_x = cx + pad;
    int content_w = cw - pad * 2;
    if (content_w < 100) content_w = 100;

    /* Title */
    gfx_draw_string_scaled("Settings", content_x, cy + 12, 2, T->win_text);

    /* Tabs */
    int tab_y = cy + 46;
    int tx = content_x;
    for (int i = 0; i < TAB_N; i++) {
        const char *name = g_tab_name[i];
        int tw = gfx_string_width(name, 1);
        int hit_w = tw + 20;
        int hit_h = 28;
        Rect r = { tx, tab_y - 4, hit_w, hit_h, i };
        st->tab_hit[i] = r;
        if (st->tab == i) {
            gfx_fill_rounded_rect(r.x, r.y, r.w, r.h, 6, T->tile_focus);
            gfx_draw_rect(r.x, r.y, r.w, r.h, T->accent);
        }
        gfx_draw_string(name, tx + 10, tab_y + 2, st->tab == i ? T->win_text : T->win_text_dim);
        tx += hit_w + 8;
    }
    gfx_fill_rect(cx, cy + 78, cw, 1, T->win_border);

    int y = cy + 92;

    if (st->tab == TAB_PERSONALIZE) {
        draw_section_title(T, content_x, y, "Theme");
        y += 20;

        int row_h = 46;
        int gap = 8;
        int max_rows = (cy + ch - y - 34) / (row_h + gap);
        if (max_rows < 1) max_rows = 1;
        int count = theme_count();
        if (count > 16) count = 16;

        for (int i = 0; i < count; i++) {
            const Theme *th = theme_at(i);
            Rect r = { content_x, y, content_w, row_h, i };
            st->theme_hit[i] = r;
            int foc = (i == st->sel_theme);
            UINT32 bg = foc ? T->tile_focus : T->tile_bg;
            gfx_fill_rounded_rect(r.x, r.y, r.w, r.h, 8, bg);
            if (foc) gfx_draw_rect(r.x, r.y, r.w, r.h, T->accent);

            int sw = 24;
            int sx = r.x + 12;
            int sy = r.y + (r.h - sw) / 2;
            gfx_fill_rounded_rect(sx, sy, sw, sw, 5, th->panel_bg);
            gfx_fill_rounded_rect(sx + 4, sy + 4, sw - 8, sw - 8, 4, th->accent);

            gfx_draw_string(th->name, r.x + 48, r.y + 15, T->win_text);
            if (theme_at(i) == theme_current())
                gfx_draw_string(i18n_t("Active","Активна"), r.x + r.w - 64, r.y + 15, T->accent);

            y += row_h + gap;
            if (i + 1 >= max_rows) break;
        }
        for (int i = count; i < 16; i++) st->theme_hit[i] = (Rect){0,0,0,0,0};

        gfx_draw_string(i18n_t("Click a theme to apply. Up/Down + Enter also work.","Нажмите на тему для применения. Работают Up/Down + Enter."), content_x, cy + ch - 20, T->win_text_dim);

    } else if (st->tab == TAB_SYSTEM) {
        draw_section_title(T, content_x, y, i18n_t("Security","Безопасность"));
        y += 20;

        {
            Rect r = { content_x, y, content_w, 52, 0 };
            st->toggle_hit[0] = r;
            toggle_row(T, r, i18n_t("Allow kernel apps","Разрешить kernel apps"),
                       sysconf_allow_kernel_apps(),
                       i18n_t("Allow exec --full to run a .self at ring 0 (default: off).","Разрешить exec --full запускать .self в ring 0 (по умолчанию: выкл)."),
                       st->sel_row == 0);
            y += 60;
        }

        gfx_draw_string(i18n_t("AUTORUN.FULL is not affected: it is an ESP file.","AUTORUN.FULL не затрагивается: это файл ESP."), content_x, y, T->win_text_dim);
        y += 24;

        draw_section_title(T, content_x, y, i18n_t("Interface","Интерфейс"));
        y += 20;

        {
            Rect r = { content_x, y, content_w, 52, 1 };
            st->toggle_hit[1] = r;
            toggle_row(T, r, i18n_t("Show version in UI","Показывать версию в UI"),
                       sysconf_show_version(),
                       i18n_t("Show StrangeOS version in login, shell, and branding.","Показывать версию StrangeOS в логине, shell и брендинге."),
                       st->sel_row == 1);
            y += 60;
        }

        draw_section_title(T, content_x, y, i18n_t("Files and clock","Файлы и часы"));
        y += 20;

        {
            Rect r = { content_x, y, content_w, 52, 2 };
            st->toggle_hit[2] = r;
            toggle_row(T, r, i18n_t("Show 8.3 aliases in file manager","Показывать 8.3 алиасы в менеджере файлов"),
                       sysconf_get_int("show_8_3_aliases", 0),
                       i18n_t("Show short FAT names alongside long names.","Показывать короткие FAT-имена рядом с длинными."),
                       st->sel_row == 2);
            y += 60;
        }
        {
            Rect r = { content_x, y, content_w, 52, 3 };
            st->toggle_hit[3] = r;
            toggle_row(T, r, i18n_t("Show seconds in taskbar clock","Показывать секунды в часах"),
                       sysconf_get_int("show_seconds", 0),
                       i18n_t("Add :SS to the taskbar clock.","Добавить :SS к часам в панели."),
                       st->sel_row == 3);
            y += 60;
        }

        draw_section_title(T, content_x, y, i18n_t("Language", "Язык"));
        y += 20;
        {
            Rect r = { content_x, y, content_w, 52, 4 };
            st->toggle_hit[4] = r;
            toggle_row(T, r, i18n_t("Russian language (RU)", "Русский язык (RU)"),
                       sysconf_lang_ru(),
                       i18n_t("Switch interface language (RU/EN) and keyboard layout.", "Переключить язык интерфейса (RU/EN) и раскладку."),
                       st->sel_row == 4);
            y += 60;
        }

        draw_section_title(T, content_x, y, "LEmu");
        y += 18;
        gfx_draw_string(i18n_t("LEmu settings moved to the LEmu tab.","Настройки LEmu перенесены во вкладку LEmu."), content_x, y, T->win_text_dim);
        y += 24;

        gfx_draw_string("Click a row or use Up/Down + Enter/Space.", content_x, cy + ch - 20, T->win_text_dim);

    } else if (st->tab == TAB_LEMU) {
        draw_section_title(T, content_x, y, i18n_t("LEmu / Layers","LEmu / Слои"));
        y += 20;
        gfx_fill_rounded_rect(content_x, y, content_w, 92, 10, T->tile_bg);
        int mode = sysconf_lemu_mode();
        const char *mname = (mode==LEMU_MODE_FULL)?"FULL":(mode==LEMU_MODE_SANDBOX)?"SANDBOX":"OFF";
        gfx_draw_string("Mode", content_x+14, y+12, T->win_text_dim);
        gfx_draw_string(mname, content_x+120, y+12, T->win_text);
        gfx_draw_string("Layer path", content_x+14, y+32, T->win_text_dim);
        gfx_draw_string("/LAYERS/LEMU", content_x+120, y+32, T->win_text);
        gfx_draw_string("Status", content_x+14, y+52, T->win_text_dim);
        gfx_draw_string(st->lemu_status[0]?st->lemu_status:"Ready.", content_x+120, y+52, st->lemu_busy?T->accent:T->win_text);
        gfx_draw_string(st->lemu_detail, content_x+120, y+70, T->win_text_dim);
        y += 104;

        /* mode buttons */
        st->lemu_btn_full = (Rect){content_x, y, 120, 30, 0};
        st->lemu_btn_sandbox = (Rect){content_x+130, y, 120, 30, 0};
        st->lemu_btn_off = (Rect){content_x+260, y, 120, 30, 0};
        gfx_fill_rounded_rect(st->lemu_btn_full.x, st->lemu_btn_full.y, st->lemu_btn_full.w, st->lemu_btn_full.h, 8, (mode==LEMU_MODE_FULL)?T->accent:T->tile_bg);
        gfx_draw_string("FULL", st->lemu_btn_full.x+40, st->lemu_btn_full.y+9, (mode==LEMU_MODE_FULL)?T->panel_bg:T->win_text);
        gfx_fill_rounded_rect(st->lemu_btn_sandbox.x, st->lemu_btn_sandbox.y, st->lemu_btn_sandbox.w, st->lemu_btn_sandbox.h, 8, (mode==LEMU_MODE_SANDBOX)?T->accent:T->tile_bg);
        gfx_draw_string("SANDBOX", st->lemu_btn_sandbox.x+28, st->lemu_btn_sandbox.y+9, (mode==LEMU_MODE_SANDBOX)?T->panel_bg:T->win_text);
        gfx_fill_rounded_rect(st->lemu_btn_off.x, st->lemu_btn_off.y, st->lemu_btn_off.w, st->lemu_btn_off.h, 8, (mode==LEMU_MODE_OFF)?T->accent:T->tile_bg);
        gfx_draw_string("OFF", st->lemu_btn_off.x+46, st->lemu_btn_off.y+9, (mode==LEMU_MODE_OFF)?T->panel_bg:T->win_text);
        y += 42;

        /* download */
        draw_section_title(T, content_x, y, "Dynamic libraries");
        y += 18;
        gfx_draw_string(i18n_t("Download once from GitHub repo (only when internet is available).","Скачать один раз из GitHub (только при наличии интернета)."), content_x, y, T->win_text_dim);
        y += 20;
        st->lemu_btn_dl = (Rect){content_x, y, 260, 34, 0};
        gfx_fill_rounded_rect(st->lemu_btn_dl.x, st->lemu_btn_dl.y, st->lemu_btn_dl.w, st->lemu_btn_dl.h, 8, st->lemu_busy?T->win_border:T->accent);
        gfx_draw_string(i18n_t("Download Dynamic Libraries","Скачать динамические библиотеки"), st->lemu_btn_dl.x+18, st->lemu_btn_dl.y+10, st->lemu_busy?T->win_text_dim:T->panel_bg);
        y += 46;
        gfx_draw_string("Files saved to /LAYERS/LEMU and kept on disk:", content_x, y, T->win_text_dim);
        y += 18;
        for (UINTN i=0;i<N_LEMU_ITEMS;i++){
            char line[160]; int n=0; const char *p="- "; while(*p) line[n++]=*p++; p=g_lemu_items[i].dst_dir; while(*p&&n<150) line[n++]=*p++; line[n++]='/'; p=g_lemu_items[i].dst_name; while(*p&&n<158) line[n++]=*p++; line[n]=0;
            gfx_draw_string(line, content_x+8, y, T->win_text);
            y += 14;
            if (y > cy + ch - 24) break;
        }
    } else {
        draw_about(T, content_x, y, content_w, ch - (y - cy) - 20);
    }

    if (st->pw_mode) {
        int bx = cx + cw/2 - 180;
        int by = cy + ch/2 - 60;
        gfx_fill_rounded_rect(bx, by, 360, 120, 10, T->tile_bg);
        gfx_draw_rect(bx, by, 360, 120, T->accent);
        gfx_draw_string("Disable LEmu (OFF)", bx + 16, by + 14, T->win_text);
        gfx_draw_string("Enter password (Enter=confirm, ESC=cancel):", bx + 16, by + 34, T->win_text_dim);
        char mask[40]; int m=0; for(int i=0;i<st->pw_len && m<36;i++) mask[m++]='*'; mask[m]=0;
        gfx_fill_rounded_rect(bx + 16, by + 56, 328, 24, 4, T->panel_bg);
        gfx_draw_rect(bx + 16, by + 56, 328, 24, T->win_border);
        gfx_draw_string(mask, bx + 22, by + 62, T->win_text);
        if (st->pw_msg[0]) gfx_draw_string(st->pw_msg, bx + 16, by + 90, T->accent);
    }
}

static void apply_theme_choice(int idx) {
    if (idx < 0 || idx >= theme_count()) return;
    const Theme *th = theme_at(idx);
    theme_set(th);
    if (g_theme_apply) g_theme_apply(th->name);
    sysconf_set("theme", th->name);
}

static void toggle_sys_row(SettingsState *st, int row) {
    extern void kbd_set_lang_ru(int on);
    if (row == 0) sysconf_set_int(SYSCONF_ALLOW_KERNEL_APPS, !sysconf_allow_kernel_apps());
    else if (row == 1) sysconf_set_int(SYSCONF_SHOW_VERSION, !sysconf_show_version());
    else if (row == 2) sysconf_set_int("show_8_3_aliases", !sysconf_get_int("show_8_3_aliases", 0));
    else if (row == 3) sysconf_set_int("show_seconds", !sysconf_get_int("show_seconds", 0));
    else if (row == 4) {
        int ru = !sysconf_lang_ru();
        sysconf_set("lang", ru ? "ru" : "en");
        kbd_set_lang_ru(ru);
        settings_localize();
    }
    (void)st;
}

static int settings_key(Window *w, EFI_INPUT_KEY *key) {
    SettingsState *st = (SettingsState *)w->state;
    if (!st) return 0;

    if (st->pw_mode) {
        if (KEY_IS_ESC(key) || key->ScanCode == SC_ESC) { st->pw_mode = 0; st->pw_len = 0; st->pw[0]=0; return 1; }
        if (key->UnicodeChar == '\r') {
            st->pw[st->pw_len] = 0;
            if (sysconf_lemu_set_sandbox(0, st->pw) == 0) { st->pw_mode = 0; st->pw_len = 0; st->pw[0]=0; st->pw_msg[0]=0; }
            else { const char *m=i18n_t("Wrong/empty password","Неверный/пустой пароль"); int i=0; while(m[i]&&i<63){st->pw_msg[i]=m[i];i++;} st->pw_msg[i]=0; st->pw_len=0; st->pw[0]=0; }
            return 1;
        }
        if (key->UnicodeChar == '\b') { if (st->pw_len>0) { st->pw_len--; st->pw[st->pw_len]=0; } return 1; }
        char c = (char)key->UnicodeChar;
        if (c >= 32 && c < 127 && st->pw_len < 31) { st->pw[st->pw_len++]=c; st->pw[st->pw_len]=0; return 1; }
        return 1;
    }

    if (KEY_IS_ESC(key) || key->ScanCode == SC_ESC) { wm_close(w); return 1; }

    if (key->UnicodeChar == '\t') {
        st->tab = kbd_mod_shift() ? (st->tab + TAB_N - 1) % TAB_N : (st->tab + 1) % TAB_N;
        st->sel_row = 0;
        return 1;
    }
    if (key->ScanCode == SC_LEFT)  { st->tab = (st->tab + TAB_N - 1) % TAB_N; st->sel_row = 0; return 1; }
    if (key->ScanCode == SC_RIGHT) { st->tab = (st->tab + 1) % TAB_N;         st->sel_row = 0; return 1; }

    if (st->tab == TAB_PERSONALIZE) {
        int count = theme_count();
        if (key->ScanCode == SC_UP && st->sel_theme > 0) { st->sel_theme--; return 1; }
        if (key->ScanCode == SC_DOWN && st->sel_theme < count - 1) { st->sel_theme++; return 1; }
        if (key->ScanCode == SC_HOME) { st->sel_theme = 0; return 1; }
        if (key->ScanCode == SC_END)  { st->sel_theme = count - 1; return 1; }
        if (key->ScanCode == SC_PGUP) { st->sel_theme = clampi(st->sel_theme - 3, 0, count - 1); return 1; }
        if (key->ScanCode == SC_PGDN) { st->sel_theme = clampi(st->sel_theme + 3, 0, count - 1); return 1; }
        if (key->UnicodeChar == '\r') { apply_theme_choice(st->sel_theme); return 1; }
    } else if (st->tab == TAB_SYSTEM) {
        if (key->ScanCode == SC_UP && st->sel_row > 0) { st->sel_row--; return 1; }
        if (key->ScanCode == SC_DOWN && st->sel_row < SYS_ROWS - 1) { st->sel_row++; return 1; }
        if (key->UnicodeChar == '\r' || key->UnicodeChar == ' ') { toggle_sys_row(st, st->sel_row); return 1; }
    }
    return 0;
}

static void settings_mouse(Window *w, int mx, int my, int kind) {
    if (kind != WM_MOUSE_PRESS) return;
    SettingsState *st = (SettingsState *)w->state;
    if (!st) return;
    mx += st->ox; my += st->oy;

    for (int i = 0; i < TAB_N; i++) {
        if (rect_hit(st->tab_hit[i], mx, my)) {
            st->tab = i;
            st->sel_row = 0;
            return;
        }
    }

    if (st->tab == TAB_PERSONALIZE) {
        int count = theme_count();
        if (count > 16) count = 16;
        for (int i = 0; i < count; i++) {
            if (!rect_hit(st->theme_hit[i], mx, my)) continue;
            st->sel_theme = i;
            apply_theme_choice(i);
            return;
        }
    } else if (st->tab == TAB_SYSTEM) {
        if (st->pw_mode) return;
        for (int i = 0; i < SYS_ROWS; i++) {
            if (!rect_hit(st->toggle_hit[i], mx, my)) continue;
            st->sel_row = i;
            toggle_sys_row(st, i);
            return;
        }
    } else if (st->tab == TAB_LEMU) {
        if (st->pw_mode) return;
        if (rect_hit(st->lemu_btn_full, mx, my)) { sysconf_lemu_set_mode(LEMU_MODE_FULL, 0); return; }
        if (rect_hit(st->lemu_btn_sandbox, mx, my)) { sysconf_lemu_set_mode(LEMU_MODE_SANDBOX, 0); return; }
        if (rect_hit(st->lemu_btn_off, mx, my)) {
            st->pw_mode = 1; st->pw_len = 0; st->pw[0]=0; st->pw_msg[0]=0;
            if (!sysconf_lemu_has_password()) { const char *m=i18n_t("Set new password to disable LEmu","Задайте пароль для отключения LEmu"); int i=0; while(m[i]&&i<63){st->pw_msg[i]=m[i];i++;} st->pw_msg[i]=0; }
            return;
        }
        if (rect_hit(st->lemu_btn_dl, mx, my)) { lemu_start_download(st); return; }
    }
}

static void settings_close(Window *w) { (void)w; }

static void settings_open(Window *w) {
    SettingsState *st = (SettingsState *)w->state;
    st->tab = g_want_tab;
    st->sel_row = 0;
    st->sel_theme = 0;
    int count = theme_count();
    for (int i = 0; i < count; i++) {
        if (theme_at(i) == theme_current()) { st->sel_theme = i; break; }
    }
    st->pw_mode = 0; st->pw_len = 0; st->pw[0]=0; st->pw_msg[0]=0;
    st->lemu_busy=0; st->lemu_done=0; st->lemu_ok=0; st->lemu_fail=0;
    st->lemu_status[0]=0; st->lemu_detail[0]=0;
    st->lemu_btn_dl=(Rect){0,0,0,0,0}; st->lemu_btn_full=(Rect){0,0,0,0,0}; st->lemu_btn_sandbox=(Rect){0,0,0,0,0}; st->lemu_btn_off=(Rect){0,0,0,0,0};
    for (int i = 0; i < TAB_N; i++) st->tab_hit[i] = (Rect){0,0,0,0,0};
    for (int i = 0; i < SYS_ROWS; i++) st->toggle_hit[i] = (Rect){0,0,0,0,0};
    for (int i = 0; i < 16; i++) st->theme_hit[i] = (Rect){0,0,0,0,0};
}

const App app_settings = {
    .name = "Settings",
    .icon_kind = ICON_SETTINGS,
    .accent_kind = 1,
    .default_w = 780,
    .default_h = 520,
    .open = settings_open,
    .draw = settings_draw,
    .key = settings_key,
    .close = settings_close,
    .mouse = settings_mouse,
};
