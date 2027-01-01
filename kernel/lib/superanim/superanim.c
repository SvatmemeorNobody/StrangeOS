#include "superanim.h"
#include "../../fs/fat32.h"
#include "../../mem/heap.h"
#include "../../cpu/pit.h"
#include "../../kernel.h"
#include "../gfx/gfx.h"
#include "../theme/theme.h"
#include "../libc/string.h"

extern Fat32 *g_root_fs;

static UINT32 rd_u32(const UINT8 *p) {
    return (UINT32)p[0] | ((UINT32)p[1] << 8) | ((UINT32)p[2] << 16) | ((UINT32)p[3] << 24);
}
static INT32 rd_i32(const UINT8 *p) { return (INT32)rd_u32(p); }

static int memeq(const void *a, const void *b, UINTN n) {
    const UINT8 *x = (const UINT8 *)a, *y = (const UINT8 *)b;
    for (UINTN i = 0; i < n; i++) if (x[i] != y[i]) return 0;
    return 1;
}

void superanim_free(SuperAnim *a) {
    if (!a) return;
    if (a->frames) { kfree(a->frames); a->frames = 0; }
    a->frame_count = 0;
}

int superanim_parse(const void *data, UINTN size, SuperAnim *out) {
    if (!data || !out || size < 0x20) return 0;
    memset(out, 0, sizeof(*out));
    const UINT8 *p = (const UINT8 *)data;
    if (!memeq(p, STA_MAGIC, 8)) return 0;
    out->version = rd_u32(p + 0x08);
    out->type = rd_u32(p + 0x0C);
    out->duration_ms = rd_u32(p + 0x10);
    out->flags = rd_u32(p + 0x14);
    out->frame_count = rd_u32(p + 0x18);
    if (out->version != STA_VERSION) return 0;
    if (out->frame_count == 0 || out->frame_count > 4096) return 0;
    UINTN need = 0x20 + (UINTN)out->frame_count * 16;
    if (need > size) return 0;
    out->frames = (SuperAnimFrame *)kzalloc((UINTN)out->frame_count * sizeof(SuperAnimFrame));
    if (!out->frames) return 0;
    const UINT8 *fp = p + 0x20;
    for (UINT32 i = 0; i < out->frame_count; i++) {
        out->frames[i].t_ms = rd_u32(fp + 0);
        out->frames[i].fold_permille = rd_i32(fp + 4);
        out->frames[i].crease_permille = rd_i32(fp + 8);
        out->frames[i].bend_permille = rd_i32(fp + 12);
        fp += 16;
    }
    return 1;
}

static int name_eq_ci(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        char ca = *a, cb = *b;
        if (ca >= 'a' && ca <= 'z') ca = (char)(ca - 32);
        if (cb >= 'a' && cb <= 'z') cb = (char)(cb - 32);
        if (ca != cb) return 0;
        a++; b++;
    }
    return *a == 0 && *b == 0;
}

int superanim_load_path(const char *path, SuperAnim *out) {
    if (!path || !out || !g_root_fs) return 0;
    memset(out, 0, sizeof(*out));

     
    const char *p = path;
    if (*p == '/') p++;
    char name[64];
    UINT32 dir_cluster = g_root_fs->root_cluster;
    while (*p) {
        int ni = 0;
        while (*p && *p != '/' && ni < 63) name[ni++] = *p++;
        name[ni] = 0;
        if (*p == '/') p++;
        if (!name[0]) continue;
        Fat32Entry *ents = (Fat32Entry *)kzalloc(64 * sizeof(Fat32Entry));
        if (!ents) return 0;
        int n = fat32_list(g_root_fs, dir_cluster, ents, 64);
        int found = -1;
        for (int i = 0; i < n; i++) {
            if (name_eq_ci(name, ents[i].name)) { found = i; break; }
        }
        if (found < 0) { kfree(ents); return 0; }
        Fat32Entry ecopy = ents[found];
        kfree(ents);
        Fat32Entry *e = &ecopy;
        int is_dir = (e->attr & 0x10) != 0;
        if (*p == 0) {
            /* file */
            if (is_dir) return 0;
            UINT32 sz = e->size;
            if (sz < 0x20 || sz > 1024*1024) return 0;
            UINT8 *buf = (UINT8 *)kzalloc(sz);
            if (!buf) return 0;
            UINTN got = 0;
            int rc = fat32_read_file(g_root_fs, e->first_cluster, sz, buf, sz, &got);
            if (rc != 0 || got != sz) { kfree(buf); return 0; }
            int okp = superanim_parse(buf, sz, out);
            kfree(buf);
            return okp;
        } else {
            if (!is_dir) return 0;
            dir_cluster = e->first_cluster;
        }
    }
    return 0;
}

