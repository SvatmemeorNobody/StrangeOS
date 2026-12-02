#include "theme.h"
#include "theme_sth.h"
#include "../../fs/fat32.h"
#include "../fsbrowse/fsbrowse.h"
#include "../console/fbcon.h"
#include "../libc/string.h"

#define C(r,g,b) ((UINT32)((b) | ((g) << 8) | ((r) << 16)))

 
const Theme theme_win11 = {
    .name = "Default",
    .wall_style = 0,
    .wall_a = C( 55,100,165),
    .wall_b = C( 40, 80,145),
    .wall_c = C( 25, 55,105),
    .wall_bloom = C(120,180,230),

    .taskbar_style = 0,
    .taskbar_bg   = C(240,244,250),
    .taskbar_bd   = C(200,210,225),
    .taskbar_icon = C( 30, 40, 55),
    .taskbar_text = C( 30, 40, 55),

    .panel_bg       = C(243,246,250),
    .panel_bd       = C(210,216,225),
    .panel_text     = C( 30, 40, 55),
    .panel_text_dim = C(100,110,125),
    .accent         = C(  0,120,212),

    .tile_bg    = C(255,255,255),
    .tile_focus = C(215,230,250),

    .win_bg       = C(248,250,253),
    .win_title_bg = C(235,240,248),
    .win_border   = C(180,195,215),
    .win_text     = C( 30, 40, 55),
    .win_text_dim = C(120,130,145),
    .win_title_text = C( 30, 40, 55),
    .taskbar_entry  = C(255,255,255),

    .corner_radius = 8,
    .titlebar_height = 32,

    .login_bg          = C( 55,100,165),
    .login_bg2         = C( 25, 55,105),
    .login_panel_bg    = C(243,246,250),
    .login_panel_border= C(210,216,225),
    .login_text        = C( 30, 40, 55),
    .login_text_dim    = C(100,110,125),
    .login_input_bg    = C(255,255,255),
    .login_input_border= C(200,210,225),
    .login_accent      = C(  0,120,212),
    .login_title       = "StrangeOS",
    .login_subtitle    = "Sign in",
    .login_style       = 0,

    .cursor_style      = 0,
    .cursor_size       = 9,
    .cursor_color      = C(250,250,255),
    .cursor_outline    = C( 15, 15, 20),
    .cursor_accent     = C(  0,120,212),
    .cursor_anim       = 0,
    .cursor_anim_speed = 1000,
    .login_card_radius = 22,
    .login_field_radius= 10,
    .login_button_radius=12,
    .super_login_reveal = {0},
    .super_login_anim = 0,
};

 
const Theme theme_ubuntu = {
    .name = "Ubuntu",
    .wall_style = 1,
    .wall_a = C( 30, 20, 50),
    .wall_b = C( 60, 25, 70),
    .wall_c = C( 20, 15, 35),
    .wall_bloom = C(230,120, 40),

    .taskbar_style = 1,           /* full-width dark strip */
    .taskbar_bg   = C( 28, 28, 30),
    .taskbar_bd   = C( 50, 50, 54),
    .taskbar_icon = C(230,230,235),
    .taskbar_text = C(230,230,235),

    .panel_bg       = C( 40, 40, 44),
    .panel_bd       = C( 60, 60, 66),
    .panel_text     = C(240,240,245),
    .panel_text_dim = C(150,150,160),
    .accent         = C(233, 84, 32),

    .tile_bg    = C( 52, 52, 58),
    .tile_focus = C( 78, 78, 88),

    .win_bg       = C( 50, 50, 54),
    .win_title_bg = C( 38, 38, 42),
    .win_border   = C( 70, 70, 78),
    .win_text     = C(240,240,245),
    .win_text_dim = C(160,160,170),
    .win_title_text = C(240,240,245),
    .taskbar_entry  = C( 52, 52, 58),

    .corner_radius = 10,
    .titlebar_height = 36,

    .login_bg          = C( 30, 20, 50),
    .login_bg2         = C( 20, 15, 35),
    .login_panel_bg    = C( 40, 40, 44),
    .login_panel_border= C( 60, 60, 66),
    .login_text        = C(240,240,245),
    .login_text_dim    = C(150,150,160),
    .login_input_bg    = C( 52, 52, 58),
    .login_input_border= C( 70, 70, 78),
    .login_accent      = C(233, 84, 32),
    .login_title       = "StrangeOS",
    .login_subtitle    = "Welcome back",
    .login_style       = 0,

    .cursor_style      = 0,
    .cursor_size       = 9,
    .cursor_color      = C(240,240,245),
    .cursor_outline    = C( 20, 20, 24),
    .cursor_accent     = C(233, 84, 32),
    .cursor_anim       = 0,
    .cursor_anim_speed = 1000,
    .login_card_radius = 20,
    .login_field_radius= 10,
    .login_button_radius=12,
    .super_login_reveal = {0},
    .super_login_anim = 0,
};

 
const Theme theme_dark = {
    .name = "Dark",
    .wall_style = 2,
    .wall_a = C( 12, 14, 20),
    .wall_b = C( 22, 26, 36),
    .wall_c = C(  8, 10, 14),
    .wall_bloom = C( 60, 90,140),

    .taskbar_style = 0,
    .taskbar_bg   = C( 22, 24, 30),
    .taskbar_bd   = C( 40, 44, 54),
    .taskbar_icon = C(220,225,235),
    .taskbar_text = C(220,225,235),

    .panel_bg       = C( 28, 30, 38),
    .panel_bd       = C( 46, 50, 60),
    .panel_text     = C(230,235,245),
    .panel_text_dim = C(130,140,155),
    .accent         = C( 80,160,240),

    .tile_bg    = C( 40, 44, 54),
    .tile_focus = C( 60, 80,120),

    .win_bg       = C( 30, 34, 42),
    .win_title_bg = C( 22, 26, 34),
    .win_border   = C( 60, 66, 80),
    .win_text     = C(230,235,245),
    .win_text_dim = C(140,150,165),
    .win_title_text = C(230,235,245),
    .taskbar_entry  = C( 40, 44, 54),

    .corner_radius = 6,
    .titlebar_height = 30,

    .login_bg          = C( 12, 14, 20),
    .login_bg2         = C(  8, 10, 14),
    .login_panel_bg    = C( 28, 30, 38),
    .login_panel_border= C( 46, 50, 60),
    .login_text        = C(230,235,245),
    .login_text_dim    = C(130,140,155),
    .login_input_bg    = C( 40, 44, 54),
    .login_input_border= C( 60, 66, 80),
    .login_accent      = C( 80,160,240),
    .login_title       = "StrangeOS",
    .login_subtitle    = "Sign in",
    .login_style       = 0,

    .cursor_style      = 0,
    .cursor_size       = 9,
    .cursor_color      = C(230,235,245),
    .cursor_outline    = C( 12, 14, 20),
    .cursor_accent     = C( 80,160,240),
    .cursor_anim       = 0,
    .cursor_anim_speed = 1000,
    .login_card_radius = 18,
    .login_field_radius= 8,
    .login_button_radius=10,
    .super_login_reveal = {0},
    .super_login_anim = 0,
};

