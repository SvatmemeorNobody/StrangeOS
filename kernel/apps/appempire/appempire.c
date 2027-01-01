#include "appempire.h"
#include "lib/i18n/i18n.h"
#include "../../lib/gfx/gfx.h"
#include "../../lib/theme/theme.h"
#include "../../gui/icons.h"
#include "../../net/net.h"
#include "../../fs/fat32.h"
#include "../../lib/fsbrowse/fsbrowse.h"
#include "../../gui/wm.h"
extern Fat32 *g_root_fs;
extern void *kmalloc(UINTN size);
extern void kfree(void *p);

typedef enum { KIND_STELF=0, KIND_THEME=1, KIND_UTILITY=2 } ItemKind;
typedef enum { TYPE_GRAPHICAL=0, TYPE_TOOL=1, TYPE_TERMINAL=2, TYPE_THEMEANIM=3 } ItemType;
typedef enum { AGE_3=0, AGE_7=1, AGE_12=2, AGE_16=3 } AgeRating;

typedef struct {
    const char *name;
    const char *desc;
    const char *size;
    ItemKind kind;
    ItemType type;
    AgeRating age;
    int superanim; /* 0 none, 1 includes, 2 overuses */
} StoreItem;

static const StoreItem g_items[] = {
    /* Portable games */
    {"DOOM (Portable)", "Classic DOOM portable build (demo/WAD-ready).", "2.4 MB", KIND_STELF, TYPE_GRAPHICAL, AGE_12, 0},
    {"Snake",        "Classic snake game. Smooth controls.",           "24 KB", KIND_STELF, TYPE_GRAPHICAL, AGE_3,  0},
    {"Pong",         "Paddle & ball: 1P vs CPU, 2P local, fast rounds.", "24 KB", KIND_STELF, TYPE_GRAPHICAL, AGE_3,  0},
    {"Tetris",       "Stack blocks, clear lines.",                     "28 KB", KIND_STELF, TYPE_GRAPHICAL, AGE_3,  0},
    {"Chess",        "Chess with local bots (easy/normal).",           "96 KB", KIND_STELF, TYPE_GRAPHICAL, AGE_3,  0},
    {"Checkers",     "Checkers with bot and 2P mode.",                 "64 KB", KIND_STELF, TYPE_GRAPHICAL, AGE_3,  0},
    {"Minesweeper",  "Classic mine puzzle.",                           "32 KB", KIND_STELF, TYPE_GRAPHICAL, AGE_3,  0},
    {"2048",         "Slide tiles, reach 2048.",                       "28 KB", KIND_STELF, TYPE_GRAPHICAL, AGE_3,  0},
    {"Game Center",  "Launcher for built-in and portable games.",      "16 KB", KIND_STELF, TYPE_GRAPHICAL, AGE_3,  0},
    /* Apps */
    {"Notepad",      "Simple text editor for notes.",                  "32 KB", KIND_STELF, TYPE_TOOL,      AGE_3,  0},
    {"Image Viewer", "View images from disk.",                         "36 KB", KIND_STELF, TYPE_TOOL,      AGE_3,  0},
    {"Calculator",   "Quick calculator.",                              "20 KB", KIND_STELF, TYPE_TOOL,      AGE_3,  0},
    {"Clock",        "Clock and timer.",                               "20 KB", KIND_STELF, TYPE_TOOL,      AGE_3,  0},
    {"Paint",        "Simple drawing app.",                            "40 KB", KIND_STELF, TYPE_TOOL,      AGE_3,  0},
    {"File Manager", "Manage files and folders.",                      "48 KB", KIND_STELF, TYPE_TOOL,      AGE_3,  0},
    {"Hello",        "Sample native SSELF app.",                        "4 KB", KIND_STELF, TYPE_TERMINAL,  AGE_3,  0},
    {"StrangeShell", "Terminal shell and commands.",                   "64 KB", KIND_STELF, TYPE_TERMINAL,  AGE_7,  0},
    /* Themes */
    {"Paper Fold",   "Login/theme animation pack.",                    "1.2 MB",KIND_THEME, TYPE_THEMEANIM, AGE_3,  1},
    {"Midnight Mac", "Dark theme with smooth accents.",                "8 KB",  KIND_THEME, TYPE_THEMEANIM, AGE_3,  0},
    {"Sunset Ubuntu","Warm theme preset.",                             "8 KB",  KIND_THEME, TYPE_THEMEANIM, AGE_3,  0},
    {"StrangeOS",    "Default system theme.",                          "8 KB",  KIND_THEME, TYPE_THEMEANIM, AGE_3,  0},
    /* Utilities */
    {"LEmu Runtime", "Linux runtime libs for LEmu layer.",             "48 MB", KIND_UTILITY,TYPE_TOOL,     AGE_12, 0},
    {"Net Tools",    "Network utilities and diagnostics.",             "40 KB", KIND_UTILITY,TYPE_TOOL,     AGE_12, 0},
    {"DOOM WADs",    "Free/shareware WAD packs for DOOM portable.",    "4 MB",  KIND_UTILITY,TYPE_TOOL,     AGE_12, 0},
};
#define ITEM_COUNT ((int)(sizeof(g_items)/sizeof(g_items[0])))

static const char *type_name(ItemType t){
    switch(t){ case TYPE_GRAPHICAL: return "Graphical App"; case TYPE_TOOL: return "Tool";
    case TYPE_TERMINAL: return "Terminal App"; case TYPE_THEMEANIM: return "Themes & SuperAnimations"; }
    return "";
}
static const char *age_name(AgeRating a){
    switch(a){ case AGE_3: return "3+"; case AGE_7: return "7+"; case AGE_12: return "12+"; case AGE_16: return "16+"; }
    return "";
}
static const char *kind_name(ItemKind k){
    switch(k){ case KIND_STELF: return "Native SSELF"; case KIND_THEME: return i18n_t("Theme","Тема"); case KIND_UTILITY: return "Utility"; }
    return "";
}