void superanim_sample(const SuperAnim *a, UINT32 t_ms,
                      int *fold, int *crease, int *bend) {
    int f = 1000, c = 0, b = 0;
    if (!a || !a->frames || a->frame_count == 0) {
        if (fold) *fold = f; if (crease) *crease = c; if (bend) *bend = b; return;
    }
    if (t_ms >= a->duration_ms) t_ms = a->duration_ms;
    /* find surrounding frames */
    UINT32 i = 0;
    while (i + 1 < a->frame_count && a->frames[i + 1].t_ms <= t_ms) i++;
    SuperAnimFrame *a0 = &a->frames[i];
    SuperAnimFrame *a1 = (i + 1 < a->frame_count) ? &a->frames[i + 1] : a0;
    UINT32 span = (a1->t_ms > a0->t_ms) ? (a1->t_ms - a0->t_ms) : 1;
    UINT32 dt = t_ms - a0->t_ms;
    if (dt > span) dt = span;
    f = a0->fold_permille + (int)((a1->fold_permille - a0->fold_permille) * (int)dt / (int)span);
    c = a0->crease_permille + (int)((a1->crease_permille - a0->crease_permille) * (int)dt / (int)span);
    b = a0->bend_permille + (int)((a1->bend_permille - a0->bend_permille) * (int)dt / (int)span);
    if (f < 0) f = 0; if (f > 1000) f = 1000;
    if (c < 0) c = 0; if (c > 1000) c = 1000;
    if (b < 0) b = 0; if (b > 1000) b = 1000;
    if (fold) *fold = f; if (crease) *crease = c; if (bend) *bend = b;
}

static UINT32 darken(UINT32 col, int amount_permille) {
    if (amount_permille <= 0) return col;
    if (amount_permille > 900) amount_permille = 900;
    int keep = 1000 - amount_permille;
    int r = ((col >> 16) & 0xFF) * keep / 1000;
    int g = ((col >> 8) & 0xFF) * keep / 1000;
    int b = (col & 0xFF) * keep / 1000;
    return (UINT32)((b) | (g << 8) | (r << 16));
}

static UINT32 lighten(UINT32 col, int amount_permille) {
    if (amount_permille <= 0) return col;
    if (amount_permille > 1000) amount_permille = 1000;
    int r = (col >> 16) & 0xFF, g = (col >> 8) & 0xFF, b = col & 0xFF;
    r = r + (255 - r) * amount_permille / 1000;
    g = g + (255 - g) * amount_permille / 1000;
    b = b + (255 - b) * amount_permille / 1000;
    return (UINT32)((b) | (g << 8) | (r << 16));
}

static UINT32 shade_rgb(UINT32 col, int delta_permille) {
    if (delta_permille >= 0) return lighten(col, delta_permille);
    return darken(col, -delta_permille);
}

