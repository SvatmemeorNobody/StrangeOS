 

#include "editor.h"
#include "edlex.h"
#include "filetree.h"
#include "disasmview.h"
#include "terminal.h"

 
#include "../../lib/font/font.h"
#include "../../kernel.h"
#include "../../lib/gfx/gfx.h"
#include "../../lib/theme/theme.h"
#include "../../fs/fat32.h"
#include "../../lib/fsbrowse/fsbrowse.h"
#include "../../mem/heap.h"
#include "../../gui/icons.h"
#include "../../hw/kbd.h"
#include "../../lib/libc/string.h"

 
extern Fat32 *g_root_fs;

#define ED_BUF_MAX    (192 * 1024)
#define ED_MAX_LINES  16384
#define ED_PATH_MAX   64
#define ED_STATUS_MAX 96
#define ED_LINE_MAX   512       
#define ED_MAX_ENTS   64        

 
#define CH FONT_ADV

 
#define ED_UI_SCALE 1

 
enum { ED_TAB_CODE = 0, ED_TAB_DISASM, ED_TAB_N };

/* The zones' heights, in pixels. */
#define ED_TABROW_H  20     /* the file tab strip            */
#define ED_CRUMB_H   16     /* the breadcrumb row            */
#define ED_STATUS_H  18     /* the status bar                */
#define ED_TERM_H    150    /* the terminal panel            */
#define ED_TREE_ROW  12     /* one row of the project tree   */

 
typedef struct {
    int   used;
    char  path[ED_PATH_MAX];
    int   has_path;
    char *saved;         
    int   saved_len;
    int   cx, cy, top, left;
    int   dirty;
} EdTab;

#define ED_MAX_TABS 8

 
typedef struct {
    int   off;        /* where the replacement started */
    int   del;        /* bytes the edit removed */
    char *old;         
    int   ins_len;    /* bytes the edit inserted */
    char *new;         
} EdUndo;

 

#define ED_UNDO_MAX 256

 
typedef struct {
    UINT32 bg;          /* the editor's background            */
    UINT32 fg;          /* the default text                   */
    UINT32 dim;          
    UINT32 accent;
    UINT32 strip_bg;    /* the file tab strip                 */
    UINT32 tab_bg;      /* an inactive tab                    */
    UINT32 tab_active;  /* the active tab                     */
    UINT32 crumb_bg;
    UINT32 line_band;   /* the row the caret is on            */
    UINT32 sel;
    UINT32 caret;
    UINT32 gutter_bg;
    UINT32 tree_bg;
    UINT32 tree_sel;
    UINT32 term_bg;
    UINT32 bar_bg;      /* the status bar                     */
    UINT32 warn;
    EdPalette syn;
} EdColors;

 
typedef struct {
    int cx, cy;           
    int cw, ch;
    int cell;            /* the code cell, in pixels                      */
    int scale;
    int gut;             /* the gutter's width                            */
    int x0, y0;          /* where the code starts                         */
    int rows, cols;      /* the code area, in characters                  */
    int tree_w;          /* the project tree's width                      */
    int text_x;          /* the code pane's left edge                     */
    int tabrow_y;
    int crumb_y;
    int body_y0, body_y1;
    int term_y0, term_y1;
    int status_y;
} EdGeom;

typedef struct {
    char *buf;            /* ED_BUF_MAX + 1, NUL-terminated */
    int  *line_off;       /* cap_lines + 1 entries */
     
    unsigned char *line_st;

     
    Fat32Entry *ents;

    int   len;
    int   nlines;

    int   cx, cy;         /* cursor: column, line */
    int   want_col;        
    int   top;            /* first visible line */
    int   left;            

    int   view_rows;       

     
    int   mx, my;

    int   dirty;
    char  path[ED_PATH_MAX];
    int   has_path;

     
    int   cmd_active;
    char  cmd[ED_PATH_MAX];
    int   cmd_len;

    int   mode;             
    UINT32 b_dir;          /* directory being listed */
    char  b_path[ED_PATH_MAX];   
    Fat32Entry *b_ents;    /* heap: listing of b_dir */
    int   b_n, b_sel, b_top;
    char  b_filter[ED_PATH_MAX];
    int   b_filter_on;
    int   b_msg[64];        

    int   blink;
    int   want_blink;
    char  status[ED_STATUS_MAX];

     
    EdUndo *undo;
    int     undo_n, undo_cap;
    int     redo_n;

     
    int   sel_anchor, sel_head;
    int   selecting;
    int   shift_held;       

     
    char *clip;
    int   clip_len;

     
    int   scale;            /* 1, 2, 3 */
     
    int   spacing;          /* -2 .. +6, added to FONT_ADV */
    int   wrap;             /* soft-wrap long lines */
    int   show_status;      /* the bottom status strip */
    int   cx_visible, cy_visible;    

    /* ---- find (Ctrl+F) ---- */
    int   find_active;
    char  find[64];
    int   find_len;

     
    int   tab;
    Rect  tab_hit[ED_TAB_N];

    EdTab tabs[ED_MAX_TABS];
    int   n_tabs;
    int   cur_tab;
    Rect  ftab_hit[ED_MAX_TABS];      /* the tab strip's hit rectangles */
    Rect  ftab_close[ED_MAX_TABS];    /* and their close buttons */

     
    Rect  crumb_hit[8];
    int   crumb_n;

     
    FileTree *ft;
    DvView *dv;
    int   show_tree;         
    int   tree_w;            
    int   tree_drag;         
     
    int   tree_focus;

     
    EdTerm *term;
    int   show_term;         
    int   term_h;
    int   term_focus;       /* the terminal owns the keyboard */

     
    int   diag_errors, diag_warnings;
    int   diag_dirty;
    UINT64 diag_last;       

     
    int   menu_open;
    int   menu_focus;
    int   menu_x, menu_y;

     
    EdGeom geom;
} EdState;

 
_Static_assert(sizeof(EdState) <= 4096, "EdState must fit in the 4 KB window state");

 
enum {
    QM_SAVE = 0, QM_OPEN, QM_FIND, QM_DISASM, QM_TERMINAL,
    QM_WORDWRAP, QM_SCALE_UP, QM_SCALE_DOWN,
    QM_SPACE_WIDER, QM_SPACE_TIGHTER, QM_CLOSE_TAB, QM_N
};
static const char *const QM_NAME[QM_N] = {
    "Save", "Open...", "Find", "Disassemble", "Terminal",
    "Toggle word wrap", "Bigger text", "Smaller text",
    "Wider spacing", "Tighter spacing", "Close tab"
};

 
static char *g_clip;
static int   g_clip_len;
 
static void ed_set_status(EdState *st, const char *s);

 
static void ed_browse_begin(EdState *st);

 

 
static UINT32 ed_mix(UINT32 a, UINT32 b, int t) {
    int ar = (int)((a >> 16) & 0xFF), ag = (int)((a >> 8) & 0xFF), ab = (int)(a & 0xFF);
    int br = (int)((b >> 16) & 0xFF), bg = (int)((b >> 8) & 0xFF), bb = (int)(b & 0xFF);
    ar += (br - ar) * t / 256;
    ag += (bg - ag) * t / 256;
    ab += (bb - ab) * t / 256;
    if (ar < 0) ar = 0; if (ar > 255) ar = 255;
    if (ag < 0) ag = 0; if (ag > 255) ag = 255;
    if (ab < 0) ab = 0; if (ab > 255) ab = 255;
    return RGB(ar, ag, ab);
}

static void ed_colors(const Theme *T, EdColors *C) {
    C->bg         = T->win_bg;
    C->fg         = T->win_text;
    C->dim        = T->win_text_dim;
    C->accent     = T->accent;

    C->strip_bg   = ed_mix(T->win_bg, T->win_text, 12);
    C->tab_bg     = ed_mix(T->win_bg, T->win_text, 6);
    C->tab_active = T->win_bg;
    C->crumb_bg   = ed_mix(T->win_bg, T->win_text, 5);
     
    C->line_band  = ed_mix(T->win_bg, T->win_text, 13);
    C->sel        = ed_mix(T->win_bg, T->accent, 70);
    C->caret      = T->accent;
    C->gutter_bg  = ed_mix(T->win_bg, T->win_text, 4);
    C->tree_bg    = ed_mix(T->win_bg, T->win_text, 6);
    C->tree_sel   = ed_mix(T->win_bg, T->accent, 85);
    C->term_bg    = ed_mix(T->win_bg, T->win_text, 9);
    C->bar_bg     = ed_mix(T->win_bg, T->win_text, 15);
    C->warn       = ed_mix(T->accent, T->win_text, 15);

     
    C->syn.plain   = C->fg;
    C->syn.key     = ed_mix(0x7EA6FAu, C->fg, 30);
    C->syn.type    = ed_mix(0x56CCD8u, C->fg, 30);
    C->syn.num     = ed_mix(0xEEB65Eu, C->fg, 30);
    C->syn.str     = ed_mix(0x7ED886u, C->fg, 30);
    C->syn.comment = ed_mix(T->win_bg, C->fg, 55);
    C->syn.prep    = ed_mix(0xC894ECu, C->fg, 30);
    C->syn.label   = ed_mix(0xFFAC7Au, C->fg, 30);
    C->syn.reg     = ed_mix(0x76D8CAu, C->fg, 30);
    C->syn.op      = ed_mix(C->fg, T->win_bg, 22);
}

 

static void ed_reindex(EdState *st) {
    int n = 0;
    st->line_off[n++] = 0;
    for (int i = 0; i < st->len && n < ED_MAX_LINES; i++)
        if (st->buf[i] == '\n') st->line_off[n++] = i + 1;
    st->line_off[n] = st->len;
    st->nlines = n;

     
    if (st->line_st) {
        unsigned int carry = 0;
        int lang = edlex_lang_for(st->path);
        for (int i = 0; i < n; i++) {
            st->line_st[i] = (unsigned char)carry;
            int b = st->line_off[i];
            int e = (i + 1 < n) ? st->line_off[i + 1] - 1 : st->len;
            if (e > b) carry = edlex_carry(st->buf + b, e - b, carry, lang);
        }
    }
}

 
static int ed_line_len(EdState *st, int i) {
    if (i < 0 || i >= st->nlines) return 0;
    int end = st->line_off[i + 1];
    if (end > 0 && end <= st->len && st->buf[end - 1] == '\n') end--;
    return end - st->line_off[i];
}

 
static void ed_clamp(EdState *st) {
    if (st->cy < 0) st->cy = 0;
    if (st->cy >= st->nlines) st->cy = st->nlines - 1;
    if (st->cx < 0) st->cx = 0;
    int len = ed_line_len(st, st->cy);
    if (st->cx > len) st->cx = len;
}

 

static int ed_cur_off(EdState *st) { return st->line_off[st->cy] + st->cx; }

/* ---- undo log ---- */

static void ed_undo_free(EdUndo *u) {
    if (u->old) kfree(u->old);
    if (u->new) kfree(u->new);
    u->old = u->new = 0;
}

static void ed_undo_reset(EdState *st) {
    for (int i = 0; i < st->undo_n + st->redo_n; i++) ed_undo_free(&st->undo[i]);
    st->undo_n = 0;
    st->redo_n = 0;
}

 
static void ed_redo_clear(EdState *st) {
    for (int i = 0; i < st->redo_n; i++) ed_undo_free(&st->undo[st->undo_n + i]);
    st->redo_n = 0;
}

 
static int ed_undo_record(EdState *st, int off, int del,
                          const char *newbytes, int n) {
    ed_redo_clear(st);
    if (st->undo_n >= st->undo_cap) return -1;
    EdUndo *u = &st->undo[st->undo_n];
    u->off = off;
    u->del = del;
    u->ins_len = n;
    u->old = u->new = 0;
    if (del > 0) {
        u->old = kzalloc((UINTN)del);
        if (!u->old) return -1;
        for (int i = 0; i < del; i++) u->old[i] = st->buf[off + i];
    }
    if (n > 0 && newbytes) {
        u->new = kzalloc((UINTN)n);
        if (!u->new) { if (u->old) { kfree(u->old); u->old = 0; } return -1; }
        for (int i = 0; i < n; i++) u->new[i] = newbytes[i];
    }
    return st->undo_n++;
}

static void ed_mark(EdState *st) {
    st->dirty = 1;
    ed_reindex(st);
    ed_clamp(st);
    st->diag_dirty = 1;
}

