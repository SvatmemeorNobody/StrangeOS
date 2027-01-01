#include "desktop.h"
#include "icons.h"
#include "logo.h"
#include "cursor.h"
#include "wm.h"
#include "../kernel.h"
#include "../lib/gfx/gfx.h"
#include "../lib/i18n/i18n.h"
#include "../lib/theme/theme.h"
#include "../lib/version.h"
#include "../lib/sysconfig/sysconf.h"
#include "../fs/fat32.h"
#include "../lib/img/img.h"
extern Fat32 *g_root_fs;


#include "../lib/sysconfig/sysconf.h"
#include "../lib/console/fbcon.h"
#include "../lib/rtc/rtc.h"
#include "../hw/ps2.h"
#include "../hw/kbd.h"
#include "../hw/port.h"
#include "../apps/app.h"
#include "../apps/strangeshell/strangeshell.h"
#include "../apps/settings/settings.h"

#include "../lib/input/mouse.h"
#include "../sched/thread.h"

typedef enum {
    F_DESK_THISPC = 0, F_DESK_RECYCLE, F_DESK_LAYERS, F_DESK_SHELL,
    F_DESK_EDITOR, F_DESK_MYSTI, F_DESK_SETTINGS, F_DESK_APPEMPIRE,
    F_DESK_WRITER, F_DESK_SHEETS, F_DESK_SLIDES, F_DESK_MAIL, F_DESK_CALENDAR,
    F_TASK_START, F_TASK_SEARCH, F_TASK_SHELL, F_TASK_SETTINGS,
    F_COUNT
} FocusId;

static Rect g_items[F_COUNT];
static int  g_focus = F_TASK_START;
static int  g_start_open = 0;
static int  g_start_focus = 0;

#define START_APPS 14
static Rect g_start_tiles[START_APPS];
static Rect g_start_panel, g_start_search, g_start_power;

static int        g_have_mouse = 0;
static int        g_desktop_ready = 0;
static MouseState g_mouse;
static RtcTime    g_time;
static volatile int g_redraw_all = 1;

 
typedef struct { Window *win; int x, y, w, h; } TbEntry;
static TbEntry g_tb[8];
static int     g_tb_count = 0;

static void tb_rebuild(void) {
    g_tb_count = 0;
    int n = wm_count();
    if (n > 8) n = 8;
    for (int i = 0; i < n; i++) {
        g_tb[g_tb_count].win = wm_at(i);
        g_tb_count++;
    }
}

static int tb_hit(int x, int y, Window **out) {
    for (int i = 0; i < g_tb_count; i++) {
        TbEntry *e = &g_tb[i];
        if (x >= e->x && x < e->x + e->w &&
            y >= e->y && y < e->y + e->h) {
            if (out) *out = e->win;
            return 1;
        }
    }
    return 0;
}

 
#define CTX_ITEM_H   26
#define CTX_WIDTH    200
#define CTX_PAD      4
#define MENU_MAX_DEPTH 3

enum {
    CTX_NONE = 0, CTX_OPEN, CTX_REFRESH, CTX_TERMINAL, CTX_SETTINGS,
    CTX_ABOUT, CTX_DELETE,
    CTX_THEME_WIN11, CTX_THEME_UBUNTU, CTX_THEME_DARK, CTX_THEME_CYCLE,
    CTX_SET_PERSONALIZE, CTX_SET_SYSTEM,
    CTX_REBOOT, CTX_SHUTDOWN, CTX_LOCK,
};

typedef struct MenuItem MenuItem;
struct MenuItem {
    const char *label;
    int         action;
    const MenuItem *submenu;
    int         submenu_count;
};

 
static MenuItem submenu_settings[] = {
    { "Personalization", CTX_SET_PERSONALIZE, 0, 0 },
    { "System",          CTX_SET_SYSTEM,      0, 0 },
    { "About",           CTX_ABOUT,           0, 0 },
};

static MenuItem submenu_theme[] = {
    { "Default",    CTX_THEME_WIN11,  0, 0 },
    { "Ubuntu",     CTX_THEME_UBUNTU, 0, 0 },
    { "Dark",       CTX_THEME_DARK,   0, 0 },
    { "Cycle next", CTX_THEME_CYCLE,  0, 0 },
};

static MenuItem desktop_menu[] = {
    { "Refresh",          CTX_REFRESH,  0,             0 },
    { "Change theme",     CTX_NONE,     submenu_theme, 4 },
    { "Open Terminal",    CTX_TERMINAL, 0,             0 },
    { "Settings",         CTX_NONE,     submenu_settings, 3 },
};

static MenuItem icon_menu[] = {
    { "Open",       CTX_OPEN,  0, 0 },
    { "Properties", CTX_ABOUT, 0, 0 },
};

static MenuItem power_menu[] = {
    { "Lock",     CTX_LOCK,     0, 0 },
    { "Reboot",   CTX_REBOOT,   0, 0 },
    { "Shutdown", CTX_SHUTDOWN, 0, 0 },
};

typedef struct {
    const MenuItem *items;
    int n_items;
    int x, y, w, h;
    int focus;
} MenuLevel;

static MenuLevel g_menu[MENU_MAX_DEPTH];
static int       g_menu_depth = 0;
static int       g_ctx_target_focus = -1;

static void menu_close_all(void) { g_menu_depth = 0; }

static void menu_localize(void){
    submenu_settings[0].label = i18n_t("Display","Экран");
    submenu_settings[1].label = i18n_t("System","Система");
    submenu_settings[2].label = i18n_t("About","О системе");
    submenu_theme[0].label = i18n_t("Default","Стандартная");
    submenu_theme[1].label = i18n_t("Ubuntu","Ubuntu");
    submenu_theme[2].label = i18n_t("Dark","Тёмная");
    submenu_theme[3].label = i18n_t("Cycle next","Следующая");
    desktop_menu[0].label = i18n_t("Refresh","Обновить");
    desktop_menu[1].label = i18n_t("Change theme","Сменить тему");
    desktop_menu[2].label = i18n_t("Open Terminal","Открыть терминал");
    desktop_menu[3].label = i18n_t("Settings","Настройки");
    icon_menu[0].label = i18n_t("Open","Открыть");
    icon_menu[1].label = i18n_t("Properties","Свойства");
    power_menu[0].label = i18n_t("Lock","Блокировка");
    power_menu[1].label = i18n_t("Reboot","Перезагрузка");
    power_menu[2].label = i18n_t("Shutdown","Выключение");
}
static void menu_calc(MenuLevel *m) {
    m->w = CTX_WIDTH;
    m->h = CTX_PAD * 2 + m->n_items * CTX_ITEM_H;
}

static void menu_clamp_root(MenuLevel *m) {
    if (m->x + m->w > gfx_width())  m->x = gfx_width()  - m->w;
    if (m->y + m->h > gfx_height()) m->y = gfx_height() - m->h;
    if (m->x < 0) m->x = 0;
    if (m->y < 0) m->y = 0;
}

static void menu_open_root(const MenuItem *items, int n, int x, int y) {
    g_menu_depth = 0;
    MenuLevel *m = &g_menu[0];
    m->items   = items;
    m->n_items = n;
    m->x = x;
    m->y = y;
    m->focus = 0;
    menu_calc(m);
    menu_clamp_root(m);
    g_menu_depth = 1;
}

static void menu_push_submenu(int level, int item_idx) {
    if (level + 1 >= MENU_MAX_DEPTH) return;
    const MenuItem *it = &g_menu[level].items[item_idx];
    if (!it->submenu) return;

    MenuLevel *parent = &g_menu[level];
    MenuLevel *child  = &g_menu[level + 1];
    child->items   = it->submenu;
    child->n_items = it->submenu_count;
    child->focus   = 0;
    child->x = parent->x + parent->w - 4;
    child->y = parent->y + CTX_PAD + item_idx * CTX_ITEM_H;
    menu_calc(child);

    if (child->x + child->w > gfx_width())
        child->x = parent->x - child->w + 4;
    if (child->x < 0) child->x = 0;
    if (child->y + child->h > gfx_height())
        child->y = gfx_height() - child->h;
    if (child->y < 0) child->y = 0;

    g_menu_depth = level + 2;
}

static int menu_item_at(int level, int mx, int my) {
    if (level < 0 || level >= g_menu_depth) return -1;
    MenuLevel *m = &g_menu[level];
    if (mx < m->x || mx >= m->x + m->w) return -1;
    int rel = my - m->y - CTX_PAD;
    if (rel < 0) return -1;
    int idx = rel / CTX_ITEM_H;
    if (idx >= m->n_items) return -1;
    return idx;
}

static void redraw(void);
static void launch_focused(void);

 
static void dbg_num(int v) {
    char b[12]; int i = 12;
    b[--i] = 0;
    if (v < 0) { b[--i] = '-'; v = -v; }
    if (!v) b[--i] = '0';
    while (v > 0 && i > 0) { b[--i] = (char)('0' + v % 10); v /= 10; }
    fbcon_dbg(&b[i]);
}

static int desktop_login(void);

static void menu_run_action(int action) {
    switch (action) {
        case CTX_OPEN:
            if (g_ctx_target_focus >= 0) { g_focus = g_ctx_target_focus; launch_focused(); }
            break;
        case CTX_REFRESH:  g_redraw_all = 1; break;
        case CTX_TERMINAL: { const App *x = app_find("StrangeShell"); if (x) wm_create(x); } break;
        case CTX_SETTINGS:
        case CTX_SET_PERSONALIZE:
        case CTX_SET_SYSTEM: {
            extern void settings_want_tab(int);
            settings_want_tab(action == CTX_SET_SYSTEM ? 1 : 0);
            const App *x = app_find("Settings");
            if (x) wm_create(x);
            break;
        }
        case CTX_THEME_WIN11:  theme_set(theme_at(0)); g_redraw_all = 1; break;
        case CTX_THEME_UBUNTU: theme_set(theme_at(1)); g_redraw_all = 1; break;
        case CTX_THEME_DARK:   theme_set(theme_at(2)); g_redraw_all = 1; break;
        case CTX_THEME_CYCLE: {
            const Theme *cur = theme_current();
            int i = 0;
            for (int k = 0; k < theme_count(); k++) if (theme_at(k) == cur) i = k;
            theme_set(theme_at((i + 1) % theme_count()));
            g_redraw_all = 1;
            break;
        }
        case CTX_ABOUT: {
            extern void settings_want_tab(int);
            settings_want_tab(2);
            const App *x = app_find("Settings");
            if (x) wm_create(x);
            break;
        }
        case CTX_REBOOT:
            fbcon_puts("desktop: reboot requested\n");
            hw_reboot();
            break;
        case CTX_SHUTDOWN:
            fbcon_puts("desktop: shutdown requested\n");
            hw_poweroff();
            break;
        case CTX_LOCK:
            g_start_open = 0;
            menu_close_all();
            if (sysconf_login_required()) desktop_login();
            g_redraw_all = 1;
            redraw();
            return;
        default: break;
    }
    redraw();
}