int superanim_play_login(const SuperAnim *a) {
    if (!a || a->frame_count == 0) return 0;
    if (a->type != STA_TYPE_PAPER_FOLD_REVEAL_LOGIN) return 0;

    int sw = gfx_width(), sh = gfx_height();
    if (sw <= 0 || sh <= 0) return 0;

     
    UINT32 *desk = (UINT32 *)kzalloc((UINTN)sw * (UINTN)sh * 4);
    UINT32 *frame = (UINT32 *)kzalloc((UINTN)sw * (UINTN)sh * 4);
    if (!desk || !frame) { if (desk) kfree(desk); if (frame) kfree(frame); return 0; }
    for (int y = 0; y < sh; y++) {
        for (int x = 0; x < sw; x++) desk[(UINTN)y * sw + x] = gfx_get_pixel(x, y);
    }

    const Theme *T = theme_current();
    UINT32 paper = T ? T->login_bg : 0xEDE6D6;
    UINT32 paper2 = T ? T->login_bg2 : 0xE4DCC8;
    UINT32 ink = T ? T->panel_text : 0x1C1A17;

    UINT32 start = pit_uptime_ms();
    UINT32 dur = a->duration_ms ? a->duration_ms : 500;
    for (;;) {
        UINT32 now = pit_uptime_ms();
        UINT32 t = (now >= start) ? (now - start) : 0;
        if (t > dur) t = dur;
        int fold, crease, bend; superanim_sample(a, t, &fold, &crease, &bend);

         
        int hinge = (sw * (1000 - fold)) / 1000; /* x position of fold/hinge */
        if (hinge < 0) hinge = 0; if (hinge > sw) hinge = sw;

         
        int turn_w = hinge;
        int proj_w = (turn_w * (1000 - (bend * 55 / 100))) / 1000; /* perspective compression */
        if (proj_w < 0) proj_w = 0;
        if (proj_w > turn_w) proj_w = turn_w;

        for (int y = 0; y < sh; y++) {
            UINT32 *drow = frame + (UINTN)y * sw;
            UINT32 *sdesk = desk + (UINTN)y * sw;
            UINT32 base_paper = (y < sh/2) ? paper : paper2;
             
            int grid = ((y % 28) == 0) ? 1 : 0;

            for (int x = 0; x < sw; x++) {
                 
                if (x >= hinge) {
                    drow[x] = sdesk[x];
                    continue;
                }

                 
                int rel = hinge - x;  
                UINT32 col;
                if (rel <= proj_w && proj_w > 0) {
                    /* On the bent page surface */
                     
                    int px_page = (rel * turn_w) / proj_w;
                    if (px_page < 0) px_page = 0; if (px_page > turn_w) px_page = turn_w;

                     
                    int bend_pos = (proj_w > 0) ? (rel * 1000 / proj_w) : 0; /* 0 at hinge -> 1000 far */
                    int shade = 0;
                    /* shadow near hinge/crease */
                    shade -= (crease * (1000 - bend_pos) / 1000) * 35 / 100;
                    /* curvature darkening */
                    if (bend_pos > 200 && bend_pos < 800) shade -= (bend * 18) / 100;
                    /* far edge curl shadow */
                    if (bend_pos > 820) shade -= (bend * (bend_pos - 820) / 180) * 30 / 100;
                    /* slight highlight */
                    if (bend_pos > 350 && bend_pos < 650) shade += (crease * 10) / 100;

                    col = base_paper;
                    if (grid) col = darken(col, 18);
                    col = shade_rgb(col, shade);

                     
                    if (rel == proj_w || rel == proj_w - 1) col = darken(col, 120);
                } else {
                     
                    UINT32 under = sdesk[x];
                    int under_sh = 180 + (crease * 20) / 100;
                    col = darken(under, under_sh);
                }

                 
                if (x >= hinge - 2 && x < hinge) {
                    int d = hinge - x;
                    col = darken(col, (crease * (90 - d * 20)) / 100);
                }
                /* subtle ink edge on page */
                if (proj_w > 0 && rel == proj_w - 1) col = (fold < 980) ? darken(col, 60) : col;

                drow[x] = col;
            }
        }

         
        for (int y = 0; y < sh; y++) {
            UINT32 *drow = frame + (UINTN)y * sw;
            for (int s = 0; s < 10 && hinge + s < sw; s++) {
                int amt = (crease * (10 - s) * 10) / 100;
                int xx = hinge + s;
                drow[xx] = darken(drow[xx], amt);
            }
        }

        /* Present */
        for (int y = 0; y < sh; y++) {
            for (int x = 0; x < sw; x++) gfx_put_pixel(x, y, frame[(UINTN)y * sw + x]);
        }
        gfx_present();

        if (t >= dur) break;
        { extern void thread_sleep_ms(UINTN ms); thread_sleep_ms(16); }
    }

    /* leave fully revealed desktop */
    for (int y = 0; y < sh; y++)
        for (int x = 0; x < sw; x++) gfx_put_pixel(x, y, desk[(UINTN)y * sw + x]);
    gfx_present();

    kfree(desk);
    kfree(frame);
    (void)ink;
    return 1;
}
