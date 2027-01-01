 

#include "files.h"
#include "../../kernel.h"
#include "../../lib/gfx/gfx.h"
#include "../../fs/fat32.h"
#include "../../lib/font/font.h"
#include "../../lib/fsbrowse/fsbrowse.h"
#include "../../mem/heap.h"
#include "../../gui/icons.h"
#include "../../gui/wm.h"
#include "lib/i18n/i18n.h"

extern Fat32 *g_root_fs;

 
#define FILES_MAX_BYTES (192 * 1024)
#define FILES_MAX_ENTS  256

/* The places, in the order Dolphin shows them. One that does not exist on this
 * volume is drawn greyed and refuses to navigate, which is what Dolphin does --
 * more honest than silently omitting a bookmark you may want to create. */
typedef struct { const char *label; const char *path; } Place;
static const Place PLACES[] = {
    { "This PC",     "" },          /* "" is the volume root */
    { "Recycle Bin", "/TRASHBIN" },
    { "Mysti",       "/MYSTI" },
    { "Images",      "/IMG" },
};
#define PLACES_N ((int)(sizeof(PLACES) / sizeof(PLACES[0])))

typedef struct {
    UINT32       dir;                 /* directory being listed */
    char         path[FSB_PATH_MAX];   
    Fat32Entry  *ents;
    int          n, sel, top;
    int          view_rows;             

    int          mode;                /* 0 = list, 1 = name prompt */
    char         prompt[64];
    char         entry[FSB_PATH_MAX];
    int          entry_len;

    char         status[96];

     
     
    int          menu;              
    int          menu_n;
    int          menu_sel;
    int          menu_x, menu_y;
    int          menu_anchor;       

    int          focus;            /* 0 = places, 1 = list  */
    int          place;            /* selected place          */
    int          place_ok[PLACES_N];
} FilesState;

 

static void f_open_path(FilesState *st, const char *path);
static const char *f_ext(const char *name);
static void f_reload(FilesState *st);

static void f_set(FilesState *st, const char *s) {
    int i = 0;
    for (; s[i] && i < 95; i++) st->status[i] = s[i];
    st->status[i] = 0;
}

static void f_reload(FilesState *st) {
    if (!g_root_fs) { st->n = 0; return; }
    st->n = fsb_list(g_root_fs, st->dir, st->ents, FILES_MAX_ENTS);
    if (st->n < 0) st->n = 0;
    if (st->sel >= st->n) st->sel = st->n - 1;
    if (st->sel < 0) st->sel = 0;
    if (st->top > st->n) st->top = st->n;
}

static void f_select_name(FilesState *st, const char *name) {
     
    for (int i = 0; i < st->n; i++)
        if (fsb_ieq(st->ents[i].name, name)) { st->sel = i; st->top = 0; return; }
}

 
static void f_sel_path(FilesState *st, char *dst, int max) {
    if (st->n <= 0 || st->sel < 0 || st->sel >= st->n) { dst[0] = 0; return; }
    fsb_join(dst, max, st->path, st->ents[st->sel].name);
}

 
 
static void f_places_resolve(FilesState *st) {
    for (int i = 0; i < PLACES_N; i++) {
        if (!PLACES[i].path[0]) { st->place_ok[i] = 1; continue; }
        UINT32 d = FSB_ROOT;
        char leaf[FAT32_NAME_MAX], dc[FSB_PATH_MAX];
        st->place_ok[i] = (fsb_resolve(g_root_fs, PLACES[i].path, &d, leaf,
                                       sizeof(leaf), dc, sizeof(dc)) == 0);
    }
}

 
static int f_go_place(FilesState *st, int i) {
    if (i < 0 || i >= PLACES_N || !st->place_ok[i]) {
        f_set(st, "no such place");
        return -1;
    }
    st->dir = FSB_ROOT;
    st->path[0] = 0;
    if (PLACES[i].path[0]) {
        char leaf[FAT32_NAME_MAX];
        if (fsb_resolve(g_root_fs, PLACES[i].path, &st->dir, leaf, sizeof(leaf),
                        st->path, FSB_PATH_MAX) != 0) {
            f_set(st, "cannot open place");
            return -1;
        }
    }
    st->place = i;
    f_reload(st);
    return 0;
}