static void menu_handle_move(int mx, int my) {
    if (g_menu_depth == 0) return;
    int hov_level = -1, hov_idx = -1;
    for (int level = 0; level < g_menu_depth; level++) {
        int idx = menu_item_at(level, mx, my);
        if (idx >= 0) { hov_level = level; hov_idx = idx; }
    }
    if (hov_level < 0) return;
    g_menu[hov_level].focus = hov_idx;
    if (g_menu_depth > hov_level + 1) g_menu_depth = hov_level + 1;
    const MenuItem *it = &g_menu[hov_level].items[hov_idx];
    if (it->submenu && g_menu_depth == hov_level + 1)
        menu_push_submenu(hov_level, hov_idx);
}

static int menu_handle_click(int mx, int my) {
    if (g_menu_depth == 0) return 0;
    for (int level = g_menu_depth - 1; level >= 0; level--) {
        int idx = menu_item_at(level, mx, my);
        if (idx >= 0) {
            const MenuItem *it = &g_menu[level].items[idx];
            if (it->submenu) { g_menu[level].focus = idx; return 1; }
            menu_close_all();
            menu_run_action(it->action);
            return 1;
        }
    }
    menu_close_all();
    return 1;
}

static void draw_menu_level(int level) {
    MenuLevel *m = &g_menu[level];
    const Theme *T = theme_current();

    if (level == 0) {
        if (T->shadow_on)
            gfx_fill_rounded_rect(m->x + T->shadow_x, m->y + T->shadow_y,
                                  m->w, m->h, 6, T->shadow_col);
        else
            gfx_fill_rounded_rect(m->x + 3, m->y + 3, m->w, m->h, 8,
                                  RGB(15,20,30));
    }
    if (T->border_size > 0)
        gfx_fill_rounded_rect(m->x - T->border_size, m->y - T->border_size,
                              m->w + 2*T->border_size,
                              m->h + 2*T->border_size,
                              6 + T->border_size, T->panel_bd);
    gfx_fill_rounded_rect(m->x, m->y, m->w, m->h, 6, T->panel_bg);
    if (T->border_size <= 0)
        gfx_draw_rect(m->x, m->y, m->w, m->h, T->panel_bd);

    for (int i = 0; i < m->n_items; i++) {
        int ry = m->y + CTX_PAD + i * CTX_ITEM_H;
        if (i == m->focus)
            gfx_fill_rounded_rect(m->x + 3, ry, m->w - 6, CTX_ITEM_H, 4, T->tile_focus);
        gfx_draw_string(m->items[i].label, m->x + 14, ry + (CTX_ITEM_H-8)/2, T->panel_text);
        if (m->items[i].submenu) {
            int ax = m->x + m->w - 14;
            int ay = ry + CTX_ITEM_H/2;
            for (int k = 0; k < 5; k++) {
                gfx_put_pixel(ax + k, ay - k, T->panel_text);
                gfx_put_pixel(ax + k, ay + k, T->panel_text);
            }
        }
    }
}

static void draw_menus(void) {
    for (int i = 0; i < g_menu_depth; i++) draw_menu_level(i);
}

 
static void draw_wallpaper_win11(const Theme *T) {
    int w = gfx_width(), h = gfx_height();
    for (int y = 0; y < h; y++) {
        int t = (y * 255) / (h ? h : 1);
        UINT8 r0=(T->wall_a>>16)&0xFF,g0=(T->wall_a>>8)&0xFF,b0=T->wall_a&0xFF;
        UINT8 r1=(T->wall_b>>16)&0xFF,g1=(T->wall_b>>8)&0xFF,b1=T->wall_b&0xFF;
        UINT8 r2=(T->wall_c>>16)&0xFF,g2=(T->wall_c>>8)&0xFF,b2=T->wall_c&0xFF;
        UINT8 rr,gg,bb;
        if (t<128){int u=(t*255)/128;
            rr=(UINT8)(r0+((r1-r0)*u)/255);gg=(UINT8)(g0+((g1-g0)*u)/255);bb=(UINT8)(b0+((b1-b0)*u)/255);
        }else{int u=((t-128)*255)/127;
            rr=(UINT8)(r1+((r2-r1)*u)/255);gg=(UINT8)(g1+((g2-g1)*u)/255);bb=(UINT8)(b1+((b2-b1)*u)/255);
        }
        gfx_fill_rect(0,y,w,1,RGB(rr,gg,bb));
    }
    int cx=w/2,cy=h/2+h/8;
    UINT32 B2=T->wall_c,B1=T->wall_b,B4=T->wall_a,B3=T->wall_bloom;
    gfx_fill_ellipse_blend(cx-w/4,cy-h/6,w/3,h/2,B2,90);
    gfx_fill_ellipse_blend(cx+w/4,cy-h/8,w/3,h/2,B2,90);
    gfx_fill_ellipse_blend(cx-w/5,cy+h/5,w/3,h/2,B2,80);
    gfx_fill_ellipse_blend(cx+w/5,cy+h/5,w/3,h/2,B2,80);
    gfx_fill_ellipse_blend(cx-w/6,cy-h/8,w/4,h/3,B1,120);
    gfx_fill_ellipse_blend(cx+w/6,cy-h/6,w/4,h/3,B1,120);
    gfx_fill_ellipse_blend(cx-w/7,cy+h/6,w/4,h/3,B4,110);
    gfx_fill_ellipse_blend(cx+w/7,cy+h/7,w/4,h/3,B4,110);
    gfx_fill_ellipse_blend(cx-w/10,cy-h/6,w/6,h/5,B3,140);
    gfx_fill_ellipse_blend(cx+w/12,cy-h/8,w/7,h/6,B3,120);
    gfx_fill_ellipse_blend(cx,cy-h/10,w/12,h/10,B3,160);
}

static void draw_wallpaper_flat(const Theme *T) {
    int w=gfx_width(),h=gfx_height();
    for (int y=0;y<h;y++){
        int t=(y*255)/(h?h:1);
        UINT8 r0=(T->wall_a>>16)&0xFF,g0=(T->wall_a>>8)&0xFF,b0=T->wall_a&0xFF;
        UINT8 r1=(T->wall_c>>16)&0xFF,g1=(T->wall_c>>8)&0xFF,b1=T->wall_c&0xFF;
        UINT8 rr=(UINT8)(r0+((r1-r0)*t)/255);
        UINT8 gg=(UINT8)(g0+((g1-g0)*t)/255);
        UINT8 bb=(UINT8)(b0+((b1-b0)*t)/255);
        gfx_fill_rect(0,y,w,1,RGB(rr,gg,bb));
    }
    gfx_fill_ellipse_blend(w,h,w/2,h/3,T->wall_bloom,60);
}

 
static UINT32 wall_blend(UINT32 base, UINT32 fg, int a) {
    int br=(base>>16)&0xFF, bg=(base>>8)&0xFF, bb=base&0xFF;
    int fr=(fg>>16)&0xFF,  fgn=(fg>>8)&0xFF,  fb=fg&0xFF;
    int r=br+((fr-br)*a)/255, g=bg+((fgn-bg)*a)/255, b=bb+((fb-bb)*a)/255;
    return RGB(r,g,b);
}

 
static void draw_wallpaper_ruled(const Theme *T) {
    int w=gfx_width(),h=gfx_height();
    gfx_fill_rect(0,0,w,h,T->wall_a);
    if (T->wall_grid > 0) {
        UINT32 line = wall_blend(T->wall_a, T->wall_grid_col,
                                 T->wall_grid_a ? T->wall_grid_a : 20);
        for (int x=0;x<w;x+=T->wall_grid) gfx_fill_rect(x,0,1,h,line);
        for (int y=0;y<h;y+=T->wall_grid) gfx_fill_rect(0,y,w,1,line);
    }
    if (T->wall_crease) {
        int cx=w/2;
        UINT32 ink = wall_blend(T->wall_a,
                                T->wall_grid_col ? T->wall_grid_col
                                                 : RGB(0,0,0), 14);
        UINT32 lit = wall_blend(T->wall_a, RGB(255,255,255), 89);
        gfx_fill_rect(cx,0,1,h,ink);
        gfx_fill_rect(cx+1,0,1,h,lit);
    }
}

static void draw_wallpaper(void) {
    const Theme *T = theme_current();
    if (T->wall_style == 0)      draw_wallpaper_win11(T);
    else if (T->wall_style == 3) draw_wallpaper_ruled(T);
    else                         draw_wallpaper_flat(T);
}

 
static void text_c(const char *s,int x,int y,UINT32 col){gfx_draw_string(s,x,y,col);}
static void text_center(const char *s,int cx,int y,UINT32 col){
    gfx_draw_string(s,cx-gfx_string_width(s,1)/2,y,col);
}
static void label_on_wall(const char *s,int cx,int y){
    const Theme *T=theme_current();
    int w=gfx_string_width(s,1); int x=cx-w/2;
    for(int i=0;i<2;i++)
        gfx_fill_ellipse_blend(x+w/2,y+5,w/2+4+i*2,9+i*2,RGB(0,0,0),20);
     
    gfx_draw_string(s,x,y,T->win_text);
}

 
typedef struct { char name[32]; char exec[96]; char icon[96]; UINT32 *px; int iw,ih; int used; } DeskShortcut;
static DeskShortcut g_dsk[8];
static int g_dsk_n = 0;
static int g_dsk_loaded = 0;

static void dsk_trim(char *s){ int i=0; while(s[i]==' '||s[i]=='\t'||s[i]=='\r'||s[i]=='\n') i++; if(i){ int j=0; while(s[i]) s[j++]=s[i++]; s[j]=0; } int l=0; while(s[l]) l++; while(l>0 && (s[l-1]==' '||s[l-1]=='\t'||s[l-1]=='\r'||s[l-1]=='\n')) s[--l]=0; }
static int dsk_ends_dsk(const char *s){ int l=0; while(s[l]) l++; if(l<4) return 0; char a=s[l-4],b=s[l-3],c=s[l-2],d=s[l-1]; if(a!='.')return 0; if(b>='a')b-=32; if(c>='a')c-=32; if(d>='a')d-=32; return b=='D'&&c=='S'&&d=='K'; }
static void dsk_cpy(char *d,int n,const char *s){ int i=0; if(!s)s=""; while(s[i]&&i<n-1){d[i]=s[i];i++;} d[i]=0; }