#define MAX_LOCAL 32
typedef struct {
    int type_filter; /* -1 all */
    int age_filter;  /* -1 all */
    int sel;
    int scroll;
    char source[64];
    char status[96];
    int  loaded;
    int  connected;
    int  local_count;
    int  local_idx[MAX_LOCAL]; /* indices into g_items that were "downloaded" */
    int  view; /* 0=list 1=detail */
    int  detail_idx; /* real item index */
} AEState;

static int item_is_local(AEState *st, int idx){
    for(int i=0;i<st->local_count;i++) if(st->local_idx[i]==idx) return 1;
    return 0;
}
static int item_visible_idx(AEState *st, int idx){
    const StoreItem *it=&g_items[idx];
    if(!st->connected){
        if(!item_is_local(st, idx)) return 0;
    }
    if(st->type_filter >= 0 && (int)it->type != st->type_filter) return 0;
    if(st->age_filter >= 0 && (int)it->age != st->age_filter) return 0;
    return 1;
}
static int item_visible(const StoreItem *it, AEState *st){
    /* legacy; used nowhere after refactor */
    if(st->type_filter >= 0 && (int)it->type != st->type_filter) return 0;
    if(st->age_filter >= 0 && (int)it->age != st->age_filter) return 0;
    return 1;
}

static void ae_set_status(AEState *st, const char *msg){
    int j=0; while(msg[j] && j<95){ st->status[j]=msg[j]; j++; } st->status[j]=0;
}

static void ae_slug(const char *name, char *out, int max){
    /* 8.3-safe uppercase dir name */
    int n=0; for(int i=0; name[i] && n<8; i++){
        char c=name[i]; if(c>='a'&&c<='z') c=c-'a'+'A';
        if((c>='A'&&c<='Z')||(c>='0'&&c<='9')) out[n++]=c;
        /* skip separators */
    }
    if(n==0){ out[0]='A'; out[1]='P'; out[2]='P'; n=3; }
    out[n]=0;
}

static int ae_ensure_dir(const char *name){
    if(!g_root_fs) return -1;
    /* create under root */
    fat32_mkdir(g_root_fs, g_root_fs->root_cluster, name);
    return 0;
}
static int ae_ensure_dir2(const char *parent, const char *name){
    if(!g_root_fs) return -1;
    fat32_mkdir(g_root_fs, g_root_fs->root_cluster, parent);
    /* resolve parent */
    Fat32Entry e; 
    if(fsb_find(g_root_fs, g_root_fs->root_cluster, parent, &e)!=0) return -1;
    fat32_mkdir(g_root_fs, e.first_cluster, name);
    return 0;
}

/* FAT writes 8.3 short names: "APP.SELF" -> "APP.SEL". Find matches
 * by stem prefix + 3-char extension. */
static int ae_find(Fat32 *fs, UINT32 dir, const char *want, Fat32Entry *out){
    if (fsb_find(fs, dir, want, out)==0) return 0;
    static Fat32Entry ents[64];
    int n = fsb_list(fs, dir, ents, 64);
    for(int i=0;i<n;i++){
        const char *nm=ents[i].name;
        const char *wd=want; int wi=0,ni=0;
        char wstem[9],nstem[9],wext[4],next_[4];
        while(wd[wi] && wd[wi]!='.' && wi<8){ wstem[wi]=wd[wi]; if(wstem[wi]>='a'&&wstem[wi]<='z') wstem[wi]-=32; wi++; }
        wstem[wi]=0;
        while(nm[ni] && nm[ni]!='.' && nm[ni]!='~' && ni<8){ nstem[ni]=nm[ni]; if(nstem[ni]>='a'&&nstem[ni]<='z') nstem[ni]-=32; ni++; }
        nstem[ni]=0;
        int stem_ok=0;
        if(wi>=ni && ni>0){ stem_ok=1; for(int q=0;q<ni;q++) if(wstem[q]!=nstem[q]) stem_ok=0; }
        if(!stem_ok) continue;
        const char *we=wd; while(*we && *we!='.') we++;
        const char *ne=nm; while(*ne && *ne!='.') ne++;
        if(*we && *ne){ int q=0; for(;q<3;q++){ char a=we[q+1],b=ne[q+1]; if(a>='a'&&a<='z')a-=32; if(b>='a'&&b<='z')b-=32; wext[q]=a; next_[q]=b; } wext[3]=0; next_[3]=0; if(fsb_ieq(wext,next_)){ *out=ents[i]; return 0; } }
    }
    return -1;
}

static int ae_write_file_dir(const char *parent, const char *dir, const char *name, const void *buf, UINT32 len){
    if(!g_root_fs) return -1;
    Fat32Entry p,d;
    if(fsb_find(g_root_fs, g_root_fs->root_cluster, parent, &p)!=0){
        if(fat32_mkdir(g_root_fs, g_root_fs->root_cluster, parent)!=0) return -2;
        if(fsb_find(g_root_fs, g_root_fs->root_cluster, parent, &p)!=0) return -3;
    }
    if(fsb_find(g_root_fs, p.first_cluster, dir, &d)!=0){
        if(fat32_mkdir(g_root_fs, p.first_cluster, dir)!=0) return -4;
        if(fsb_find(g_root_fs, p.first_cluster, dir, &d)!=0) return -5;
    }
    if(fat32_write_file(g_root_fs, d.first_cluster, name, buf, len)!=0) return -6;
    return 0;
}

