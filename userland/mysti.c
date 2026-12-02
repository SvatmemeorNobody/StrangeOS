 

#include "lib/libstrange.h"

 
#include "../kernel/apps/mysti/mysti_html.c"
#include "../kernel/apps/mysti/mysti_css.c"

 
#define DEFAULT_PAGE "/MYSTI/WELCOME.HTML"

 
 
static const unsigned char FONT[95][8] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    {0x18,0x3C,0x3C,0x18,0x18,0x00,0x18,0x00},
    {0x36,0x36,0x00,0x00,0x00,0x00,0x00,0x00},
    {0x36,0x36,0x7F,0x36,0x7F,0x36,0x36,0x00},
    {0x0C,0x3E,0x03,0x1E,0x30,0x1F,0x0C,0x00},
    {0x00,0x63,0x33,0x18,0x0C,0x66,0x63,0x00},
    {0x1C,0x36,0x1C,0x6E,0x3B,0x33,0x6E,0x00},
    {0x06,0x06,0x03,0x00,0x00,0x00,0x00,0x00},
    {0x18,0x0C,0x06,0x06,0x06,0x0C,0x18,0x00},
    {0x06,0x0C,0x18,0x18,0x18,0x0C,0x06,0x00},
    {0x00,0x66,0x3C,0xFF,0x3C,0x66,0x00,0x00},
    {0x00,0x0C,0x0C,0x3F,0x0C,0x0C,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C,0x06},
    {0x00,0x00,0x00,0x3F,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C,0x00},
    {0x60,0x30,0x18,0x0C,0x06,0x03,0x01,0x00},
    {0x3E,0x63,0x73,0x7B,0x6F,0x67,0x3E,0x00},
    {0x0C,0x0E,0x0C,0x0C,0x0C,0x0C,0x3F,0x00},
    {0x1E,0x33,0x30,0x1C,0x06,0x33,0x3F,0x00},
    {0x1E,0x33,0x30,0x1C,0x30,0x33,0x1E,0x00},
    {0x38,0x3C,0x36,0x33,0x7F,0x30,0x78,0x00},
    {0x3F,0x03,0x1F,0x30,0x30,0x33,0x1E,0x00},
    {0x1C,0x06,0x03,0x1F,0x33,0x33,0x1E,0x00},
    {0x3F,0x33,0x30,0x18,0x0C,0x0C,0x0C,0x00},
    {0x1E,0x33,0x33,0x1E,0x33,0x33,0x1E,0x00},
    {0x1E,0x33,0x33,0x3E,0x30,0x18,0x0E,0x00},
    {0x00,0x0C,0x0C,0x00,0x00,0x0C,0x0C,0x00},
    {0x00,0x0C,0x0C,0x00,0x00,0x0C,0x0C,0x06},
    {0x18,0x0C,0x06,0x03,0x06,0x0C,0x18,0x00},
    {0x00,0x00,0x3F,0x00,0x00,0x3F,0x00,0x00},
    {0x06,0x0C,0x18,0x30,0x18,0x0C,0x06,0x00},
    {0x1E,0x33,0x30,0x18,0x0C,0x00,0x0C,0x00},
    {0x3E,0x63,0x7B,0x7B,0x7B,0x03,0x1E,0x00},
    {0x0C,0x1E,0x33,0x33,0x3F,0x33,0x33,0x00},
    {0x3F,0x66,0x66,0x3E,0x66,0x66,0x3F,0x00},
    {0x3C,0x66,0x03,0x03,0x03,0x66,0x3C,0x00},
    {0x1F,0x36,0x66,0x66,0x66,0x36,0x1F,0x00},
    {0x7F,0x46,0x16,0x1E,0x16,0x46,0x7F,0x00},
    {0x7F,0x46,0x16,0x1E,0x16,0x06,0x0F,0x00},
    {0x3C,0x66,0x03,0x03,0x73,0x66,0x7C,0x00},
    {0x33,0x33,0x33,0x3F,0x33,0x33,0x33,0x00},
    {0x1E,0x0C,0x0C,0x0C,0x0C,0x0C,0x1E,0x00},
    {0x78,0x30,0x30,0x30,0x33,0x33,0x1E,0x00},
    {0x67,0x66,0x36,0x1E,0x36,0x66,0x67,0x00},
    {0x0F,0x06,0x06,0x06,0x46,0x66,0x7F,0x00},
    {0x63,0x77,0x7F,0x7F,0x6B,0x63,0x63,0x00},
    {0x63,0x67,0x6F,0x7B,0x73,0x63,0x63,0x00},
    {0x1C,0x36,0x63,0x63,0x63,0x36,0x1C,0x00},
    {0x3F,0x66,0x66,0x3E,0x06,0x06,0x0F,0x00},
    {0x1E,0x33,0x33,0x33,0x3B,0x1E,0x38,0x00},
    {0x3F,0x66,0x66,0x3E,0x36,0x66,0x67,0x00},
    {0x1E,0x33,0x07,0x0E,0x38,0x33,0x1E,0x00},
    {0x3F,0x2D,0x0C,0x0C,0x0C,0x0C,0x1E,0x00},
    {0x33,0x33,0x33,0x33,0x33,0x33,0x3F,0x00},
    {0x33,0x33,0x33,0x33,0x33,0x1E,0x0C,0x00},
    {0x63,0x63,0x63,0x6B,0x7F,0x77,0x63,0x00},
    {0x63,0x63,0x36,0x1C,0x1C,0x36,0x63,0x00},
    {0x33,0x33,0x33,0x1E,0x0C,0x0C,0x1E,0x00},
    {0x7F,0x63,0x31,0x18,0x4C,0x66,0x7F,0x00},
    {0x1E,0x06,0x06,0x06,0x06,0x06,0x1E,0x00},
    {0x03,0x06,0x0C,0x18,0x30,0x60,0x40,0x00},
    {0x1E,0x18,0x18,0x18,0x18,0x18,0x1E,0x00},
    {0x08,0x1C,0x36,0x63,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF},
    {0x0C,0x0C,0x18,0x00,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x1E,0x30,0x3E,0x33,0x6E,0x00},
    {0x07,0x06,0x06,0x3E,0x66,0x66,0x3B,0x00},
    {0x00,0x00,0x1E,0x33,0x03,0x33,0x1E,0x00},
    {0x38,0x30,0x30,0x3E,0x33,0x33,0x6E,0x00},
    {0x00,0x00,0x1E,0x33,0x3F,0x03,0x1E,0x00},
    {0x1C,0x36,0x06,0x0F,0x06,0x06,0x0F,0x00},
    {0x00,0x00,0x6E,0x33,0x33,0x3E,0x30,0x1F},
    {0x07,0x06,0x36,0x6E,0x66,0x66,0x67,0x00},
    {0x0C,0x00,0x0E,0x0C,0x0C,0x0C,0x1E,0x00},
    {0x30,0x00,0x30,0x30,0x30,0x33,0x33,0x1E},
    {0x07,0x06,0x66,0x36,0x1E,0x36,0x67,0x00},
    {0x0E,0x0C,0x0C,0x0C,0x0C,0x0C,0x1E,0x00},
    {0x00,0x00,0x33,0x7F,0x7F,0x6B,0x63,0x00},
    {0x00,0x00,0x1F,0x33,0x33,0x33,0x33,0x00},
    {0x00,0x00,0x1E,0x33,0x33,0x33,0x1E,0x00},
    {0x00,0x00,0x3B,0x66,0x66,0x3E,0x06,0x0F},
    {0x00,0x00,0x6E,0x33,0x33,0x3E,0x30,0x78},
    {0x00,0x00,0x3B,0x6E,0x66,0x06,0x0F,0x00},
    {0x00,0x00,0x3E,0x03,0x1E,0x30,0x1F,0x00},
    {0x08,0x0C,0x3E,0x0C,0x0C,0x2C,0x18,0x00},
    {0x00,0x00,0x33,0x33,0x33,0x33,0x6E,0x00},
    {0x00,0x00,0x33,0x33,0x33,0x1E,0x0C,0x00},
    {0x00,0x00,0x63,0x6B,0x7F,0x7F,0x36,0x00},
    {0x00,0x00,0x63,0x36,0x1C,0x36,0x63,0x00},
    {0x00,0x00,0x33,0x33,0x33,0x3E,0x30,0x1F},
    {0x00,0x00,0x3F,0x19,0x0C,0x26,0x3F,0x00},
    {0x38,0x0C,0x0C,0x07,0x0C,0x0C,0x38,0x00},
    {0x18,0x18,0x18,0x00,0x18,0x18,0x18,0x00},
    {0x07,0x0C,0x0C,0x38,0x0C,0x0C,0x07,0x00},
    {0x6E,0x3B,0x00,0x00,0x00,0x00,0x00,0x00}
};

 
#define C_BG     0xFF08050Fu
#define C_TEXT   0xFFC9B6FFu
#define C_DIM    0xFF3D3358u
#define C_HEAD   0xFF8E6CFFu
#define C_LINK   0xFF6E64FFu
#define C_RULE   0xFF2A2140u
#define C_BAR    0xFF130D22u