static void dsk_load_icon(DeskShortcut *d){
    d->px=0; d->iw=d->ih=0; if(!d->icon[0]||!g_root_fs) return;
    const char *p=d->icon; if(p[0]=='/') p++;
    UINT32 dir=g_root_fs->root_cluster; char leaf[64]; leaf[0]=0;
    char tmp[96]; dsk_cpy(tmp,sizeof(tmp),p);
    char *seg=tmp;
    while(*seg){
        char *sl=seg; while(*sl && *sl!='/') sl++; char c=*sl; *sl=0;
        if(c=='/' && sl[1]){
            UINT32 nxt=fat32_lookup(g_root_fs,dir,seg);
            if(!nxt) return; dir=nxt; seg=sl+1; continue;
        }
        dsk_cpy(leaf,sizeof(leaf),seg); break;
    }
    if(!leaf[0]) return;
    extern void *kmalloc(UINTN size); extern void kfree(void *p);
    Fat32Entry *ents=(Fat32Entry*)kmalloc(sizeof(Fat32Entry)*32); if(!ents) return;
    int cnt=fat32_list(g_root_fs,dir,ents,32);
    for(int i=0;i<cnt;i++){
        const char *a=ents[i].name,*b=leaf; int ok=1; while(*a||*b){ char ca=*a,cb=*b; if(ca>='a'&&ca<='z')ca-=32; if(cb>='a'&&cb<='z')cb-=32; if(ca!=cb){ok=0;break;} if(*a)a++; if(*b)b++; }
        if(!ok || (ents[i].attr&0x10) || ents[i].size==0 || ents[i].size>256*1024) continue;
        UINT8 *buf=(UINT8*)kmalloc(ents[i].size); if(!buf) { kfree(ents); return; }
        UINTN rd=0; if(fat32_read_file(g_root_fs,ents[i].first_cluster,ents[i].size,buf,ents[i].size,&rd)!=0){kfree(buf);kfree(ents);return;}
        Img im; im.px=0; im.w=0; im.h=0;
        if(img_decode(buf,(int)rd,&im)==0 && im.px && im.w>0 && im.h>0){
            d->px=im.px; d->iw=im.w; d->ih=im.h;
        } else {
            img_free(&im);
        }
        kfree(buf); kfree(ents); return;
    }
    kfree(ents);
}

static void desktop_load_shortcuts(void){
    if(g_dsk_loaded) return; g_dsk_loaded=1; g_dsk_n=0; if(!g_root_fs) return;
    UINT32 dir=fat32_lookup(g_root_fs,g_root_fs->root_cluster,"DESKTOP");
    if(!dir) return;
    extern void *kmalloc(UINTN size); extern void kfree(void *p);
    Fat32Entry *ents=(Fat32Entry*)kmalloc(sizeof(Fat32Entry)*32); if(!ents) return;
    int cnt=fat32_list(g_root_fs,dir,ents,32);
    for(int i=0;i<cnt && g_dsk_n<8;i++){
        if(ents[i].attr&0x10) continue;
        if(!dsk_ends_dsk(ents[i].name)) continue;
        if(ents[i].size==0 || ents[i].size>1024) continue;
        extern void *kmalloc(UINTN size); extern void kfree(void *p);
        char *buf=(char*)kmalloc(ents[i].size+1); if(!buf) continue;
        UINTN rd=0; if(fat32_read_file(g_root_fs,ents[i].first_cluster,ents[i].size,buf,ents[i].size,&rd)!=0){kfree(buf);continue;}
        buf[rd]=0;
        DeskShortcut *d=&g_dsk[g_dsk_n]; d->name[0]=d->exec[0]=d->icon[0]=0; d->px=0; d->iw=d->ih=0; d->used=1;
        char *line=buf;
        while(*line){
            char *nl=line; while(*nl && *nl!='\n') nl++; char cc=*nl; *nl=0;
            char *eq=line; while(*eq && *eq!='=') eq++;
            if(*eq=='='){ *eq=0; char *k=line,*v=eq+1; dsk_trim(k); dsk_trim(v);
                if((k[0]=='n'||k[0]=='N')) dsk_cpy(d->name,sizeof(d->name),v);
                else if((k[0]=='e'||k[0]=='E')) dsk_cpy(d->exec,sizeof(d->exec),v);
                else if((k[0]=='i'||k[0]=='I')) dsk_cpy(d->icon,sizeof(d->icon),v);
            }
            if(cc==0) break; line=nl+1;
        }
        kfree(buf);
        if(d->name[0] && d->exec[0]){ dsk_load_icon(d); g_dsk_n++; }
    }
    kfree(ents);
}

static void draw_desktop_icons(void){
    const Theme *T=theme_current();
    Rect *pc=&g_items[F_DESK_THISPC];
    Rect *rec=&g_items[F_DESK_RECYCLE];
    Rect *eg=&g_items[F_DESK_LAYERS];
    Rect *sh=&g_items[F_DESK_SHELL];
    Rect *ed=&g_items[F_DESK_EDITOR];
    icon_draw(ICON_FOLDER,  pc->x+pc->w/2, pc->y+pc->h/2-14, 48, T->accent, T->accent);
    label_on_wall(i18n_t("Files","Файлы"),        pc->x+pc->w/2, pc->y+pc->h-22);
    icon_draw(ICON_RECYCLE, rec->x+rec->w/2, rec->y+rec->h/2-14, 44, T->accent, T->accent);
    label_on_wall(i18n_t("Recycle Bin","Корзина"),  rec->x+rec->w/2, rec->y+rec->h-22);
    icon_draw(ICON_CIRCLE, eg->x+eg->w/2, eg->y+eg->h/2-14, 44, T->accent, T->accent);
    label_on_wall(i18n_t("Layer Manager","Слои"), eg->x+eg->w/2, eg->y+eg->h-22);
    icon_draw(ICON_SHELL,   sh->x+sh->w/2, sh->y+sh->h/2-14, 44, T->accent, T->accent);
    label_on_wall("StrangeShell", sh->x+sh->w/2, sh->y+sh->h-22);
    icon_draw(ICON_DOC, ed->x+ed->w/2, ed->y+ed->h/2-14, 44, T->accent, T->accent);
    label_on_wall(i18n_t("Editor","Редактор"), ed->x+ed->w/2, ed->y+ed->h-22);

     
    Rect *my=&g_items[F_DESK_MYSTI];
    icon_draw(ICON_MYSTI, my->x+my->w/2, my->y+my->h/2-14, 44, T->accent, T->accent);
    label_on_wall("Mysti", my->x+my->w/2, my->y+my->h-22);
    Rect *se=&g_items[F_DESK_SETTINGS];
    icon_draw(ICON_SETTINGS, se->x+se->w/2, se->y+se->h/2-14, 44, T->accent, T->accent);
    label_on_wall(i18n_t("Settings","Настройки"), se->x+se->w/2, se->y+se->h-22);
    Rect *ae=&g_items[F_DESK_APPEMPIRE];
    icon_draw(ICON_STORE, ae->x+ae->w/2, ae->y+ae->h/2-14, 44, T->accent, T->accent);
    label_on_wall("App Empire", ae->x+ae->w/2, ae->y+ae->h-22);
    /* Right side: StrangeOffice + Mail (own logos) */
    { Rect *r = &g_items[F_DESK_WRITER];
      int ix=r->x+r->w/2, iy=r->y+r->h/2-14;
      /* StrangeOffice logo: stacked sheets */
      gfx_fill_rounded_rect(ix-18, iy-18, 36, 42, 4, RGB(40,110,220));
      gfx_fill_rect(ix-10, iy-8, 20, 2, RGB(220,235,255));
      gfx_fill_rect(ix-10, iy-2, 20, 2, RGB(220,235,255));
      gfx_fill_rect(ix-10, iy+4, 14, 2, RGB(220,235,255));
      gfx_fill_rounded_rect(ix-10, iy-24, 28, 12, 3, RGB(90,170,255));
      gfx_draw_string("SO", ix-8, iy-22, RGB(255,255,255));
      label_on_wall("StrangeOffice", r->x+r->w/2, r->y+r->h-22);
    }
    { Rect *r = &g_items[F_DESK_MAIL];
      int ix=r->x+r->w/2, iy=r->y+r->h/2-14;
      /* Mail logo: envelope */
      gfx_fill_rounded_rect(ix-22, iy-14, 44, 30, 4, RGB(240,245,250));
      gfx_draw_rect(ix-22, iy-14, 44, 30, RGB(60,120,200));
      gfx_fill_rect(ix-20, iy-12, 40, 2, RGB(60,120,200));
      gfx_fill_rect(ix-2, iy-10, 4, 12, RGB(80,150,220));
      gfx_fill_rect(ix-12, iy+2, 24, 2, RGB(60,120,200));
      label_on_wall(i18n_t("Mail","Почта"), r->x+r->w/2, r->y+r->h-22);
    }
    /* .DSK shortcuts from /DESKTOP */
    desktop_load_shortcuts();
    for(int i=0;i<g_dsk_n;i++){
        int col=2 + i/6; int row=i%6;
        int sx0=24 + (96+28)*col; int sy0=20 + row*(92+12);
        DeskShortcut *d=&g_dsk[i];
        if(d->px && d->iw>0 && d->ih>0){
            int dw=44, dh=44;
            int ox=sx0+48-dw/2, oy=sy0+32-dh/2;
            for(int yy=0; yy<dh; yy++){
                int syy = yy * d->ih / dh;
                for(int xx=0; xx<dw; xx++){
                    int sxx = xx * d->iw / dw;
                    UINT32 px = d->px[syy*d->iw + sxx];
                    UINT8 a=(px>>24)&0xFF;
                    if(a<8) continue;
                    if(a>247) { gfx_put_pixel(ox+xx, oy+yy, px&0x00FFFFFF); }
                    else {
                        UINT32 dst=gfx_get_pixel(ox+xx,oy+yy);
                        UINT8 rr=((px>>16)&0xFF)*a/255 + ((dst>>16)&0xFF)*(255-a)/255;
                        UINT8 gg=((px>>8)&0xFF)*a/255 + ((dst>>8)&0xFF)*(255-a)/255;
                        UINT8 bb=(px&0xFF)*a/255 + (dst&0xFF)*(255-a)/255;
                        gfx_put_pixel(ox+xx,oy+yy, RGB(rr,gg,bb));
                    }
                }
            }
        } else {
            icon_draw(ICON_DOC, sx0+48, sy0+32, 44, T->accent, T->accent);
        }
        label_on_wall(d->name, sx0+48, sy0+70);
    }
}

 
#define DSK_TILE_W 104
#define DSK_TILE_H 100
static UINT32 g_under[DSK_TILE_W * DSK_TILE_H];