static const char *ae_server_id(const StoreItem *it){
    const char *n=it->name;
    if(n[0]=='D'&&n[1]=='O'&&n[2]=='O'&&n[3]=='M'&&n[5]=='(') return "doom-portable";
    if(n[0]=='D'&&n[1]=='O'&&n[2]=='O'&&n[3]=='M'&&n[5]=='W') return "doom-wads";
    if(n[0]=='P'&&n[1]=='o'&&n[2]=='n'&&n[3]=='g') return "pong";
    if(n[0]=='S'&&n[1]=='n'&&n[2]=='a') return "snake";
    if(n[0]=='C'&&n[1]=='h'&&n[2]=='e'&&n[3]=='s') return "chess";
    if(n[0]=='C'&&n[1]=='h'&&n[2]=='e'&&n[3]=='c') return "checkers";
    if(n[0]=='2'&&n[1]=='0') return "2048";
    if(n[0]=='M'&&n[1]=='i'&&n[2]=='n') return "minesweeper";
    if(n[0]=='T'&&n[1]=='e'&&n[2]=='t') return "tetris";
    if(n[0]=='G'&&n[1]=='a'&&n[2]=='m') return "game-center";
    if(n[0]=='H'&&n[1]=='e'&&n[2]=='l') return "hello-self";
    if(n[0]=='I'&&n[1]=='m'&&n[2]=='a') return "image-viewer";
    if(n[0]=='S'&&n[1]=='t'&&n[2]=='r') return "strangeshell";
    if(n[0]=='N'&&n[1]=='o'&&n[2]=='t') return "notepad";
    if(n[0]=='C'&&n[1]=='a'&&n[2]=='l') return "calc";
    if(n[0]=='C'&&n[1]=='l'&&n[2]=='o') return "clock";
    if(n[0]=='P'&&n[1]=='a'&&n[2]=='i') return "paint";
    if(n[0]=='F'&&n[1]=='i'&&n[2]=='l') return "file-manager";
    return "app";
}

static void ae_make_shortcut(const char *app_name, const char *exec_path){
    if(!g_root_fs || !app_name || !exec_path) return;
    /* ensure /DESKTOP exists */
    UINT32 ddir = fat32_lookup(g_root_fs, g_root_fs->root_cluster, "DESKTOP");
    if(!ddir){ fat32_mkdir(g_root_fs, g_root_fs->root_cluster, "DESKTOP"); ddir = fat32_lookup(g_root_fs, g_root_fs->root_cluster, "DESKTOP"); }
    if(!ddir) return;
    char buf[256]; int n=0;
    const char *a="name="; while(*a && n<250) buf[n++]=*a++;
    const char *nm=app_name; while(*nm && n<250) buf[n++]=*nm++; buf[n++]='\n';
    a="exec="; while(*a && n<250) buf[n++]=*a++;
    const char *ep=exec_path; while(*ep && n<250) buf[n++]=*ep++; buf[n++]='\n';
    a="icon=\n"; while(*a && n<250) buf[n++]=*a++; buf[n]=0;
    /* 8.3-safe name */
    char fn[12]; int i=0; for(; i<8 && app_name[i]; i++){ char c=app_name[i]; if(c>='a'&&c<='z') c-=32; if((c<'A'||c>'Z')&&(c<'0'||c>'9')) c='_'; fn[i]=c; }
    if(i==0){ fn[i++]='A'; fn[i++]='P'; fn[i++]='P'; }
    fn[i++]='.'; fn[i++]='D'; fn[i++]='S'; fn[i++]='K'; fn[i]=0;
    fat32_write_file(g_root_fs, ddir, fn, buf, (UINT32)n);
}

static int ae_download_one(AEState *st, const StoreItem *it){
    if(!g_root_fs){ ae_set_status(st,"No filesystem mounted."); return -1; }
    const char *sid = ae_server_id(it);
    char dir83[16]; ae_slug(it->name, dir83, sizeof(dir83));

    static char url[256]; static char data[1024*1024]; int len=0;
    /* download app.json (save as APP.TXT for 8.3 FAT) */
    {
        int n=0; const char *pfx="http://kovati.ru/storage/"; while(*pfx && n<240) url[n++]=*pfx++;
        const char *pid=sid; while(*pid && n<250) url[n++]=*pid++;
        const char *sfx="/app.json"; while(*sfx && n<255) url[n++]=*sfx++; url[n]=0;
        len=0;
        if(http_get(url, data, (int)sizeof(data)-1, &len) != 0 || len<=0){ ae_set_status(st,"Download failed (no connection/server)."); return -1; }
        data[len]=0;
        { int wr=ae_write_file_dir("APPS", dir83, "APP.TXT", data, (UINT32)len); if(wr!=0){ char msg[64]; const char *p="Download failed (write APP.TXT err "; int n=0; while(*p&&n<60) msg[n++]=*p++; msg[n++]=(char)('0'+(-wr)%10); msg[n++]=')'; msg[n]=0; ae_set_status(st,msg); return -1; } }
    }
    /* download README.txt */
    {
        int n=0; const char *pfx="http://kovati.ru/storage/"; while(*pfx && n<240) url[n++]=*pfx++;
        const char *pid=sid; while(*pid && n<250) url[n++]=*pid++;
        const char *sfx="/README.txt"; while(*sfx && n<255) url[n++]=*sfx++; url[n]=0;
        len=0;
        if(http_get(url, data, (int)sizeof(data)-1, &len) == 0 && len>0){
            data[len]=0;
            ae_write_file_dir("APPS", dir83, "README.TXT", data, (UINT32)len);
        }
    }
    /* download actual app binaries/assets if present */
    {
        const char *names[] = { "APP.SELF", "GAME.SELF", "MAIN.SELF", "DOOM.WAD", "DOOM1.WAD", "ICON.BMP", "LOGO.BMP", 0 };
        for(int ni=0; names[ni]; ni++){
            int n=0; const char *pfx="http://kovati.ru/storage/"; while(*pfx && n<240) url[n++]=*pfx++;
            const char *pid=sid; while(*pid && n<250) url[n++]=*pid++;
            url[n++]='/';
            const char *nm=names[ni]; while(*nm && n<255) url[n++]=*nm++; url[n]=0;
            len=0;
            if(http_get(url, data, (int)sizeof(data)-1, &len) == 0 && len>0){
                data[len]=0;
                ae_write_file_dir("APPS", dir83, (char*)names[ni], data, (UINT32)len);
            }
        }
        /* also try <id>.self and <id>.wad (8.3 safe) */
        const char *exts[] = {".SEL",".WAD",".ELF",0};
        const char *exts_url[] = {".self",".wad",".elf",0};
        for(int ei=0; exts[ei]; ei++){
            int n=0; const char *pfx="http://kovati.ru/storage/"; while(*pfx && n<240) url[n++]=*pfx++;
            const char *pid=sid; while(*pid && n<250) url[n++]=*pid++;
            url[n++]='/'; const char *pid2=sid; while(*pid2 && n<240) url[n++]=*pid2++;
            const char *ex=exts_url[ei]; while(*ex && n<255) url[n++]=*ex++; url[n]=0;
            len=0;
            if(http_get(url, data, (int)sizeof(data)-1, &len) == 0 && len>0){
                data[len]=0;
                char fn[16]; int k=0; const char *a=dir83; while(*a&&k<8){ fn[k++]=*a++; }
                const char *b=exts[ei]; while(*b&&k<12) fn[k++]=*b++; fn[k]=0;
                ae_write_file_dir("APPS", dir83, fn, data, (UINT32)len);
            }
        }
    }
    /* create desktop shortcut for installed StELF */
    {
        char exec[96]; int n=0; const char *pfx="/APPS/"; while(*pfx&&n<90) exec[n++]=*pfx++;
        const char *d=dir83; while(*d&&n<90) exec[n++]=*d++;
        const char *sfx="/APP.SELF"; while(*sfx&&n<95) exec[n++]=*sfx++; exec[n]=0;
        /* if we don't know, still create shortcut to folder app.self path */
        ae_make_shortcut(it->name, exec);
    }
    ae_set_status(st,"Downloaded to /APPS and added desktop shortcut.");
    return 0;
}