#define GW 8               /* glyph width  */
#define GH 8                

static void put_glyph(uint32_t *fb, int W, int H, int x, int y,
                      unsigned char ch, uint32_t col) {
    if (ch < 32 || ch > 126) ch = '?';
    const unsigned char *g = FONT[ch - 32];
    for (int r = 0; r < GH; r++) {
        unsigned char bits = g[r];
        int py = y + r;
        if (py < 0 || py >= H) continue;
        for (int c = 0; c < GW; c++) {
            if (!(bits & (0x80 >> c))) continue;
            int px = x + c;
            if (px < 0 || px >= W) continue;
            fb[(unsigned long)py * (unsigned long)W + (unsigned long)px] = col;
        }
    }
}

static int text_w(const char *s) { int n = 0; while (s[n]) n++; return n * GW; }

static void put_text(uint32_t *fb, int W, int H, int x, int y,
                     const char *s, uint32_t col, int maxcols) {
    int i = 0;
    for (; s[i] && (maxcols <= 0 || i < maxcols); i++)
        put_glyph(fb, W, H, x + i * GW, y, (unsigned char)s[i], col);
}

 

#define LINE_MAX 300

typedef struct {
    char text[120];
    uint32_t  col;
    int  indent;
    int  gap_after;     
    int  rule;         /* this line is a horizontal rule */
} Line;