static void f_enter_dir(FilesState *st, const Fat32Entry *e, const char *from) {
    st->dir = e->first_cluster;
    fsb_join(st->path, FSB_PATH_MAX, st->path, e->name);
    st->sel = 0;
    st->top = 0;
    f_reload(st);
    if (from && from[0]) f_select_name(st, from);
}

 
static void f_up(FilesState *st) {
    if (!st->path[0]) { f_set(st, "already at the root"); return; }

    char leaf[FAT32_NAME_MAX], dircase[FSB_PATH_MAX];
    UINT32 dir = FSB_ROOT;
    if (fsb_resolve(g_root_fs, st->path, &dir, leaf, sizeof(leaf),
                    dircase, sizeof(dircase)) != 0) {
        f_set(st, "cannot go up from here");
        return;
    }
    char parent[FSB_PATH_MAX];
    fsb_parent(st->path, parent, sizeof(parent));

    UINT32 pdir = FSB_ROOT;
    char pleaf[FAT32_NAME_MAX], pdc[FSB_PATH_MAX];
    fsb_resolve(g_root_fs, parent, &pdir, pleaf, sizeof(pleaf), pdc, sizeof(pdc));

    st->dir = pdir;
    int i = 0;
    for (; pdc[i] && i < FSB_PATH_MAX - 1; i++) st->path[i] = pdc[i];
    st->path[i] = 0;
    st->sel = 0;
    st->top = 0;
    f_reload(st);
    if (leaf[0]) f_select_name(st, leaf);   /* highlight the dir we left */
}

 

static void f_open_selected(FilesState *st) {
    if (st->n <= 0 || st->sel < 0 || st->sel >= st->n) return;
    Fat32Entry *e = &st->ents[st->sel];

    if (fsb_is_dir(e)) { f_enter_dir(st, e, 0); f_set(st, ""); return; }

    char path[FSB_PATH_MAX];
    f_sel_path(st, path, sizeof(path));
    if (!path[0]) return;
    f_open_path(st, path);
}

 
static const char *f_ext(const char *name) {
    int n = 0;
    while (name[n] && name[n] != '.') n++;
    return name[n] ? name + n + 1 : "";
}