static int ed_insert(EdState *st, char c) {
    if (st->len >= ED_BUF_MAX) { ed_set_status(st, "buffer full"); return 0; }
    int at = ed_cur_off(st);

     
    ed_undo_record(st, at, 0, &c, 1);

    
    for (int i = st->len; i > at; i--) st->buf[i + 1] = st->buf[i];
    st->buf[at] = c;
    st->len++;
    st->buf[st->len] = 0;

    ed_reindex(st);
    
    st->cx++;
    st->dirty = 1;
    st->diag_dirty = 1;
    return 1;
}

 
static void ed_split(EdState *st) {
    if (st->len >= ED_BUF_MAX) { ed_set_status(st, "buffer full"); return; }
    int at = ed_cur_off(st);
    ed_undo_record(st, at, 0, "\n", 1);
    for (int i = st->len; i > at; i--) st->buf[i + 1] = st->buf[i];
    st->buf[at] = '\n';
    st->len++;
    st->buf[st->len] = 0;
    ed_reindex(st);
    st->cy++;
    st->cx = 0;
    st->dirty = 1;
    st->diag_dirty = 1;
}

static void ed_backspace(EdState *st);   /* defined below; used above */

 
static int ed_is_word_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_';
}

static void ed_move_h(EdState *st, int dir) {
    int len = ed_line_len(st, st->cy);
    if (dir < 0) {
        if (st->cx == 0) return;
         
        int i = st->cx;
        while (i > 0 && ed_is_word_char(st->buf[st->line_off[st->cy] + i - 1])) i--;
        while (i > 0 && !ed_is_word_char(st->buf[st->line_off[st->cy] + i - 1])) i--;
        st->cx = i;
    } else {
        if (st->cx >= len) return;
        int i = st->cx;
        if (ed_is_word_char(st->buf[st->line_off[st->cy] + i])) {
            while (i < len && ed_is_word_char(st->buf[st->line_off[st->cy] + i])) i++;
        } else {
            while (i < len && !ed_is_word_char(st->buf[st->line_off[st->cy] + i])) i++;
        }
        st->cx = i;
    }
    st->want_col = st->cx;
}

 
static void ed_del_span(EdState *st, int from, int to) {
    if (to <= from) return;
    int base = st->line_off[st->cy];
    int n = to - from;
     
    ed_undo_record(st, base + from, n, 0, 0);
    for (int i = base + from; i + n <= st->len; i++) st->buf[i] = st->buf[i + n];
    st->len -= n;
    st->buf[st->len] = 0;
    st->cx = from;
    st->want_col = st->cx;
    ed_mark(st);
}

static void ed_delete_word(EdState *st, int dir) {
    int save = st->cx;
    ed_move_h(st, dir);
    int from = (dir < 0) ? st->cx : save;
    int to   = (dir < 0) ? save : st->cx;
    st->cx = save;
    ed_del_span(st, from, to);
}

static void ed_backspace_word(EdState *st) {
    if (st->cx == 0) { ed_backspace(st); return; }   /* join lines */
    int save = st->cx;
    ed_move_h(st, -1);
    int from = st->cx;
    st->cx = save;
    ed_del_span(st, from, save);
}

static void ed_backspace(EdState *st) {
    int at = ed_cur_off(st);
    if (at == 0) return;                        /* start of the file */

    if (st->cx == 0) {
         
        at = st->line_off[st->cy] - 1;
        st->cy--;
        st->cx = ed_line_len(st, st->cy);
    } else {
        st->cx--;
    }

    ed_undo_record(st, at, 1, 0, 0);      /* remove one byte, insert none */

    for (int i = at; i < st->len; i++) st->buf[i] = st->buf[i + 1];
    st->len--;
    st->buf[st->len] = 0;
    ed_mark(st);
}

static void ed_delete(EdState *st) {
    int at;
    if (st->cx >= ed_line_len(st, st->cy)) {
         
        if (st->cy + 1 >= st->nlines) return;
        at = st->line_off[st->cy] + st->cx;
    } else {
        at = ed_cur_off(st);
    }
    ed_undo_record(st, at, 1, 0, 0);
    for (int i = at; i < st->len; i++) st->buf[i] = st->buf[i + 1];
    st->len--;
    st->buf[st->len] = 0;
    ed_mark(st);
}

 

 
static void ed_goto_off(EdState *st, int off) {
    if (off < 0) off = 0;
    if (off > st->len) off = st->len;
    ed_reindex(st);
    st->cy = 0;
    for (int i = 0; i < st->nlines; i++) {
        int end = st->line_off[i + 1];
        if (off < end || i == st->nlines - 1) { st->cy = i; break; }
    }
    st->cx = off - st->line_off[st->cy];
    ed_clamp(st);
}

 
static void ed_history(EdState *st, int redo) {
    int *n = redo ? &st->redo_n : &st->undo_n;
    if (*n <= 0) { ed_set_status(st, redo ? "nothing to redo" : "nothing to undo"); return; }

    int idx = redo ? (st->undo_n + *n - 1) : (*n - 1);
    EdUndo *u = &st->undo[idx];

     
    int cut = redo ? u->del : u->ins_len;
    const char *put = redo ? u->new : u->old;
    int put_len = redo ? u->ins_len : u->del;

    int end = u->off + cut;
    if (end > st->len) end = st->len;
    for (int i = end; i < st->len; i++) st->buf[i - cut] = st->buf[i];
    st->len -= cut;

    if (put_len > 0 && put) {
        for (int i = st->len; i > u->off; i--) st->buf[i + put_len] = st->buf[i - 1];
        for (int i = 0; i < put_len; i++) st->buf[u->off + i] = put[i];
        st->len += put_len;
    }
    st->buf[st->len] = 0;

    ed_reindex(st);
    ed_goto_off(st, u->off);
    st->dirty = 1;
    st->diag_dirty = 1;

     
    EdUndo moved = *u;
    if (redo) {
        (*n)--;
        if (st->undo_n >= st->undo_cap) {
             
            ed_undo_free(&moved);
        } else {
            st->undo[st->undo_n] = moved;
            st->undo_n++;
        }
    } else {
        st->undo_n--;
        st->undo[st->undo_n + st->redo_n] = moved;
        st->redo_n++;
    }
    ed_set_status(st, redo ? "redo" : "undo");
}

 

 
static void ed_find_next(EdState *st, int backwards) {
    if (st->find_len == 0) { ed_set_status(st, "nothing to find"); return; }
    int n = st->len;
    if (n < st->find_len) { ed_set_status(st, "not found"); return; }

    int from = backwards ? ed_cur_off(st) - 1 : ed_cur_off(st);
    if (from < 0) from = n - 1;
    if (from > n - st->find_len) from = backwards ? n - st->find_len : 0;

    for (int k = 0; k <= n - st->find_len; k++) {
        int i = backwards ? ((from - k % (n - st->find_len + 1)) + (n - st->find_len + 1))
                          % (n - st->find_len + 1)
                          : (from + k) % (n - st->find_len + 1);
        int hit = 1;
        for (int j = 0; j < st->find_len; j++) {
            char a = st->buf[i + j], b = st->find[j];
            if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
            if (a != b) { hit = 0; break; }
        }
        if (hit) {
            ed_goto_off(st, i);
            st->sel_anchor = i;
            st->sel_head = i + st->find_len;
            ed_set_status(st, "found");
            return;
        }
    }
    ed_set_status(st, "not found");
}

static int ed_sel_lo(EdState *st) { return st->sel_anchor < st->sel_head ? st->sel_anchor : st->sel_head; }
static int ed_sel_hi(EdState *st) { return st->sel_anchor < st->sel_head ? st->sel_head : st->sel_anchor; }
static int ed_has_sel(EdState *st) { return st->sel_head > st->sel_anchor; }

static void ed_sel_clear(EdState *st) {
    st->sel_anchor = st->sel_head = ed_cur_off(st);
    st->selecting = 0;
}

static void ed_clip_set(EdState *st, const char *p, int n) {
    (void)st;                       
    if (g_clip) kfree(g_clip);
    g_clip = kzalloc((UINTN)(n > 0 ? n : 1));
    if (!g_clip) { g_clip_len = 0; return; }
    for (int i = 0; i < n; i++) g_clip[i] = p[i];
    g_clip[n] = 0;
    g_clip_len = n;
}

 
static void ed_clip_copy(EdState *st, int cut) {
    if (!ed_has_sel(st)) { ed_set_status(st, "nothing selected"); return; }
    int lo = ed_sel_lo(st), hi = ed_sel_hi(st);
    int n = hi - lo;
    ed_clip_set(st, st->buf + lo, n);
    if (cut) {
         
        ed_undo_record(st, lo, n, 0, 0);
        for (int i = lo; i < st->len; i++) st->buf[i] = st->buf[i + n];
        st->len -= n;
        st->buf[st->len] = 0;
        ed_reindex(st);
        ed_goto_off(st, lo);
        st->dirty = 1;
        st->diag_dirty = 1;
    }
    ed_sel_clear(st);
    ed_set_status(st, cut ? "cut" : "copied");
}

 
static void ed_clip_paste(EdState *st) {
    if (!g_clip || g_clip_len <= 0) { ed_set_status(st, "clipboard is empty"); return; }
    int at = ed_has_sel(st) ? ed_sel_lo(st) : ed_cur_off(st);
    int del = ed_has_sel(st) ? ed_sel_hi(st) - at : 0;

    ed_undo_record(st, at, del, g_clip, g_clip_len);

    for (int i = st->len; i > at + del; i--) st->buf[i - del + g_clip_len] = st->buf[i];
    for (int i = 0; i < g_clip_len; i++) st->buf[at + i] = g_clip[i];
    st->len += g_clip_len - del;
    st->buf[st->len] = 0;

    ed_reindex(st);
    ed_goto_off(st, at + g_clip_len);
    ed_sel_clear(st);
    st->dirty = 1;
    st->diag_dirty = 1;
    ed_set_status(st, "pasted");
}

 

static void ed_move_v(EdState *st, int delta) {
    int t = st->cy + delta;
    if (t < 0) t = 0;
    if (t >= st->nlines) t = st->nlines - 1;
    st->cy = t;
    st->cx = st->want_col;
    ed_clamp(st);
}

 

static void ed_set_status(EdState *st, const char *s) {
    int i = 0;
    for (; s[i] && i < ED_STATUS_MAX - 1; i++) st->status[i] = s[i];
    st->status[i] = 0;
}

static void ed_strcpy(char *dst, int max, const char *src) {
    int i = 0;
    for (; src[i] && i < max - 1; i++) dst[i] = src[i];
    dst[i] = 0;
}
static void ed_reset_view(EdState *st) {
    st->cx = st->cy = 0;
    st->top = st->left = 0;
    st->want_col = 0;
}

 
static const char *ed_base_name(const char *path) {
    const char *s = path;
    for (const char *p = path; *p; p++) if (*p == '/') s = p + 1;
    return s;
}

 
static int ed_looks_binary(const char *p, int len) {
    if (len <= 0) return 0;
    int scan = len < 4096 ? len : 4096;
    int ctrl = 0;
    for (int i = 0; i < scan; i++) {
        unsigned char c = (unsigned char)p[i];
        if (c == 0) return 1;                              /* definitive */
        if (c < 9 || (c > 13 && c < 32) || c == 127) ctrl++;
    }
    return ctrl * 100 / scan > 5;
}

static int ed_open(EdState *st, const char *path) {
    if (!g_root_fs) { ed_set_status(st, "no filesystem"); return -1; }

    UINT32 dc = FSB_ROOT;
    char leaf[FAT32_NAME_MAX], dircase[ED_PATH_MAX];
    if (fsb_resolve(g_root_fs, path, &dc, leaf, sizeof(leaf),
                    dircase, sizeof(dircase)) != 0) {
        ed_set_status(st, "bad path");
        return -1;
    }
    if (!leaf[0]) { ed_set_status(st, "no filename"); return -1; }

     
    char realpath[ED_PATH_MAX];
    fsb_join(realpath, ED_PATH_MAX, dircase, "");

    st->len = 0;
    int found = 0;

    Fat32Entry e;
    if (fsb_find(g_root_fs, dc, leaf, &e) == 0) {
        if (fsb_is_dir(&e)) { ed_set_status(st, "that is a directory"); return -1; }
        if (e.size > (UINT32)ED_BUF_MAX) {
            ed_set_status(st, "file too large");
            return -1;
        }
        UINTN got = 0;
        if (fat32_read_file(g_root_fs, e.first_cluster, e.size,
                            st->buf, ED_BUF_MAX, &got) != 0) {
            ed_set_status(st, "read failed");
            return -1;
        }
        st->len = (int)got;

         
        if (ed_looks_binary(st->buf, st->len)) {
            st->len = 0;
            ed_set_status(st, "binary files not supported");
            return -1;
        }
        found = 1;

        int n = 0;
        for (; realpath[n]; n++) ;
        for (const char *t = e.name; *t && n < ED_PATH_MAX - 1; t++) realpath[n++] = *t;
        realpath[n] = 0;
    }

     
    int w = 0;
    for (int i = 0; i < st->len; i++) {
        char c = st->buf[i];
        if (c == '\r') { if (i + 1 < st->len && st->buf[i + 1] == '\n') continue; c = '\n'; }
        else if (c == 0) c = ' ';
        st->buf[w++] = c;
    }
    st->len = w;
    st->buf[st->len] = 0;

    if(!found){
        st->len = 0; st->buf[0]=0;
        ed_reindex(st); ed_reset_view(st); ed_undo_reset(st); ed_sel_clear(st);
        st->dirty = 0;
        st->path[0]=0; st->has_path = 0;
        st->diag_dirty = 1;
        ed_set_status(st, "Error Finding File");
        return -1;
    }

    ed_reindex(st);
    ed_reset_view(st);
    ed_undo_reset(st);
    ed_sel_clear(st);
    st->dirty = 0;
    ed_strcpy(st->path, ED_PATH_MAX, realpath);
    st->has_path = 1;
    st->diag_dirty = 1;
    ed_set_status(st, "opened");
    return 0;
}