static const Theme *g_cur = &theme_win11;

const Theme *theme_current(void) { return g_cur; }
void theme_set(const Theme *t) { if (t) g_cur = t; }

 
#define THEME_MAX_DYN 16
static Theme g_dyn[THEME_MAX_DYN];
static int   g_dyn_n = 0;

extern Fat32 *g_root_fs;

 
int theme_load_sth(void) {
    g_dyn_n = 0;
    if (!g_root_fs) return 0;

    static Fat32Entry ents[THEME_MAX_DYN + 8];
    int n = fat32_list(g_root_fs, g_root_fs->root_cluster, ents,
                       THEME_MAX_DYN + 8);
     
    Fat32Entry dir;
    UINT32 dir_cluster = g_root_fs->root_cluster;
    if (fsb_find(g_root_fs, g_root_fs->root_cluster, "THEMES", &dir) == 0 &&
        (dir.attr & 0x10)) {
        dir_cluster = dir.first_cluster;
        n = fat32_list(g_root_fs, dir_cluster, ents, THEME_MAX_DYN + 8);
    }

    for (int i = 0; i < n && g_dyn_n < THEME_MAX_DYN; i++) {
        const char *nm = ents[i].name;
        int len = (int)strlen(nm);
        if (len < 5 || (ents[i].attr & 0x10)) continue;
         
        const char *suf = nm + len - 4;
        if (!(suf[0] == '.' &&
              (suf[1] == 's' || suf[1] == 'S') &&
              (suf[2] == 't' || suf[2] == 'T') &&
              (suf[3] == 'h' || suf[3] == 'H'))) continue;
        if (ents[i].size == 0 || ents[i].size > 8192) continue;

        static char buf[8192];
        UINTN got = 0;
        memset(buf, 0, sizeof(buf));
        if (fat32_read_file(g_root_fs, ents[i].first_cluster, ents[i].size,
                            buf, sizeof(buf) - 1, &got) != 0) continue;
        buf[got] = 0;

         
        static SthTheme g_sth[THEME_MAX_DYN];
        SthTheme *sth = &g_sth[g_dyn_n];
        if (sth_parse(sth, buf) < 0) {
            fbcon_puts("theme: skip unparseable "); fbcon_puts(nm);
            fbcon_puts("\n");
            continue;
        }
         
        if (!sth->name[0]) {
            int k = 0;
            while (k < len - 4 && k < THEME_NAME_MAX - 1) {
                sth->name[k] = nm[k]; k++;
            }
            sth->name[k] = 0;
        }
        sth_apply(sth, &g_dyn[g_dyn_n]);
        g_dyn_n++;
        fbcon_puts("theme: loaded "); fbcon_puts(nm); fbcon_puts("\n");
    }
    return g_dyn_n;
}

static const Theme *g_all[] = { &theme_win11, &theme_ubuntu, &theme_dark };

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif

 
int theme_count(void) { return (int)ARRAY_SIZE(g_all) + g_dyn_n; }
const Theme *theme_at(int i) {
    if (i >= 0 && i < (int)ARRAY_SIZE(g_all)) return g_all[i];
    i -= (int)ARRAY_SIZE(g_all);
    return (i >= 0 && i < g_dyn_n) ? &g_dyn[i] : 0;
}