static int g_local_count = 0;
static int g_local_idx[MAX_LOCAL];
static void ae_open(Window *w){
    AEState *st=(AEState*)w->state;
    st->type_filter=-1; st->age_filter=-1; st->sel=0; st->scroll=0; st->loaded=0;
    st->connected=0;
    st->view=0; st->detail_idx=-1;
    st->local_count = g_local_count;
    for(int k=0;k<g_local_count && k<MAX_LOCAL;k++) st->local_idx[k]=g_local_idx[k];
    const char *src = "Kovati.ru/storage";
    int i=0; while(src[i] && i<63){ st->source[i]=src[i]; i++; } st->source[i]=0;
    /* fetch index via virtual server (dynamic) */
    static char buf[1024];
    int len=0;
    int rc = http_get("http://kovati.ru/storage/index.json", buf, sizeof(buf)-1, &len);
    if(rc==0 && len>0){
        st->connected=1; st->loaded=1;
        const char *ok = "Connected: Kovati.ru/storage (virtual server)";
        int j=0; while(ok[j] && j<95){ st->status[j]=ok[j]; j++; } st->status[j]=0;
    } else {
        st->connected=0; st->loaded=0;
        const char *ok = "NO Connection";
        int j=0; while(ok[j] && j<95){ st->status[j]=ok[j]; j++; } st->status[j]=0;
    }
}
static void ae_close(Window *w){ (void)w; }

static void draw_chip(const Theme *T, int x, int y, int w, int h, const char *label, int active){
    gfx_fill_rounded_rect(x,y,w,h,8, active?T->accent:T->tile_bg);
    gfx_draw_rect(x,y,w,h, active?T->accent:T->win_border);
    gfx_draw_string(label, x+10, y+(h-8)/2, active?T->panel_bg:T->win_text);
}

static int chip_w(const char *s){ int n=0; while(s[n]) n++; return 20 + n*8; }