static void ed_save(EdState *st) {
    if (!g_root_fs) { ed_set_status(st, "no filesystem"); return; }

    if (!st->has_path || !st->path[0]) {
         
        ed_browse_begin(st);
        ed_set_status(st, "pick a name to save as");
        return;
    }

    UINT32 dc = FSB_ROOT;
    char leaf[FAT32_NAME_MAX], dircase[ED_PATH_MAX];
    if (fsb_resolve(g_root_fs, st->path, &dc, leaf, sizeof(leaf),
                    dircase, sizeof(dircase)) != 0) {
        ed_set_status(st, "bad path");
        return;
    }

     
    if (fat32_write_file(g_root_fs, dc, leaf, st->buf, (UINT32)st->len) != 0) {
        ed_set_status(st, "write failed");
        return;
    }
    st->dirty = 0;
    ed_set_status(st, "saved");
}

 

static void ed_tab_cpy_path(EdTab *t, const char *path, int has_path) {
    ed_strcpy(t->path, ED_PATH_MAX, path);
    t->has_path = has_path;
}

 
static void ed_tab_leave(EdState *st) {
    if (st->cur_tab < 0 || st->cur_tab >= ED_MAX_TABS) return;
    EdTab *t = &st->tabs[st->cur_tab];
    t->cx = st->cx; t->cy = st->cy; t->top = st->top; t->left = st->left;
    t->dirty = st->dirty;
    ed_tab_cpy_path(t, st->path, st->has_path);

    if (st->dirty && st->buf && st->len >= 0) {
        if (!t->saved) t->saved = kzalloc(ED_BUF_MAX + 1);
        if (t->saved) {
            for (int i = 0; i < st->len; i++) t->saved[i] = st->buf[i];
            t->saved[st->len] = 0;
            t->saved_len = st->len;
        }
    } else if (t->saved) {
        kfree(t->saved);
        t->saved = 0;
        t->saved_len = 0;
    }
}

 
static void ed_tab_enter(EdState *st, int idx) {
    if (idx < 0 || idx >= ED_MAX_TABS) return;
    EdTab *t = &st->tabs[idx];
    st->cur_tab = idx;

     
    ed_undo_reset(st);

    if (t->saved) {
        int n = t->saved_len;
        if (n > ED_BUF_MAX) n = ED_BUF_MAX;
        for (int i = 0; i < n; i++) st->buf[i] = t->saved[i];
        st->buf[n] = 0;
        st->len = n;
        kfree(t->saved);
        t->saved = 0;
        t->saved_len = 0;
        ed_strcpy(st->path, ED_PATH_MAX, t->path);
        st->has_path = t->has_path;
        st->dirty = t->dirty;
        ed_reindex(st);
        st->cx = t->cx; st->cy = t->cy; st->top = t->top; st->left = t->left;
        ed_clamp(st);
        ed_sel_clear(st);
        st->diag_dirty = 1;
        return;
    }

     
    if (t->has_path && t->path[0]) {
        ed_open(st, t->path);
    } else {
        st->len = 0;
        st->buf[0] = 0;
        st->has_path = 0;
        st->path[0] = 0;
        st->dirty = 0;
        ed_reindex(st);
        ed_sel_clear(st);
    }
    st->cx = t->cx; st->cy = t->cy; st->top = t->top; st->left = t->left;
    ed_clamp(st);
}

 
static void ed_tab_switch(EdState *st, int idx) {
    if (idx < 0 || idx >= st->n_tabs) return;
    if (idx == st->cur_tab) return;
    ed_tab_leave(st);
    ed_tab_enter(st, idx);
}

/* The tab holding `path`, or -1. */
static int ed_tab_find(EdState *st, const char *path) {
    for (int i = 0; i < st->n_tabs; i++) {
        if (!st->tabs[i].used) continue;
        if (fsb_ieq(st->tabs[i].path, path)) return i;
    }
    return -1;
}

 
static void ed_tab_open(EdState *st, const char *path) {
    int idx = ed_tab_find(st, path);
    if (idx >= 0) { ed_tab_switch(st, idx); return; }

    if (st->n_tabs >= ED_MAX_TABS) {
         
        int victim = -1;
        for (int i = 0; i < st->n_tabs; i++)
            if (i != st->cur_tab && !st->tabs[i].dirty) { victim = i; break; }
        if (victim < 0) {
            ed_set_status(st, "too many files open");
            return;
        }
        if (st->tabs[victim].saved) { kfree(st->tabs[victim].saved); st->tabs[victim].saved = 0; }
        st->tabs[victim].has_path = 0;
        st->tabs[victim].path[0] = 0;
        st->tabs[victim].dirty = 0;
        idx = victim;
    } else {
        idx = st->n_tabs++;
        st->tabs[idx].used = 1;
        st->tabs[idx].has_path = 0;
        st->tabs[idx].path[0] = 0;
        st->tabs[idx].dirty = 0;
    }

     
    if (idx != st->cur_tab) ed_tab_leave(st);
    st->cur_tab = idx;
    ed_undo_reset(st);
    ed_sel_clear(st);
    ed_reset_view(st);
    if (ed_open(st, path) != 0) ed_set_status(st, "open failed");
    ed_tab_cpy_path(&st->tabs[idx], st->path, st->has_path);
    st->tabs[idx].dirty = st->dirty;
    st->diag_dirty = 1;

     
    if (st->ft && st->has_path && st->path[0]) {
        char full[ED_PATH_MAX + 2];
        full[0] = '/';
        int k = 0;
        while (st->path[k] && k < ED_PATH_MAX - 1) { full[k + 1] = st->path[k]; k++; }
        full[k + 1] = 0;
        ft_select_path(st->ft, full);
    }
}

 
static void ed_tab_close(EdState *st, int idx) {
    if (idx < 0 || idx >= st->n_tabs) return;
    if (st->n_tabs <= 1) {
        ed_set_status(st, "the last file stays open");
        return;
    }
    if (st->tabs[idx].saved) { kfree(st->tabs[idx].saved); st->tabs[idx].saved = 0; }
    if (idx == st->cur_tab) {
         
        int next = (idx + 1 < st->n_tabs) ? idx + 1 : idx - 1;
        for (int i = idx; i < st->n_tabs - 1; i++) st->tabs[i] = st->tabs[i + 1];
        st->n_tabs--;
        st->tabs[st->n_tabs].used = 0;
        st->tabs[st->n_tabs].saved = 0;
        st->cur_tab = -1;
        ed_tab_enter(st, next < st->n_tabs ? next : 0);
        return;
    }
    for (int i = idx; i < st->n_tabs - 1; i++) st->tabs[i] = st->tabs[i + 1];
    st->n_tabs--;
    st->tabs[st->n_tabs].used = 0;
    st->tabs[st->n_tabs].saved = 0;
    if (st->cur_tab > idx) st->cur_tab--;
}

 

static void ed_browse_reload(EdState *st) {
    if (!st->b_ents) {
        st->b_ents = kzalloc((UINTN)ED_MAX_ENTS * sizeof(Fat32Entry));
        if (!st->b_ents) { st->b_n = 0; return; }
    }
    st->b_n = fsb_list(g_root_fs, st->b_dir, st->b_ents, ED_MAX_ENTS);
    if (st->b_n < 0) st->b_n = 0;
    if (st->b_sel >= st->b_n) st->b_sel = st->b_n - 1;
    if (st->b_sel < 0) st->b_sel = 0;
}

 
static int ed_browse_visible(EdState *st, int i) {
    if (!st->b_filter_on || !st->b_filter[0]) return 1;
    const char *n = st->b_ents[i].name;
    for (int k = 0; st->b_filter[k] && n[k]; k++) {
        char a = st->b_filter[k], b = n[k];
        if (a >= 'a' && a <= 'z') a = (char)(a - 'a' + 'A');
        if (b >= 'a' && b <= 'z') b = (char)(b - 'a' + 'A');
        if (a != b) return 0;
    }
    return st->b_filter[0] == 0;
}

 
static void ed_browse_move(EdState *st, int dir) {
    if (st->b_n <= 0) return;
    int i = st->b_sel;
    for (int step = 0; step < st->b_n; step++) {
        i += dir;
        if (i < 0) i = st->b_n - 1;
        if (i >= st->b_n) i = 0;
        if (ed_browse_visible(st, i)) { st->b_sel = i; return; }
    }
}

static void ed_browse_begin(EdState *st) {
     
    UINT32 dir = FSB_ROOT;
    char leaf[FAT32_NAME_MAX], dircase[ED_PATH_MAX];
    if (st->has_path && st->path[0] &&
        fsb_resolve(g_root_fs, st->path, &dir, leaf, sizeof(leaf),
                    dircase, sizeof(dircase)) == 0) {
        st->b_dir = dir;
        ed_strcpy(st->b_path, ED_PATH_MAX, dircase);
    } else {
        st->b_dir = FSB_ROOT;
        st->b_path[0] = 0;
    }
    st->b_sel = 0;
    st->b_filter[0] = 0;
    st->b_filter_on = 0;
    st->b_msg[0] = 0;
    ed_browse_reload(st);
     
    if (st->has_path) {
        UINT32 d2 = FSB_ROOT; char l2[FAT32_NAME_MAX], dc2[ED_PATH_MAX];
        if (fsb_resolve(g_root_fs, st->path, &d2, l2, sizeof(l2), dc2, sizeof(dc2)) == 0)
            for (int i = 0; i < st->b_n; i++)
                if (fsb_ieq(st->b_ents[i].name, l2)) { st->b_sel = i; break; }
    }
    st->cmd_active = 1;
    st->mode = 2;
    ed_set_status(st, "Enter open   Tab path   Esc cancel");
}

 
static void ed_browse_commit(EdState *st) {
    if (st->b_n <= 0 || st->b_sel < 0 || st->b_sel >= st->b_n) return;
    Fat32Entry *e = &st->b_ents[st->b_sel];
    if (fsb_is_dir(e)) {
        st->b_dir = e->first_cluster;
        fsb_join(st->b_path, ED_PATH_MAX, st->b_path, e->name);
        st->b_sel = 0;
        st->b_top = 0;
        ed_browse_reload(st);
        return;
    }
    char path[ED_PATH_MAX];
    fsb_join(path, ED_PATH_MAX, st->b_path, e->name);
    st->cmd_active = 0;
    st->mode = 0;
    ed_tab_open(st, path);
}

 
static void ed_browse_up(EdState *st) {
    if (!st->b_path[0]) {
        st->b_msg[0] = 0;
        ed_set_status(st, "already at the root");
        return;
    }
    char leaf[FAT32_NAME_MAX], dircase[ED_PATH_MAX];
    UINT32 dir = FSB_ROOT;
    if (fsb_resolve(g_root_fs, st->b_path, &dir, leaf, sizeof(leaf),
                    dircase, sizeof(dircase)) != 0) {
        ed_set_status(st, "cannot go up from here");
        return;
    }
    char parent[ED_PATH_MAX];
    fsb_parent(st->b_path, parent, ED_PATH_MAX);
    UINT32 pdir = FSB_ROOT;
    char pleaf[FAT32_NAME_MAX], pdc[ED_PATH_MAX];
    fsb_resolve(g_root_fs, parent, &pdir, pleaf, sizeof(pleaf), pdc, sizeof(pdc));
    st->b_dir = pdir;
    ed_strcpy(st->b_path, ED_PATH_MAX, pdc);
    st->b_sel = 0;
    st->b_filter[0] = 0;
    st->b_filter_on = 0;
    ed_browse_reload(st);
     
    if (leaf[0])
        for (int i = 0; i < st->b_n; i++)
            if (fsb_ieq(st->b_ents[i].name, leaf)) { st->b_sel = i; break; }
}

static void ed_cmd_begin(EdState *st) { ed_browse_begin(st); }

static void ed_cmd_cancel(EdState *st) {
    st->cmd_active = 0;
    st->mode = 0;
    st->cmd_len = 0;
    st->cmd[0] = 0;
    ed_set_status(st, "");
}