static Line  g_lines[LINE_MAX];
static int   g_nlines;

static void line_add(const char *t, int n, uint32_t col, int indent, int gap) {
    if (g_nlines >= LINE_MAX) return;
    Line *l = &g_lines[g_nlines++];
    int k = 0;
    while (t[k] && k < n && k < (int)sizeof(l->text) - 1) { l->text[k] = t[k]; k++; }
    l->text[k] = 0;
    l->col = col;
    l->indent = indent;
    l->gap_after = gap;
    l->rule = 0;
}

 
static void emit_wrapped(const char *t, int cols, uint32_t col, int indent, int gap) {
    int pad = indent * 2;
    int room = cols - pad;
    if (room < 8) room = 8;
    char line[128];
    int li = 0;

    while (*t) {
         
        const char *w = t;
        while (*w && *w != ' ') w++;
        int wl = (int)(w - t);
        if (wl == 0) { t++; continue; }

        if (li > 0 && li + 1 + wl > room) {
            line[li] = 0;
            line_add(line, li, col, indent, 0);
            li = 0;
        }
        if (li > 0) line[li++] = ' ';
        if (wl > room) {
            /* hard split */
            int done = 0;
            while (done < wl) {
                int take = room - li;
                if (take > wl - done) take = wl - done;
                for (int i = 0; i < take; i++) line[li++] = t[done + i];
                done += take;
                line[li] = 0;
                line_add(line, li, col, indent, 0);
                li = 0;
            }
            g_lines[g_nlines - 1].gap_after = gap;
        } else {
            for (int i = 0; i < wl; i++) line[li++] = t[i];
        }
        t = w;
        while (*t == ' ') t++;
    }
    if (li > 0) {
        line[li] = 0;
        line_add(line, li, col, indent, gap);
    }
}

