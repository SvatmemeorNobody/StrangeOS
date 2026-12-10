#include "strangeshell.h"
#include "ss_cmds.h"
#include "../../kernel.h"
#include "../../lib/gfx/gfx.h"
#include "../../lib/theme/theme.h"
#include "../../gui/icons.h"

#define SS_ROWS 60
#define SS_LINE 128

static char g_lines[SS_ROWS][SS_LINE];
static int  g_n_lines = 0;

static char g_input[256];
static int  g_input_len = 0;
static char g_hint[256];
static int  g_hint_len = 0;
static char g_prompt_label[32] = "strange";
static UINT32 g_prompt_color = 0;
static UINT32 g_input_color = 0;

 
#define SS_HIST 64
static char g_hist[SS_HIST][256];
static int  g_hist_n = 0;
static int  g_hist_pos = -1;      /* -1 = not browsing history */
static char g_draft[256];
static int  g_draft_len = 0;

static int ss_streq(const char *a, const char *b) {
    while (*a && *b) { if (*a != *b) return 0; a++; b++; }
    return *a == 0 && *b == 0;
}

static void hist_push(const char *cmd) {
    if (!cmd[0]) return;
     
    if (g_hist_n > 0 && ss_streq(g_hist[g_hist_n - 1], cmd)) return;
    if (g_hist_n >= SS_HIST) {
        for (int i = 1; i < SS_HIST; i++)
            for (int j = 0; j < 256; j++) g_hist[i - 1][j] = g_hist[i][j];
        g_hist_n = SS_HIST - 1;
    }
    int i = 0;
    for (; cmd[i] && i < 255; i++) g_hist[g_hist_n][i] = cmd[i];
    g_hist[g_hist_n][i] = 0;
    g_hist_n++;
}

static void input_set(const char *t) {
    int i = 0;
    for (; t[i] && i < 255; i++) { g_input[i] = t[i]; }
    g_input[i] = 0;
    g_input_len = i;
}

static int starts_with(const char *s, const char *pfx){
    int i=0; while(pfx[i]){ if(s[i]!=pfx[i]) return 0; i++; } return 1;
}

static void hint_update(void){
    g_hint[0]=0; g_hint_len=0;
    if(g_input_len==0) return;
    /* history suggestion (most recent) */
    for(int h=g_hist_n-1; h>=0; h--){
        if(starts_with(g_hist[h], g_input) && g_hist[h][g_input_len]){
            int i=0; while(g_hist[h][i] && i<255){ g_hint[i]=g_hist[h][i]; i++; } g_hint[i]=0; g_hint_len=i; return;
        }
    }
    /* command completion */
    char comp[128];
    if(ss_complete(g_input, comp, sizeof(comp))){
        int i=0; while(comp[i] && i<255){ g_hint[i]=comp[i]; i++; } g_hint[i]=0; g_hint_len=i;
    }
}

static void hint_accept(void){
    if(g_hint_len > g_input_len){
        input_set(g_hint);
    }
}

static void hist_save_draft(void) {
    int i = 0;
    for (; g_input[i] && i < 255; i++) g_draft[i] = g_input[i];
    g_draft[i] = 0;
    g_draft_len = i;
}

static void hist_prev(void) {
    if (g_hist_n == 0) return;
    if (g_hist_pos == -1) { hist_save_draft(); g_hist_pos = g_hist_n; }
    if (g_hist_pos > 0) g_hist_pos--;
    input_set(g_hist[g_hist_pos]);
}

static void hist_next(void) {
    if (g_hist_pos < 0) return;
    g_hist_pos++;
    if (g_hist_pos >= g_hist_n) {
        g_hist_pos = -1;
        input_set(g_draft);              /* back to the half-typed command */
        return;
    }
    input_set(g_hist[g_hist_pos]);
}

static ThemeApplyFn g_theme_apply = 0;

 
static int g_scroll = 0;           
static int g_scroll_pinned = 0;    

 
#define PROMPT_PATH_MAX 12