static void ed_cmd_commit(EdState *st) {
    if (st->cmd_len == 0) { ed_cmd_cancel(st); return; }
    st->cmd[st->cmd_len] = 0;
    int rc = 0;
    char path[ED_PATH_MAX];
    ed_strcpy(path, ED_PATH_MAX, st->cmd);
    st->cmd_active = 0;
    st->mode = 0;
    st->cmd_len = 0;
    st->cmd[0] = 0;
    ed_tab_open(st, path);
    (void)rc;
}

 

static void ed_layout(EdState *st, int cx, int cy, int cw, int chh, EdGeom *g) {
    g->cx = cx; g->cy = cy; g->cw = cw; g->ch = chh;

     
    int cell = (CH + st->spacing) * st->scale;
     
    if (cell < 4) cell = 4;
    g->cell  = cell;
    g->scale = st->scale;

    g->tabrow_y = cy;
    g->crumb_y  = cy + ED_TABROW_H;
    g->body_y0  = cy + ED_TABROW_H + ED_CRUMB_H;
    g->status_y = cy + chh - ED_STATUS_H;

    int term_h = st->show_term ? st->term_h : 0;
    int room = g->status_y - g->body_y0 - 40;
    if (term_h > room) term_h = room > 0 ? room : 0;
    if (term_h < 0) term_h = 0;
    g->term_y1 = g->status_y;
    g->term_y0 = g->term_y1 - term_h;
    g->body_y1 = g->term_y0;

    g->tree_w = (st->show_tree && st->ft) ? st->tree_w : 0;
    g->text_x = cx + g->tree_w;

     
    int digits = 1;
    for (int v = st->nlines; v >= 10; v /= 10) digits++;
    g->gut = (digits + 1) * cell + 6;
    g->x0   = g->text_x + g->gut + 6;
    g->y0   = g->body_y0 + 2;

    int avail_w = (cx + cw) - g->x0 - 6;
    if (avail_w < 0) avail_w = 0;
    g->cols = avail_w / cell;
    if (g->cols < 1) g->cols = 1;

    int avail_h = g->body_y1 - g->y0 - 2;
    g->rows = avail_h / cell;
    if (g->rows < 1) g->rows = 1;
}

 

static void editor_open(Window *w) {
    EdState *st = (EdState *)w->state;
    if (!st) return;

    st->buf     = kzalloc(ED_BUF_MAX + 1);
    st->line_off = kzalloc((UINTN)(ED_MAX_LINES + 1) * sizeof(int));
    st->line_st  = kzalloc((UINTN)(ED_MAX_LINES + 1));
    st->ents     = kzalloc((UINTN)ED_MAX_ENTS * sizeof(Fat32Entry));
    st->undo     = kzalloc((UINTN)ED_UNDO_MAX * sizeof(EdUndo));
    st->undo_cap = ED_UNDO_MAX;
    st->undo_n = st->redo_n = 0;
    st->sel_anchor = st->sel_head = 0;
    st->selecting = 0;
    st->find_active = 0;
    st->find[0] = 0;
    st->find_len = 0;
    st->tab = ED_TAB_CODE;
     
     
    st->spacing = 0;          /* cell 9 at scale 1 */
    st->scale = 1;             
    st->ft = (FileTree *)kzalloc(sizeof(FileTree));
    st->dv = (DvView *)kzalloc(sizeof(DvView));
    st->term = (EdTerm *)kzalloc(sizeof(EdTerm));
    if (st->ft) {
        st->ft->n = 0; st->ft->cur = 0; st->ft->top = 0; st->ft->view = 0;
        st->ft->dir[0] = 0;
        ft_build(st->ft, "");
    }
    if (st->term) ed_term_init(st->term);
    st->show_tree = 1;
     
    st->tree_w = 170;
    st->tree_drag = -1;
    st->tree_focus = 0;
    st->show_term = 1;
     
    st->term_h = 120;
    st->term_focus = 0;
    st->n_tabs = 0;
    st->cur_tab = -1;
    st->crumb_n = 0;
    for (int i = 0; i < ED_TAB_N; i++) st->tab_hit[i] = (Rect){0,0,0,0,i};
    for (int i = 0; i < ED_MAX_TABS; i++) {
        st->ftab_hit[i] = (Rect){0,0,0,0,i};
        st->ftab_close[i] = (Rect){0,0,0,0,i};
    }

     
    st->show_status = 1;
    if (!st->buf || !st->line_off || !st->line_st || !st->ents || !st->undo) {
        if (st->buf)      kfree(st->buf);
        if (st->line_off) kfree(st->line_off);
        if (st->line_st)  kfree(st->line_st);
        if (st->ents)     kfree(st->ents);
        if (st->undo)     kfree(st->undo);
        st->buf = 0; st->line_off = 0; st->line_st = 0; st->ents = 0; st->undo = 0;
        ed_set_status(st, "out of memory");
        return;
    }

    st->len = 0;
    st->nlines = 0;
    st->cmd_active = 0;
    st->cmd_len = 0;
    st->cmd[0] = 0;
    st->mode = 0;
    st->b_dir = FSB_ROOT;
    st->b_path[0] = 0;
    st->b_n = 0;
    st->b_sel = 0;
    st->b_top = 0;
    st->b_filter[0] = 0;
    st->b_filter_on = 0;
    st->b_msg[0] = 0;
    st->path[0] = 0;
    st->has_path = 0;
    st->status[0] = 0;
    st->view_rows = 20;
    st->blink = 0;
    st->want_blink = 1;
    st->diag_errors = 0;
    st->diag_warnings = 0;
    st->diag_dirty = 0;
    ed_reset_view(st);
    ed_reindex(st);

     
    char want[APP_HANDOFF_MAX];
    if (app_handoff_take(want, sizeof(want))) {
        ed_tab_open(st, want);           
        return;
    }

     
    st->n_tabs = 1;
    st->tabs[0].used = 1;
    st->cur_tab = 0;

    ed_set_status(st, "Ctrl+O open   Ctrl+S save   Ctrl+` terminal");
}

static void editor_close(Window *w) {
    EdState *st = (EdState *)w->state;
    if (!st) return;
    if (st->buf)      kfree(st->buf);
    if (st->line_off) kfree(st->line_off);
    if (st->line_st)  kfree(st->line_st);
    if (st->ft)       kfree(st->ft);
    if (st->dv)       kfree(st->dv);
    if (st->term)     kfree(st->term);
    if (st->ents)     kfree(st->ents);
    if (st->b_ents)   kfree(st->b_ents);
    if (st->undo)     { ed_undo_reset(st); kfree(st->undo); }
    for (int i = 0; i < ED_MAX_TABS; i++)
        if (st->tabs[i].saved) kfree(st->tabs[i].saved);
    st->buf = 0; st->line_off = 0; st->line_st = 0; st->ents = 0;
    st->b_ents = 0; st->undo = 0;
    st->ft = 0; st->dv = 0; st->term = 0;
    st->b_n = 0; st->b_sel = 0; st->mode = 0;
    st->len = st->nlines = 0;
}

 
static void ed_diag_update(EdState *st) {
    int lang = edlex_lang_for(st->path);
    edlex_diagnose(st->buf, st->len, lang, &st->diag_errors, &st->diag_warnings);
    st->diag_dirty = 0;
    
}

/* Count the diagnostics, if it is time to.
 *
 * The limit is wall-clock rather than a keystroke count, and the reason is
 * that the editor only REDRAWS when something has changed. A count of
 * keystrokes would never reach its threshold on a file that was opened and
 * then left alone -- the redraw that showed the file would be the only one,
 * and the counters would sit at zero until the user happened to press
 * something.
 *
 * The TSC is the clock: there is no timer the GUI thread can wait on, and
 * rdtsc is already used for the double-click. */
static void ed_diag_maybe(EdState *st) {
    if (!st->diag_dirty || !st->buf) return;
    UINT32 lo = 0, hi = 0;
    __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
    UINT64 now = ((UINT64)hi << 32) | lo;
    if (now - st->diag_last < 750000000ULL) return;   /* ~250 ms at 3 GHz */
    ed_diag_update(st);
    st->diag_last = now;
}

static void editor_tick(Window *w) {
    EdState *st = (EdState *)w->state;
    if (!st || !st->buf) return;
     
    if (++st->blink < 30) return;
    st->blink = 0;
    st->want_blink = !st->want_blink;
}

 
static unsigned char g_tok[EDLEX_LINE_MAX];

 
static void ed_itoa(char *out, int v) {
    char rev[12];
    int n = 0;
    if (v < 0) { out[0] = '-'; v = -v; out++; }
    if (!v) { out[0] = '0'; out[1] = 0; return; }
    while (v) { rev[n++] = (char)('0' + v % 10); v /= 10; }
    for (int i = 0; i < n; i++) out[i] = rev[n - 1 - i];
    out[n] = 0;
}

 
static void ed_draw_italic_char(char c, int x, int y, UINT32 col) {
    const UINT8 *g = font8x8_get(c);
    for (int row = 0; row < FONT_H; row++) {
        int off = (FONT_H - 1 - row) / 3;      /* 0 at the foot, 2 at the top */
        for (int colx = 0; colx < FONT_W; colx++) {
            if (g[row] & (1 << colx))
                gfx_put_pixel(x + colx + off, y + row, col);
        }
    }
}

static void ed_draw_italic(const char *s, int x, int y, UINT32 col) {
    int cx = x;
    for (; *s; s++) {
        ed_draw_italic_char(*s, cx, y, col);
        cx += FONT_ADV;
    }
}

 
static void ed_paint_range(EdState *st, int line, int from, int to,
                           int x0, int left0, int y, const EdPalette *pal,
                           int scale, int cell) {
    int len = ed_line_len(st, line);
    if (from < 0) from = 0;
    if (to > len) to = len;
    if (to <= from) return;

     
    unsigned int carry_out = 0;
    edlex_line(st->buf + st->line_off[line], len,
               edlex_lang_for(st->path),
               st->line_st ? st->line_st[line] : 0u,
               g_tok, &carry_out);

    for (int i = from; i < to; i++) {
        char ch = st->buf[st->line_off[line] + i];
        if (ch == '\t') ch = ' ';
        UINT32 col = (UINT32)edlex_colour(g_tok[i], pal);
        int x = x0 + (i - left0) * cell;
        if (scale == 1) gfx_draw_char(ch, x, y, col);
        else            gfx_draw_char_scaled(ch, x, y, scale, col);
    }
}

 
static int ed_col_is_match(EdState *st, int line, int i, int *run_start) {
    if (st->find_len <= 0) return 0;
    int len = ed_line_len(st, line);
    int base = st->line_off[line];
    for (int k = 0; k + st->find_len <= len; k++) {
        if (i < k || i >= k + st->find_len) continue;
        int hit = 1;
        for (int j = 0; j < st->find_len; j++) {
            char a = st->buf[base + k + j], b = st->find[j];
            if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
            if (a != b) { hit = 0; break; }
        }
        if (hit) { *run_start = k; return 1; }
    }
    return 0;
}

 
static void ed_tree_draw(EdState *st, int cx, int cy, int cw, int chh,
                         const EdColors *C) {
    FileTree *ft = st->ft;
    if (!ft) return;

    gfx_fill_rect(cx, cy, cw, chh, C->tree_bg);
     
    gfx_fill_rect(cx + cw - 1, cy, 1, chh, C->strip_bg);

    int row_h = ED_TREE_ROW;
    int rows_fit = chh / row_h;
    if (rows_fit < 1) rows_fit = 1;
    ft->view = rows_fit;
    ft_scroll_to(ft, ft->cur);

    for (int r = 0; r < rows_fit; r++) {
        int i = ft->top + r;
        if (i >= ft->n) break;
        int ry = cy + r * row_h;
        int on = (i == ft->cur);
        int depth = ft->rows[i].depth;

         
        if (on) gfx_fill_rect(cx, ry, cw - 1, row_h, C->tree_sel);

         
        for (int g = 0; g < depth; g++) {
            int gx = cx + 8 + g * 9;
            if (gx < cx + cw - 4) gfx_fill_rect(gx, ry, 1, row_h, C->strip_bg);
        }

        int tx = cx + 8 + depth * 9;

         
        if (ft->rows[i].is_dir) {
            int ex = tx + 3, ey = ry + row_h / 2;
            UINT32 mc = on ? C->bg : C->dim;
            if (ft->nodes[ft->rows[i].node].expanded) {
                /* pointing down */
                gfx_fill_rect(ex - 3, ey - 1, 7, 1, mc);
                gfx_fill_rect(ex - 2, ey, 5, 1, mc);
                gfx_fill_rect(ex - 1, ey + 1, 3, 1, mc);
            } else {
                /* pointing right */
                gfx_fill_rect(ex - 1, ey - 3, 1, 7, mc);
                gfx_fill_rect(ex, ey - 2, 1, 5, mc);
                gfx_fill_rect(ex + 1, ey - 1, 1, 3, mc);
            }
            tx += 9;
        }

         
        UINT32 ic = on ? C->bg : C->dim;
        if (ft->rows[i].is_dir)
            icon_draw(ICON_FOLDER, tx + 4, ry + row_h / 2, 9, ic, ic);
        else
            icon_draw(ICON_DOC, tx + 4, ry + row_h / 2, 7, ic, ic);
        tx += 11;

        gfx_draw_string(ft->rows[i].name, tx, ry + 2, on ? C->bg : C->fg);
    }

     
    if (ft->n == 0) {
        gfx_draw_string("empty", cx + 8, cy + 4, C->dim);
    } else {
        char buf[16];
        ed_itoa(buf, ft->n);
        gfx_draw_string(buf, cx + cw - 8 - gfx_string_width(buf, 1),
                        cy + chh - 12, C->dim);
    }
}