static void emit_rule(int cols) {
    if (g_nlines >= LINE_MAX) return;
    Line *l = &g_lines[g_nlines++];
    int n = cols - 4;
    if (n > (int)sizeof(l->text) - 1) n = (int)sizeof(l->text) - 1;
    for (int i = 0; i < n; i++) l->text[i] = '-';
    l->text[n] = 0;
    l->col = C_RULE;
    l->indent = 2;
    l->gap_after = 1;
    l->rule = 1;
}

 
static void layout(const MhEl *e, int n, int cols) {
    g_nlines = 0;
    char buf[128];

    for (int i = 0; i < n; i++) {
        const MhEl *el = &e[i];

        switch (el->tag) {
            case MH_SCRIPT:
            case MH_STYLE:
                continue;                    /* dropped, not rendered */

            case MH_TITLE:
                continue;                    /* <title> is metadata */

            case MH_H1: case MH_H2: case MH_H3:
            case MH_H4: case MH_H5: case MH_H6: {
                int lvl = el->tag - MH_H1;
                uint32_t col = el->fg ? el->fg : ((lvl == 0) ? C_HEAD : C_TEXT);
                emit_wrapped(el->text, cols - lvl * 2, col, 0, 1);
                 
                if (g_nlines > 0) {
                    int last = g_nlines - 1;
                    int len = 0;
                    while (g_lines[last].text[len]) len++;
                    Line *r = &g_lines[g_nlines < LINE_MAX ? g_nlines++ : last];
                    int n2 = len;
                    if (n2 > (int)sizeof(r->text) - 1) n2 = (int)sizeof(r->text) - 1;
                    for (int k = 0; k < n2; k++) r->text[k] = '=';
                    r->text[n2] = 0;
                    r->col = C_DIM;
                    r->indent = 0;
                    r->gap_after = 1;
                    r->rule = 0;
                }
                continue;
            }

            case MH_P:
                 
                emit_wrapped(el->text, cols, el->fg ? el->fg : C_TEXT, 0, 1);
                continue;

            case MH_LI:
                 
                buf[0] = '*'; buf[1] = ' '; buf[2] = 0;
                {
                    char joined[120];
                    int k = 0;
                    while (buf[k] && k < 118) { joined[k] = buf[k]; k++; }
                    int j = 0;
                    while (el->text[j] && k < 119) { joined[k++] = el->text[j++]; }
                    joined[k] = 0;
                    emit_wrapped(joined, cols - 2, C_TEXT, 1, 0);
                }
                continue;

            case MH_PRE:
            case MH_CODE:
                emit_wrapped(el->text, cols - 2, C_HEAD, 1, 0);
                continue;

            case MH_BLOCKQUOTE:
                emit_wrapped(el->text, cols - 4, C_DIM, 2, 0);
                continue;

            case MH_HR:
                emit_rule(cols);
                continue;

            case MH_BR:
                if (g_nlines < LINE_MAX) g_lines[g_nlines++].text[0] = 0;
                continue;

            case MH_A:
                emit_wrapped(el->text, cols, C_LINK, 0, 0);
                continue;

            case MH_IMG:
                 
                buf[0] = '['; buf[1] = 'i'; buf[2] = 'm'; buf[3] = 'g'; buf[4] = ']';
                buf[5] = 0;
                {
                    char joined[120];
                    int k = 0;
                    const char *p = "[img] ";
                    while (*p && k < 118) joined[k++] = *p++;
                    int j = 0;
                    while (el->alt[j] && k < 119) joined[k++] = el->alt[j++];
                    if (el->alt[0] == 0) {
                        k = 0;
                        p = "[img] (no alt text)";
                        while (*p && k < 119) joined[k++] = *p++;
                    }
                    joined[k] = 0;
                    emit_wrapped(joined, cols - 2, C_DIM, 1, 0);
                }
                continue;

            case MH_TEXT:
                if (el->text[0] == 0) continue;
                emit_wrapped(el->text, cols, el->fg ? el->fg : C_TEXT, 0, 0);
                continue;

            default:
                continue;
        }
    }
}