static void draw_focus_desktop(void){
    if (g_start_open || wm_count() || g_menu_depth) return;
    if (g_focus > F_DESK_CALENDAR) return;
    const Theme *T=theme_current();
    Rect *r=&g_items[g_focus];

     
    int bx = r->x - 6, by = r->y - 6;
    int bw = r->w + 12, bh = r->h + 12;
    if (bx < 0) bx = 0;
    if (by < 0) by = 0;
    if (bx + bw > gfx_width())  bw = gfx_width()  - bx;
    if (by + bh > gfx_height()) bh = gfx_height() - by;
    int save_ok = (bw > 0 && bh > 0 && bw <= DSK_TILE_W && bh <= DSK_TILE_H);
    if (save_ok) gfx_save_region(bx, by, bw, bh, g_under);
    gfx_fill_rounded_rect(r->x-2,r->y-2,r->w+4,r->h+4,8,T->tile_focus);
    int cx=r->x+r->w/2, cy=r->y+r->h/2-14;
    const char *lbl=i18n_t("This PC","Этот ПК"); IconKind k=ICON_PC;
    if      (g_focus==F_DESK_THISPC) {k=ICON_FOLDER;  lbl=i18n_t("Files","Файлы");}
    else if (g_focus==F_DESK_RECYCLE){k=ICON_RECYCLE; lbl=i18n_t("Recycle Bin","Корзина");}
    else if (g_focus==F_DESK_LAYERS) {k=ICON_CIRCLE;    lbl=i18n_t("Layer Manager","Слои");}
    else if (g_focus==F_DESK_SHELL)  {k=ICON_SHELL;   lbl="StrangeShell";}
    else if (g_focus==F_DESK_EDITOR) {k=ICON_DOC;     lbl=i18n_t("Editor","Редактор");}
    else if (g_focus==F_DESK_MYSTI)  {k=ICON_MYSTI;  lbl="Mysti";}
    else if (g_focus==F_DESK_SETTINGS){k=ICON_SETTINGS; lbl=i18n_t("Settings","Настройки");}
    else if (g_focus==F_DESK_APPEMPIRE){k=ICON_STORE; lbl="App Empire";}
    else if (g_focus==F_DESK_WRITER){k=ICON_DOC; lbl="StrangeOffice";}
    else if (g_focus==F_DESK_SHEETS){k=ICON_DOC; lbl=i18n_t("Sheets","Таблицы");}
    else if (g_focus==F_DESK_SLIDES){k=ICON_DOC; lbl=i18n_t("Slides","Слайды");}
    else if (g_focus==F_DESK_MAIL){k=ICON_CIRCLE; lbl=i18n_t("Mail","Почта");}
    else if (g_focus==F_DESK_CALENDAR){k=ICON_CIRCLE; lbl=i18n_t("Calendar","Календарь");}
    icon_draw(k,cx,cy,(g_focus==F_DESK_THISPC)?48:44,T->panel_text,T->accent);
    label_on_wall(lbl, r->x+r->w/2, r->y+r->h-22);

     
    if (!save_ok) return;
    int hover = g_have_mouse
             && g_mouse.x >= bx && g_mouse.x < bx + bw
             && g_mouse.y >= by && g_mouse.y < by + bh;
    if (!hover) gfx_blend_region(bx, by, bw, bh, g_under, 176);
}

 
static int taskbar_h(void){
    const Theme *T = theme_current();
    if (T->taskbar_h > 0) return T->taskbar_h;
    return T->taskbar_style==0?48:40;
}
static int taskbar_y(void){return gfx_height()-taskbar_h();}
 
static int taskbar_bh(void){
    const Theme *T = theme_current();
    return T->taskbar_bh > 0 ? T->taskbar_bh : 1;
}

static void fmt_time(char *out, int outsz, const RtcTime *t) {
    rtc_format_time(t, out);
    if (!sysconf_get_int("show_seconds", 0) || !t->valid) return;
     
    int n = 0; while (out[n]) n++;
    if (n < 4 || outsz < 16) return;
    char ampm[4] = {0,0,0,0};
    int p = n - 1;
    /* find space before AM/PM */
    while (p > 0 && out[p] != ' ') p--;
    if (p <= 0) return;
    int a = 0;
    for (int k = p; out[k] && a < 3; k++) ampm[a++] = out[k];
    ampm[a] = 0;
    char ss[4];
    ss[0] = ':';
    ss[1] = (char)('0' + (t->second / 10));
    ss[2] = (char)('0' + (t->second % 10));
    ss[3] = 0;
    int i = p;
    for (int k = 0; ss[k] && i < outsz - 1; k++) out[i++] = ss[k];
    for (int k = 0; ampm[k] && i < outsz - 1; k++) out[i++] = ampm[k];
    out[i] = 0;
}

static void draw_taskbar_win11(void){
    const Theme *T=theme_current();
    int w=gfx_width(), tby=taskbar_y(), tbh=taskbar_h();
    int glass = sysconf_get_int("ui_glass", 0);
    UINT32 bg = T->taskbar_bg;
    if (glass) {
        /* "liquid glass": lighten bg and add highlight for translucent feel */
        UINT32 r=(bg>>16)&0xFF, g=(bg>>8)&0xFF, b=(bg)&0xFF;
        bg = RGB((int)((r*2 + 255)/3), (int)((g*2 + 255)/3), (int)((b*2 + 255)/3));
        gfx_fill_rect(0,tby,w,tbh,bg);
        gfx_fill_rect(0,tby,w,1,RGB(255,255,255));
        gfx_fill_rect(0,tby+1,w,1,RGB(210,225,255));
    } else {
        gfx_fill_rect(0,tby,w,tbh,bg);
        gfx_fill_rect(0,tby,w,taskbar_bh(),T->taskbar_bd);
    }

     

     
    int n=2, ic_s=32, gap=8;
    int total=n*ic_s+(n-1)*gap;
    int x0=(w-total)/2 - 80;
    int icy=tby+(tbh-ic_s)/2;

    g_items[F_TASK_START]  = (Rect){ x0 + 0*(ic_s+gap), icy, ic_s, ic_s, F_TASK_START };
    g_items[F_TASK_SEARCH] = (Rect){ x0 + 1*(ic_s+gap), icy, ic_s, ic_s, F_TASK_SEARCH };

     
    if (!g_start_open && !wm_focused() && !g_menu_depth &&
        g_focus >= F_TASK_START && g_focus <= F_TASK_SETTINGS) {
        Rect *r=&g_items[g_focus];
        gfx_fill_rounded_rect(r->x-2,r->y-2,r->w+4,r->h+4,8,T->tile_focus);
    }

     
    {
        Rect *r=&g_items[F_TASK_START];
        logo_draw(r->x+r->w/2, r->y+r->h/2, 20, T->taskbar_icon, T->taskbar_bg);
    }
    icon_draw(ICON_SEARCH,
              g_items[F_TASK_SEARCH].x+ic_s/2,
              g_items[F_TASK_SEARCH].y+ic_s/2,
              20, T->taskbar_icon, T->accent);

     
    tb_rebuild();
    int entry_w = 40;
    int entry_h = 32;
    int entry_gap = 4;
    int ex = (w / 2) + 40;
    int ey = tby + (tbh - entry_h) / 2;

    for (int i = 0; i < g_tb_count && ex + entry_w < w - 220; i++) {
        TbEntry *e = &g_tb[i];
        e->x = ex; e->y = ey; e->w = entry_w; e->h = entry_h;

        Window *win = e->win;
        int is_foc = (win == wm_focused()) && !win->minimized;

        UINT32 bg = is_foc ? T->tile_focus : T->taskbar_entry;
        gfx_fill_rounded_rect(ex, ey, entry_w, entry_h, 6, bg);

        if (is_foc)
            gfx_fill_rect(ex + entry_w/2 - 8, ey + entry_h - 3, 16, 2, T->accent);

         
        icon_draw(win->app->icon_kind, ex + entry_w/2, ey + entry_h/2,
                  20, is_foc ? T->panel_text : T->taskbar_icon, T->accent);

        ex += entry_w + entry_gap;
    }

    /* Tray (right) with real time */
    {
        int pad=10, tx=w-pad, ty=tby+tbh/2;
        rtc_read(&g_time);
        char ts[16], ds[16];
        fmt_time(ts, sizeof(ts), &g_time); rtc_format_date(&g_time, ds);
        int cw=gfx_string_width(ts,1), dw=gfx_string_width(ds,1);
        if (dw>cw) cw=dw;
        int cxx=tx-cw;
        text_c(ts,cxx,tby+6,T->taskbar_text);
        text_c(ds,cxx,tby+22,T->taskbar_text);
        tx=cxx-14;
        icon_draw(ICON_BATTERY,tx-10,ty,20,T->taskbar_icon,T->accent); tx-=30;
        icon_draw(ICON_VOLUME, tx-8, ty,18,T->taskbar_icon,T->accent); tx-=26;
        for(int i=0;i<3;i++){int bh=4+i*3; gfx_fill_rect(tx-20+i*5, ty+5-bh/2, 3, bh, T->taskbar_icon);}
        tx-=26;
        for(int i=0;i<5;i++){
            gfx_fill_rect(tx-10+i,ty-i,1,1,T->taskbar_icon);
            gfx_fill_rect(tx-6-i, ty-i,1,1,T->taskbar_icon);
        }
    }
}