/* ---- the file tab strip ---- */
static void ed_tabs_draw(EdState *st, int cx, int cy, int cw, const EdColors *C) {
    gfx_fill_rect(cx, cy, cw, ED_TABROW_H, C->strip_bg);

    int x = cx;
    for (int i = 0; i < st->n_tabs; i++) {
        EdTab *t = &st->tabs[i];
        int active = (i == st->cur_tab);
        const char *name = (t->has_path && t->path[0])
                         ? ed_base_name(t->path) : "(untitled)";
        int w = gfx_string_width(name, ED_UI_SCALE) + 34;
        if (t->dirty) w += 8;
        Rect r = { x, cy, w, ED_TABROW_H, i };

         
        gfx_fill_rect(r.x, r.y, r.w, r.h, active ? C->tab_active : C->tab_bg);
        if (active) gfx_fill_rect(r.x, r.y + r.h - 2, r.w, 2, C->accent);

        icon_draw(ICON_DOC, r.x + 11, r.y + ED_TABROW_H / 2, 8,
                  active ? C->accent : C->dim, C->accent);

         
        if (active) ed_draw_italic(name, r.x + 20, r.y + 6, C->fg);
        else       gfx_draw_string(name, r.x + 20, r.y + 6, C->dim);

        if (t->dirty) {
            gfx_draw_string("*", r.x + 20 + gfx_string_width(name, ED_UI_SCALE) + 4,
                            r.y + 6, C->warn);
        }

         
        if (active) {
            int bx = r.x + r.w - 12, by = r.y + ED_TABROW_H / 2 - 3;
            gfx_fill_rect(bx, by, 7, 1, C->dim);
            gfx_fill_rect(bx + 1, by + 1, 5, 1, C->dim);
            gfx_fill_rect(bx + 2, by + 2, 3, 1, C->dim);
            gfx_fill_rect(bx + 3, by + 3, 1, 1, C->dim);
            st->ftab_close[i] = (Rect){ bx - 3, by - 3, 13, 13, i };
        } else {
            st->ftab_close[i] = (Rect){0,0,0,0,i};
        }
        st->ftab_hit[i] = r;
        x += w + 1;
    }
}

/* ---- the breadcrumb ---- */
static void ed_crumb_draw(EdState *st, int cx, int cy, int cw, const EdColors *C) {
    gfx_fill_rect(cx, cy, cw, ED_CRUMB_H, C->crumb_bg);
    st->crumb_n = 0;

    if (!st->has_path || !st->path[0]) {
        gfx_draw_string("(untitled)", cx + 8, cy + 4, C->dim);
        return;
    }

     
    int x = cx + 8;
    const char *p = st->path;
    int last = 1;
     
    for (const char *q = p; *q; q++) if (*q == '/') last = 0;

    while (*p && st->crumb_n < 8) {
        const char *e = p;
        while (*e && *e != '/') e++;
        int len = (int)(e - p);
        int is_last = (*e == 0);

        UINT32 col = is_last ? C->fg : C->dim;
        if (len > 0) {
             
            int sx = x;
            for (int i = 0; i < len; i++) {
                char c = p[i];
                gfx_draw_char(c, sx, cy + 4, col);
                sx += FONT_ADV;
            }
            if (st->crumb_n < 8)
                st->crumb_hit[st->crumb_n++] = (Rect){ x, cy, sx - x, ED_CRUMB_H, 0 };
            x = sx;
        }
        if (!is_last) {
            gfx_draw_string(" / ", x, cy + 4, C->dim);
            x += 3 * FONT_ADV;
        }
        p = e;
        while (*p == '/') p++;
    }
    (void)last;
}

 
static void ed_disasm_draw(EdState *st, int cx, int cy, int cw, int chh,
                            const EdColors *C) {
    DvView *v = st->dv;
    if (!v) return;

     
    char want[DV_PATH_MAX];
    want[0] = 0;
    int k = 0;                        
    if (st->ft && st->ft->n > 0 && st->ft->cur < st->ft->n) {
        FtRow *r = &st->ft->rows[st->ft->cur];
        if (st->ft->dir[0]) {
            while (st->ft->dir[k] && k < DV_PATH_MAX - 12) { want[k] = st->ft->dir[k]; k++; }
            if (k && want[k-1] != '/') want[k++] = '/';
        }
        int j = 0;
        while (r->name[j] && k < DV_PATH_MAX - 1) { want[k++] = r->name[j++]; }
        want[k] = 0;
    }

     
    int need = (want[0] != 0);
    int same = 0;
    { int i = 0; while (want[i] && v->path[i] && want[i] == v->path[i]) i++;
      same = (!want[i] && !v->path[i]); }
    if (need && !same) {
        int oor = 0;
        dv_load(v, want, &oor);
    }

    int cell = 12;
    int x0 = cx + 12;
    int aw = cw - 24;
    if (aw < 40) aw = 40;

     
    int off_x = x0;
    int byt_x = x0 + cell * 10;
    int txt_x = byt_x + cell * 19;

    /* Header */
    gfx_draw_string("offset",  off_x, cy + 2, C->dim);
    gfx_draw_string("bytes",   byt_x, cy + 2, C->dim);
    gfx_draw_string("disasm",  txt_x, cy + 2, C->dim);

    int rows_fit = (chh - 26) / cell;
    if (rows_fit < 1) rows_fit = 1;
    v->view = rows_fit;
    dv_scroll_to(v, v->cur);

    if (v->n == 0) {
        const char *why = want[0]
            ? "select a file in the tree to disassemble it"
            : "the tree is empty -- pick a directory on the left";
        gfx_draw_string(why, x0, cy + cell * 2, C->dim);
        return;
    }

    for (int r = 0; r < rows_fit; r++) {
        int i = v->top + r;
        if (i >= v->n) break;
        DvRow *row = &v->rows[i];
        int ry = cy + cell + r * cell;
        int on = (i == v->cur);
        if (on) gfx_fill_rect(x0 - 6, ry, aw + 6, cell, C->sel);

        char ob[12];
        ed_itoa(ob, (int)row->addr);
        gfx_draw_string(ob, off_x, ry, on ? C->fg : C->dim);

        int nb = row->len;
        if (nb > 12) nb = 12;
        for (int b = 0; b < nb; b++) {
            static const char HEX[] = "0123456789ABCDEF";
            char pair[3];
            pair[0] = HEX[(row->bytes[b] >> 4) & 0xF];
            pair[1] = HEX[row->bytes[b] & 0xF];
            pair[2] = 0;
            gfx_draw_string(pair, byt_x + b * (cell * 2 - 2), ry, on ? C->fg : C->dim);
        }

        gfx_draw_string(row->text, txt_x, ry, on ? C->accent : C->fg);
    }

     
    char cnt[40];
    k = 0;                           
    char tmp[12];
    ed_itoa(tmp, v->n);
    int t = 0; while (tmp[t]) { cnt[k++] = tmp[t++]; }
    cnt[k++] = ' '; cnt[k++] = 'i'; cnt[k++] = 'n'; cnt[k++] = 's';
    cnt[k++] = 't'; cnt[k++] = 'r'; cnt[k++] = 'u'; cnt[k++] = 'c';
    cnt[k++] = 't'; cnt[k++] = 'i'; cnt[k++] = 'o'; cnt[k++] = 'n';
    cnt[k++] = 's'; cnt[k] = 0;
    gfx_draw_string(cnt, x0, cy + chh - 14, C->dim);
    if (v->n >= DV_ROWS_MAX) {
        gfx_draw_string("(truncated)", x0 + gfx_string_width(cnt, 1) + 12,
                        cy + chh - 14, C->dim);
    }
}

/* ---- the status bar ---- */
static void ed_status_draw(EdState *st, int cx, int cy, int cw, const EdColors *C) {
    gfx_fill_rect(cx, cy, cw, ED_STATUS_H, C->bar_bg);

    int x = cx + 8;
    const char *name = (st->has_path && st->path[0])
                     ? ed_base_name(st->path) : "(untitled)";
    gfx_draw_string(name, x, cy + 5, C->dim);
    x += gfx_string_width(name, 1) + 8;
    if (st->dirty) {
        gfx_draw_string("*", x, cy + 5, C->warn);
        x += 10;
    }
    if (st->status[0]) {
        gfx_draw_string(st->status, x, cy + 5, C->dim);
    }

     
    char buf[32];
    int rx = cx + cw - 8;

    /* L:C, at the very right. */
    char pos[24];
    int p = 0;
    ed_itoa(buf, st->cy + 1);
    for (const char *t = buf; *t; t++) pos[p++] = *t;
    pos[p++] = ':';
    ed_itoa(buf, st->cx + 1);
    for (const char *t = buf; *t; t++) pos[p++] = *t;
    pos[p] = 0;
    rx -= gfx_string_width(pos, 1);
    gfx_draw_string(pos, rx, cy + 5, C->fg);

     
    rx -= 14;
    if (st->diag_errors > 0 || st->diag_warnings > 0) {
        char d[40];
        int q = 0;
        ed_itoa(buf, st->diag_errors);
        for (const char *t = buf; *t; t++) d[q++] = *t;
        d[q++] = ' '; d[q++] = 'e'; d[q++] = 'r'; d[q++] = 'r';
        d[q++] = 'o'; d[q++] = 'r'; d[q++] = 's';
        d[q++] = ' '; d[q++] = '/'; d[q++] = ' ';
        ed_itoa(buf, st->diag_warnings);
        for (const char *t = buf; *t; t++) d[q++] = *t;
        d[q++] = ' '; d[q++] = 'w'; d[q++] = 'a'; d[q++] = 'r';
        d[q++] = 'n'; d[q++] = 'i'; d[q++] = 'n'; d[q++] = 'g';
        d[q++] = 's'; d[q] = 0;
        rx -= gfx_string_width(d, 1);
        gfx_draw_string(d, rx, cy + 5,
                        st->diag_errors ? C->warn : C->dim);
    } else {
        const char *np = "no problems";
        rx -= gfx_string_width(np, 1);
        gfx_draw_string(np, rx, cy + 5, C->dim);
    }

    /* The word-wrap toggle. */
    rx -= 14;
    const char *wrap = st->wrap ? "wrap" : "no wrap";
    rx -= gfx_string_width(wrap, 1);
    gfx_draw_string(wrap, rx, cy + 5, st->wrap ? C->accent : C->dim);

     
    const char *lang = edlex_lang_name(edlex_lang_for(st->path));
    rx -= 14;
    rx -= gfx_string_width(lang, 1);
    gfx_draw_string(lang, rx, cy + 5, C->accent);
}

 