static int ext_is(const char *e, const char *want) {
    int i = 0;
    while (e[i] && want[i]) {
        char a = e[i], b = want[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
        if (a != b) return 0;
        i++;
    }
    return e[i] == 0 && want[i] == 0;
}

static void f_open_editor(FilesState *st, const char *path) {
    if (!path || !path[0]) { f_set(st, "nothing selected"); return; }
    const App *ed = app_find("Editor");
    if (!ed) { f_set(st, "the Editor app is not registered"); return; }
    app_handoff_set(path);
    wm_create(ed);
}

 
static void f_run_self(FilesState *st, const char *path) {
    /* Open .SELF inside a window (StrangeELF). Safe, non-blocking host. */
    const App *sw = app_find("StrangeELF");
    if (!sw) { f_set(st, "StrangeELF host is not registered"); return; }
    app_handoff_set(path);
    wm_create(sw);
    f_set(st, "opened in StrangeELF window");
}

static void f_run_elf(FilesState *st, const char *path) {
    extern int lemu_run(const char *path);
    int rc = lemu_run(path);
    if (rc != 0) { f_set(st, "LEmu could not run this ELF"); return; }
    f_set(st, "ran in LEmu");
}

static void f_open_path(FilesState *st, const char *path) {
    const char *e = f_ext(path);

    if (ext_is(e, "self"))  { f_run_self(st, path);  return; }
    if (ext_is(e, "elf"))   { f_run_elf(st, path);   return; }
    if (ext_is(e, "html"))  {
        const App *a = app_find("Mysti");
        if (!a) { f_set(st, "Mysti is not registered"); return; }
        extern void mysti_load_path(const char *p);
        mysti_load_path(path);
        wm_create(a);
        return;
    }
    if (ext_is(e, "bmp") || ext_is(e, "raw")) {
         
        if (ext_is(e, "bmp")) { f_run_self(st, path); return; }
        f_set(st, "a raw image needs its width and height -- use the shell");
        f_open_editor(st, path);
        return;
    }
    if (ext_is(e, "c") || ext_is(e, "h") || ext_is(e, "asm") ||
        ext_is(e, "txt") || ext_is(e, "md")) { f_open_editor(st, path); return; }

     
    f_open_editor(st, path);
    f_set(st, "no app for this type - opened as text");
}

static void f_prompt(FilesState *st, const char *what, const char *seed) {
    st->mode = 1;
    int i = 0;
    for (; what[i] && i < 63; i++) st->prompt[i] = what[i];
    st->prompt[i] = 0;

     
    st->entry_len = 0;
    st->entry[0] = 0;
    if (seed) {
        for (; seed[st->entry_len] && st->entry_len < FSB_PATH_MAX - 1; st->entry_len++)
            st->entry[st->entry_len] = seed[st->entry_len];
        st->entry[st->entry_len] = 0;
    }
}

static void f_new_file(FilesState *st) {
    f_prompt(st, "new file name:", 0);
}

static void f_rename(FilesState *st) {
    if (st->n <= 0 || st->sel < 0 || st->sel >= st->n) return;
    if (fsb_is_dir(&st->ents[st->sel])) { f_set(st, "cannot rename a directory yet"); return; }
    f_prompt(st, "rename to:", st->ents[st->sel].name);
}

/* Commit the name prompt. Renaming is copy-then-delete: FAT32 has no rename
 * primitive in this driver, and the bytes are copied before the source is
 * removed so a failure cannot lose the file. */
static void f_commit_prompt(FilesState *st) {
    if (st->entry_len == 0) { st->mode = 0; return; }
    st->entry[st->entry_len] = 0;

    int renaming = st->prompt[0] == 'r';
    if (!renaming) {
         
        Fat32Entry probe;
        if (fsb_find(g_root_fs, st->dir, st->entry, &probe) == 0) {
            f_set(st, "something with that name already exists");
            return;
        }
        if (fat32_write_file(g_root_fs, st->dir, st->entry, "", 0) != 0) {
            f_set(st, "could not create the file");
            return;
        }
        f_reload(st);
        f_select_name(st, st->entry);
        f_set(st, "created");
        st->mode = 0;
        return;
    }

    if (st->n <= 0 || st->sel < 0 || st->sel >= st->n) { st->mode = 0; return; }
    Fat32Entry *e = &st->ents[st->sel];
    if (e->size > (UINT32)FILES_MAX_BYTES) {
        f_set(st, "too large to rename here");
        return;
    }
    static UINT8 buf[FILES_MAX_BYTES];
    UINTN got = 0;
    if (fat32_read_file(g_root_fs, e->first_cluster, e->size, buf,
                        sizeof(buf), &got) != 0 || got != e->size) {
        f_set(st, "read failed; not renaming");
        return;
    }
    char oldname[FAT32_NAME_MAX];
    int i = 0;
    for (; e->name[i] && i < FAT32_NAME_MAX - 1; i++) oldname[i] = e->name[i];
    oldname[i] = 0;

    if (fat32_write_file(g_root_fs, st->dir, st->entry, buf, (UINT32)got) != 0) {
        f_set(st, "write failed; not renaming");
        return;
    }
    if (fat32_delete(g_root_fs, st->dir, oldname) != 0) {
        f_set(st, "copied, but the old name could not be removed");
        return;
    }
    st->mode = 0;
    f_reload(st);
    f_select_name(st, st->entry);
    f_set(st, "renamed");
}

static void f_delete_selected(FilesState *st) {
    if (st->n <= 0 || st->sel < 0 || st->sel >= st->n) return;
    if (fsb_is_dir(&st->ents[st->sel])) { f_set(st, "cannot delete a directory yet"); return; }

    char path[FSB_PATH_MAX], tname[FAT32_NAME_MAX];
    f_sel_path(st, path, sizeof(path));
    if (!path[0]) return;

    if (fsb_trash(g_root_fs, path, tname, sizeof(tname)) != 0) {
        f_set(st, "delete failed");
        return;
    }
    f_reload(st);
    f_set(st, "moved to .TRASH");
}

 

static void files_open(Window *w) {
    FilesState *st = (FilesState *)w->state;
    if (!st) return;

    st->ents = kzalloc((UINTN)FILES_MAX_ENTS * sizeof(Fat32Entry));
    if (!st->ents) { f_set(st, "out of memory"); return; }

    st->dir = FSB_ROOT;
    st->path[0] = 0;
    st->sel = st->top = 0;
     
    st->focus = 1;
    st->place = 0;
    f_places_resolve(st);
    st->mode = 0;
    st->entry_len = 0;
    st->entry[0] = 0;
    st->prompt[0] = 0;
    /* handoff: open a specific folder path */
    {
        char want[APP_HANDOFF_MAX];
        if(app_handoff_take(want, sizeof(want)) && want[0]){
            UINT32 dir=FSB_ROOT; char leaf[FAT32_NAME_MAX], dircase[256];
            /* try as directory */
            if(fsb_resolve(g_root_fs, want, &dir, leaf, sizeof(leaf), dircase, sizeof(dircase))==0){
                if(leaf[0]==0){
                    /* root */
                    st->dir = FSB_ROOT; st->path[0]=0;
                } else {
                    /* resolve full path as dir */
                    Fat32Entry e;
                    if(fsb_find(g_root_fs, dir, leaf, &e)==0 && fsb_is_dir(&e)){
                        st->dir = e.first_cluster;
                        /* build path */
                        int n=0; for(int i=0; want[i] && n<255; i++) st->path[n++]=want[i];
                        st->path[n]=0;
                    } else {
                        /* maybe it's a file - open parent */
                        st->dir = dir;
                        int n=0; /* copy dircase */
                        /* best effort: use want */
                        const char *p=want; int last=-1; for(int i=0;p[i];i++) if(p[i]=='/') last=i;
                        if(last>0){ for(int i=0;i<last && n<255;i++) st->path[n++]=p[i]; st->path[n]=0; }
                        else { st->path[0]=0; }
                    }
                }
            }
        }
    }
    f_reload(st);
    f_set(st, g_root_fs ? "" : "no filesystem");
}

static void files_close(Window *w) {
    FilesState *st = (FilesState *)w->state;
    if (!st) return;
    if (st->ents) kfree(st->ents);
    st->ents = 0;
    st->n = 0;
}

static void files_tick(Window *w) { (void)w; }

 
#define FL_TOOLBAR   26      /* path bar                              */
#define FL_HEAD      18      /* column headings                      */
#define FL_STATUS    18      /* "12 items, 3 folders" strip          */
#define FL_LH        11       
#define FL_SIDE      132     /* places panel width                   */

static int files_rows(int ch) {
    int r = (ch - FL_TOOLBAR - FL_HEAD - FL_STATUS) / FL_LH;
    return r < 1 ? 1 : r;
}

 
static void f_bytes(UINT32 b, char *out, int max) {
    const char *u = "B";
    UINT32 d = b;
    if (b >= 1024u * 1024u) { d = b / (1024u * 1024u); u = "MB"; }
    else if (b >= 1024u)     { d = b / 1024u;           u = "KB"; }
    int n = 0;
    char t[12];
    if (!d) t[n++] = '0';
    while (d && n < 11) { t[n++] = (char)('0' + d % 10); d /= 10; }
    int i = 0;
    while (n > 0 && i < max - 3) out[i++] = t[--n];
    out[i++] = ' '; out[i++] = u[0]; out[i++] = u[1];
    out[i] = 0;
}

 
static const char *f_kind(const Fat32Entry *e) {
    if (fsb_is_dir(e)) return "Folder";
    const char *x = f_ext(e->name);
    if (x[0]=='s'&&x[1]=='e'&&x[2]=='l'&&x[3]=='f'&&!x[4]) return "StrangeOS program";
    if (x[0]=='h'&&x[1]=='t'&&x[2]=='m'&&x[3]=='l'&&!x[4]) return "HTML page";
    if (x[0]=='b'&&x[1]=='m'&&x[2]=='p'&&!x[3])            return "Bitmap image";
    if (x[0]=='r'&&x[1]=='a'&&x[2]=='w'&&!x[3])            return "Raw image";
    if ((x[0]=='c'||x[0]=='h')&&x[1]=='.')                return "C source";
    if (x[0]=='a'&&x[1]=='s'&&x[2]=='m'&&!x[3])           return "Assembly";
    if (x[0]=='t'&&x[1]=='x'&&x[2]=='t'&&!x[3])           return "Text";
    if (x[0]=='c'&&x[1]=='f'&&x[2]=='g'&&!x[3])           return "Config";
    return "File";
}

/* ---- the right-click menu ---- */

#define FM_OPEN    0
#define FM_EDIT    1
#define FM_NEW     2
#define FM_RENAME  3
#define FM_TRASH   4
#define FM_REFRESH 5
#define FM_UP      6
#define FM_N       7

static void f_menu_open(FilesState *st, int mx, int my, int anchor) {
    st->menu = 1;
    st->menu_anchor = anchor;
    st->menu_sel = 0;
    st->menu_n = FM_N;
    st->menu_x = mx;
    st->menu_y = my;
}

 
static void f_menu_draw(FilesState *st, int cx, int cy, int cw, int ch) {
    static const char *L[FM_N] = {
        "Open", "Open in the Editor", "New file",
        "Rename", "Move to Trash", "Refresh", "Up one folder"
    };
    int w = 0;
    for (int i = 0; i < FM_N; i++) {
        int x = gfx_string_width(L[i], 1);
        if (x > w) w = x;
    }
    w += 26;
    int h = FM_N * (FL_LH + 3) + 8;
    int x = st->menu_x, y = st->menu_y;
    if (x + w > cw) x = cw - w;
    if (y + h > ch) y = ch - h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    st->menu_x = x; st->menu_y = y;

    gfx_fill_rect(x + 3, y + 3, w, h, RGB(0,0,0));        /* the drop shadow */
    gfx_fill_rect(x, y, w, h, RGB(46, 50, 60));
    gfx_fill_rect(x, y, w, 1, RGB(80, 86, 100));
    for (int i = 0; i < FM_N; i++) {
        int ry = y + 4 + i * (FL_LH + 3);
        if (i == st->menu_sel)
            gfx_fill_rect(x + 2, ry - 1, w - 4, FL_LH + 2, RGB(58, 96, 158));
        gfx_draw_string(L[i], x + 12, ry, RGB(226, 230, 238));
    }
}

static int f_menu_at(FilesState *st, int mx, int my) {
    int i = (my - st->menu_y - 4) / (FL_LH + 3);
    if (my < st->menu_y || my > st->menu_y + FM_N * (FL_LH + 3) + 4) return -1;
    if (mx < st->menu_x || mx > st->menu_x + 200) return -1;
    return (i >= 0 && i < FM_N) ? i : -1;
}

static void files_draw(Window *w, int cx, int cy, int cw, int ch) {
    FilesState *st = (FilesState *)w->state;
    if (!st || !st->ents) return;

     
    const UINT32 BG      = RGB(31, 34, 42);
    const UINT32 PANEL   = RGB(41, 45, 55);   /* places panel   */
    const UINT32 TOOL    = RGB(45, 49, 60);   /* toolbar        */
    const UINT32 HEAD_BG = RGB(37, 40, 49);   /* column heads   */
    const UINT32 LINE    = RGB(52, 57, 69);   /* hairlines      */
    const UINT32 FG      = RGB(222, 226, 234);
    const UINT32 MUTED   = RGB(140, 148, 164);
    const UINT32 DIM     = RGB(96, 102, 116);
    const UINT32 SEL     = RGB(58, 96, 158);  /* Dolphin blue   */
    const UINT32 DIR_C   = RGB(126, 178, 255);
    const UINT32 OK_C    = RGB(126, 200, 130);
    const UINT32 WARN    = RGB(226, 160, 96);

    gfx_fill_rect(cx, cy, cw, ch, BG);

     
    gfx_fill_rect(cx, cy, cw, FL_TOOLBAR, TOOL);
    gfx_fill_rect(cx, cy + FL_TOOLBAR - 1, cw, 1, LINE);

     
    {
        int tx = cx + 10;
        const char *seg = "";
        int first = 1;
        char crumb[FSB_PATH_MAX];
        int ci = 0;
        crumb[0] = 0;
        int sy = cy + (FL_TOOLBAR - 8) / 2;
        /* root */
        UINT32 rootc = st->path[0] ? MUTED : FG;
        gfx_draw_string("/", tx, sy, rootc);
        tx += gfx_string_width("/", 1) + 2;
         
        int last = 1;
        for (int pass = 0; pass < 2; pass++) {
            (void)pass; (void)seg; (void)first; (void)ci; (void)crumb; (void)last;
            break;
        }
         
        const char *p = st->path[0] ? st->path : "";
        int comp = 0;
        while (*p) {
            while (*p == '/') p++;
            if (!*p) break;
            const char *e2 = p;
            while (*e2 && *e2 != '/') e2++;
            int cl = (int)(e2 - p);
            int is_last = (e2[0] == 0);
            UINT32 c2 = is_last ? FG : MUTED;
            int lim = cl;
             
            if (tx + lim * (FONT_ADV) > cx + cw - 150) { lim = 0; }
            for (int i = 0; i < lim; i++)
                gfx_draw_char(p[i], tx + i * FONT_ADV, sy, c2);
            tx += lim * FONT_ADV;
            p = e2;
            if (*p == '/' && tx + FONT_ADV < cx + cw - 150) {
                gfx_draw_char('/', tx, sy, DIM);
                tx += FONT_ADV;
            }
            comp++;
        }
    }

    if (st->status[0]) {
        int sw = gfx_string_width(st->status, 1);
        UINT32 col = (st->status[0]=='m'||st->status[0]=='c') ? OK_C : WARN;
        gfx_draw_string(st->status, cx + cw - sw - 10, cy + (FL_TOOLBAR-8)/2, col);
    }

     
    if (st->mode == 1) {
        int py = cy + FL_TOOLBAR;
        gfx_fill_rect(cx, py, cw, ch - FL_TOOLBAR, BG);
        gfx_draw_string(st->prompt, cx + 14, py + 14, FG);
        gfx_draw_string(st->entry, cx + 14, py + 34, OK_C);
        gfx_fill_rect(cx + 14 + gfx_string_width(st->entry, 1), py + 34, 8, 8, FG);
        gfx_draw_string(i18n_t("Enter confirm    Esc cancel","Enter подтвердить    Esc отмена"), cx + 14, py + 58, MUTED);
        return;
    }

     
    gfx_fill_rect(cx, cy + FL_TOOLBAR, FL_SIDE, ch - FL_TOOLBAR, PANEL);
    gfx_fill_rect(cx + FL_SIDE, cy + FL_TOOLBAR, 1, ch - FL_TOOLBAR, LINE);
    {
        int sy = cy + FL_TOOLBAR + 10;
        for (int i = 0; i < PLACES_N; i++) {
            int on = (i == st->place);
            int keyed = (st->focus == 0 && on);
            int dead = !st->place_ok[i];
            if (on) gfx_fill_rect(cx + 3, sy - 2, FL_SIDE - 6, FL_LH + 2,
                                  keyed ? SEL : RGB(54, 60, 73));
            if (keyed) gfx_fill_rect(cx + 3, sy - 2, 2, FL_LH + 2, DIR_C);
            gfx_fill_rect(cx + 11, sy + 1, 6, 6, dead ? DIM : (on ? DIR_C : MUTED));
            gfx_draw_string(PLACES[i].label, cx + 24, sy,
                            dead ? DIM : (on ? FG : MUTED));
            sy += FL_LH + 2;
        }
    }

     
    int lx = cx + FL_SIDE + 1;
    int lw = cw - FL_SIDE - 1;
    int hy = cy + FL_TOOLBAR;
    gfx_fill_rect(lx, hy, lw, FL_HEAD, HEAD_BG);
    gfx_fill_rect(lx, hy + FL_HEAD - 1, lw, 1, LINE);

     
    int col_size = lx + lw - 78;
    int col_type = lx + lw - 8;

    gfx_draw_string(i18n_t("Name","Имя"), lx + 10, hy + 5, MUTED);
    const char *hsize = "Size", *htype = "Type";
    gfx_draw_string(hsize, col_size - gfx_string_width(hsize, 1), hy + 5, MUTED);
    gfx_draw_string(htype, col_type - gfx_string_width(htype, 1), hy + 5, MUTED);
     
    gfx_fill_rect(col_size - 12, hy + 4, 1, FL_HEAD - 8, LINE);
    gfx_fill_rect(col_type - 48, hy + 4, 1, FL_HEAD - 8, LINE);

     
    int ly = hy + FL_HEAD + 2;
    int rows = (cy + ch - FL_STATUS - ly) / FL_LH;
    if (rows < 1) rows = 1;
     
    st->view_rows = rows;

    if (st->focus == 1) {
        if (st->sel < st->top) st->top = st->sel;
        if (st->sel >= st->top + rows) st->top = st->sel - rows + 1;
    }
    if (st->top < 0) st->top = 0;

     
    int ndir = 0, nfile = 0;
    for (int i = 0; i < st->n; i++) { if (fsb_is_dir(&st->ents[i])) ndir++; else nfile++; }

    if (st->n == 0) {
        gfx_draw_string("(empty)", lx + 14, ly + 2, DIM);
    }

    for (int r = 0; r < rows; r++) {
        int i = st->top + r;
        if (i >= st->n) break;
        int ry = ly + r * FL_LH;
        Fat32Entry *e = &st->ents[i];
        int isdir = fsb_is_dir(e);
        int on = (i == st->sel && st->focus == 1);

        if (on) gfx_fill_rect(lx, ry - 1, lw, FL_LH, SEL);

         
        else if ((i & 1) && st->focus == 1) gfx_fill_rect(lx, ry - 1, lw, FL_LH, RGB(34, 37, 46));

        int tx = lx + 10;
        if (isdir) {
             
            gfx_fill_rect(tx, ry + 2, 7, 6, DIR_C);
            gfx_fill_rect(tx, ry + 1, 3, 2, DIR_C);
            tx += 14;
        }
         
        UINT32 nc = isdir ? DIR_C : FG;
        int maxch = (col_size - 16 - tx) / FONT_ADV;
        if (maxch < 1) maxch = 1;
        int nlen = 0;
        while (e->name[nlen] && nlen < maxch) nlen++;
        for (int i2 = 0; i2 < nlen; i2++)
            gfx_draw_char(e->name[i2], tx + i2 * FONT_ADV, ry, nc);
        if (e->name[nlen]) gfx_draw_char('>', tx + nlen * FONT_ADV, ry, DIM);

        if (!isdir) {
            char sz[24];
            f_bytes(e->size, sz, (int)sizeof(sz));
            gfx_draw_string(sz, col_size - gfx_string_width(sz, 1), ry, MUTED);
        }
        const char *kd = f_kind(e);
        int kw = (col_type - 6 - (col_size + 10)) / FONT_ADV;
        if (kw < 1) kw = 1;
        int klen = 0;
        while (kd[klen] && klen < kw) klen++;
        for (int i2 = 0; i2 < klen; i2++)
            gfx_draw_char(kd[i2], col_type - klen * FONT_ADV + i2 * FONT_ADV, ry,
                          on ? FG : DIM);
    }

     
    int fy = cy + ch - FL_STATUS;
    gfx_fill_rect(cx, fy, cw, FL_STATUS, TOOL);
    gfx_fill_rect(cx, fy, cw, 1, LINE);
    {
        char cnt[64];
        int k = 0;
         
        const char *w1 = "items, ";
        const char *w2 = " folders, ";
        const char *w3 = " files";
        int vals[3] = { st->n, ndir, nfile };
        for (int i = 0; i < 3; i++) {
            char t[12];
            int n = 0;
            int v = vals[i];
            if (!v) t[n++] = '0';
            while (v && n < 11) { t[n++] = (char)('0' + v % 10); v /= 10; }
            while (n > 0) cnt[k++] = t[--n];
            const char *w = (i == 0) ? w1 : (i == 1) ? w2 : w3;
            while (*w) cnt[k++] = *w++;
        }
        cnt[k] = 0;
        gfx_draw_string(cnt, cx + 10, fy + 5, MUTED);
        const char *hint = "Enter open  Bksp up  n new  r rename  Del trash";
        gfx_draw_string(hint, cx + cw - gfx_string_width(hint, 1) - 10, fy + 5, DIM);
    }

     
    if (st->menu) f_menu_draw(st, cx, cy, cw, ch);
}

static int files_key(Window *w, EFI_INPUT_KEY *key) {
    FilesState *st = (FilesState *)w->state;
    if (!st || !st->ents) return 1;

     
    if (st->mode == 1) {
        if (KEY_IS_ESC(key)) { st->mode = 0; f_set(st, "cancelled"); return 1; }
        if (key->UnicodeChar == 13) { f_commit_prompt(st); return 1; }
        if (key->UnicodeChar == 8) {
            if (st->entry_len > 0) st->entry[--st->entry_len] = 0;
            return 1;
        }
        if (key->UnicodeChar >= 32 && key->UnicodeChar < 127 &&
            st->entry_len < FSB_PATH_MAX - 1) {
            st->entry[st->entry_len++] = (char)key->UnicodeChar;
            st->entry[st->entry_len] = 0;
        }
        return 1;
    }

     
    if (st->menu) {
        if (key->UnicodeChar == 27) { st->menu = 0; return 1; }
        if (key->UnicodeChar == 0) {
            switch (key->ScanCode) {
                case 0x01: if (st->menu_sel > 0) st->menu_sel--; return 1;
                case 0x02: if (st->menu_sel < FM_N - 1) st->menu_sel++; return 1;
                case 0x05: st->menu_sel = 0; return 1;
                case 0x06: st->menu_sel = FM_N - 1; return 1;
            }
            return 1;
        }
        if (key->UnicodeChar == 13) {
            int hit = st->menu_sel;
            st->menu = 0;
            if (st->menu_anchor >= 0 && st->menu_anchor < st->n)
                st->sel = st->menu_anchor;
            switch (hit) {
                case FM_OPEN:   f_open_selected(st); break;
                case FM_NEW:    f_new_file(st); break;
                case FM_RENAME: f_rename(st); break;
                case FM_TRASH:  f_delete_selected(st); break;
                case FM_REFRESH:f_reload(st); f_set(st, "refreshed"); break;
                case FM_UP:     f_up(st); break;
            }
            return 1;
        }
        return 1;
    }

     
    if (key->UnicodeChar == 9) { st->focus = st->focus ? 0 : 1; return 1; }

    if (st->focus == 0) {
        if (key->UnicodeChar == 13) { f_go_place(st, st->place); return 1; }
        if (key->UnicodeChar == 0) {
            switch (key->ScanCode) {
                case 0x01: if (st->place > 0) st->place--; return 1;
                case 0x02: if (st->place < PLACES_N - 1) st->place++; return 1;
                case 0x05: st->place = 0; return 1;
                case 0x06: st->place = PLACES_N - 1; return 1;
                default: return 1;
            }
        }
        return 1;
    }

    if (key->UnicodeChar == 0) {
        switch (key->ScanCode) {
            case 0x01: if (st->sel > 0) { st->sel--; } return 1;                 /* Up */
            case 0x02: if (st->sel < st->n - 1) { st->sel++; } return 1;         /* Down */
            case 0x05: st->sel = 0; return 1;                                    /* Home */
            case 0x06: st->sel = st->n - 1; return 1;                            /* End */
            case 0x07: st->sel -= 8; if (st->sel < 0) st->sel = 0; return 1;    /* PgUp */
            case 0x08: st->sel += 8; if (st->sel > st->n - 1) st->sel = st->n - 1; return 1;
            case 0x0A: f_delete_selected(st); return 1;                          /* Delete */
            default: return 1;
        }
    }

    switch (key->UnicodeChar) {
        case 13: f_open_selected(st);   return 1;   /* Enter */
        case 8:  f_up(st);               return 1;   /* Backspace */
        case 'n': case 'N': f_new_file(st);  return 1;
        case 'r': case 'R': f_rename(st);    return 1;
        case 'd': case 'D': f_delete_selected(st); return 1;
        default: return 1;
    }
}

 

static UINT64 files_now(void) {
    UINT32 lo = 0, hi = 0;
    __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
    return ((UINT64)hi << 32) | lo;
}

static UINT64 g_files_last_click = 0;

 
#define DBL_TICKS 1350000000ULL

 
#define FL_WHEEL_ROWS 3
static void files_wheel(Window *w, int dy, int dx) {
    FilesState *st = w->state;
    if (dx) return;
    if (st->mode) return;                  

    int rows = st->view_rows > 0 ? st->view_rows : 1;
    int max  = st->n - rows;
    if (max < 0) max = 0;
    st->top += dy * FL_WHEEL_ROWS;
    if (st->top < 0)   st->top = 0;
    if (st->top > max) st->top = max;
}

static void files_mouse(Window *w, int mx, int my, int kind) {
    FilesState *st = (FilesState *)w->state;
    if (!st || !st->ents) return;
    if (st->mode == 1) return;                  /* the name prompt owns input */
    if (kind == WM_MOUSE_LEAVE) return;

     
    if (st->menu) {
        if (kind == WM_MOUSE_PRESS) {
            int hit = f_menu_at(st, mx, my);
            st->menu = 0;
            if (hit >= 0) {
                st->focus = 1;
                if (st->menu_anchor >= 0 && st->menu_anchor < st->n)
                    st->sel = st->menu_anchor;
                switch (hit) {
                    case FM_OPEN:   f_open_selected(st); break;
                    case FM_EDIT:   if (st->path[0]) f_open_editor(st, st->path); break;
                    case FM_NEW:    f_new_file(st); break;
                    case FM_RENAME: f_rename(st); break;
                    case FM_TRASH:  f_delete_selected(st); break;
                    case FM_REFRESH:f_reload(st); f_set(st, "refreshed"); break;
                    case FM_UP:     f_up(st); break;
                }
            }
        } else if (kind == WM_MOUSE_HOVER) {
            int hit = f_menu_at(st, mx, my);
            if (hit >= 0) st->menu_sel = hit;
        }
        return;
    }

     
    if (kind == WM_MOUSE_RIGHT) {
        int anchor = -1;
        if (mx > FL_SIDE) {
            int ly = FL_TOOLBAR + FL_HEAD + 2;
            int rows = files_rows(w->h);
            if (my >= ly && my < ly + rows * FL_LH) {
                int i = st->top + (my - ly) / FL_LH;
                if (i >= 0 && i < st->n) { st->sel = i; anchor = i; }
            }
        }
        f_menu_open(st, mx, my, anchor);
        return;
    }

     
    if (mx < FL_SIDE && my >= FL_TOOLBAR && my < FL_TOOLBAR + 10 + PLACES_N * (FL_LH + 2)) {
        if (kind != WM_MOUSE_PRESS) return;
        int i = (my - (FL_TOOLBAR + 10)) / (FL_LH + 2);
        if (i < 0 || i >= PLACES_N) return;
        st->place = i;
        st->focus = 1;                  
        f_go_place(st, i);
        return;
    }

    int rows = files_rows(w->h);
    int ly = FL_TOOLBAR + FL_HEAD + 2;   /* toolbar + column headings */

    /* clicking a row */
    if (mx > FL_SIDE && my >= ly && my < ly + rows * FL_LH) {
        st->focus = 1;                   
        int i = st->top + (my - ly) / FL_LH;
        if (i >= 0 && i < st->n) {
            if (kind == WM_MOUSE_PRESS) {
                UINT64 now = files_now();
                int dbl = (i == st->sel) && (now - g_files_last_click) < DBL_TICKS;
                g_files_last_click = now;
                st->sel = i;
                if (dbl) f_open_selected(st);   /* second click opens */
            }
        }
        return;
    }

     
    if (my >= w->h - FL_STATUS && my < w->h) {
        if (kind != WM_MOUSE_PRESS) return;
        int cell = (mx - 10) / 96;
        switch (cell) {
            case 0: f_open_selected(st);  break;   /* Enter open   */
            case 1: f_up(st);              break;   /* Bksp up      */
            case 2: f_new_file(st);        break;   /* n new        */
            case 3: f_rename(st);          break;   /* r rename     */
            case 4: f_delete_selected(st); break;   /* Del trash    */
            default: break;
        }
        return;
    }
}

const App app_files = {
    .name = "Files",
    .icon_kind = ICON_FOLDER,
    .accent_kind = 0,
    .open = files_open,
    .draw = files_draw,
    .key = files_key,
    .tick = files_tick,
    .close = files_close,
    .mouse = files_mouse,
    .wheel = files_wheel,
};