static void ae_draw_detail(Window *w, AEState *st, int cx, int cy, int cw, int ch){
    const Theme *T = theme_current();
    gfx_fill_rect(cx,cy,cw,ch,T->win_bg);
    int pad=18;
    const StoreItem *it = (st->detail_idx>=0 && st->detail_idx<ITEM_COUNT)? &g_items[st->detail_idx] : 0;
    /* top bar */
    gfx_fill_rounded_rect(cx+pad, cy+12, 90, 30, 8, T->tile_bg);
    gfx_draw_rect(cx+pad, cy+12, 90, 30, T->accent);
    gfx_draw_string("< Back", cx+pad+18, cy+23, T->win_text);
    gfx_draw_string_scaled(it?it->name:"App", cx+pad+110, cy+12, 2, T->win_text);
    if(st->connected) gfx_draw_string("Connected: Kovati.ru/storage", cx+pad+110, cy+44, T->accent);
    else { gfx_draw_string("NO Connection", cx+pad+110, cy+44, RGB(220,80,80)); gfx_draw_string("Local Apps mode", cx+pad+240, cy+44, T->win_text_dim); }

    if(!it){ gfx_draw_string("No app selected.", cx+pad, cy+80, T->win_text_dim); return; }
    /* hero card */
    gfx_fill_rounded_rect(cx+pad, cy+70, cw-pad*2, 170, 12, T->tile_bg);
    gfx_draw_rect(cx+pad, cy+70, cw-pad*2, 170, T->panel_bd);
    icon_draw(ICON_STORE, cx+pad+50, cy+140, 64, T->accent, T->win_text);
    gfx_draw_string_scaled(it->name, cx+pad+110, cy+90, 2, T->win_text);
    gfx_draw_string(kind_name(it->kind), cx+pad+110, cy+122, T->accent);
    gfx_draw_string(type_name(it->type), cx+pad+230, cy+122, T->win_text_dim);
    gfx_draw_string("Age:", cx+pad+110, cy+144, T->win_text_dim); gfx_draw_string(age_name(it->age), cx+pad+150, cy+144, T->win_text);
    gfx_draw_string("Size:", cx+pad+200, cy+144, T->win_text_dim); gfx_draw_string(it->size, cx+pad+240, cy+144, T->win_text);
    gfx_draw_string(it->desc, cx+pad+110, cy+166, T->win_text);

    /* buttons */
    int bx=cx+pad+110, by=cy+194;
    /* Download/Open buttons */
    int is_local = item_is_local(st, st->detail_idx);
    if(!is_local && st->connected){
        gfx_fill_rounded_rect(bx, by, 120, 34, 8, T->accent);
        gfx_draw_string(i18n_t("Download","Скачать"), bx+20, by+12, T->panel_bg);
        gfx_fill_rounded_rect(bx+132, by, 90, 34, 8, T->tile_bg); gfx_draw_rect(bx+132, by, 90, 34, T->win_border);
        gfx_draw_string(i18n_t("Open","Открыть"), bx+160, by+12, T->win_text);
        /* Open folder */
        gfx_fill_rounded_rect(bx+234, by, 110, 34, 8, T->tile_bg); gfx_draw_rect(bx+234, by, 110, 34, T->win_border);
        gfx_draw_string("Open folder", bx+250, by+12, T->win_text);
        /* Open README */
        gfx_fill_rounded_rect(bx+356, by, 110, 34, 8, T->tile_bg); gfx_draw_rect(bx+356, by, 110, 34, T->win_border);
        gfx_draw_string("README", bx+388, by+12, T->win_text);
    } else {
        gfx_fill_rounded_rect(bx, by, 120, 34, 8, T->accent);
        gfx_draw_string(i18n_t("Open","Открыть"), bx+40, by+12, T->panel_bg);
        gfx_fill_rounded_rect(bx+132, by, 110, 34, 8, T->tile_bg); gfx_draw_rect(bx+132, by, 110, 34, T->win_border);
        gfx_draw_string("Open folder", bx+148, by+12, T->win_text);
        gfx_fill_rounded_rect(bx+254, by, 110, 34, 8, T->tile_bg); gfx_draw_rect(bx+254, by, 110, 34, T->win_border);
        gfx_draw_string("README", bx+286, by+12, T->win_text);
    }

    /* info */
    int iy = cy+260;
    gfx_draw_string("Source URL", cx+pad, iy, T->win_text_dim);
    {
        char url[120]; int n=0; const char *pfx="http://Kovati.ru/storage/"; while(*pfx&&n<110) url[n++]=*pfx++;
        char id[64]; ae_slug(it->name,id,sizeof(id)); const char *pid=id; while(*pid&&n<118) url[n++]=*pid++; url[n]=0;
        gfx_draw_string(url, cx+pad+110, iy, T->accent);
    }
    iy+=24;
    gfx_draw_string("Local folder", cx+pad, iy, T->win_text_dim);
    {
        char p[96]; int n=0; const char *pfx="/APPS/"; while(*pfx&&n<90) p[n++]=*pfx++;
        char id[64]; ae_slug(it->name,id,sizeof(id)); const char *pid=id; while(*pid&&n<94) p[n++]=*pid++; p[n]=0;
        gfx_draw_string(p, cx+pad+110, iy, T->win_text);
    }
    iy+=24;
    gfx_draw_string(i18n_t("Status","Статус"), cx+pad, iy, T->win_text_dim);
    gfx_draw_string(st->status[0]?st->status:"", cx+pad+110, iy, T->win_text);

    iy+=40;
    gfx_fill_rounded_rect(cx+pad, iy, cw-pad*2, ch-(iy-cy)-24, 10, T->tile_bg);
    gfx_draw_rect(cx+pad, iy, cw-pad*2, ch-(iy-cy)-24, T->panel_bd);
    gfx_draw_string("About this app", cx+pad+12, iy+12, T->win_text);
    gfx_draw_string(it->desc, cx+pad+12, iy+36, T->win_text_dim);
    gfx_draw_string("Downloads: app.json, README.txt (and more files if present on server).", cx+pad+12, iy+58, T->win_text_dim);
    gfx_draw_string("Use Open folder to see files in Files. Back returns to store.", cx+pad+12, iy+76, T->win_text_dim);
}

static int ae_file_exists(UINT32 dir, const char *name){
    Fat32Entry ents[32]; int cnt=fat32_list(g_root_fs,dir,ents,32);
    for(int i=0;i<cnt;i++){ const char *a=ents[i].name,*b=name; int ok=1; while(*a||*b){ char ca=*a,cb=*b; if(ca>='a'&&ca<='z')ca-=32; if(cb>='a'&&cb<='z')cb-=32; if(ca!=cb){ok=0;break;} if(*a)a++; if(*b)b++; } if(ok) return 1; }
    return 0;
}
static void ae_draw_fonts(Window *w, AEState *st, int cx,int cy,int cw,int ch){
    (void)w; (void)st; const Theme *T=theme_current(); gfx_fill_rect(cx,cy,cw,ch,T->win_bg);
    gfx_fill_rounded_rect(cx+16, cy+14, 80, 30, 8, T->tile_bg); gfx_draw_rect(cx+16, cy+14, 80, 30, T->win_border);
    gfx_draw_string("< Back", cx+34, cy+23, T->win_text);
    gfx_draw_string_scaled("Fonts (App Empire)", cx+110, cy+14, 2, T->win_text);
    gfx_draw_string("In-package fonts for apps. Verified fonts require .SIG/.SHA.", cx+110, cy+44, T->win_text_dim);
    int y=cy+80;
    gfx_draw_string("Package", cx+30, y, T->win_text_dim); gfx_draw_string("Status", cx+320, y, T->win_text_dim); gfx_draw_string("Path", cx+460, y, T->win_text_dim); y+=18;
    if(!g_root_fs){ gfx_draw_string("No filesystem.", cx+30,y,T->win_text); return; }
    UINT32 dir=fat32_lookup(g_root_fs,g_root_fs->root_cluster,"FONTS");
    if(!dir){ gfx_draw_string("No /FONTS folder. Create /FONTS and add font packages.", cx+30,y,T->win_text);
        gfx_draw_string("Example: /FONTS/ROBOTO.FNT + /FONTS/ROBOTO.SIG", cx+30,y+20,T->win_text_dim);
        gfx_draw_string("Built-in fallback: 8x8 bitmap font.", cx+30,y+40,T->win_text_dim);
        return; }
    Fat32Entry *ents=(Fat32Entry*)kmalloc(sizeof(Fat32Entry)*32); if(!ents) return; int cnt=fat32_list(g_root_fs,dir,ents,32);
    int shown=0;
    for(int i=0;i<cnt && y<cy+ch-40;i++){
        if(ents[i].attr&0x10) continue;
        const char *nm=ents[i].name; int l=0; while(nm[l]) l++;
        int isFont=(l>4 && ((nm[l-4]=='.') && ((nm[l-3]=='F'||nm[l-3]=='f')||(nm[l-3]=='T'||nm[l-3]=='t')||(nm[l-3]=='P'||nm[l-3]=='p'))));
        if(!isFont) continue;
        /* check .SIG */
        char sig[16]; int k=0; for(;k<8 && nm[k] && nm[k]!='.';k++) sig[k]=nm[k]; sig[k++]='.'; sig[k++]='S'; sig[k++]='I'; sig[k++]='G'; sig[k]=0;
        int verified = ae_file_exists(dir,sig);
        gfx_draw_string(nm, cx+30, y, T->win_text);
        gfx_draw_string(verified?"VERIFIED":"UNVERIFIED", cx+320, y, verified?T->accent:RGB(220,140,60));
        gfx_draw_string("/FONTS/", cx+460, y, T->win_text_dim); gfx_draw_string(nm, cx+520, y, T->win_text_dim);
        y+=20; shown++;
    }
    kfree(ents);
    if(!shown) gfx_draw_string("No font packages found in /FONTS. Built-in: 8x8.", cx+30, y, T->win_text_dim);
    gfx_draw_string("Note: verification is manifest/hash based (stub). Enterprise enforces verified fonts.", cx+30, cy+ch-28, T->win_text_dim);
}