static void editor_draw(Window *w, int cx, int cy, int cw, int chh) {
    EdState *st = (EdState *)w->state;
    if (!st || !st->buf) return;

    const Theme *T = theme_current();
    EdColors C;
    ed_colors(T, &C);

     
    ed_diag_maybe(st);

    EdGeom g;
    ed_layout(st, cx, cy, cw, chh, &g);
    st->geom = g;           /* the hit tests read this back */

    gfx_fill_rect(cx, cy, cw, chh, C.bg);

    /* ---- the zones ---- */
    ed_tabs_draw(st, cx, g.tabrow_y, cw, &C);
    ed_crumb_draw(st, cx, g.crumb_y, cw, &C);

     
    if (g.tree_w > 0 && st->ft)
        ed_tree_draw(st, cx, g.body_y0, g.tree_w, g.body_y1 - g.body_y0, &C);

    int text_x = g.text_x;
    int text_w = (cx + cw) - text_x;

    if (st->tab == ED_TAB_DISASM) {
        ed_disasm_draw(st, text_x, g.body_y0, text_w, g.body_y1 - g.body_y0, &C);
    } else {
        /* the pane */
        gfx_fill_rect(text_x, g.body_y0, text_w, g.body_y1 - g.body_y0, C.bg);
        gfx_fill_rect(text_x, g.body_y0, g.gut, g.body_y1 - g.body_y0, C.gutter_bg);

        int rows = g.rows;
        int cols = g.cols;

         
        if (st->cy < st->top) st->top = st->cy;
        if (st->cy >= st->top + rows) st->top = st->cy - rows + 1;
        if (st->top < 0) st->top = 0;
        if (st->cx < st->left) st->left = st->cx;
        if (st->cx >= st->left + cols) st->left = st->cx - cols + 1;
        if (st->left < 0) st->left = 0;
        st->view_rows = rows;

        for (int r = 0; r < rows; r++) {
            int line = st->top + r;
            if (line >= st->nlines) break;
            int y = g.y0 + r * g.cell;
            int on_cur = (line == st->cy);

             
            if (on_cur)
                gfx_fill_rect(text_x, y - 1, text_w, g.cell, C.line_band);

             
            char num[12], rev[12];
            int n = 0, v = line + 1;
            do { rev[n++] = (char)('0' + v % 10); v /= 10; } while (v);
            for (int i = 0; i < n; i++) num[i] = rev[n - 1 - i];
            num[n] = 0;
            gfx_draw_string(num, text_x + g.gut - 6 - gfx_string_width(num, 1),
                            y + (g.cell - 8) / 2, on_cur ? C.fg : C.dim);

             
            int len = ed_line_len(st, line);
            int start = st->left;
            if (start > len) start = len;
            int count = len - start;
            if (count > cols) count = cols;
            if (count > ED_LINE_MAX) count = ED_LINE_MAX;

             
            if (st->find_len > 0) {
                int lo = ed_sel_lo(st), hi = ed_sel_hi(st);
                int base = st->line_off[line];
                int i = 0;
                while (i < count) {
                    int rs = 0;
                    if (!ed_col_is_match(st, line, start + i, &rs)) { i++; continue; }
                    int re = rs;
                    while (re < len && ed_col_is_match(st, line, re, &rs)) re++;
                    int cur = (lo == base + rs && hi == base + re);
                    int c0 = rs - start, c1 = re - start;
                    if (c1 > 0 && c0 < count) {
                        if (c0 < 0) c0 = 0;
                        if (c1 > count) c1 = count;
                        gfx_fill_rect(g.x0 + c0 * g.cell, y - 1,
                                      (c1 - c0) * g.cell, g.cell + 2,
                                      cur ? C.caret : C.line_band);
                    }
                    i += re - (start + i);
                }
            }

            ed_paint_range(st, line, start, start + count, g.x0, start, y,
                           &C.syn, g.scale, g.cell);
        }

         
        if (st->want_blink && !st->cmd_active) {
            int sr = st->cy - st->top;
            int sc = st->cx - st->left;
            if (sr >= 0 && sr < rows && sc >= 0 && sc < cols) {
                int co = ed_cur_off(st);
                int in_sel = ed_has_sel(st) && co >= ed_sel_lo(st) && co < ed_sel_hi(st);
                gfx_fill_rect(g.x0 + sc * g.cell, g.y0 + sr * g.cell,
                              2, g.cell, in_sel ? C.warn : C.caret);
            }
        }

         
        if (ed_has_sel(st)) {
            int lo = ed_sel_lo(st), hi = ed_sel_hi(st);
            for (int r = 0; r < rows; r++) {
                int line = st->top + r;
                if (line >= st->nlines) break;
                int y = g.y0 + r * g.cell;
                int row_lo = st->line_off[line];
                int row_hi = row_lo + ed_line_len(st, line);
                int a = lo > row_lo ? lo : row_lo;
                int b = hi < row_hi ? hi : row_hi;
                if (b <= a) continue;
                int c0 = a - row_lo - st->left;
                int c1 = b - row_lo - st->left;
                if (c1 <= 0 || c0 >= cols) continue;
                if (c0 < 0) c0 = 0;
                if (c1 > cols) c1 = cols;
                gfx_fill_rect(g.x0 + c0 * g.cell, y - 1,
                              (c1 - c0) * g.cell, g.cell + 2, C.sel);
                 
                ed_paint_range(st, line, st->left + c0, st->left + c1,
                               g.x0, st->left, y, &C.syn, g.scale, g.cell);
            }
        }
    }

    /* ---- the terminal panel ---- */
    if (st->show_term && st->term && g.term_y1 > g.term_y0) {
        ed_term_draw(st->term, cx, g.term_y0, cw, g.term_y1 - g.term_y0,
                     C.term_bg, C.fg, C.dim, C.accent);
    }

    /* ---- the status bar ---- */
    if (st->show_status)
        ed_status_draw(st, cx, g.status_y, cw, &C);

     
    int cmd_h = st->cmd_active ? 20 : 0;
    if (cmd_h) {
        int by = g.status_y - cmd_h;
        gfx_fill_rect(cx, by, cw, cmd_h, C.bar_bg);
        gfx_draw_string(">", cx + 6, by + 6, C.accent);
        gfx_draw_string(st->cmd, cx + 18, by + 6, C.fg);
        if (st->cmd_len)
            gfx_fill_rect(cx + 18 + gfx_string_width(st->cmd, 1), by + 5, 2, CH, C.caret);
    }

    /* ---- find bar ---- */
    if (st->find_active) {
        int fy = g.status_y - 20;
        gfx_fill_rect(cx, fy, cw, 20, C.bar_bg);
        gfx_draw_string("find:", cx + 8, fy + 6, C.accent);
        gfx_draw_string(st->find, cx + 40, fy + 6, C.fg);
        gfx_fill_rect(cx + 40 + gfx_string_width(st->find, 1), fy + 5, 2, CH, C.caret);
    }

     
    if (st->cmd_active && st->mode == 2 && st->b_ents) {
        const UINT32 PANEL = ed_mix(C.bg, C.fg, 10);
        const UINT32 ROW_SEL = C.tree_sel;
        const UINT32 DIR_C  = C.accent;
        const UINT32 MUTED  = C.dim;

        int ph = (chh * 3) / 4;
        if (ph < 120) ph = chh - 40;
        int py = cy + chh - ph;

        gfx_fill_rect(cx, py, cw, ph, PANEL);
        gfx_fill_rect(cx, py, cw, 1, C.bar_bg);

         
        char loc[ED_PATH_MAX + 16];
        int k = 0;
        const char *pre = "Open: ";
        for (const char *t = pre; *t && k < (int)sizeof(loc) - 1; t++) loc[k++] = *t;
        const char *p = st->b_path[0] ? st->b_path : "/";
        for (; *p && k < (int)sizeof(loc) - 2; p++) loc[k++] = *p;
        if (st->b_path[0]) loc[k++] = '/';
        loc[k] = 0;
        gfx_draw_string(loc, cx + 8, py + 6, C.fg);

         
        char info[48];
        int m = 0;
        char nums[12];
        int n = 0, v = st->b_n;
        char rev[12];
        do { rev[n++] = (char)('0' + v % 10); v /= 10; } while (v);
        while (n > 0) nums[m++] = rev[--n];
        nums[m] = 0;
        int q = 0;
        for (const char *t = nums; *t && q < (int)sizeof(info) - 3; t++) info[q++] = *t;
        info[q++] = ' '; info[q++] = 'i'; info[q++] = 't'; info[q++] = 'e';
        info[q++] = 'm'; info[q++] = 's';
        info[q] = 0;
        gfx_draw_string(info, cx + cw - gfx_string_width(info, 1) - 8, py + 6, MUTED);

        int ly = py + 22;
        int lh = CH + 2;
        int rows = (ph - 30) / lh;
        if (rows < 1) rows = 1;

        /* keep the selection on screen */
        if (st->b_sel < st->b_top) st->b_top = st->b_sel;
        if (st->b_sel >= st->b_top + rows) st->b_top = st->b_sel - rows + 1;
        if (st->b_top < 0) st->b_top = 0;

        int shown = 0;
        for (int i = 0; i < st->b_n && shown < rows; i++) {
            if (!ed_browse_visible(st, i)) continue;
            int ry = ly + (i - st->b_top) * lh;
            if (ry < ly) continue;
            int sel = (i == st->b_sel);
            if (sel) gfx_fill_rect(cx + 4, ry - 1, cw - 8, lh, ROW_SEL);

            Fat32Entry *e = &st->b_ents[i];
            UINT32 col = fsb_is_dir(e) ? DIR_C : C.fg;

            /* folder marker, then the name */
            int tx = cx + 12;
            if (fsb_is_dir(e)) {
                gfx_fill_rect(tx, ry + 1, 6, 6, col);
                tx += 11;
            }
            gfx_draw_string(e->name, tx, ry, col);

             
            if (!fsb_is_dir(e)) {
                char sz[24];
                int a = 0;
                UINT32 bytes = e->size;
                char digs[16];
                int dn = 0;
                if (bytes == 0) { digs[dn++] = '0'; }
                while (bytes && dn < 15) { digs[dn++] = (char)('0' + bytes % 10); bytes /= 10; }
                while (dn > 0) sz[a++] = digs[--dn];
                sz[a++] = 'B';
                sz[a] = 0;
                gfx_draw_string(sz, cx + cw - gfx_string_width(sz, 1) - 10, ry, MUTED);
            }
            shown++;
        }

        if (st->b_n == 0) {
            gfx_draw_string(st->b_filter_on ? "no match" : "(empty directory)",
                            cx + 14, ly, MUTED);
        }

         
        char foot[ED_PATH_MAX + 64];
        int f = 0;
        if (st->b_filter_on) {
            const char *q1 = "find: ";
            for (const char *t = q1; *t && f < (int)sizeof(foot) - 1; t++) foot[f++] = *t;
            for (const char *t = st->b_filter; *t && f < (int)sizeof(foot) - 40; t++) foot[f++] = *t;
            foot[f] = 0;
            gfx_draw_string(foot, cx + 12, py + ph - CH - 4, C.accent);
        } else {
            const char *q1 = "Enter open   Bksp up   Tab type a path   Esc cancel";
            for (const char *t = q1; *t && f < (int)sizeof(foot) - 1; t++) foot[f++] = *t;
            foot[f] = 0;
            gfx_draw_string(foot, cx + 12, py + ph - CH - 4, MUTED);
        }
        return;
    }

}

 
static void ed_set_tab(EdState *st, int t);   /* defined below */
static void ed_browse_begin(EdState *st);    /* defined below */

static void ed_menu_open(EdState *st, int x, int y) {
    st->menu_open = 1;
    st->menu_focus = 0;
    st->menu_x = x;
    st->menu_y = y;
     
    int h = QM_N * 20 + 12;
    int ww = 190;
    if (st->menu_x + ww > 1920) st->menu_x = 1920 - ww - 8;
    if (st->menu_y + h > 1000)  st->menu_y = 1000 - h - 8;
    if (st->menu_x < 8) st->menu_x = 8;
    if (st->menu_y < 8) st->menu_y = 8;
}

static void ed_menu_close(EdState *st) { st->menu_open = 0; }

static void ed_menu_run(EdState *st, int which) {
    switch (which) {
         
        case QM_SAVE:       st->cmd_active = 1; st->cmd[0] = 0; st->cmd_len = 0;
                          st->mode = 1; break;
        case QM_OPEN:       ed_browse_begin(st); break;
        case QM_FIND:       st->find_active = 1; st->find[0] = 0; st->find_len = 0; break;
        case QM_DISASM:     ed_set_tab(st, ED_TAB_DISASM); break;
         
        case QM_TERMINAL:   st->show_term = 1; st->term_focus = 1; st->tree_focus = 0;
                          ed_set_status(st, "terminal -- type a command, Enter runs it");
                          break;
        case QM_WORDWRAP:   st->wrap = !st->wrap; break;
        case QM_SCALE_UP:   if (st->scale < 3) st->scale++; break;
        case QM_SCALE_DOWN: if (st->scale > 1) st->scale--; break;
         
        case QM_SPACE_WIDER:  if (st->spacing < 6) st->spacing++; break;
        case QM_SPACE_TIGHTER:if (st->spacing > -2) st->spacing--; break;
        case QM_CLOSE_TAB: ed_tab_close(st, st->cur_tab); break;
        default: break;
    }
    ed_menu_close(st);
}

static void ed_set_tab(EdState *st, int t) {
    if (t < 0 || t >= ED_TAB_N || t == st->tab) return;
    st->tab = t;
    st->find_active = 0;
    st->find[0] = 0;
    st->find_len = 0;
    st->cmd_active = 0;
    st->cmd[0] = 0;
    st->cmd_len = 0;
}