static void draw_taskbar_ubuntu(void){
    const Theme *T=theme_current();
    int w=gfx_width(), tby=taskbar_y(), tbh=taskbar_h();
    gfx_fill_rect(0,tby,w,tbh,T->taskbar_bg);
    gfx_fill_rect(0,tby,w,taskbar_bh(),T->taskbar_bd);

    int pad=12, ic_s=26, icy=tby+(tbh-ic_s)/2, x=pad, gap=12;
    text_c("Activities", x, tby+(tbh-8)/2, T->taskbar_text);
    x += gfx_string_width("Activities",1)+20;

    g_items[F_TASK_START]  = (Rect){ x+0*(ic_s+gap), icy, ic_s, ic_s, F_TASK_START };
    g_items[F_TASK_SEARCH] = (Rect){ x+1*(ic_s+gap), icy, ic_s, ic_s, F_TASK_SEARCH };

    if (!g_start_open && !wm_focused() && !g_menu_depth &&
        g_focus>=F_TASK_START && g_focus<=F_TASK_SETTINGS){
        Rect *r=&g_items[g_focus];
        gfx_fill_rounded_rect(r->x-2,r->y-2,r->w+4,r->h+4,6,T->tile_focus);
    }

    /* The same mark as the win11 taskbar, at this taskbar's icon size.
     *
     * This used to be a filled disc with a 3x3 grid of holes punched out of it,
     * which is Ubuntu's mark for the same reason the win11 one was Microsoft's:
     * both taskbars are styled after a real desktop, and both had the
     * identifying mark of that desktop left in place. Theming the shell does not
     * license keeping someone else's logo in it. */
    {
        Rect *r=&g_items[F_TASK_START];
        logo_draw(r->x+ic_s/2, r->y+ic_s/2, 18, T->taskbar_icon, T->taskbar_bg);
    }
    icon_draw(ICON_SEARCH, g_items[F_TASK_SEARCH].x+ic_s/2, g_items[F_TASK_SEARCH].y+ic_s/2,
              18, T->taskbar_icon, T->accent);

    /* Window entries */
    tb_rebuild();
    int ex = x + 2*(ic_s+gap) + 20;
    int entry_w = 34, entry_h = 26, entry_gap = 4;

    for (int i = 0; i < g_tb_count && ex + entry_w < w - 200; i++) {
        TbEntry *e = &g_tb[i];
        e->x = ex; e->y = icy; e->w = entry_w; e->h = entry_h;

        Window *win = e->win;
        int is_foc = (win == wm_focused()) && !win->minimized;
        UINT32 bg = is_foc ? T->tile_focus : T->taskbar_entry;
        gfx_fill_rounded_rect(ex, icy, entry_w, entry_h, 4, bg);
        if (is_foc)
            gfx_fill_rect(ex + entry_w/2 - 6, icy + entry_h - 2, 12, 2, T->accent);
        icon_draw(win->app->icon_kind, ex + entry_w/2, icy + entry_h/2,
                  16, is_foc ? T->panel_text : T->taskbar_icon, T->accent);
        ex += entry_w + entry_gap;
    }

    /* Center clock */
    {
        rtc_read(&g_time);
        char ts[16],dy[8];
        fmt_time(ts, sizeof(ts), &g_time); rtc_format_day(&g_time,dy);
        char line[32]; int i=0;
        for(int k=0;dy[k]&&i<31;k++) line[i++]=dy[k];
        line[i++]=' ';
        for(int k=0;ts[k]&&i<31;k++) line[i++]=ts[k];
        line[i]=0;
        text_center(line, w/2, tby+(tbh-8)/2, T->taskbar_text);
    }

    /* Tray */
    {
        int tx=w-14, ty=tby+tbh/2;
        icon_draw(ICON_BATTERY,tx-10,ty,20,T->taskbar_icon,T->accent); tx-=32;
        icon_draw(ICON_VOLUME, tx-8, ty,18,T->taskbar_icon,T->accent); tx-=26;
        for(int i=0;i<3;i++){int bh=4+i*3; gfx_fill_rect(tx-20+i*5, ty+5-bh/2, 3, bh, T->taskbar_icon);}
    }
}

static void draw_taskbar(void){
    if (theme_current()->taskbar_style==0) draw_taskbar_win11();
    else                                   draw_taskbar_ubuntu();
}

 
 
static const struct { const char *name; IconKind icon; } g_start_app_names[START_APPS] = {
    {"StrangeOffice", ICON_DOC},{"Mail",ICON_CIRCLE},{"Layer Manager", ICON_CIRCLE},{"Editor",ICON_DOC},
    {"App Empire",ICON_STORE},{"StrangeShell",ICON_SHELL},{"Settings",ICON_SETTINGS},{"Files",ICON_FOLDER},
    {"Mysti",ICON_STORE},{"Calendar",ICON_CIRCLE},{"Notes",ICON_DOC},{"PDF Viewer",ICON_DOC},
    {"Sheets",ICON_DOC},{"Slides",ICON_DOC},
};
static const char *start_name_ru(int i){
    static const char *ru[START_APPS] = {
        "StrangeOffice","Почта","Слои","Редактор",
        "App Empire","Терминал","Настройки","Файлы",
        "Mysti","Календарь","Заметки","PDF",
        "Таблицы","Слайды"
    };
    if(i<0||i>=START_APPS) return "";
    return sysconf_lang_ru() ? ru[i] : g_start_app_names[i].name;
}

 
_Static_assert(sizeof(g_start_app_names) / sizeof(g_start_app_names[0]) == START_APPS,
               "START_APPS must match g_start_app_names");

 
#define START_HEAD_H 44

static void startmenu_layout(void){
    int w=gfx_width(), tb_top=taskbar_y();
    int pw=700, ph=700;
    if (pw>w-40) pw=w-40;
    if (ph>tb_top-20) ph=tb_top-20;
    int px=(w-pw)/2, py=tb_top-ph-8;
    g_start_panel=(Rect){px,py,pw,ph,-1};
    int pad=24;
     
    g_start_search=(Rect){px+pad,py+20+START_HEAD_H,pw-2*pad,36,-2};
    int grid_top=py+20+START_HEAD_H+36+24+16;
    int cols=6, rows=3, tile_gap=6;
    int tile_w=(pw-2*pad-(cols-1)*tile_gap)/cols;
    int tile_h=tile_w+18;
    int grid_x=px+pad;
    for(int i=0;i<START_APPS;i++) g_start_tiles[i] = (Rect){0,0,0,0,i};
    for(int r=0;r<rows;r++) for(int c=0;c<cols;c++){
        int idx=r*cols+c; if (idx>=START_APPS) break;
        g_start_tiles[idx].x=grid_x+c*(tile_w+tile_gap);
        g_start_tiles[idx].y=grid_top+r*(tile_h+tile_gap);
        g_start_tiles[idx].w=tile_w;
        g_start_tiles[idx].h=tile_h;
        g_start_tiles[idx].id=idx;
    }
}

static void draw_startmenu(void){
    if (!g_start_open) return;
    const Theme *T=theme_current();
    Rect *p=&g_start_panel; int pad=24; int r=T->corner_radius+4;
    if (T->shadow_on)
        gfx_fill_rounded_rect(p->x+T->shadow_x, p->y+T->shadow_y,
                              p->w, p->h, r, T->shadow_col);
    else
        gfx_fill_rounded_rect(p->x-6,p->y-6,p->w+12,p->h+12,r+4,RGB(15,20,30));
    if (T->border_size > 0)
        gfx_fill_rounded_rect(p->x-T->border_size, p->y-T->border_size,
                              p->w+2*T->border_size, p->h+2*T->border_size,
                              r+T->border_size, T->panel_bd);
    {
        UINT32 pbg = T->panel_bg;
        if (sysconf_get_int("ui_glass",0)) {
            UINT32 rr=(pbg>>16)&0xFF, gg=(pbg>>8)&0xFF, bb=pbg&0xFF;
            pbg = RGB((int)((rr*2+245)/3),(int)((gg*2+250)/3),(int)((bb*2+255)/3));
        }
        gfx_fill_rounded_rect(p->x,p->y,p->w,p->h,r,pbg);
        if (sysconf_get_int("ui_glass",0)) gfx_draw_rect(p->x+1,p->y+1,p->w-2,1,RGB(255,255,255));
    }
    if (T->border_size <= 0)
        gfx_draw_rect(p->x,p->y,p->w,p->h,T->panel_bd);
     
    logo_draw_tile(p->x+pad+14, p->y+20+START_HEAD_H/2, 28,
                   T->tile_bg, T->panel_text, T->accent);
    {
        int tx=p->x+pad+14+28+12;
        int ty=p->y+20+(START_HEAD_H-16)/2;
        {
            char brand[40]; int bi = 0;
            const char *bn = "StrangeOS"; while (*bn) brand[bi++] = *bn++;
            if (sysconf_show_version()) { brand[bi++]=' '; const char *vv = STRANGEOS_VERSION_STRING; while (*vv) brand[bi++] = *vv++; }
            brand[bi] = 0;
            gfx_draw_string_scaled(brand, tx, ty, 2, T->panel_text);
        }
        gfx_draw_string(i18n_t("StrangeOS workspace","Рабочее пространство StrangeOS"), tx, ty+20, T->panel_text_dim);
    }

    Rect *s=&g_start_search;
    gfx_fill_rounded_rect(s->x,s->y,s->w,s->h,s->h/2,T->tile_bg);
    gfx_fill_rounded_rect(s->x,s->y,s->w,1,0,T->panel_bd);
    gfx_fill_rounded_rect(s->x,s->y+s->h-1,s->w,1,0,T->panel_bd);
    icon_draw(ICON_SEARCH,s->x+16,s->y+s->h/2,14,T->panel_text,T->accent);
    text_c("Search for apps, settings, and documents", s->x+34, s->y+(s->h-8)/2, T->panel_text_dim);
    int head_y=p->y+20+START_HEAD_H+36+14;
    text_c(i18n_t("Pinned apps","Закреплённые"), p->x+pad, head_y, T->panel_text);

    for(int i=0;i<START_APPS;i++){
        Rect *t=&g_start_tiles[i];
        UINT32 bg=(i==g_start_focus)?T->tile_focus:T->tile_bg;
        gfx_fill_rounded_rect(t->x,t->y,t->w,t->h,T->corner_radius,bg);
        if(i==g_start_focus) gfx_draw_rect(t->x,t->y,t->w,t->h,T->accent);
        int ix=t->x+t->w/2, iy=t->y+t->w/2-6, isz=(t->w*3)/5;
        icon_draw(g_start_app_names[i].icon, ix, iy, isz, T->panel_text, T->accent);
        const char *nm = start_name_ru(i);
        int lw=gfx_string_width(nm,1);
        int lx=t->x+(t->w-lw)/2;
        int ly=t->y+t->h-14;
        gfx_draw_string(nm, lx, ly, T->panel_text);
    }

    /* Recommended */
    {
        int ry = p->y + p->h - 210;
        text_c(i18n_t("StrangeOffice","StrangeOffice"), p->x+pad, ry, T->panel_text);
        const char *rec_name_en[] = {"Writer","Sheets","Mail","Settings"};
        const char *rec_name_ru[] = {"Writer","Таблицы","Почта","Настройки"};
        const char *rec_desc_en[] = {"Documents","Spreadsheets","Enterprise mail","System and personalization"};
        const char *rec_desc_ru[] = {"Документы","Таблицы","Корп. почта","Система и персонализация"};
        IconKind rec_icon[] = {ICON_DOC,ICON_DOC,ICON_CIRCLE,ICON_SETTINGS};
        int ru = sysconf_lang_ru();
        for(int i=0;i<4;i++){
            int rx = p->x+pad + (i%2)*((p->w-2*pad)/2);
            int ryy = ry + 18 + (i/2)*44;
            gfx_fill_rounded_rect(rx, ryy, (p->w-2*pad)/2-10, 38, 8, T->tile_bg);
            icon_draw(rec_icon[i], rx+18, ryy+19, 22, T->panel_text, T->accent);
            gfx_draw_string(ru?rec_name_ru[i]:rec_name_en[i], rx+38, ryy+8, T->panel_text);
            gfx_draw_string(ru?rec_desc_ru[i]:rec_desc_en[i], rx+38, ryy+22, T->panel_text_dim);
        }
    }
    int by=p->y+p->h-56;
    {
        char uname[32];
        if (sysconf_get("login_user", uname, sizeof(uname)) <= 0 || !uname[0]) {
            uname[0]='U'; uname[1]='s'; uname[2]='e'; uname[3]='r'; uname[4]=0;
        }
        char ini[2] = { uname[0], 0 };
        if (ini[0] >= 'a' && ini[0] <= 'z') ini[0] = (char)(ini[0] - 'a' + 'A');
        gfx_fill_circle(p->x+pad+14,by+20,14,T->accent);
        text_center(ini, p->x+pad+14-3, by+16, RGB(255,255,255));
        text_c(uname, p->x+pad+40, by+16, T->panel_text);
    }

    /* Power button */
    g_start_power = (Rect){ p->x+p->w-pad-36, by+6, 32, 32, -1 };
    gfx_fill_rounded_rect(g_start_power.x, g_start_power.y,
                          g_start_power.w, g_start_power.h, 6, T->tile_bg);
    icon_draw(ICON_POWER, g_start_power.x+16, g_start_power.y+16, 20, T->panel_text, T->accent);
}

 