static void ae_draw(Window *w, int cx, int cy, int cw, int ch){
    AEState *st=(AEState*)w->state;
    const Theme *T = theme_current();
    if(st->view==1){ ae_draw_detail(w,st,cx,cy,cw,ch); return; }
    if(st->view==2){ ae_draw_fonts(w,st,cx,cy,cw,ch); return; }
    gfx_fill_rect(cx,cy,cw,ch,T->win_bg);

    int pad=16;
    gfx_draw_string_scaled("App Empire", cx+pad, cy+12, 2, T->win_text);
    gfx_draw_string("Native apps, tools, terminal apps, and themes.", cx+pad, cy+40, T->win_text_dim);
    gfx_fill_rounded_rect(cx+cw-pad-90, cy+14, 80, 28, 8, T->tile_bg); gfx_draw_rect(cx+cw-pad-90, cy+14, 80, 28, T->win_border);
    gfx_draw_string("Fonts", cx+cw-pad-68, cy+22, T->win_text);
    if(st->connected){
        gfx_draw_string("Connected: Kovati.ru/storage (virtual server)", cx+pad, cy+54, T->accent);
    } else {
        gfx_draw_string("NO Connection", cx+pad, cy+54, RGB(220,80,80));
        gfx_draw_string("Local Apps:", cx+pad+140, cy+54, T->win_text);
    }

    /* filters */
    int y = cy + 74;
    gfx_draw_string(i18n_t("Type","Тип"), cx+pad, y+6, T->win_text_dim);
    int x = cx+pad+52;
    const char *types[] = {"All","Graphical App","Tool","Terminal App","Themes & SuperAnimations"};
    for(int i=0;i<5;i++){
        int active = (i==0) ? (st->type_filter==-1) : (st->type_filter==i-1);
        int ww = chip_w(types[i]);
        draw_chip(T, x, y, ww, 28, types[i], active);
        x += ww + 8;
        if(x > cx+cw-120 && i<4){ x=cx+pad+52; y+=34; }
    }
    y += 38;
    gfx_draw_string("Age", cx+pad, y+6, T->win_text_dim);
    x = cx+pad+52;
    const char *ages[] = {"All","3+","7+","12+","16+"};
    for(int i=0;i<5;i++){
        int active = (i==0) ? (st->age_filter==-1) : (st->age_filter==i-1);
        int ww = chip_w(ages[i]);
        draw_chip(T, x, y, ww, 28, ages[i], active);
        x += ww + 8;
    }
    y += 42;

    /* list */
    int list_x = cx+pad;
    int list_y = y;
    int list_w = cw - pad*2 - 280;
    int list_h = ch - (list_y - cy) - 16;
    if(list_w < 260) list_w = cw - pad*2;
    gfx_fill_rounded_rect(list_x, list_y, list_w, list_h, 10, T->panel_bg);
    gfx_draw_rect(list_x, list_y, list_w, list_h, T->panel_bd);

    int rowH = 44;
    int visIndex = 0;
    int drawY = list_y + 8;
    int selectedReal = -1;
    for(int i=0;i<ITEM_COUNT;i++){
        if(!item_visible_idx(st,i)) continue;
        if(visIndex < st->scroll){ visIndex++; continue; }
        if(drawY + rowH > list_y + list_h - 8) break;
        int selected = (visIndex == st->sel);
        if(selected) selectedReal = i;
        UINT32 bg = selected ? T->tile_focus : T->tile_bg;
        gfx_fill_rounded_rect(list_x+6, drawY, list_w-12, rowH-4, 8, bg);
        if(selected) gfx_draw_rect(list_x+6, drawY, list_w-12, rowH-4, T->accent);
        icon_draw(ICON_STORE, list_x+26, drawY+(rowH-4)/2, 20, T->accent, T->win_text);
        gfx_draw_string(g_items[i].name, list_x+48, drawY+8, T->win_text);
        gfx_draw_string(g_items[i].desc, list_x+48, drawY+24, T->win_text_dim);
        const char *kn = kind_name(g_items[i].kind);
        int knw = 0; while(kn[knw]) knw++;
        int bx = list_x + list_w - (knw*8+26);
        gfx_fill_rounded_rect(bx, drawY+7, knw*8+14, 20, 6, selected?T->accent:T->win_border);
        gfx_draw_string(kn, bx+7, drawY+13, selected?T->panel_bg:T->win_text_dim);
        drawY += rowH;
        visIndex++;
    }

    /* details panel */
    int dx = list_x + list_w + 12;
    int dw = cx + cw - pad - dx;
    if(dw >= 180){
        gfx_fill_rounded_rect(dx, list_y, dw, list_h, 10, T->tile_bg);
        gfx_draw_rect(dx, list_y, dw, list_h, T->panel_bd);
        const StoreItem *it = 0;
        if(selectedReal >= 0) it = &g_items[selectedReal];
        else { for(int i=0;i<ITEM_COUNT;i++) if(item_visible_idx(st,i)){ it=&g_items[i]; break; } }
        if(it){
            gfx_draw_string_scaled(it->name, dx+14, list_y+14, 2, T->win_text);
            gfx_draw_string(kind_name(it->kind), dx+14, list_y+42, T->accent);
            gfx_draw_string(type_name(it->type), dx+14, list_y+58, T->win_text_dim);
            gfx_draw_string("Age rating:", dx+14, list_y+84, T->win_text_dim);
            gfx_draw_string(age_name(it->age), dx+110, list_y+84, T->win_text);
            gfx_draw_string("Size:", dx+14, list_y+100, T->win_text_dim);
            gfx_draw_string(it->size, dx+110, list_y+100, T->win_text);
            gfx_draw_string(it->desc, dx+14, list_y+128, T->win_text);
            {
                char url[96]; int n=0; const char *pfx="http://Kovati.ru/storage/"; while(*pfx && n<90) url[n++]=*pfx++;
                char id[64]; ae_slug(it->name,id,sizeof(id)); const char *pid=id; while(*pid&&n<94) url[n++]=*pid++; url[n]=0;
                gfx_draw_string("URL:", dx+14, list_y+148, T->win_text_dim);
                gfx_draw_string(url, dx+50, list_y+148, T->accent);
            }
            gfx_fill_rounded_rect(dx+14, list_y+list_h-46, dw-28, 32, 8, T->accent);
            gfx_draw_string("Open page", dx+28, list_y+list_h-36, T->panel_bg);
        } else {
            if(!st->connected)
                gfx_draw_string("No local apps yet. Connect and download first.", dx+14, list_y+20, T->win_text_dim);
            else
                gfx_draw_string("No items match filters.", dx+14, list_y+20, T->win_text_dim);
        }
    }

    gfx_draw_string("Click app to open page   Tab age   Left/Right type   Esc close", cx+pad, cy+ch-14, T->win_text_dim);
}