static int editor_key(Window *w, EFI_INPUT_KEY *key) {
    EdState *st = (EdState *)w->state;
    if (!st || !st->buf) return 1;

     
    if (st->term_focus && st->term && st->show_term) {
        if (KEY_IS_ESC(key)) {
            st->term_focus = 0;
            ed_set_status(st, "");
            return 1;
        }
        return ed_term_key(st->term, key);
    }

     
    if (st->ft && st->show_tree && st->tree_focus && key->UnicodeChar == 0) {
        if (key->ScanCode == 0x01) { ft_move(st->ft, -1); return 1; }  /* Up   */
        if (key->ScanCode == 0x02) { ft_move(st->ft, +1); return 1; }  /* Down */
         
        if (key->ScanCode == 0x03) {                                   /* Right */
            if (st->ft->n > 0 && st->ft->cur < st->ft->n &&
                st->ft->rows[st->ft->cur].is_dir &&
                !st->ft->nodes[st->ft->rows[st->ft->cur].node].expanded)
                ft_toggle(st->ft, st->ft->cur);
            return 1;
        }
        if (key->ScanCode == 0x04) {                                   /* Left */
            if (st->ft->n > 0 && st->ft->cur < st->ft->n) {
                int cur = st->ft->cur;
                if (st->ft->rows[cur].is_dir &&
                    st->ft->nodes[st->ft->rows[cur].node].expanded) {
                    ft_toggle(st->ft, cur);
                } else {
                     
                    int depth = st->ft->rows[cur].depth;
                    for (int i = cur - 1; i >= 0; i--) {
                        if (st->ft->rows[i].depth < depth) {
                            st->ft->cur = i;
                            ft_scroll_to(st->ft, i);
                            break;
                        }
                    }
                }
            }
            return 1;
        }
        if (key->ScanCode == 0x05) { st->ft->cur = 0; return 1; }      /* Home */
        if (key->ScanCode == 0x06) { st->ft->cur = st->ft->n - 1; return 1; }
    }
     
    if (st->ft && st->show_tree && st->tree_focus && key->UnicodeChar >= 32 &&
        key->UnicodeChar < 127 && key->UnicodeChar != 127) {
         
        char c0 = (char)key->UnicodeChar;
        if (c0 >= 'A' && c0 <= 'Z') c0 = (char)(c0 - 'A' + 'a');
        for (int i = 0; i < st->ft->n; i++) {
            char n0 = st->ft->rows[i].name[0];
            if (n0 >= 'A' && n0 <= 'Z') n0 = (char)(n0 - 'A' + 'a');
            if (n0 == c0) {
                st->ft->cur = i;
                ft_scroll_to(st->ft, i);
                return 1;
            }
        }
        return 1;
    }

     
    if (st->ft && st->show_tree && st->tree_focus && key->UnicodeChar == 13) {
        if (st->ft->n > 0 && st->ft->cur < st->ft->n) {
            FtRow *r = &st->ft->rows[st->ft->cur];
            if (r->is_dir) {
                ft_toggle(st->ft, st->ft->cur);
            } else {
                ed_tab_open(st, ft_path(st->ft, st->ft->cur));
            }
            return 1;
        }
        return 1;
    }

     
    if (st->menu_open) {
        if (KEY_IS_ESC(key)) { ed_menu_close(st); return 1; }   /* Esc */
        if (key->UnicodeChar == 13) { ed_menu_run(st, st->menu_focus); return 1; }
        if (key->UnicodeChar == 0 && key->ScanCode == 0x01) {         /* Up */
            st->menu_focus = (st->menu_focus + QM_N - 1) % QM_N; return 1;
        }
        if (key->UnicodeChar == 0 && key->ScanCode == 0x02) {         /* Down */
            st->menu_focus = (st->menu_focus + 1) % QM_N; return 1;
        }
         
        if (key->UnicodeChar >= 'a' && key->UnicodeChar <= 'z') {
            for (int i = 0; i < QM_N; i++) {
                char c0 = QM_NAME[i][0];
                if (c0 >= 'A' && c0 <= 'Z') c0 = (char)(c0 - 'A' + 'a');
                if (c0 == key->UnicodeChar) { ed_menu_run(st, i); return 1; }
            }
        }
        return 1;         
    }

     
    if (kbd_mod_alt() && key->UnicodeChar == ' ') {
        EdGeom gm;
        ed_layout(st, 0, 0, 0, 0, &gm);
        ed_menu_open(st, gm.text_x + 16, gm.gut);
        return 1;
    }

     
    if (kbd_mod_ctrl() && key->UnicodeChar == '`') {
        st->show_term = 1;
        st->term_focus = 1;
        st->tree_focus = 0;
        ed_set_status(st, "terminal -- type a command, Enter runs it");
        return 1;
    }

     
    if (kbd_mod_ctrl()) {
        switch (key->ScanCode) {
            case 0x0B: ed_tab_switch(st, (st->cur_tab + 1) % (st->n_tabs ? st->n_tabs : 1));
                       return 1;
            case 0x0A: ed_tab_switch(st, (st->cur_tab + st->n_tabs - 1) %
                                              (st->n_tabs ? st->n_tabs : 1));
                       return 1;
            case 0x02: ed_tab_switch(st, (st->cur_tab + 1) % (st->n_tabs ? st->n_tabs : 1));
                       return 1;
            case 0x01: ed_tab_switch(st, (st->cur_tab + st->n_tabs - 1) %
                                              (st->n_tabs ? st->n_tabs : 1));
                       return 1;
        }
         
        if (key->UnicodeChar == 4) {
            ed_set_tab(st, st->tab == ED_TAB_DISASM ? ED_TAB_CODE : ED_TAB_DISASM);
            return 1;
        }
         
        if (key->UnicodeChar == 5) {
            st->tree_focus = 1;
            st->term_focus = 0;
            ed_set_status(st, "tree -- Enter opens, Esc back to the code");
            return 1;
        }
    }

     
    st->blink = 0;
    st->want_blink = 1;

     
    if (key->UnicodeChar == 0 && key->ScanCode == 0x17) {
        if (st->tree_focus) {
            st->tree_focus = 0;
            ed_set_status(st, "");
            return 1;
        }
        return 0;
    }

     
    if (st->cmd_active && st->mode == 2) {
        if (KEY_IS_ESC(key)) { ed_cmd_cancel(st); return 1; }   /* Esc */
        if (key->UnicodeChar == 13) { ed_browse_commit(st); return 1; } /* Enter */
        if (key->UnicodeChar == 9)  {                                  /* Tab */
            st->mode = 1;
            ed_strcpy(st->cmd, ED_PATH_MAX, st->b_path);
            if (!st->cmd[0]) ed_strcpy(st->cmd, ED_PATH_MAX, "EDIT");
            st->cmd_len = 0;
            while (st->cmd[st->cmd_len] && st->cmd_len < ED_PATH_MAX - 1) st->cmd_len++;
            ed_set_status(st, "Enter = open (or create)   Esc = cancel");
            return 1;
        }
        if (key->UnicodeChar == 8) {                                  /* Backspace */
            if (st->b_filter_on) {
                int n = 0;
                while (st->b_filter[n] && n < ED_PATH_MAX - 1) n++;
                if (n > 0) { st->b_filter[n - 1] = 0; if (!st->b_filter[0]) st->b_filter_on = 0; }
            } else {
                ed_browse_up(st);
            }
            return 1;
        }
        if (key->UnicodeChar == 0) {
            switch (key->ScanCode) {
                case 0x01: ed_browse_move(st, -1); return 1;   /* Up */
                case 0x02: ed_browse_move(st,  1); return 1;   /* Down */
                case 0x04: ed_browse_move(st, -1); return 1;   /* Left = up a dir */
                case 0x03: ed_browse_move(st,  1); return 1;   /* Right = down */
                case 0x06:                                      /* End */
                    st->b_sel = st->b_n - 1; return 1;
                default: return 1;
            }
        }
         
        if (key->UnicodeChar >= 32 && key->UnicodeChar < 127) {
            int n = 0;
            while (st->b_filter[n] && n < ED_PATH_MAX - 2) n++;
            st->b_filter[n++] = (char)key->UnicodeChar;
            st->b_filter[n] = 0;
            st->b_filter_on = 1;
            for (int i = 0; i < st->b_n; i++)
                if (ed_browse_visible(st, i)) { st->b_sel = i; break; }
            return 1;
        }
        return 1;
    }

     
    if (st->cmd_active) {
        if (KEY_IS_ESC(key)) { ed_cmd_cancel(st); return 1; }   /* Esc */
        if (key->UnicodeChar == 13) { ed_cmd_commit(st);  return 1; }   /* Enter */
        if (key->UnicodeChar == 8) {                                  /* Backspace */
            if (st->cmd_len > 0) st->cmd[--st->cmd_len] = 0;
            return 1;
        }
        if (key->UnicodeChar >= 32 && key->UnicodeChar < 127 &&
            st->cmd_len < ED_PATH_MAX - 1) {
            st->cmd[st->cmd_len++] = (char)key->UnicodeChar;
            st->cmd[st->cmd_len] = 0;
        }
        return 1;
    }

    if (key->UnicodeChar == 18) {                     /* Ctrl+R: reload */
        if (!st->has_path) { ed_set_status(st, "nothing to reload"); return 1; }
        if (st->dirty) { ed_set_status(st, "unsaved changes would be lost"); return 1; }
        char keep[ED_PATH_MAX];
        ed_strcpy(keep, ED_PATH_MAX, st->path);
        ed_open(st, keep);
        return 1;
    }

     
    if (key->UnicodeChar == 15) { ed_cmd_begin(st); return 1; }   /* Ctrl+O */
    if (key->UnicodeChar == 19) { ed_save(st);         return 1; }   /* Ctrl+S */

     
    if (key->UnicodeChar == 19 && kbd_mod_shift()) { ed_browse_begin(st); return 1; }
    if (key->UnicodeChar == 18) { ed_cmd_begin(st); return 1; }   /* Ctrl+R: reload */
    if (key->UnicodeChar == 26) { ed_history(st, 0);   return 1; }   /* Ctrl+Z */
    if (key->UnicodeChar == 25) { ed_history(st, 1);   return 1; }   /* Ctrl+Y */
    if (key->UnicodeChar == 1)  {                                      /* Ctrl+A */
        st->sel_anchor = 0;
        st->sel_head = st->len;
        ed_set_status(st, "selected all");
        return 1;
    }
    if (key->UnicodeChar == 3)  { ed_clip_copy(st, 0);  return 1; }    /* Ctrl+C */
    if (key->UnicodeChar == 24) { ed_clip_copy(st, 1);  return 1; }    /* Ctrl+X */
    if (key->UnicodeChar == 22) { ed_clip_paste(st);     return 1; }    /* Ctrl+V */
    if (key->UnicodeChar == 16 && kbd_mod_shift()) {                   /* Ctrl+Shift+W */
        st->wrap = !st->wrap;
        ed_set_status(st, st->wrap ? "wrap on" : "wrap off");
        return 1;
    }
    if (key->UnicodeChar == '=' || key->UnicodeChar == '+') {         /* Ctrl+= */
        if (st->scale < 3) st->scale++;
        ed_set_status(st, "zoom in");
        return 1;
    }
    if (key->UnicodeChar == '-') {                                     /* Ctrl+- */
        if (st->scale > 1) st->scale--;
        ed_set_status(st, "zoom out");
        return 1;
    }
    if (key->UnicodeChar == 6)  {                                      /* Ctrl+F */
        st->find_active = 1;
        st->find_len = 0;
        st->find[0] = 0;
        ed_set_status(st, "find: type, Enter next, Esc done");
        return 1;
    }

     
    if (st->find_active) {
        if (KEY_IS_ESC(key)) { st->find_active = 0; ed_set_status(st, ""); return 1; }
        if (key->UnicodeChar == 13) { ed_find_next(st, 0); return 1; }
        if (key->UnicodeChar == 8) {
            if (st->find_len > 0) st->find[--st->find_len] = 0;
            return 1;
        }
        if (key->UnicodeChar == 0 && key->ScanCode == 0x01) { ed_find_next(st, 1); return 1; }
        if (key->UnicodeChar >= 32 && key->UnicodeChar < 127 &&
            st->find_len < (int)sizeof(st->find) - 1) {
            st->find[st->find_len++] = (char)key->UnicodeChar;
            st->find[st->find_len] = 0;
            ed_find_next(st, 0);
            return 1;
        }
        return 1;
    }

     
    if (st->tab == ED_TAB_DISASM && st->ft && key->UnicodeChar == 0) {
        if (!st->dv) return 1;       
        int used = 1;
        switch (key->ScanCode) {
            case 0x01:                                        /* Up */
                if (st->ft->cur > 0) st->ft->cur--;
                ft_scroll_to(st->ft, st->ft->cur);
                break;
            case 0x02:                                        /* Down */
                if (st->ft->cur < st->ft->n - 1) st->ft->cur++;
                ft_scroll_to(st->ft, st->ft->cur);
                break;
            case 0x07: dv_move(st->dv, -(st->dv->view > 1 ? st->dv->view - 1 : 1)); break;
            case 0x08: dv_move(st->dv,  (st->dv->view > 1 ? st->dv->view - 1 : 1)); break;
            case 0x05:                                        /* Home */
                if (st->dv) st->dv->cur = 0; dv_scroll_to(st->dv, 0); break;
            case 0x06:                                        /* End */
                if (st->dv) st->dv->cur = st->dv->n - 1; dv_scroll_to(st->dv, st->dv->cur); break;
            default: used = 0; break;
        }
        if (used) return 1;
    }

     
    if (KEY_IS_ESC(key)) return 0;

     
    if (ed_has_sel(st)) {
        if (key->UnicodeChar == 8 || (key->UnicodeChar == 0 && key->ScanCode == 0x0A)) {
            ed_clip_copy(st, 1);
            return 1;
        }
        if (key->UnicodeChar >= 32 && key->UnicodeChar < 127) {
            int at = ed_sel_lo(st);
            ed_clip_set(st, st->buf + at, ed_sel_hi(st) - at);
            ed_clip_paste(st);       
            return 1;
        }
    }
    if (key->UnicodeChar == 14) {                        /* Ctrl+N */
        st->len = 0; st->buf[0] = 0; ed_reindex(st); ed_reset_view(st);
        ed_undo_reset(st); ed_sel_clear(st);
        st->has_path = 0; st->path[0] = 0; st->dirty = 0;
         
        if (st->n_tabs < ED_MAX_TABS) {
            int idx = st->n_tabs++;
            st->tabs[idx].used = 1;
            st->tabs[idx].has_path = 0;
            st->tabs[idx].path[0] = 0;
            st->tabs[idx].dirty = 0;
            ed_tab_leave(st);
            ed_tab_enter(st, idx);
        }
        ed_set_status(st, "new file - Ctrl+S to save, Ctrl+O to open");
        return 1;
    }

     
    if (key->UnicodeChar == 0) {
        /* Shift extends the selection. The driver never emits an event for
         * Shift itself -- it is consumed as a modifier -- so the state has to
         * be sampled from kbd_mod_shift() rather than inferred from the key we
         * were handed. */
        int extend = kbd_mod_shift();
         
        int word = kbd_mod_ctrl();
        switch (key->ScanCode) {
            case 0x01: if (word) ed_move_h(st, -1);
                       else { st->want_col = st->cx; ed_move_v(st, -1); }
                       break;
            case 0x02: if (word) ed_move_h(st, 1);
                       else { st->want_col = st->cx; ed_move_v(st, 1); }
                       break;
            case 0x03: if (word) ed_move_h(st, 1);
                       else { if (st->cx < ed_line_len(st, st->cy)) st->cx++;
                              st->want_col = st->cx; }
                       break;
            case 0x04: if (word) ed_move_h(st, -1);
                       else { if (st->cx > 0) st->cx--;
                              st->want_col = st->cx; }
                       break;
            default: break;
        }
        if (extend) {
            if (!st->selecting) { st->sel_anchor = ed_cur_off(st) - st->cx; st->selecting = 1; }
            st->sel_head = ed_cur_off(st);
        } else {
            ed_sel_clear(st);
        }
        switch (key->ScanCode) {
            case 0x01: case 0x02: case 0x03: case 0x04: return 1;
            case 0x05: st->cx = 0; st->want_col = 0; return 1;
            case 0x06: st->cx = ed_line_len(st, st->cy);
                      st->want_col = st->cx; return 1;
            case 0x07: st->want_col = st->cx; ed_move_v(st, -(st->view_rows - 1)); return 1;
            case 0x08: st->want_col = st->cx; ed_move_v(st,  (st->view_rows - 1)); return 1;
            case 0x0A: ed_delete(st); return 1;   /* Delete */
            default: return 1;
        }
    }

    if (key->UnicodeChar == 13) { ed_split(st);     return 1; }  /* Enter */
     
    if (key->UnicodeChar == 8) {
        if (kbd_mod_ctrl()) ed_backspace_word(st);
        else                ed_backspace(st);
        return 1;
    }
     
    if (key->UnicodeChar == 0 && key->ScanCode == 0x0A) {
        if (kbd_mod_ctrl()) ed_delete_word(st, +1);
        return 1;
    }
    if (key->UnicodeChar == 9)  { ed_insert(st, ' '); return 1; } /* Tab -> space */

    if (key->UnicodeChar >= 32 && key->UnicodeChar < 127) {
        ed_insert(st, (char)key->UnicodeChar);
        return 1;
    }
    return 1;
}

 
static UINT64 g_editor_last_click_ms = 0;

 
#define DBL_TICKS 1350000000ULL