static void build_prompt(char *dst, int max) {
    int i = 0;
    for (const char *t = g_prompt_label; *t && i < max - 1; t++) dst[i++] = *t;
    if (i < max - 1) dst[i++] = '>';
    /* space */
    const char *cwd = ss_cwd();
    int n = 0;
    while (cwd[n]) n++;

    if (n <= PROMPT_PATH_MAX) {
        for (int k = 0; cwd[k] && i < max - 1; k++) dst[i++] = cwd[k];
    } else {
        for (const char *t = ".."; *t && i < max - 1; t++) dst[i++] = *t;
        int start = n - (PROMPT_PATH_MAX - 2);
        if (start < 0) start = 0;
        for (int k = start; cwd[k] && i < max - 1; k++) dst[i++] = cwd[k];
    }
    if (i < max - 1) dst[i++] = ' ';
    dst[i] = 0;
}

void strangeshell_set_theme_apply(ThemeApplyFn fn) { g_theme_apply = fn; }
ThemeApplyFn strangeshell_get_theme_apply(void)   { return g_theme_apply; }

static void ss_push(const char *line) {
     
    if (!g_scroll_pinned) g_scroll = 0;

    if (g_n_lines >= SS_ROWS) {
        for (int i = 1; i < SS_ROWS; i++)
            for (int j = 0; j < SS_LINE; j++) g_lines[i-1][j] = g_lines[i][j];
        g_n_lines = SS_ROWS - 1;
    }
    int i = 0;
    while (line[i] && i < SS_LINE - 1) { g_lines[g_n_lines][i] = line[i]; i++; }
    g_lines[g_n_lines][i] = 0;
    g_n_lines++;
}

static void shell_open(Window *w) {
    (void)w;
    g_n_lines = 0;
    g_input_len = 0;
    g_input[0] = 0;
    g_hint[0] = 0; g_hint_len = 0;
    g_hist_pos = -1;
    g_draft_len = 0;
    g_draft[0] = 0;
    ss_init(ss_push);
    ss_push("StrangeShell v0.3  (TUI)");
    ss_push("Type 'help' for commands. Tab completes. Up/Down history.");
    ss_push("Try: alias ll='ls'   alias   unalias ll   lemu /TESTDYN.ELF");
    ss_push("");
}

static void shell_close(Window *w) { (void)w; }

static void shell_draw(Window *w, int cx, int cy, int cw, int ch) {
    (void)w;
    const Theme *T = theme_current();

    UINT32 bg = RGB(10, 12, 14);
    UINT32 panel = RGB(18, 22, 28);
    UINT32 border = RGB(45, 60, 70);
    UINT32 text = RGB(214, 232, 220);
    UINT32 dim = RGB(120, 140, 150);
    UINT32 accent = g_prompt_color ? g_prompt_color : RGB(120, 220, 180);
    UINT32 incol = g_input_color ? g_input_color : RGB(236, 240, 244);
    gfx_fill_rect(cx, cy, cw, ch, bg);

    /* header */
    gfx_fill_rect(cx, cy, cw, 24, panel);
    gfx_fill_rect(cx, cy+23, cw, 1, border);
    gfx_draw_string("StrangeShell", cx + 10, cy + 7, accent);
    char hdr[96]; int hn=0;
    const char *cwd = ss_cwd(); while(cwd && *cwd && hn < 70){ hdr[hn++]=*cwd++; } hdr[hn]=0;
    gfx_draw_string(hdr, cx + cw - 10 - gfx_string_width(hdr,1), cy + 7, dim);

    /* footer / status */
    int foot_h = 18;
    gfx_fill_rect(cx, cy + ch - foot_h, cw, foot_h, panel);
    gfx_fill_rect(cx, cy + ch - foot_h, cw, 1, border);
    char st[128]; int sn=0;
    const char *s1="Tab:complete  Up/Down:history  PgUp/PgDn:scroll  history:";
    while(*s1 && sn<120) st[sn++]=*s1++;
    /* append history count */
    int hc=g_hist_n; char tmp[16]; int ti=0; if(hc==0) tmp[ti++]='0'; else { char r[16]; int ri=0; while(hc>0&&ri<15){r[ri++]=('0'+(hc%10));hc/=10;} while(ri>0) tmp[ti++]=r[--ri]; } tmp[ti]=0;
    while(ti>0 && sn<126) { /* no-op */ break; }
    for(int k=0; tmp[k] && sn<126; k++) st[sn++]=tmp[k];
    if(g_scroll>0){ const char *sc="  [scroll]"; while(*sc && sn<126) st[sn++]=*sc++; }
    st[sn]=0;
    gfx_draw_string(st, cx + 8, cy + ch - foot_h + 5, dim);

    int line_h = 12;
    int pad = 10;
    int top = cy + 30;
    int input_y_reserved = line_h + 10;
    int max_visible = (ch - 30 - foot_h - input_y_reserved) / line_h;
    if (max_visible < 1) max_visible = 1;
    if (max_visible > SS_ROWS) max_visible = SS_ROWS;

    int first = g_n_lines - max_visible - g_scroll;
    if (first < 0) first = 0;
    if (first > g_n_lines) first = g_n_lines;

    int y = top;
    for (int i = first; i < g_n_lines; i++) {
        UINT32 lc = text;
        if (g_lines[i][0]=='u' && g_lines[i][1]=='n' && g_lines[i][2]=='k' && g_lines[i][3]=='n') lc = RGB(255,140,120);
        gfx_draw_string(g_lines[i], cx + pad, y, lc);
        y += line_h;
    }

    /* input separator */
    int iy = cy + ch - foot_h - line_h - 8;
    if (iy < y) iy = y;
    gfx_fill_rect(cx + 6, iy - 4, cw - 12, 1, border);

    char prompt[64];
    build_prompt(prompt, sizeof(prompt));
    gfx_draw_string(prompt, cx + pad, iy, accent);
    int px = cx + pad + gfx_string_width(prompt, 1);
    gfx_draw_string(g_input, px, iy, incol);

    /* hint (ghost) */
    if (g_hint_len > g_input_len && starts_with(g_hint, g_input)) {
        const char *ghost = g_hint + g_input_len;
        int gx = px + gfx_string_width(g_input, 1);
        gfx_draw_string(ghost, gx, iy, RGB(80, 95, 100));
    }

    static int blink = 0;
    blink = (blink + 1) % 40;
    if (blink < 20) {
        int cur_x = px + gfx_string_width(g_input, 1);
        gfx_fill_rect(cur_x, iy, 7, 9, incol);
    }
}