static void ae_mouse(Window *w, int mx, int my, int kind){
    AEState *st=(AEState*)w->state;
    if(kind != WM_MOUSE_PRESS) return;
    int cx=0, cy=0, cw=w->w, ch=w->h;
    int pad0=16;
    if(st->view==0 && mx>=cx+cw-pad0-90 && mx<cx+cw-pad0-10 && my>=cy+14 && my<cy+42){ st->view=2; return; }
    if(st->view==2){ if(mx>=cx+16 && mx<cx+96 && my>=cy+14 && my<cy+44){ st->view=0; } return; }
    if(st->view==1){
        int pad=18;
        if(mx>=cx+pad && mx<cx+pad+90 && my>=cy+12 && my<cy+42){ st->view=0; return; }
        const StoreItem *it = (st->detail_idx>=0 && st->detail_idx<ITEM_COUNT)? &g_items[st->detail_idx] : 0;
        if(!it) return;
        int bx=cx+pad+110, by=cy+194;
        int is_local = item_is_local(st, st->detail_idx);
        /* primary button */
        if(mx>=bx && mx<bx+120 && my>=by && my<by+34){
            if(!is_local && st->connected){
                if(ae_download_one(st,it)==0){
                    if(!item_is_local(st, st->detail_idx) && st->local_count < MAX_LOCAL){
                        st->local_idx[st->local_count++]=st->detail_idx; g_local_count=st->local_count; for(int k=0;k<g_local_count;k++) g_local_idx[k]=st->local_idx[k];
                    }
                }
            } else {
                char id[64]; ae_slug(it->name,id,sizeof(id));
                char path[128]; const char *cands[]={"APP.SELF","GAME.SELF","MAIN.SELF","PONG.SELF","ZETA.SELF","SW3D.SELF","IMGVIEW.SELF",0};
                int launched=0;
                for(int ci=0;cands[ci] && !launched;ci++){
                    int n=0; const char *pfx="/APPS/"; while(*pfx&&n<100) path[n++]=*pfx++;
                    const char *pid=id; while(*pid&&n<110) path[n++]=*pid++; path[n++]='/';
                    const char *nm=cands[ci]; while(*nm&&n<126) path[n++]=*nm++; path[n]=0;
                    Fat32Entry ap,ad,e;
                    if(g_root_fs && fsb_find(g_root_fs, g_root_fs->root_cluster, "APPS",&ap)==0 && fsb_find(g_root_fs, ap.first_cluster, id,&ad)==0){
                        if(ae_find(g_root_fs, ad.first_cluster, cands[ci], &e)==0){ app_handoff_set(path); const App *sw=app_find("StrangeELF"); if(sw) wm_create(sw); launched=1; }
                    }
                }
                if(!launched) { ae_set_status(st,"No .SELF found. Use Open folder."); }
            }
            return;
        }
        if(!is_local && st->connected){
            if(mx>=bx+132 && mx<bx+222 && my>=by && my<by+34){ /* Open */
                char id[64]; ae_slug(it->name,id,sizeof(id)); char path[128]; const char *cands[]={"APP.SELF","GAME.SELF","MAIN.SELF","PONG.SELF",0}; int launched=0;
                for(int ci=0;cands[ci]&&!launched;ci++){ int n=0; const char *pfx="/APPS/"; while(*pfx&&n<100) path[n++]=*pfx++; const char *pid=id; while(*pid&&n<110) path[n++]=*pid++; path[n++]='/'; const char *nm=cands[ci]; while(*nm&&n<126) path[n++]=*nm++; path[n]=0; Fat32Entry ap,ad,e; if(g_root_fs && fsb_find(g_root_fs,g_root_fs->root_cluster,"APPS",&ap)==0 && fsb_find(g_root_fs,ap.first_cluster,id,&ad)==0){ if(fsb_find(g_root_fs,ad.first_cluster,cands[ci],&e)==0){ app_handoff_set(path); const App *sw=app_find("StrangeELF"); if(sw) wm_create(sw); launched=1; } } }
                if(!launched) ae_set_status(st,"No local .SELF yet. Download first."); return;
            }
            if(mx>=bx+234 && mx<bx+344 && my>=by && my<by+34){ char path[96]; int n=0; const char *pfx="/APPS/"; while(*pfx&&n<90) path[n++]=*pfx++; char id[64]; ae_slug(it->name,id,sizeof(id)); const char *pid=id; while(*pid&&n<94) path[n++]=*pid++; path[n]=0; ae_ensure_dir2("APPS", id); app_handoff_set(path); const App *fa=app_find(i18n_t("Files","Файлы")); if(fa) wm_create(fa); ae_set_status(st,"Opened native folder."); return; }
            if(mx>=bx+356 && mx<bx+466 && my>=by && my<by+34){ char path[128]; int n=0; const char *pfx="/APPS/"; while(*pfx&&n<100) path[n++]=*pfx++; char id[64]; ae_slug(it->name,id,sizeof(id)); const char *pid=id; while(*pid&&n<110) path[n++]=*pid++; const char *sfx="/README.TXT"; while(*sfx&&n<126) path[n++]=*sfx++; path[n]=0; app_handoff_set(path); const App *ed=app_find("Editor"); if(ed) wm_create(ed); ae_set_status(st,"Opened README."); return; }
        } else {
            if(mx>=bx+132 && mx<bx+242 && my>=by && my<by+34){ char path[96]; int n=0; const char *pfx="/APPS/"; while(*pfx&&n<90) path[n++]=*pfx++; char id[64]; ae_slug(it->name,id,sizeof(id)); const char *pid=id; while(*pid&&n<94) path[n++]=*pid++; path[n]=0; ae_ensure_dir2("APPS", id); app_handoff_set(path); const App *fa=app_find(i18n_t("Files","Файлы")); if(fa) wm_create(fa); ae_set_status(st,"Opened native folder."); return; }
            if(mx>=bx+254 && mx<bx+364 && my>=by && my<by+34){ char path[128]; int n=0; const char *pfx="/APPS/"; while(*pfx&&n<100) path[n++]=*pfx++; char id[64]; ae_slug(it->name,id,sizeof(id)); const char *pid=id; while(*pid&&n<110) path[n++]=*pid++; const char *sfx="/README.TXT"; while(*sfx&&n<126) path[n++]=*sfx++; path[n]=0; app_handoff_set(path); const App *ed=app_find("Editor"); if(ed) wm_create(ed); ae_set_status(st,"Opened README."); return; }
        }
        return;
    }

    /* list view mouse */
    int pad=16;
    int y = cy + 74;
    int x = cx+pad+52;
    const char *types[] = {"All","Graphical App","Tool","Terminal App","Themes & SuperAnimations"};
    for(int i=0;i<5;i++){
        int ww = chip_w(types[i]);
        if(mx>=x && mx<x+ww && my>=y && my<y+28){ st->type_filter = (i==0)?-1:(i-1); st->sel=0; st->scroll=0; return; }
        x += ww + 8;
        if(x > cx+cw-120 && i<4){ x=cx+pad+52; y+=34; }
    }
    y += 38;
    x = cx+pad+52;
    const char *ages[] = {"All","3+","7+","12+","16+"};
    for(int i=0;i<5;i++){
        int ww = chip_w(ages[i]);
        if(mx>=x && mx<x+ww && my>=y && my<y+28){ st->age_filter = (i==0)?-1:(i-1); st->sel=0; st->scroll=0; return; }
        x += ww + 8;
    }
    int list_y = y + 40;
    int list_h = ch - (list_y - cy) - 30;
    if(list_h < 100) list_h = 100;
    int list_w = cw - pad*2 - 260;
    if(list_w < 260) list_w = cw - pad*2;
    int list_x = cx + pad;
    int rowH = 44;
    int visIndex=0;
    for(int i=0;i<ITEM_COUNT;i++){
        if(!item_visible_idx(st,i)) continue;
        int drawY = list_y + 8 + (visIndex - st->scroll) * rowH;
        if(drawY >= list_y + 8 && drawY + rowH-4 <= list_y + list_h - 8){
            if(mx>=list_x && mx<list_x+list_w && my>=drawY && my<drawY+rowH-4){ st->sel = visIndex; st->detail_idx=i; st->view=1; return; }
        }
        visIndex++;
    }
    int dx = list_x + list_w + 12;
    int dw = cx + cw - pad - dx;
    if(dw >= 180){
        int bx=dx+14, by=list_y+list_h-46, bw=dw-28, bh=32;
        if(mx>=bx && mx<bx+bw && my>=by && my<by+bh){
            int selReal=-1, vi=0; for(int i=0;i<ITEM_COUNT;i++){ if(!item_visible_idx(st,i)) continue; if(vi==st->sel){ selReal=i; break; } vi++; }
            if(selReal>=0){ st->detail_idx=selReal; st->view=1; }
            return;
        }
    }
}