static void editor_mouse(Window *w, int mx, int my, int kind) {
    EdState *st = (EdState *)w->state;
    if (!st) return;

     
    st->mx = mx;
    st->my = my;

     
    if (kind == WM_MOUSE_RIGHT) {
        ed_menu_open(st, mx + st->geom.cx, my + st->geom.cy);
        return;
    }

     
    int ax = mx + st->geom.cx;
    int ay = my + st->geom.cy;
    EdGeom g = st->geom;

     
    if (st->show_tree && st->ft && mx >= st->tree_w - 4 && mx <= st->tree_w + 4) {
        if (kind == WM_MOUSE_PRESS) st->tree_drag = mx - st->tree_w;
        if (st->tree_drag >= 0) return;
    }
    if (st->tree_drag >= 0) {
        if (kind == WM_MOUSE_RELEASE) { st->tree_drag = -1; return; }
        if (kind == WM_MOUSE_HOVER) {
            int nw = mx - st->tree_drag;
            if (nw < 90)  nw = 90;
            if (nw > 420) nw = 420;
            st->tree_w = nw;
            return;
        }
    }

    /* ---- the tab strip ---- */
    if (kind == WM_MOUSE_PRESS || kind == WM_MOUSE_HOVER) {
        for (int i = 0; i < st->n_tabs; i++) {
            if (!rect_hit(st->ftab_close[i], ax, ay)) continue;
            if (kind == WM_MOUSE_PRESS) ed_tab_close(st, i);
            return;
        }
        for (int i = 0; i < st->n_tabs; i++) {
            if (!rect_hit(st->ftab_hit[i], ax, ay)) continue;
            if (kind == WM_MOUSE_PRESS) ed_tab_switch(st, i);
            return;
        }
         
        for (int i = 0; i < st->crumb_n; i++) {
            if (!rect_hit(st->crumb_hit[i], ax, ay)) continue;
            if (kind == WM_MOUSE_PRESS && st->ft) {
                char p[ED_PATH_MAX];
                 
                int n = 0;
                const char *q = st->path;
                int seg = 0;
                while (*q && seg <= i) {
                    if (*q == '/') { seg++; q++; continue; }
                    q++;
                }
                (void)n;
                 
                n = 0;
                q = st->path;
                seg = 0;
                while (*q) {
                    if (n < ED_PATH_MAX - 1) p[n++] = *q;
                    if (*q == '/') { seg++; if (seg > i) break; }
                    q++;
                }
                p[n] = 0;
                 
                char full[ED_PATH_MAX];
                full[0] = '/';
                for (int k = 0; k < n && k < ED_PATH_MAX - 2; k++) full[k + 1] = p[k];
                full[n + 1] = 0;
                int row = ft_select_path(st->ft, full);
                if (row >= 0) st->tree_focus = 1;
            }
            return;
        }
    }

    /* ---- the tree ---- */
     
    if (st->show_tree && st->ft && mx < st->tree_w && ay < g.body_y1) {
        if (kind != WM_MOUSE_PRESS) return;
        int vy = ay - g.body_y0;
        int i = ft_hit(st->ft, vy / ED_TREE_ROW);
        if (i >= 0) {
            st->ft->cur = i;
            st->tree_focus = 1;
            st->term_focus = 0;
             
            UINT32 lo = 0, hi = 0;
            __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
            UINT64 now = ((UINT64)hi << 32) | lo;
            int dbl = (now - g_editor_last_click_ms) < DBL_TICKS;
            g_editor_last_click_ms = now;

            if (st->ft->rows[i].is_dir) {
                if (!dbl) ft_toggle(st->ft, i);
            } else {
                 
                if (dbl) ed_tab_open(st, ft_path(st->ft, i));
            }
        }
        return;
    }

     
    if (st->show_term && st->term && g.term_y1 > g.term_y0 &&
        ay >= g.term_y0 && ay < g.term_y1) {
        if (kind == WM_MOUSE_PRESS) {
            st->term_focus = 1;
            st->tree_focus = 0;
            ed_set_status(st, "terminal -- type a command, Enter runs it");
        }
        return;
    }

     
    st->tree_focus = 0;
    st->term_focus = 0;

     
    if (st->tab == ED_TAB_DISASM) {
        if (kind == WM_MOUSE_LEAVE) { st->selecting = 0; return; }
        if (!st->dv || kind != WM_MOUSE_PRESS) return;
        int vy = ay - (g.body_y0 + 12) - 1;
        if (vy < 0) return;
        int i = dv_hit(st->dv, vy / 12);
        if (i >= 0) st->dv->cur = i;
        return;
    }

    if (!st->buf) return;

     
    if (st->cmd_active) return;

    if (kind == WM_MOUSE_LEAVE) { st->selecting = 0; return; }

    int line = st->top + (ay - g.y0) / g.cell;
    if (line < 0) line = 0;
    if (line >= st->nlines) line = st->nlines - 1;

    if (ax < g.text_x + g.gut) {                 /* gutter: whole line */
        if (kind == WM_MOUSE_PRESS) {
            st->cy = line;
            ed_goto_off(st, st->line_off[line]);
            st->sel_anchor = st->line_off[line];
             
            int e = (line + 1 < st->nlines) ? st->line_off[line + 1]
                                            : st->line_off[line] + ed_line_len(st, line);
            st->sel_head = e;
            st->selecting = 1;
        }
        return;
    }

    int col = st->left + (ax - g.x0) / g.cell;
    int len = ed_line_len(st, line);
    if (col < 0) col = 0;
    if (col > len) col = len;

    if (kind == WM_MOUSE_PRESS || kind == WM_MOUSE_HOVER) {
        int off = st->line_off[line] + col;
        if (kind == WM_MOUSE_HOVER && !st->selecting) return;    

        st->cy = line;
        st->cx = col;
        st->want_col = col;

        if (kind == WM_MOUSE_HOVER) { st->sel_head = off; return; }

         
        UINT32 lo = 0, hi = 0;
        __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
        UINT64 now = ((UINT64)hi << 32) | lo;
        int dbl = (st->sel_anchor <= off) &&
                  (now - g_editor_last_click_ms) < DBL_TICKS;
        g_editor_last_click_ms = now;

        if (dbl) {
            int a = off, b = off;
            while (a > st->line_off[line]) {
                char c = st->buf[a - 1];
                if (c == ' ' || c == '\t' || c == '\n') break;
                a--;
            }
            while (b < st->line_off[line] + len) {
                char c = st->buf[b];
                if (c == ' ' || c == '\t' || c == '\n') break;
                b++;
            }
            st->sel_anchor = a;
            st->sel_head = b;
            st->selecting = 0;
        } else {
            st->sel_anchor = off;
            st->sel_head = off;
            st->selecting = 1;
        }
    } else if (kind == WM_MOUSE_RELEASE) {
        st->selecting = 0;
    }
}

 
enum { ED_ZONE_CODE = 0, ED_ZONE_TREE, ED_ZONE_TERM };

 
static void editor_wheel(Window *w, int dy, int dx) {
    EdState *st = (EdState *)w->state;
    (void)dx;
    if (!st || dy == 0) return;

     
    int zone = ED_ZONE_CODE;
    if (st->show_tree && st->ft && st->mx < st->tree_w) {
        zone = ED_ZONE_TREE;
    } else if (st->show_term && st->term && st->geom.term_y1 > st->geom.term_y0 &&
               st->my >= st->geom.term_y0 - st->geom.cy &&
               st->my <  st->geom.term_y1 - st->geom.cy) {
         
        zone = ED_ZONE_TERM;
    } else if (st->tree_focus && st->show_tree && st->ft) {
        zone = ED_ZONE_TREE;
    } else if (st->term_focus && st->show_term && st->term) {
        zone = ED_ZONE_TERM;
    }

    if (zone == ED_ZONE_TREE) {
        ft_move(st->ft, dy * 3);
        return;
    }

    if (zone == ED_ZONE_TERM) {
        int rows = st->term->view;
        if (rows < 1) rows = 1;
        st->term->top += dy * 3;
        int max = st->term->n - rows;
        if (max < 0) max = 0;
        if (st->term->top > max) st->term->top = max;
        if (st->term->top < 0) st->term->top = 0;
        return;
    }

    /* The code. */
    int rows = st->view_rows;
    if (rows < 1) rows = 1;
    st->top += dy * 3;
    if (st->top < 0) st->top = 0;
    int max = st->nlines - rows;
    if (max < 0) max = 0;
    if (st->top > max) st->top = max;
}

const App app_editor = {
    .name = "Editor",
    .icon_kind = ICON_DOC,
    .accent_kind = 0,
    .default_w = 1200,
    .default_h = 800,
    .open = editor_open,
    .draw = editor_draw,
    .key = editor_key,
    .tick = editor_tick,
    .close = editor_close,
    .mouse = editor_mouse,
    .wheel = editor_wheel,
};