static int shell_key(Window *w, EFI_INPUT_KEY *key) {
    (void)w;

    if (key->UnicodeChar == 13) {
        g_input[g_input_len] = 0;
        g_scroll = 0;
        g_scroll_pinned = 0;

        char buf[300];
        int i = 0;
        char prompt[64];
        build_prompt(prompt, sizeof(prompt));
        for (const char *t = prompt; *t && i < 280; t++) buf[i++] = *t;
        for (int k = 0; g_input[k] && i < 298; k++) buf[i++] = g_input[k];
        buf[i] = 0;
        ss_push(buf);

        hist_push(g_input);
        ss_run_command(g_input);

        g_input_len = 0;
        g_input[0] = 0;
        g_hist_pos = -1;          /* leave history browsing mode */
        g_hint[0]=0; g_hint_len=0;
        return 1;
    }

    /* Tab: accept hint / complete */
    if (key->UnicodeChar == '\t' || key->UnicodeChar == 9) {
        if (g_hint_len > g_input_len) { hint_accept(); hint_update(); }
        else { char comp[128]; if (ss_complete(g_input, comp, sizeof(comp))) { input_set(comp); hint_update(); } }
        return 1;
    }

     
    if (key->UnicodeChar == 0) {
        switch (key->ScanCode) {
            case 0x01: g_scroll = 0; g_scroll_pinned = 0; hist_prev(); hint_update(); return 1;
            case 0x02: g_scroll = 0; g_scroll_pinned = 0; hist_next(); hint_update(); return 1;
            case 0x07: g_scroll += 10; g_scroll_pinned = 1; return 1;  /* PgUp */
            case 0x08: g_scroll -= 10;                                /* PgDn */
                      if (g_scroll < 0) g_scroll = 0;
                      if (g_scroll == 0) g_scroll_pinned = 0;
                      return 1;
            default: return 1;
        }
    }

    if (key->UnicodeChar == 8) {
        if (g_input_len > 0) {
            g_input_len--;
            g_input[g_input_len] = 0;
        }
        hint_update();
        return 1;
    }

    if (key->UnicodeChar >= 32 && key->UnicodeChar < 127 && g_input_len < 254) {
        g_input[g_input_len++] = (char)key->UnicodeChar;
        g_input[g_input_len] = 0;
        hint_update();
    }
}

const App app_strangeshell = {
    .name = "StrangeShell",
    .icon_kind = ICON_SHELL,
    .accent_kind = 0,
    .open = shell_open,
    .draw = shell_draw,
    .key = shell_key,
    .close = shell_close,
};