static void compute_layout(void){
    int dw=96, dh=92, gap=12, dx=24, dy=20;
    g_items[F_DESK_THISPC] =(Rect){dx, dy,             dw, dh};
    g_items[F_DESK_RECYCLE]=(Rect){dx, dy+dh+gap,      dw, dh};
    g_items[F_DESK_LAYERS] =(Rect){dx, dy+2*(dh+gap),    dw, dh};
    g_items[F_DESK_SHELL]  =(Rect){dx, dy+3*(dh+gap),    dw, dh};
    g_items[F_DESK_EDITOR] =(Rect){dx, dy+4*(dh+gap),    dw, dh};
    g_items[F_DESK_MYSTI]  =(Rect){dx, dy+5*(dh+gap),    dw, dh};
    g_items[F_DESK_SETTINGS]=(Rect){dx, dy+6*(dh+gap),   dw, dh};
    g_items[F_DESK_APPEMPIRE]=(Rect){dx, dy+7*(dh+gap),  dw, dh};
    /* right side: StrangeOffice + Mail */
    { int dx2 = gfx_width() - dw - 24;
      g_items[F_DESK_WRITER]  =(Rect){dx2, dy,           dw, dh}; /* StrangeOffice */
      g_items[F_DESK_MAIL]    =(Rect){dx2, dy+dh+gap,    dw, dh};
      /* hide others offscreen */
      g_items[F_DESK_SHEETS]  =(Rect){-200, -200, dw, dh};
      g_items[F_DESK_SLIDES]  =(Rect){-200, -200, dw, dh};
      g_items[F_DESK_CALENDAR]=(Rect){-200, -200, dw, dh};
    }
    startmenu_layout();
}

 
static void redraw(void) {
    gfx_begin();                  

    draw_desktop_icons();
    draw_focus_desktop();
    draw_taskbar();
    if (g_start_open) draw_startmenu();
    wm_draw_all();
    if (g_menu_depth) draw_menus();
    if (g_have_mouse) cursor_draw(g_mouse.x, g_mouse.y);

    gfx_present();                
}

 
static void launch_app(const App *app){
    if (!app) return;
    wm_create(app);
    g_start_open = 0;
    menu_close_all();
}

static void launch_focused(void){
    const char *name=0;
     
    fbcon_dbg("desktop: launch focus="); dbg_num(g_focus); fbcon_dbg("\n");
    switch (g_focus) {
        case F_DESK_THISPC:   name="Files"; break;    
        case F_DESK_RECYCLE:  name="Files"; break;
        case F_DESK_LAYERS:   name="Layer Manager"; break;
        case F_DESK_SHELL:    name="StrangeShell"; break;
        case F_DESK_EDITOR:   name="Editor"; break;
        case F_DESK_MYSTI:    name="Mysti"; break;
        case F_DESK_SETTINGS: name="Settings"; break;
        case F_DESK_APPEMPIRE:name="App Empire"; break;
        case F_DESK_WRITER:   name="StrangeOffice"; break;
        case F_DESK_SHEETS:   name="Sheets"; break;
        case F_DESK_SLIDES:   name="Slides"; break;
        case F_DESK_MAIL:     name="Mail"; break;
        case F_DESK_CALENDAR: name="Calendar"; break;
        case F_TASK_START:    g_start_open=1; g_start_focus=0; return;
        case F_TASK_SEARCH:   g_start_open = 1; g_start_focus = 0; return;
        case F_TASK_SHELL:    name="StrangeShell"; break;
        case F_TASK_SETTINGS: name="Settings"; break;
        default: return;
    }
    if (name) {
        fbcon_dbg("desktop: launching "); fbcon_dbg(name); fbcon_dbg("\n");
        const App *a=app_find(name); if (a) launch_app(a);
    }
}

static void launch_start_tile(void){
    const char *n=g_start_app_names[g_start_focus].name;
    const App *a=app_find(n);
    if (a) launch_app(a);
    else    g_start_open = 0;
}

 
static int point_in_rect(int px,int py,Rect *r){
    return px>=r->x && px<r->x+r->w && py>=r->y && py<r->y+r->h;
}

static void handle_left_press(int mx,int my){
     
    fbcon_dbg("desktop: left press "); dbg_num(mx);
    fbcon_dbg(","); dbg_num(my); fbcon_dbg("\n");
    if (menu_handle_click(mx, my)) { redraw(); return; }

    if (wm_handle_left_press(mx,my)) { redraw(); return; }

    if (g_start_open) {
        if (point_in_rect(mx,my,&g_start_power)) {
            menu_open_root(power_menu, 3, g_start_power.x - 80, g_start_power.y - 80);
            redraw();
            return;
        }
        for (int i=0;i<START_APPS;i++){
            if (point_in_rect(mx,my,&g_start_tiles[i])) {
                g_start_focus=i;
                launch_start_tile();
                redraw();
                return;
            }
        }
        if (!point_in_rect(mx,my,&g_start_panel)) {
            g_start_open=0; redraw();
        }
        return;
    }

     
    Window *hit = 0;
    if (tb_hit(mx, my, &hit)) {
        if (hit->minimized) {
            wm_restore(hit);
        } else if (hit == wm_focused()) {
            wm_minimize(hit);
        } else {
            wm_bring_to_front(hit);
        }
        redraw();
        return;
    }

    /* Taskbar — fixed icons */
    for (int i=F_TASK_START;i<=F_TASK_SETTINGS;i++){
        if (point_in_rect(mx,my,&g_items[i])) {
            g_focus=i; launch_focused(); redraw(); return;
        }
    }

    /* Desktop icons */
    for (int i=F_DESK_THISPC;i<=F_DESK_CALENDAR;i++){
        if (point_in_rect(mx,my,&g_items[i])) {
             
            fbcon_dbg("desktop: icon ");
            dbg_num(i);
            fbcon_dbg(" at ");
            dbg_num(mx); fbcon_dbg(","); dbg_num(my);
            fbcon_dbg("\n");
            g_focus=i; launch_focused(); redraw(); return;
        }
    }
    /* .DSK shortcuts */
    for(int i=0;i<g_dsk_n;i++){
        int col=2 + i/6; int row=i%6;
        Rect r = {24 + (96+28)*col, 20 + row*(92+12), 96, 92, -1};
        if(point_in_rect(mx,my,&r)){
            app_handoff_set(g_dsk[i].exec);
            { const App *a=app_find("StrangeELF"); if(a) launch_app(a); }
            redraw(); return;
        }
    }
}

static void handle_right_press(int mx,int my){
    menu_close_all();
    g_ctx_target_focus = -1;

    for (int i=F_DESK_THISPC;i<=F_DESK_CALENDAR;i++){
        if (point_in_rect(mx,my,&g_items[i])) {
            g_ctx_target_focus = i;
            menu_open_root(icon_menu, 3, mx, my);
            redraw();
            return;
        }
    }
    menu_open_root(desktop_menu, 5, mx, my);
    redraw();
}

 
static void focus_move(int dir){
    static const int order[] = {
        F_DESK_THISPC,F_DESK_RECYCLE,F_DESK_LAYERS,F_DESK_SHELL,F_DESK_EDITOR,
        F_DESK_MYSTI,F_DESK_SETTINGS,F_DESK_APPEMPIRE,
        F_DESK_WRITER,F_DESK_SHEETS,F_DESK_SLIDES,F_DESK_MAIL,F_DESK_CALENDAR,
        F_TASK_START,F_TASK_SEARCH,F_TASK_SHELL,F_TASK_SETTINGS
    };
    int n=sizeof(order)/sizeof(order[0]);
    int cur=0;
    for (int i=0;i<n;i++) if (order[i]==g_focus) cur=i;
    cur=(cur+dir+n)%n;
    g_focus=order[cur];
}
static void start_focus_move(int dir){ g_start_focus=(g_start_focus+dir+START_APPS)%START_APPS; }
static void desktop_apply_theme(const char *name){ (void)name; g_redraw_all=1; }

 
 