static int visible_count(AEState *st){ int n=0; for(int i=0;i<ITEM_COUNT;i++) if(item_visible_idx(st,i)) n++; return n; }

static int ae_key(Window *w, EFI_INPUT_KEY *key){
    AEState *st=(AEState*)w->state;
    if(!key) return 0;
    if(key->ScanCode == 0x01){ if(st->sel>0) st->sel--; if(st->sel < st->scroll) st->scroll=st->sel; return 1; }
    if(key->ScanCode == 0x02){ int n=visible_count(st); if(st->sel < n-1) st->sel++; if(st->sel > st->scroll+6) st->scroll = st->sel-6; return 1; }
    if(key->ScanCode == 0x04){ st->type_filter--; if(st->type_filter < -1) st->type_filter = TYPE_THEMEANIM; st->sel=0; st->scroll=0; return 1; }
    if(key->ScanCode == 0x03){ st->type_filter++; if(st->type_filter > TYPE_THEMEANIM) st->type_filter = -1; st->sel=0; st->scroll=0; return 1; }
    if(key->UnicodeChar == '\t' || key->UnicodeChar == 9){ st->age_filter++; if(st->age_filter > AGE_16) st->age_filter = -1; st->sel=0; st->scroll=0; return 1; }
    return 0;
}
static void ae_tick(Window *w){ (void)w; }

const App app_appempire = {
    .name = "App Empire",
    .icon_kind = ICON_FOLDER,
    .accent_kind = 0,
    .default_w = 980,
    .default_h = 560,
    .open = ae_open,
    .draw = ae_draw,
    .key = ae_key,
    .mouse = ae_mouse,
    .tick = ae_tick,
    .close = ae_close,
};