void _start(void) {
    const char *path = DEFAULT_PAGE;
     
    { char *av[8] = {0};
      if (SYS->get_argv(av) > 0 && av[1] && av[1][0]) path = av[1]; }

    int W = SYS->gfx_width();
    int H = SYS->gfx_height();
    if (W <= 0 || H <= 0) { W = 1280; H = 800; }

    unsigned long bytes = (unsigned long)W * (unsigned long)H * 4u;
    uint32_t *fb = (uint32_t *)SYS->mmap(0, bytes, PROT_READ | PROT_WRITE,
                              MAP_PRIVATE | MAP_ANONYMOUS);
    if (fb == (void *)-1) {
        printf("mysti: no memory for a %dx%d framebuffer\n", W, H);
        st_exit();
    }

    /* ---- read the page ---- */
    int h = SYS->open(path, ST_READ);
    if (h < 0) {
        printf("mysti: cannot open %s (%s)\n", path, st_strerror(h));
        printf("mysti: SYS->open takes ONE directory level, e.g. /DIR/FILE.HTML\n");
        st_exit();
    }
    unsigned long cap = 512u * 1024u;
    char *html = (char *)SYS->mmap(0, cap, PROT_READ | PROT_WRITE,
                                   MAP_PRIVATE | MAP_ANONYMOUS);
    if (html == (void *)-1) {
        printf("mysti: no memory for the page\n");
        st_exit();
    }
    unsigned long got = 0;
    int rc;
    while ((rc = SYS->read(h, html + got, (uint32_t)(cap - got - 1))) > 0) {
        got += (unsigned long)rc;
        if (got + 1 >= cap) break;
    }
    SYS->close(h);
    html[got] = 0;

    printf("mysti: %s -- %u bytes\n", path, (uint32_t)got);

     
    int nelem = 0;
    MhEl *els = (MhEl *)SYS->mmap(0, (unsigned long)MH_ELEM_MAX * sizeof(MhEl),
                                  PROT_READ | PROT_WRITE,
                                  MAP_PRIVATE | MAP_ANONYMOUS);
    if (els == (void *)-1) {
        printf("mysti: no memory for the element pool\n");
        st_exit();
    }
    char title[64];
    title[0] = 0;
    nelem = mh_parse(html, els, MH_ELEM_MAX, title, (int)sizeof(title));
    printf("mysti: %d element(s)", nelem);
    printf(", title=\"%s\"\n", title[0] ? title : "(none)");

    if (nelem <= 0) {
        printf("mysti: nothing to render\n");
        st_exit();
    }

    /* ---- chrome geometry ---- */
    int bar = 26;
    int rows_fit = (H - bar) / GH;
    if (rows_fit < 1) rows_fit = 1;
    int cols = W / GW;
    if (cols < 20) cols = 20;

    layout(els, nelem, cols);
    printf("mysti: %d line(s), %d visible\n", g_nlines, rows_fit);

    int scroll = 0;
    int frames = 0;
     
    uint32_t idle_ms = 0;
    #define IDLE_MS 4000

    for (;;) {
        /* background */
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++)
                fb[(unsigned long)y * (unsigned long)W + (unsigned long)x] = C_BG;

        /* ---- the listing ---- */
        for (int r = 0; r < rows_fit; r++) {
            int i = scroll + r;
            if (i >= g_nlines) break;
            Line *l = &g_lines[i];
            int y = bar + r * GH;
            int x = l->indent * GW * 2;
            put_text(fb, W, H, x, y, l->text, l->col, cols - l->indent * 2);
        }

         
        for (int y = 0; y < bar; y++)
            for (int x = 0; x < W; x++)
                fb[(unsigned long)y * (unsigned long)W + (unsigned long)x] = C_BAR;
        put_text(fb, W, H, 8, 5, title[0] ? title : "Mysti", C_HEAD, 0);
        {
            char st[64];
            int k = 0;
            const char *pre = "line ";
            while (*pre) st[k++] = *pre++;
            int a = scroll + 1, b = g_nlines;
            char tmp[16];
            int t = 0;
            if (!a) tmp[t++] = '0';
            while (a) { tmp[t++] = (char)('0' + a % 10); a /= 10; }
            while (t) st[k++] = tmp[--t];
            const char *mid = " of ";
            while (*mid) st[k++] = *mid++;
            t = 0;
            if (!b) tmp[t++] = '0';
            while (b) { tmp[t++] = (char)('0' + b % 10); b /= 10; }
            while (t) st[k++] = tmp[--t];
            st[k] = 0;
            put_text(fb, W, H, W - text_w(st) - 8, 5, st, C_DIM, 0);
        }

         
        int foot = H - 20;
        for (int y = foot; y < H; y++)
            for (int x = 0; x < W; x++)
                fb[(unsigned long)y * (unsigned long)W + (unsigned long)x] = C_BAR;
        put_text(fb, W, H, 8, foot + 2,
                 "Up/Down/PgUp/PgDn scroll   Home/End jump   Q quit", C_DIM, 0);

        SYS->gfx_upload(fb, W, H, W);
        SYS->gfx_present();

         
        EFI_INPUT_KEY k;
        frames++;
        if (!st_poll_key(&k, 40)) {
            idle_ms += 40;
            if (idle_ms >= IDLE_MS) break;
            continue;
        }
        idle_ms = 0;                      /* any key resets the clock */

         
        int quit = 0;
        if (k.UnicodeChar == 'q' || k.UnicodeChar == 'Q') quit = 1;
        if (k.UnicodeChar == 27) quit = 1;                 /* Esc */
        if (k.UnicodeChar == 0) {
            switch (k.ScanCode) {
                case 0x01: if (scroll > 0) scroll--; break;
                case 0x02: if (scroll < g_nlines - 1) scroll++; break;
                case 0x07: scroll -= rows_fit - 1; if (scroll < 0) scroll = 0; break;
                case 0x08: scroll += rows_fit - 1;
                           if (scroll > g_nlines - rows_fit) scroll = g_nlines - rows_fit;
                           if (scroll < 0) scroll = 0; break;
                case 0x05: scroll = 0; break;
                case 0x06: scroll = g_nlines - rows_fit; if (scroll < 0) scroll = 0; break;
            }
        }
        if (quit) break;
    }

    SYS->munmap(fb, bytes);
    SYS->munmap(els, (unsigned long)MH_ELEM_MAX * sizeof(MhEl));
    SYS->munmap(html, cap);
    printf("mysti:done frames=%d\n", frames);
    st_exit();
}