static UINT32 login_mix(UINT32 a, UINT32 b, int t, int d) {
    if (d <= 0) return a;
    if (t < 0) t = 0; if (t > d) t = d;
    int ar=(a>>16)&0xFF, ag=(a>>8)&0xFF, ab=a&0xFF;
    int br=(b>>16)&0xFF, bg=(b>>8)&0xFF, bb=b&0xFF;
    int r = ar + (br-ar)*t/d;
    int g = ag + (bg-ag)*t/d;
    int blc=ab + (bb-ab)*t/d;
    return (UINT32)((blc) | (g<<8) | (r<<16));
}

static void draw_login_avatar(int cx, int cy, int r, const Theme *T, const char *user) {
    /* Outer ring and avatar body */
    gfx_fill_circle(cx, cy, r+6, login_mix(T->login_panel_bg, T->login_accent, 1, 6));
    gfx_fill_circle(cx, cy, r+2, login_mix(T->login_accent, T->login_panel_bg, 1, 5));
    gfx_fill_circle(cx, cy, r, T->login_accent);
    /* Simple user silhouette */
    gfx_fill_circle(cx, cy - r/6, r/4, login_mix(T->login_panel_bg, T->login_accent, 5, 6));
    gfx_fill_rounded_rect(cx - r/3, cy + r/10, (r*2)/3, r/2, r/6, login_mix(T->login_panel_bg, T->login_accent, 5, 6));
     
    if (user && user[0]) {
        char ini[2]; ini[0] = user[0]; ini[1] = 0;
        if (ini[0] >= 'a' && ini[0] <= 'z') ini[0] = (char)(ini[0] - 'a' + 'A');
        int tw = gfx_string_width(ini, 2);
        gfx_draw_string_scaled(ini, cx - tw/2, cy + r/3, 2, T->login_panel_bg);
    }
}

static void draw_login_field_modern(int x, int y, int w, int h, const char *label,
                                    const char *value, int masked, int active,
                                    const Theme *T) {
    /* Floating-style label */
    gfx_draw_string(label, x + 2, y - 16, active ? T->login_accent : T->login_text_dim);

    int r = T->login_field_radius > 0 ? T->login_field_radius : 10;
    UINT32 bg = active ? login_mix(T->login_input_bg, T->login_accent, 1, 20) : T->login_input_bg;
    UINT32 border = active ? T->login_accent : T->login_input_border;
    gfx_fill_rounded_rect(x, y, w, h, r, bg);
    gfx_draw_rect(x, y, w, h, border);
    if (active) {
        gfx_draw_rect(x+1, y+1, w-2, h-2, border);
        /* subtle focus underline accent */
        gfx_fill_rect(x + r, y + h - 3, w - r*2, 2, T->login_accent);
    }

    char show[64];
    int n = 0;
    if (masked) {
        while (value[n] && n < 40) { show[n] = '*'; n++; }
    } else {
        while (value[n] && n < 40) { show[n] = value[n]; n++; }
    }
    show[n] = 0;
    if (show[0]) {
        gfx_draw_string(show, x + 14, y + (h - 8) / 2, T->login_text);
    } else {
        gfx_draw_string(masked ? "Enter password" : "Enter username",
                        x + 14, y + (h - 8) / 2, login_mix(T->login_text_dim, T->login_input_bg, 1, 4));
    }
    if (active) {
        int cx = x + 14 + gfx_string_width(show, 1);
        gfx_fill_rect(cx, y + 10, 2, h - 20, T->login_text);
    }
}

static void draw_login_background(const Theme *T, int sw, int sh) {
     
    if (T->wall_style == 3) {
        gfx_fill_rect(0, 0, sw, sh, T->login_bg);
        if (T->wall_grid > 0) {
            UINT32 line = login_mix(T->login_bg, T->wall_grid_col ? T->wall_grid_col : T->panel_text, 1, 18);
            for (int x = 0; x < sw; x += T->wall_grid) gfx_fill_rect(x, 0, 1, sh, line);
            for (int y = 0; y < sh; y += T->wall_grid) gfx_fill_rect(0, y, sw, 1, line);
        }
        if (T->wall_crease) {
            int cx = sw / 2;
            UINT32 ink = login_mix(T->login_bg, T->panel_text, 1, 12);
            UINT32 lit = login_mix(T->login_bg, 0xFFFFFF, 1, 10);
            gfx_fill_rect(cx, 0, 1, sh, ink);
            gfx_fill_rect(cx + 1, 0, 1, sh, lit);
        }
         
        gfx_fill_ellipse_blend(sw/2, sh/2, sw/3, sh/3, T->login_accent, 18);
        return;
    }

    /* Smooth vertical gradient */
    for (int y = 0; y < sh; y++) {
        UINT32 c = login_mix(T->login_bg, T->login_bg2, y, sh);
        gfx_fill_rect(0, y, sw, 1, c);
    }
    /* Soft accent blooms */
    int r1 = sh / 3;
    gfx_fill_circle(sw/4, sh/3, r1, login_mix(T->login_bg, T->login_accent, 1, 18));
    gfx_fill_circle(sw/4, sh/3, r1 - 30, login_mix(T->login_bg, T->login_accent, 1, 28));
    gfx_fill_circle((sw*3)/4, (sh*2)/3, r1/2, login_mix(T->login_bg2, T->login_accent, 1, 22));
}

static int desktop_login(void) {
    if (!sysconf_login_required()) return 0;

    const Theme *T = theme_current();
    int sw = gfx_width(), sh = gfx_height();

    char user[64], pass[64];
    user[0] = 0; pass[0] = 0;
    sysconf_get("login_user", user, sizeof(user));
     

    int field = 1;  
    if (user[0] == 0) field = 0;
    int err = 0;

    for (;;) {
        T = theme_current();
        gfx_begin();
        draw_login_background(T, sw, sh);

        int cx = sw / 2;
        int side = (T->login_style == 1);
        int card_w = side ? (sw * 2 / 5) : 460;
        int card_h = side ? sh : 520;
        int card_x = side ? 0 : (cx - card_w / 2);
        int card_y = side ? 0 : (sh / 2 - card_h / 2);
        int card_r = side ? 0 : (T->login_card_radius > 0 ? T->login_card_radius : 22);

        /* Card/panel */
        if (side) {
            gfx_fill_rect(card_x, card_y, card_w, card_h, login_mix(T->login_panel_bg, T->login_bg, 1, 12));
            gfx_fill_rect(card_x + card_w - 1, card_y, 1, card_h, T->login_panel_border);
        } else {
            /* soft shadow */
            gfx_fill_rounded_rect(card_x + 8, card_y + 10, card_w, card_h, card_r, login_mix(T->login_bg2, T->login_bg, 1, 3));
            gfx_fill_rounded_rect(card_x, card_y, card_w, card_h, card_r, T->login_panel_bg);
            gfx_draw_rect(card_x, card_y, card_w, card_h, T->login_panel_border);
        }

        int content_cx = side ? (card_x + card_w / 2) : cx;
        int top = side ? (sh / 2 - 210) : (card_y + 44);

        /* Branding */
        const char *title = T->login_title[0] ? T->login_title : "StrangeOS";
        char title_buf[64];
        int show_ver = sysconf_show_version();
        if (show_ver) {
             
            int i = 0; const char *p = title; while (*p && i < 50) title_buf[i++] = *p++;
            const char *sp = " 0.32"; while (*sp && i < 63) title_buf[i++] = *sp++; title_buf[i]=0;
            title = title_buf;
        }
        const char *subtitle = T->login_subtitle[0] ? T->login_subtitle : "Sign in to continue";
        gfx_draw_string_scaled(title, content_cx - gfx_string_width(title, 2)/2, top, 2, T->login_text);
        gfx_draw_string(subtitle, content_cx - gfx_string_width(subtitle, 1)/2, top + 28, T->login_text_dim);

        /* Avatar + user name */
        int av_y = top + 95;
        draw_login_avatar(content_cx, av_y, 34, T, user);
        const char *uname = user[0] ? user : "User";
        gfx_draw_string(uname, content_cx - gfx_string_width(uname, 1)/2, av_y + 52, T->login_text);

        /* Fields */
        int fw = side ? (card_w - 80) : 340;
        if (fw > 360) fw = 360;
        int fx = content_cx - fw / 2;
        int fy = av_y + 90;
        draw_login_field_modern(fx, fy,      fw, 42, "Username", user, 0, field == 0, T);
        draw_login_field_modern(fx, fy + 76, fw, 42, "Password", pass, 1, field == 1, T);

        /* Sign-in button */
        int bx = fx, by = fy + 150, bw = fw, bh = 44;
        int br = T->login_button_radius > 0 ? T->login_button_radius : 12;
        gfx_fill_rounded_rect(bx, by, bw, bh, br, T->login_accent);
        /* subtle top highlight */
        gfx_fill_rounded_rect(bx+2, by+2, bw-4, bh/2, br > 2 ? br-2 : br, login_mix(T->login_accent, T->login_panel_bg, 1, 10));
        const char *btn = "Sign in";
        UINT32 btn_text = T->login_panel_bg;
         
        {
            int ar=(T->login_accent>>16)&0xFF, ag=(T->login_accent>>8)&0xFF, ab=T->login_accent&0xFF;
            int lum = (ar*30 + ag*59 + ab*11) / 100;
            btn_text = lum > 150 ? T->login_text : T->login_panel_bg;
            if (lum > 150) btn_text = login_mix(T->login_text, 0x000000, 1, 3);
            else btn_text = 0xFFFFFF;
        }
        gfx_draw_string_scaled(btn, content_cx - gfx_string_width(btn, 1)/2, by + (bh-8)/2, 1, btn_text);

        if (err) {
            const char *msg = "Incorrect username or password";
            UINT32 ec = T->danger ? T->danger : 0xD04040;
            gfx_draw_string(msg, content_cx - gfx_string_width(msg, 1)/2, by + 58, ec);
        }

        /* Footer hint */
        const char *hint = "Enter to sign in   Tab to switch";
        gfx_draw_string(hint, content_cx - gfx_string_width(hint, 1)/2,
                        side ? (sh - 40) : (card_y + card_h - 34), T->login_text_dim);

        gfx_present();

        /* Input */
        EFI_INPUT_KEY key;
        while (!kbd_read_key(&key)) {
            for (volatile int d = 0; d < 10000; d++) {}
        }

        char *dst = (field == 0) ? user : pass;
        int max = 40;

        if (key.UnicodeChar == 13) { /* Enter */
            if (sysconf_login_check(user, pass)) {
                fbcon_puts("login: authenticated\n");
                return 1;
            }
            err = 1;
            pass[0] = 0;
            continue;
        } else if (key.UnicodeChar == 9) { /* Tab */
            field = 1 - field;
            continue;
        } else if (key.UnicodeChar == 8) { /* Backspace */
            int len = 0; while (dst[len]) len++;
            if (len > 0) dst[len - 1] = 0;
            err = 0;
            continue;
        } else if (key.UnicodeChar == 27 || (key.UnicodeChar == 0 && key.ScanCode == 0x17)) {
            dst[0] = 0; err = 0;
            continue;
        } else if (key.UnicodeChar >= 32 && key.UnicodeChar < 127) {
            int len = 0; while (dst[len]) len++;
            if (len < max) { dst[len] = (char)key.UnicodeChar; dst[len+1] = 0; }
            err = 0;
            continue;
        }
        if (key.UnicodeChar == 0) {
            if (key.ScanCode == 0x01 || key.ScanCode == 0x02) { field = 1 - field; }
        }
    }
}

static void desktop_blocking_frame_from_state(void){
    if (!g_desktop_ready) return;
    if (!g_have_mouse) { redraw(); return; }

    if (g_mouse.moved) {
        if (wm_handle_move(g_mouse.x, g_mouse.y)) {
            redraw();
        } else if (g_menu_depth) {
            menu_handle_move(g_mouse.x, g_mouse.y);
            redraw();
        } else {
            redraw();
        }
    }

    if (g_mouse.left_pressed) {
        cursor_click(g_mouse.x, g_mouse.y);
        if (menu_handle_click(g_mouse.x, g_mouse.y)) { redraw(); }
        else if (wm_handle_left_press(g_mouse.x, g_mouse.y)) { redraw(); }
        else if (g_start_open && !point_in_rect(g_mouse.x,g_mouse.y,&g_start_panel)) { g_start_open=0; redraw(); }
    }
    if (g_mouse.left_released) {
        if (wm_handle_left_release(g_mouse.x, g_mouse.y)) redraw();
    }
    if (g_mouse.right_pressed) {
        cursor_click(g_mouse.x, g_mouse.y);
        if (!wm_handle_right_press(g_mouse.x, g_mouse.y)) handle_right_press(g_mouse.x, g_mouse.y);
        redraw();
    }
    if (g_mouse.middle_pressed) {
        cursor_click(g_mouse.x, g_mouse.y);
        if (wm_handle_middle_press(g_mouse.x, g_mouse.y)) redraw();
    }
    if (g_mouse.wheel || g_mouse.hwheel) {
        if (wm_handle_wheel(g_mouse.x, g_mouse.y, g_mouse.wheel, g_mouse.hwheel)) redraw();
    }
    {
        const Theme *T = theme_current();
        if ((T && T->cursor_anim != 0) || cursor_active()) redraw();
    }
}

void desktop_pump_blocking(void){
    if (!g_desktop_ready) return;
    if (!g_have_mouse) { redraw(); return; }
    mouse_poll(&g_mouse);
    desktop_blocking_frame_from_state();
}

/* Called by X11 pump when it has already polled mouse and forwarded X11
 * events. Reuses g_mouse state to keep cursor/WM alive without double-poll. */
void desktop_pump_blocking_nopoll(void){
    if (!g_desktop_ready) return;
    desktop_blocking_frame_from_state();
}

MouseState *desktop_mouse_state(void){ return &g_mouse; }
int desktop_has_mouse(void){ return g_have_mouse; }

void desktop_run(void){
    gfx_init();
    strangeshell_set_theme_apply(desktop_apply_theme);
    settings_set_theme_apply(desktop_apply_theme);

     
    int did_login = desktop_login();

    wm_init();
    compute_layout();
    draw_wallpaper();
    gfx_snapshot();
    g_focus=F_TASK_START; g_start_open=0; g_menu_depth=0;

    g_have_mouse=(mouse_init()==0);
    if (g_have_mouse){
        mouse_clamp(gfx_width(),gfx_height());
        mouse_set_pos(gfx_width()/2, gfx_height()/2);
        cursor_init();
        ps2_mouse_enable(1);
    }

    g_desktop_ready = 1;
    redraw();













     
    if (did_login) {
        const Theme *T = theme_current();
        int played = 0;
        if (T && T->super_login_anim) {
             
            gfx_snapshot();
            extern int superanim_play_login(const void *a);
            played = superanim_play_login(T->super_login_anim);
            if (played) {
                 
                redraw();
            }
        }
        if (!played) {
            int sw = gfx_width(), sh = gfx_height();
            for (int step = 0; step <= 12; step++) {
                redraw();
                int cover = sh * (12 - step) / 24;
                if (cover > 0) {
                    gfx_fill_rect(0, 0, sw, cover, T->login_bg);
                    gfx_fill_rect(0, sh - cover, sw, cover, T->login_bg2);
                }
                gfx_present();
                for (volatile int d = 0; d < 1200000; d++) { }
            }
            redraw();
        }
    }

     
    {
         
        extern int installer_gui_armed(void);
        extern void installer_gui_disarm(void);
        if (installer_gui_armed()) installer_gui_disarm();
    }

    for (;;) {
         
        {
            EFI_INPUT_KEY key;
            if (kbd_read_key(&key)) {
                /* Report first-key latency once. */
                {
                    extern UINT64 ps2_kbd_stamp(void);
                    static int reported = 0;
                    if (!reported) {
                        reported = 1;
                        UINT32 lo, hi;
                        __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
                        UINT64 now = ((UINT64)hi << 32) | lo;
                        UINT64 then = ps2_kbd_stamp();
                        UINT64 us = then ? (now - then) / 2500 : 0;
                        char nb[24]; int n = 0; UINT64 v = us;
                        if (!v) nb[n++] = '0';
                        while (v) { nb[n++] = (char)('0' + v % 10); v /= 10; }
                        nb[n] = 0;
                        char out[40]; int k = 0;
                        for (int i = n - 1; i >= 0; i--) out[k++] = nb[i];
                        out[k] = 0;
                        fbcon_dbg("kbd: first key took ");
                        fbcon_dbg(out);
                        fbcon_dbg(" us\n");
                    }
                }

                if (g_menu_depth) {
                    MenuLevel *top = &g_menu[g_menu_depth - 1];
                    if (key.UnicodeChar==0) {
                        switch (key.ScanCode) {
                            case 0x01: if (top->focus > 0) top->focus--; redraw(); break;
                            case 0x02: if (top->focus < top->n_items-1) top->focus++; redraw(); break;
                            case 0x03:
                                if (top->items[top->focus].submenu)
                                    menu_push_submenu(g_menu_depth - 1, top->focus);
                                redraw();
                                break;
                            case 0x04:
                                if (g_menu_depth > 1) g_menu_depth--;
                                redraw();
                                break;
                            case 0x17:
                                if (g_menu_depth > 1) g_menu_depth--;
                                else                  menu_close_all();
                                redraw();
                                break;
                            default: break;
                        }
                    } else if (key.UnicodeChar==13) {
                        const MenuItem *it = &top->items[top->focus];
                        if (it->submenu) {
                            menu_push_submenu(g_menu_depth - 1, top->focus);
                            redraw();
                        } else {
                            int a = it->action;
                            menu_close_all();
                            menu_run_action(a);
                        }
                    }
                    /* handled menu key */
                } else if (g_start_open) {
                    if (key.UnicodeChar==0) {
                        switch (key.ScanCode) {
                            case 0x01: start_focus_move(-1); redraw(); break;
                            case 0x02: start_focus_move(+1); redraw(); break;
                            case 0x03: start_focus_move(+1); redraw(); break;
                            case 0x04: start_focus_move(-1); redraw(); break;
                            case 0x17: g_start_open=0; redraw(); break;
                            default: break;
                        }
                    } else if (key.UnicodeChar==13) {
                        launch_start_tile(); redraw();
                    }
                } else if (wm_handle_key(&key)) {
                    redraw();
                } else if (key.UnicodeChar==0) {
                    switch (key.ScanCode) {
                        case 0x01: focus_move(-1); redraw(); break;
                        case 0x02: focus_move(+1); redraw(); break;
                        case 0x03: focus_move(+1); redraw(); break;
                        case 0x04: focus_move(-1); redraw(); break;
                        case 0x17: return;
                        default: break;
                    }
                } else if (key.UnicodeChar==13) {
                    launch_focused(); redraw();
                }
            }
        }

        if (g_redraw_all){
            g_redraw_all=0;
            compute_layout();
            draw_wallpaper();
            gfx_snapshot();
            redraw();
        }

        if (g_have_mouse) {
            mouse_poll(&g_mouse);

            if (g_mouse.moved) {
                 
                if (wm_handle_move(g_mouse.x, g_mouse.y)) {
                    redraw();
                } else if (g_menu_depth) {
                    menu_handle_move(g_mouse.x, g_mouse.y);
                    redraw();
                } else {
                    redraw();   /* cursor moved */
                }
            }

            if (g_mouse.left_pressed)   { cursor_click(g_mouse.x, g_mouse.y); handle_left_press(g_mouse.x, g_mouse.y); }
            if (g_mouse.left_released)  { if (wm_handle_left_release(g_mouse.x, g_mouse.y)) redraw(); }
            if (g_mouse.right_pressed) {
                cursor_click(g_mouse.x, g_mouse.y);
                if (!wm_handle_right_press(g_mouse.x, g_mouse.y))
                    handle_right_press(g_mouse.x, g_mouse.y);
            }
            if (g_mouse.middle_pressed) { cursor_click(g_mouse.x, g_mouse.y); if (wm_handle_middle_press(g_mouse.x, g_mouse.y)) redraw(); }
            if (g_mouse.wheel || g_mouse.hwheel) {
                if (wm_handle_wheel(g_mouse.x, g_mouse.y,
                                    g_mouse.wheel, g_mouse.hwheel)) redraw();
            }

             
            {
                const Theme *T = theme_current();
                if ((T && T->cursor_anim != 0) || cursor_active()) redraw();
            }
        }
        thread_yield();
    }
}
