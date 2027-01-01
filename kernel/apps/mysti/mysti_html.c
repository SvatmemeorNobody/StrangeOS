 

#include "mysti_html.h"
#include "../../lib/console/fbcon.h"
#include "../../mem/heap.h"
#include "../../lib/libc/string.h"
#include "mysti_css.h"

static int js_script_add(const char *s, int n);

 
#define SCRIPT_MAX 16
static const char *g_script_at[SCRIPT_MAX];
static int        g_script_len[SCRIPT_MAX];
static int        g_script_n;
static int        g_script_dropped;

static char g_ext_css[MH_EXT_CSS_MAX][MH_EXT_URL_MAX];
static int  g_ext_css_n;
static char g_ext_js[MH_EXT_JS_MAX][MH_EXT_URL_MAX];
static int  g_ext_js_n;
static int  g_restyle = 0;

void mh_set_restyle(int on) { g_restyle = on; }

static int js_script_add(const char *s, int n) {
    if (g_script_n >= SCRIPT_MAX) { g_script_dropped = 1; return 0; }
    g_script_at[g_script_n] = s;
    g_script_len[g_script_n] = n;
    g_script_n++;
    return 1;
}

int mh_script_count(void)   { return g_script_n; }
int mh_script_dropped(void) { return g_script_dropped; }
int mh_script_len_at(int i) {
    if (i < 0 || i >= g_script_n) return 0;
    return g_script_len[i];
}
 
const char *mh_script_at(int i) {
    if (i < 0 || i >= g_script_n) return 0;
    return g_script_at[i];
}

int mh_ext_css_count(void) { return g_ext_css_n; }
const char *mh_ext_css_url(int i) { return (i >= 0 && i < g_ext_css_n) ? g_ext_css[i] : 0; }
int mh_ext_js_count(void) { return g_ext_js_n; }
const char *mh_ext_js_url(int i) { return (i >= 0 && i < g_ext_js_n) ? g_ext_js[i] : 0; }

static void ext_add_css(const char *url) {
    if (!url || !url[0] || g_ext_css_n >= MH_EXT_CSS_MAX) return;
    int i = 0;
    while (url[i] && i < MH_EXT_URL_MAX - 1) { g_ext_css[g_ext_css_n][i] = url[i]; i++; }
    g_ext_css[g_ext_css_n][i] = 0;
    g_ext_css_n++;
}
static void ext_add_js(const char *url) {
    if (!url || !url[0] || g_ext_js_n >= MH_EXT_JS_MAX) return;
    int i = 0;
    while (url[i] && i < MH_EXT_URL_MAX - 1) { g_ext_js[g_ext_js_n][i] = url[i]; i++; }
    g_ext_js[g_ext_js_n][i] = 0;
    g_ext_js_n++;
}

 
static const char *css_inline(const char *attr, const char *prop, int *outn) {
    int pl = 0;
    while (prop[pl]) pl++;
    int al = 0;
    while (attr[al]) al++;
    const char *found = 0;
    int fn = 0;
    for (int i = 0; i < al; ) {
        while (i < al && (attr[i] == ' ' || attr[i] == ';')) i++;
        int ns = i;
        while (i < al && attr[i] != ':' && attr[i] != ';') i++;
        int ne = i;
        if (i < al && attr[i] == ':') {
            i++;
            while (i < al && attr[i] == ' ') i++;
            int vs = i;
            while (i < al && attr[i] != ';') i++;
            int ve = i;
            while (ve > vs && attr[ve-1] == ' ') ve--;
            int nl = ne - ns;
            while (nl > 0 && attr[ns + nl - 1] == ' ') nl--;
            if (nl == pl) {
                int k = 0;
                while (k < pl && attr[ns+k] == prop[k]) k++;
                if (k == pl) { found = attr + vs; fn = ve - vs; }
            }
        } else if (i < al) i++;
    }
    *outn = fn;
    return found;
}

 
static int css_inline_display(const char *attr) {
    int n = 0;
    const char *v = css_inline(attr, "display", &n);
    if (!v || n == 0) return -1;
    if (n == 4 && v[0]=='n' && v[1]=='o' && v[2]=='n' && v[3]=='e') return 0;
    if (n == 6 && v[0]=='i' && v[1]=='n' && v[2]=='l' && v[3]=='i' && v[4]=='n' && v[5]=='e') return 2;
    if (n == 12 && v[0]=='i' && v[1]=='n' && v[2]=='l' && v[3]=='i' && v[4]=='n' && v[5]=='e' && v[6]=='-' && v[7]=='b' && v[8]=='l' && v[9]=='o' && v[10]=='c' && v[11]=='k') return 2;
    if (n == 5 && v[0]=='b' && v[1]=='l' && v[2]=='o' && v[3]=='c' && v[4]=='k') return 1;
    if (n == 4 && v[0]=='f' && v[1]=='l' && v[2]=='e' && v[3]=='x') return 3;
    if (n == 11 && v[0]=='i' && v[1]=='n' && v[2]=='l' && v[3]=='i' && v[4]=='n' && v[5]=='e' && v[6]=='-' && v[7]=='f' && v[8]=='l' && v[9]=='e' && v[10]=='x') return 3;
    if (n == 11 && v[0]=='-'&&v[1]=='w'&&v[2]=='e'&&v[3]=='b'&&v[4]=='k'&&v[5]=='i'&&v[6]=='t'&&v[7]=='-'&&v[8]=='f'&&v[9]=='l'&&v[10]=='e'&&v[11]=='x') return 3;
    if (n == 4 && v[0]=='g' && v[1]=='r' && v[2]=='i' && v[3]=='d') return 6;
    return -1;
}
static int css_inline_visibility(const char *attr) {
    int n = 0;
    const char *v = css_inline(attr, "visibility", &n);
    if (!v || n == 0) return -1;
     
    if (n == 6 && v[0]=='h' && v[1]=='i' && v[2]=='d' && v[3]=='d' && v[4]=='e' && v[5]=='n') return 1;
    return -1;
}
static int css_inline_num(const char *attr, const char *prop, int dflt) {
    int n = 0;
    const char *v = css_inline(attr, prop, &n);
    if (!v || n == 0) return dflt;
    /* shared length parser: px, em, rem, %, unitless (base 16px) */
    int val = css_len_px(v, n, 16);
    return val < 0 ? dflt : val;
}
 
static int css_inline_kw(const char *attr, const char *prop,
                         const char *yes, const char *no, int dflt) {
    int n = 0;
    const char *v = css_inline(attr, prop, &n);
    if (!v || n == 0) return dflt;
    int yl = 0; while (yes[yl]) yl++;
    int nl = 0; while (no[nl]) nl++;
    if (n == yl) { int k = 0; while (k < yl && v[k] == yes[k]) k++; if (k == yl) return 1; }
    if (n == nl) { int k = 0; while (k < nl && v[k] == no[k]) k++;  if (k == nl) return 0; }
    return dflt;
}

static int tag_id(const char *s, int n) {
    if (n == 1) {
        if (s[0] == 'p') return MH_P;
        if (s[0] == 'a') return MH_A;
        if (s[0] == 'b') return MH_B;
        if (s[0] == 'i') return MH_I;
        if (s[0] == 'h') return MH_H1;      /* handled below */
    }
    if (n == 2) {
        if (s[0]=='h' && s[1]>='1' && s[1]<='6') return MH_H1 + (s[1]-'1');
        if (s[0]=='d' && s[1]=='i') return MH_DIV;   /* "di" prefix, checked below */
        if (s[0]=='b' && s[1]=='r') return MH_BR;
        if (s[0]=='h' && s[1]=='r') return MH_HR;
        if (s[0]=='e' && s[1]=='m') return MH_EM;
        if (s[0]=='o' && s[1]=='l') return MH_OL;
        if (s[0]=='u' && s[1]=='l') return MH_UL;
        if (s[0]=='l' && s[1]=='i') return MH_LI;
        if (s[0]=='t' && s[1]=='d') return MH_TD;
        if (s[0]=='t' && s[1]=='r') return MH_TR;
    }
    if (n == 3) {
        if (s[0]=='d' && s[1]=='i' && s[2]=='v') return MH_DIV;
        if (s[0]=='i' && s[1]=='m' && s[2]=='g') return MH_IMG;
        if (s[0]=='p' && s[1]=='r' && s[2]=='e') return MH_PRE;
         
        if (s[0]=='s' && s[1]=='v' && s[2]=='g') return MH_SVG;
    }
    if (n == 4) {
         
        if (s[0]=='s' && s[1]=='p' && s[2]=='a' && s[3]=='n') return MH_SPAN;
        if (s[0]=='c' && s[1]=='o' && s[2]=='d' && s[3]=='e') return MH_CODE;
        if (s[0]=='t' && s[1]=='e' && s[2]=='x' && s[3]=='t') return MH_TEXT; /* textarea: drop */
        if (s[0]=='b' && s[1]=='o' && s[2]=='d' && s[3]=='y') return MH_BODY;
        if (s[0]=='h' && s[1]=='t' && s[2]=='m' && s[3]=='l') return MH_HTML;
        if (s[0]=='f' && s[1]=='o' && s[2]=='r' && s[3]=='m') return MH_FORM;
        if (s[0]=='l' && s[1]=='i' && s[2]=='n' && s[3]=='k') return MH_LINK;
    }
    if (n == 5) {
        if (s[0]=='t' && s[1]=='a' && s[2]=='b' && s[3]=='l' && s[4]=='e') return MH_TABLE;
        if (s[0]=='t' && s[1]=='i' && s[2]=='t' && s[3]=='l' && s[4]=='e') return MH_TITLE;
        if (s[0]=='s' && s[1]=='t' && s[2]=='y' && s[3]=='l' && s[4]=='e') return MH_STYLE;
        if (s[0]=='i' && s[1]=='n' && s[2]=='p' && s[3]=='u' && s[4]=='t') return MH_INPUT;
        if (s[0]=='l' && s[1]=='a' && s[2]=='b' && s[3]=='e' && s[4]=='l') return MH_LABEL;
    }
    if (n == 4) {
        if (s[0]=='f' && s[1]=='o' && s[2]=='r' && s[3]=='m') return MH_FORM;
    }
    if (n == 6) {
        if (s[0]=='c' && s[1]=='e' && s[2]=='n' && s[3]=='t' && s[4]=='e' && s[5]=='r') return MH_CENTER;
        if (s[0]=='s' && s[1]=='e' && s[2]=='l' && s[3]=='e' && s[4]=='c' && s[5]=='t') return MH_SELECT;
        if (s[0]=='o' && s[1]=='p' && s[2]=='t' && s[3]=='i' && s[4]=='o' && s[5]=='n') return MH_OPTION;
        if (s[0]=='b' && s[1]=='u' && s[2]=='t' && s[3]=='t' && s[4]=='o' && s[5]=='n') return MH_BUTTON;
        if (s[0]=='s' && s[1]=='c' && s[2]=='r' && s[3]=='i' && s[4]=='p' && s[5]=='t') return MH_SCRIPT;
        if (s[0]=='e' && s[1]=='l' && s[2]=='l' && s[3]=='i' && s[4]=='p' && s[5]=='s') return MH_SVG_ELLIPSE;
        if (s[0]=='p' && s[1]=='o' && s[2]=='l' && s[3]=='y' && s[4]=='g' && s[5]=='o') return MH_SVG_POLYGON;
    }
    if (n == 4) {
        if (s[0]=='t' && s[1]=='e' && s[2]=='x' && s[3]=='t') return MH_SVG_TEXT;
    }
    if (n == 5) {
        if (s[0]=='c' && s[1]=='i' && s[2]=='r' && s[3]=='c' && s[4]=='l') return MH_SVG_CIRCLE;
        if (s[0]=='l' && s[1]=='i' && s[2]=='n' && s[3]=='e') return MH_SVG_LINE;
        if (s[0]=='p' && s[1]=='a' && s[2]=='t' && s[3]=='h') return MH_SVG_PATH;
        if (s[0]=='r' && s[1]=='e' && s[2]=='c' && s[3]=='t') return MH_SVG_RECT;
    }
    if (n == 8) {
        if (s[0]=='p' && s[1]=='o' && s[2]=='l' && s[3]=='y' && s[4]=='l' &&
            s[5]=='i' && s[6]=='n' && s[7]=='e') return MH_SVG_POLYLINE;
    }
    if (n == 1) {
        if (s[0]=='g') return MH_SVG_G;
    }
    if (n == 10) {
        if (s[0]=='b' && s[1]=='l' && s[2]=='o' && s[3]=='c' && s[4]=='k' &&
            s[5]=='q' && s[6]=='u' && s[7]=='o' && s[8]=='t' && s[9]=='e') return MH_BLOCKQUOTE;
    }
    /* modern semantic tags mapped to existing layout primitives */
    if (n == 3) { if (s[0]=='n'&&s[1]=='a'&&s[2]=='v') return MH_DIV; }
    if (n == 4) { if (s[0]=='m'&&s[1]=='a'&&s[2]=='i'&&s[3]=='n') return MH_DIV; }
    if (n == 5) { if (s[0]=='a'&&s[1]=='s'&&s[2]=='i'&&s[3]=='d'&&s[4]=='e') return MH_DIV; }
    if (n == 6) {
        if (s[0]=='h'&&s[1]=='e'&&s[2]=='a'&&s[3]=='d'&&s[4]=='e'&&s[5]=='r') return MH_DIV;
        if (s[0]=='f'&&s[1]=='o'&&s[2]=='o'&&s[3]=='t'&&s[4]=='e'&&s[5]=='r') return MH_DIV;
        if (s[0]=='f'&&s[1]=='i'&&s[2]=='g'&&s[3]=='u'&&s[4]=='r'&&s[5]=='e') return MH_DIV;
        if (s[0]=='h'&&s[1]=='g'&&s[2]=='r'&&s[3]=='o'&&s[4]=='u'&&s[5]=='p') return MH_DIV;
    }
    if (n == 7) {
        if (s[0]=='s'&&s[1]=='e'&&s[2]=='c'&&s[3]=='t'&&s[4]=='i'&&s[5]=='o'&&s[6]=='n') return MH_DIV;
        if (s[0]=='a'&&s[1]=='r'&&s[2]=='t'&&s[3]=='i'&&s[4]=='c'&&s[5]=='l'&&s[6]=='e') return MH_DIV;
        if (s[0]=='p'&&s[1]=='i'&&s[2]=='c'&&s[3]=='t'&&s[4]=='u'&&s[5]=='r'&&s[6]=='e') return MH_DIV;
        if (s[0]=='s'&&s[1]=='u'&&s[2]=='m'&&s[3]=='m'&&s[4]=='a'&&s[5]=='r'&&s[6]=='y') return MH_DIV;
        if (s[0]=='d'&&s[1]=='e'&&s[2]=='t'&&s[3]=='a'&&s[4]=='i'&&s[5]=='l'&&s[6]=='s') return MH_DIV;
        if (s[0]=='a'&&s[1]=='d'&&s[2]=='d'&&s[3]=='r'&&s[4]=='e'&&s[5]=='s'&&s[6]=='s') return MH_DIV;
    }
    if (n == 10) {
        if (s[0]=='f'&&s[1]=='i'&&s[2]=='g'&&s[3]=='c'&&s[4]=='a'&&s[5]=='p'&&s[6]=='t'&&s[7]=='i'&&s[8]=='o'&&s[9]=='n') return MH_DIV;
    }
    return -1;
}

 
 
 
#define MH_ID_MAX 96
typedef struct { char id[40]; int el; } MhId;
static MhId g_mh_id[MH_ID_MAX];
static int  g_mh_id_n;

 
void mh_id_reset(void) { g_mh_id_n = 0; }

static void mh_id_add(const char *v, int el) {
    if (g_mh_id_n >= MH_ID_MAX) return;
    MhId *d = &g_mh_id[g_mh_id_n];
    int i = 0;
    while (v[i] && i < 39) { d->id[i] = v[i]; i++; }
    d->id[i] = 0;
    if (!d->id[0]) return;                 /* id="" is not an anchor */
    d->el = el;
    g_mh_id_n++;
}

/* -> element index, or -1. */
int mh_id_find(const char *name) {
    if (!name || !name[0]) return -1;
    for (int k = 0; k < g_mh_id_n; k++) {
        const char *a = g_mh_id[k].id, *b = name;
        while (*a && *b && *a == *b) { a++; b++; }
        if (*a == 0 && *b == 0) return g_mh_id[k].el;
    }
    return -1;
}

 
MhInput g_mh_inputs[MH_INPUT_MAX];
int     g_mh_input_n = 0;
MhForm  g_mh_forms[MH_FORM_MAX];
int     g_mh_form_n = 0;

void mh_forms_clear(void) {
    g_mh_input_n = 0;
    g_mh_form_n = 0;
}

static int is_nesting(int t) {
    return t != MH_BR && t != MH_HR && t != MH_IMG;
}

static int is_block(int t) {
    return t == MH_H1 || t == MH_H2 || t == MH_H3 || t == MH_H4 || t == MH_H5 ||
           t == MH_H6 || t == MH_P || t == MH_DIV || t == MH_BR || t == MH_HR ||
           t == MH_UL || t == MH_OL || t == MH_LI || t == MH_PRE ||
           t == MH_BLOCKQUOTE || t == MH_TABLE || t == MH_TR || t == MH_TD ||
           t == MH_IMG || t == MH_CENTER || t == MH_SELECT ||
           t == MH_HTML || t == MH_BODY;
}

/* Decode one entity at *pp, advancing it. Returns the character, or 0 if the
 * sequence is not an entity -- in which case the caller emits the '&' and moves
 * on, which is the right behaviour for a bare ampersand. */
static int entity(const char **pp) {
    const char *p = *pp + 1;
    if (*p == '#') {
        int v = 0; p++;
        while (*p >= '0' && *p <= '9') { v = v * 10 + (*p - '0'); p++; }
        if (*p == ';') p++;
        *pp = p;
         
        if (v > 32 && v < 127) return v;
        return ' ';
    }
     
    static const char *const N[] = {
        "amp","lt","gt","quot","nbsp",
        "copy","reg","deg","bull","middot",       /* (c) (r) o * .        */
        "times","divide","plusmn","micro","para",/*  x   /   +-   u  P   */
        "hellip","mdash","ndash",                 /* ...  -    -         */
        "laquo","raquo","ldquo","rdquo",          /* "  "  "  "           */
        "lsquo","rsquo","trade","euro","sect"     /* '  '  (tm)  EUR  SS   */
    };
    static const int V[] = {
        '&','<','>','"', 32,
        '(', 'R', 'o', '*', '.',
        'x', '/', '+', 'u', 'P',
        '.', '-',   '-',
        '"', '"', '"', '"',
        '\'', '\'', 'T', 'E', 'S'
    };
    for (int i = 0; i < (int)(sizeof(V) / sizeof(V[0])); i++) {
        int k = 0;
        while (N[i][k] && p[k] && N[i][k] == p[k]) k++;
        if (N[i][k] == 0 && p[k] == ';') {
            *pp = p + k + 1;
            return V[i];
        }
    }
    return 0;
}

 
static int decode_entities(char *s, int max) {
    int r = 0, w = 0;
    while (s[r] && w < max - 1) {
        if (s[r] == '&') {
            const char *q = s + r;
            int c = entity(&q);
            if (c) {
                s[w++] = (char)c;
                r = (int)(q - s);
                continue;
            }
        }
        s[w++] = s[r++];
    }
    s[w] = 0;
    return w;
}

 
static const char *const TAGNAME[] = {
    "text","h1","h2","h3","h4","h5","h6","p","div","br","hr",
    "b","i","em","strong","a","span","ul","ol","li","pre","code","blockquote",
    "table","tr","td","img","title","script","style",
    "svg",
     
    "input","form","center","label","select","option","button",
    "html","body",
    "link"};
_Static_assert(sizeof(TAGNAME)/sizeof(TAGNAME[0]) == MH_TAG_N,
               "TAGNAME is out of step with the tag enum");

const char *mh_tag_name(int tag) {
    return (tag >= 0 && tag < MH_TAG_N) ? TAGNAME[tag] : 0;
}

 

MhSvgDoc g_mh_svg[MH_SVG_MAX];

 
MhGrad g_mh_grad[MH_GRAD_MAX];
int    g_mh_grad_n;

void mh_grad_clear(void) { g_mh_grad_n = 0; }

 
int g_css_dbg_left = 6;

 
static void mh_dbg_int(int v) {
    char b[16];
    int n = 0;
    if (v < 0) { fbcon_dbg("-"); v = -v; }
    if (!v) { fbcon_dbg("0"); return; }
    while (v > 0 && n < 15) { b[n++] = (char)('0' + v % 10); v /= 10; }
    while (n) fbcon_dbg_ch(b[--n]);
}

 

/* The next whitespace-delimited token in [s, s+n). Returns its length, or 0. */
static int css_tok(const char *s, int n, int *i, const char **tok) {
    while (*i < n && (s[*i] == ' ' || s[*i] == ',' || s[*i] == '	')) (*i)++;
    if (*i >= n) return 0;
    int st = *i;
    while (*i < n && s[*i] != ' ' && s[*i] != ',' && s[*i] != '	') (*i)++;
    *tok = s + st;
    return *i - st;
}

/* A length in px, or -1. */
static int css_len(const char *t, int n) {
    int v = 0, any = 0, i = 0;
    while (i < n && t[i] >= '0' && t[i] <= '9') { v = v * 10 + (t[i] - '0'); i++; any = 1; }
    if (!any) return -1;
    if (i < n && t[i] == '.') { i++; while (i < n && t[i] >= '0' && t[i] <= '9') i++; }
    return v;
}

 
static int mh_parse_shadow(const char *v, int n, int *dx, int *dy, int *blur,
                           MHColor *col, int *inset) {
    if (!v || n <= 0) return 0;
    *dx = 0; *dy = 0; *blur = 0; *col = 0; *inset = 0;
    int i = 0;
    const char *t; int tn;
    int lens[3] = {0, 0, 0}, nl = 0;
    MHColor c = 0;

    while ((tn = css_tok(v, n, &i, &t)) != 0) {
        if (tn == 5 && !strncmp(t, "inset", 5)) { *inset = 1; continue; }
        int L = css_len(t, tn);
        if (L >= 0 && nl < 3) { lens[nl++] = L; continue; }
         
        MHColor cc = css_colour(t, tn);
        if (cc) c = cc;
    }
    if (nl < 2 || !c) return 0;
    *dx = lens[0]; *dy = lens[1];
    if (nl > 2) *blur = lens[2];
    *col = c;
    return 1;
}

 
static int mh_parse_grad(const char *v, int n) {
    if (!v || n <= 0) return 0;
     
    int kind = -1;
    const char *p = 0;
     
    if (n > 15 && !strncmp(v, "linear-gradient", 15))   { kind = 0; p = v + 15; }
    else if (n > 15 && !strncmp(v, "radial-gradient", 15)) { kind = 1; p = v + 15; }
    if (kind < 0) return 0;
    while (p < v + n && (*p == '(' || *p == ' ')) p++;
    const char *end = v + n;
    while (end > p && (end[-1] == ')' || end[-1] == ' ')) end--;
    int pn = (int)(end - p);
    if (pn <= 0) return 0;
    if (g_mh_grad_n >= MH_GRAD_MAX) return 0;

    MhGrad g;
    memset(&g, 0, sizeof g);
    g.kind = kind;
    g.ang = 180;           
    g.cx = 500; g.cy = 500; g.r = 700;

    int i = 0;
    const char *t; int tn;
    while ((tn = css_tok(p, pn, &i, &t)) != 0) {
        if (tn == 2 && t[0] == 'a' && t[1] == 't') continue;
        if (kind == 0 && tn > 3 && t[tn-1] == 'g') {
             
            int L = css_len(t, tn);
            if (L >= 0) g.ang = L;
            continue;
        }
         
        const char *cp = t; int cn = tn;
        int pos = -1;
         
        int k = 0;
        while (k < cn && cp[k] != ' ') k++;
        int ccol_len = k;
        if (k < cn) {
            const char *pp = cp + k + 1;
            int pl = (int)(cn - k - 1);
            int L = css_len(pp, pl);
            if (L >= 0) { pos = L * 10; ccol_len = k; }   /* percent -> per-mille */
        }
        MHColor c = css_colour(cp, ccol_len);
        if (!c || g.n >= 8) continue;
        g.col[g.n] = c;
        g.pos[g.n] = (pos < 0) ? (g.n ? 1000 : 0) : pos;
        g.n++;
    }
    if (g.n < 2) return 0;
     
    int last = 0;
    for (int k = 0; k < g.n; k++) {
        if (k == 0 && g.pos[0] == 0 && g.n > 1) { /* keep */ }
        if (k > 0 && g.pos[k] <= last) g.pos[k] = last + 1;
        last = g.pos[k];
    }
    g_mh_grad[g_mh_grad_n] = g;
    return ++g_mh_grad_n;
}
static int g_mh_svg_n = 0;

int  mh_svg_count(void) { return g_mh_svg_n; }
void mh_svg_clear(void) {
    for (int i = 0; i < g_mh_svg_n; i++) {
        for (int j = 0; j < g_mh_svg[i].n; j++)
            if (g_mh_svg[i].sh[j].text) kfree(g_mh_svg[i].sh[j].text);
        if (g_mh_svg[i].sh) kfree(g_mh_svg[i].sh);
    }
    g_mh_svg_n = 0;
}

 
 
static int svg_num(const char *p, int *out) {
    int neg = 0, val = 0, any = 0;
    const char *start = p;
    if (*p == '-') { neg = 1; p++; }
    while (*p >= '0' && *p <= '9') { val = val * 10 + (*p - '0'); p++; any = 1; }
    if (*p == '.') {
        p++;
        int frac = 0, div = 1;
        while (*p >= '0' && *p <= '9') { frac = frac * 10 + (*p - '0'); div *= 10; p++; any = 1; }
        val = val * div + frac;
    }
    *out = neg ? -val : val;
    return any ? (int)(p - start) : 0;
}

 
static int svg_colour(const char *v, int n) {
    return css_colour(v, n);
}

 
static void svg_transform(const char *v, int *tx, int *ty) {
    *tx = *ty = 0;
    const char *q = v;
    while (*q) {
        if (q[0]=='t' && q[1]=='r' && q[2]=='a' && q[3]=='n' && q[4]=='s' &&
            q[5]=='l' && q[6]=='a' && q[7]=='t' && q[8]=='e') {
            q += 9;
            while (*q && *q != '(') q++;
            if (*q) q++;
            int a = 0, b = 0;
            if (svg_num(q, &a)) {
                while (*q && *q != ',' && *q != ')') q++;
                if (*q == ',') { q++; svg_num(q, &b); }
            }
            *tx = a; *ty = b;
            return;
        }
        q++;
    }
}

 
static const char *svg_parse_one(const char *p, MhSvgDoc *d) {
    /* name */
    char nm[16]; int nl = 0;
    while (*p && *p != '>' && *p != ' ' && *p != '/' && nl < 15) {
        char c = *p++;
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        nm[nl++] = c;
    }
    nm[nl] = 0;

    /* attributes */
    int x=0,y=0,w=0,h=0, cx=0,cy=0,r=0, rx=0,ry=0, x1=0,y1=0,x2=0,y2=0;
    int fill=0, stroke=0, sw=1, opacity=256, fs=16, tx=0, ty=0;
    char *text = NULL;
    int selfclose = 0;

    for (;;) {
        const char *aprev = p;
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        if (*p == '>' || *p == 0) break;
        if (*p == '/') { selfclose = 1; p++; continue; }
        char an[16]; int al = 0;
         
        while (*p && *p != '=' && *p != '>' && *p != ' ' &&
               *p != '"' && *p != '\'' && al < 15) {
            char c = *p++;
            if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
            an[al++] = c;
        }
        an[al] = 0;
         
        char vbuf[1024];
        const char *val = vbuf;
        int vl = 0;
        if (*p == '=') {
            p++;
            while (*p == ' ' || *p == '\t') p++;
            char q = 0;
            if (*p == '"' || *p == '\'') { q = *p; p++; }
            while (*p && vl < (int)sizeof(vbuf) - 1) {
                if (q && *p == q) { p++; break; }
                if (!q && (*p == '>' || *p == ' ' || *p == '\t')) break;
                vbuf[vl++] = *p++;
            }
            vbuf[vl] = 0;
        } else {
            vbuf[0] = 0;
        }
        if (p == aprev) p++;

        if (!strcmp(an, "x")) svg_num(val, &x);
        else if (!strcmp(an, "y")) svg_num(val, &y);
        else if (!strcmp(an, "width")) svg_num(val, &w);
        else if (!strcmp(an, "height")) svg_num(val, &h);
        else if (!strcmp(an, "cx")) svg_num(val, &cx);
        else if (!strcmp(an, "cy")) svg_num(val, &cy);
        else if (!strcmp(an, "r")) svg_num(val, &r);
        else if (!strcmp(an, "rx")) svg_num(val, &rx);
        else if (!strcmp(an, "ry")) svg_num(val, &ry);
        else if (!strcmp(an, "x1")) svg_num(val, &x1);
        else if (!strcmp(an, "y1")) svg_num(val, &y1);
        else if (!strcmp(an, "x2")) svg_num(val, &x2);
        else if (!strcmp(an, "y2")) svg_num(val, &y2);
        else if (!strcmp(an, "fill")) fill = svg_colour(val, vl);
        else if (!strcmp(an, "stroke")) stroke = svg_colour(val, vl);
        else if (!strcmp(an, "stroke-width")) svg_num(val, &sw);
        else if (!strcmp(an, "opacity")) {
            int o = 0; svg_num(val, &o);
            if (o < 0) o = 0; if (o > 256) o = 256;
            opacity = o;
        }
        else if (!strcmp(an, "font-size")) svg_num(val, &fs);
        else if (!strcmp(an, "transform")) svg_transform(val, &tx, &ty);
        else if (!strcmp(an, "points") || !strcmp(an, "d")) {
            int len = vl;
            text = (char *)kzalloc((UINTN)(len + 1));
            if (text) { for (int i = 0; i < len; i++) text[i] = val[i]; text[len] = 0; }
        }
    }

    /* text content for <text> */
    if (!strcmp(nm, "text") && !selfclose) {
         
        if (*p == '>') p++;
        const char *ts = p;
        while (*p && !(*p == '<' && p[1] == '/')) p++;
        int len = (int)(p - ts);
        text = (char *)kzalloc((UINTN)(len + 1));
        if (text) { for (int i = 0; i < len; i++) text[i] = ts[i]; text[len] = 0; }
    }

    /* classify */
    int type = -1;
    if (!strcmp(nm, "rect")) type = MH_SVG_RECT;
    else if (!strcmp(nm, "circle")) type = MH_SVG_CIRCLE;
    else if (!strcmp(nm, "ellipse")) type = MH_SVG_ELLIPSE;
    else if (!strcmp(nm, "line")) type = MH_SVG_LINE;
    else if (!strcmp(nm, "polygon")) type = MH_SVG_POLYGON;
    else if (!strcmp(nm, "polyline")) type = MH_SVG_POLYLINE;
    else if (!strcmp(nm, "path")) type = MH_SVG_PATH;
    else if (!strcmp(nm, "text")) type = MH_SVG_TEXT;
    else if (!strcmp(nm, "g")) type = -2;   /* group: recurse below */

    if (type >= 0) {
        if (d->n >= d->cap) {
            d->cap = d->cap ? d->cap * 2 : 16;
            d->sh = (MhSvgShape *)krealloc(d->sh, (UINTN)d->cap * sizeof(MhSvgShape));
        }
        if (d->sh) {
            MhSvgShape *sh = &d->sh[d->n++];
            memset(sh, 0, sizeof *sh);
            sh->type = type;
            sh->x = x; sh->y = y; sh->w = w; sh->h = h;
            sh->cx = cx; sh->cy = cy; sh->r = r;
            sh->rx = rx; sh->ry = ry;
            sh->x1 = x1; sh->y1 = y1; sh->x2 = x2; sh->y2 = y2;
            sh->fill = fill; sh->stroke = stroke; sh->sw = sw;
            sh->opacity = opacity; sh->fs = fs;
            sh->tx = tx; sh->ty = ty;
            sh->text = text;
        }
    }
    if (text && type < 0) kfree(text);
    return p;
}

 
static const char *svg_parse(const char *p, MhSvgDoc *d) {
    /* skip to end of the opening tag */
    int vbw = 0, vbh = 0, vbx = 0, vby = 0;
    int w = 0, h = 0;
    while (*p && *p != '>') {
         
        if (p[0]=='v' && p[1]=='i' && p[2]=='e' && p[3]=='w' &&
            (p[4]=='B' || p[4]=='b') && (p[5]=='o') && (p[6]=='x')) {
            p += 7;
            while (*p && *p != '"') p++;
            if (*p) p++;
             
            p += svg_num(p, &vbx);
            while (*p && (*p==' '||*p=='\t')) p++;
            p += svg_num(p, &vby);
            while (*p && (*p==' '||*p=='\t')) p++;
            p += svg_num(p, &vbw);
            while (*p && (*p==' '||*p=='\t')) p++;
            p += svg_num(p, &vbh);
            while (*p && *p != '"' && *p != '>') p++;
        }
        else if (p[0]=='w' && p[1]=='i' && p[2]=='d' && p[3]=='t' && p[4]=='h') {
            p += 5; while (*p && *p != '"') p++; if (*p) p++;
            svg_num(p, &w);
        }
        else if (p[0]=='h' && p[1]=='e' && p[2]=='i' && p[3]=='g' && p[4]=='h' && p[5]=='t') {
            p += 6; while (*p && *p != '"') p++; if (*p) p++;
            svg_num(p, &h);
        }
        p++;
    }
    if (*p == '>') p++;
    d->w = w; d->h = h;
    d->vbx = vbx; d->vby = vby; d->vbw = vbw; d->vbh = vbh;

    /* parse children until </svg> */
    int guard = 0;
    while (*p && guard++ < 100000) {
        if (*p == '<' && p[1] == '!') {
            /* comment: skip to > */
            while (*p && *p != '>') p++;
            if (*p) p++;
            continue;
        }
        if (*p == '<' && p[1] == '/') {
            if (p[2]=='s' && p[3]=='v' && p[4]=='g' && p[5]=='>') {
                p += 6;
                break;
            }
        }
        if (*p == '<' && p[1] != '/') {
            const char *save = p;
            p = svg_parse_one(p + 1, d);
            if (!p) { p = save + 1; }
            continue;
        }
        p++;
    }
    return p;
}

int mh_parse(const char *html, MhEl *out, int max, char *title_out, int title_max) {
    mh_id_reset();           
    mh_forms_clear();       /* so do the form controls                     */
    if (!g_restyle) {
        css_clear();            /* rules belong to ONE document                */
        g_script_n = 0;         /* scripts belong to ONE document               */
        g_script_dropped = 0;
        g_ext_css_n = 0; g_ext_js_n = 0;
    }
    int n = 0, depth = 0;
    int in_title = 0;
    int hidden_depth = -1;    
     
    MHColor stack_fg[32];
    MHColor stack_bg[32];
    int     stack_bold[32], stack_italic[32], stack_under[32];
    int     stack_align[32], stack_size[32];
     
    int     stack_xform[32], stack_lsp[32], stack_lh[32];
    int     css_depth = 0;
     
    int cur_form = -1;
     
    if (title_out && title_max > 0) title_out[0] = 0;
    const char *p = html;

    int guard = 0;
     
    while (*p && n < max - 1 && guard++ < 2000000) {
        if (*p != '<') {
            /* Text run. */
             
            int src_start = (int)(p - html);
            int k = 0;
            while (*p && *p != '<' && k < 158) {
                if (*p == '&') {
                    const char *q = p;
                    int c = entity(&q);
                    if (c) { out[n].text[k++] = (char)c; p = q; continue; }
                }
                out[n].text[k++] = *p++;
            }
            out[n].text[k] = 0;

             
            int only_ws = 1, nls = 0;
            for (int q = 0; q < k; q++) {
                if (out[n].text[q] == '\n') nls++;
                else if (out[n].text[q] != ' ' && out[n].text[q] != '\t'
                         && out[n].text[q] != '\r') { only_ws = 0; break; }
            }
            if (only_ws && nls < 2) continue;

            /* <title> is metadata. The TAG is dropped (n-- further down) but the
             * text between <title> and </title> was still being emitted as body
             * content, so the page printed its own title as its first line. The
             * title is what goes in the tab, not what goes on the page. */
            if (in_title) {
                 
                int w = 0;
                for (int q = 0; q < k; q++) {
                    if (title_out && w < title_max - 1) title_out[w++] = out[n].text[q];
                }
                if (title_out && title_max > 0) title_out[w] = 0;
                continue;
            }

            if (k > 0 && hidden_depth < 0) {
                out[n].tag = MH_TEXT;
                out[n].depth = depth;
                 
                out[n].fg   = css_depth ? stack_fg[css_depth - 1]   : 0;
                out[n].bg   = css_depth ? stack_bg[css_depth - 1]   : 0;
                out[n].bold = css_depth ? stack_bold[css_depth - 1] : 0;
                out[n].italic = css_depth ? stack_italic[css_depth - 1] : 0;
                out[n].underline = css_depth ? stack_under[css_depth - 1] : 0;
                out[n].align = css_depth ? stack_align[css_depth - 1] : 0;
                 
                out[n].size = css_depth ? stack_size[css_depth - 1] : 1;
                out[n].xform = css_depth ? stack_xform[css_depth - 1] : 0;
                out[n].lsp   = css_depth ? stack_lsp[css_depth - 1]   : 0;
                out[n].lh    = css_depth ? stack_lh[css_depth - 1]    : 100;
                n++;
            }
            continue;
        }

        /* A tag. */
        p++;
        if (*p == '!') {                       /* comment or doctype: skip */
            while (*p && *p != '>') p++;
            if (*p) p++;
            continue;
        }
        int closing = 0;
        if (*p == '/') { closing = 1; p++; }

        char name[16];
        int nl = 0;
        while (*p && *p != '>' && *p != ' ' && *p != '/' && nl < 15) {
            char c = *p++;
            if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
            name[nl++] = c;
        }
        name[nl] = 0;
        int t = tag_id(name, nl);

        if (t == MH_SVG) {
             
             
            if (g_mh_svg_n < MH_SVG_MAX) {
                MhSvgDoc *d = &g_mh_svg[g_mh_svg_n];
                memset(d, 0, sizeof *d);
                p = svg_parse(p, d);
                g_mh_svg_n++;
            } else {
                while (*p && !(*p=='<' && p[1]=='/' && p[2]=='s' &&
                               p[3]=='v' && p[4]=='g')) p++;
                if (*p) p += 6;
            }
            continue;
        }

        if (closing) {
            if (t >= 0 && depth > 0) depth--;
             
            if (t >= 0 && css_depth > 0 &&
                t != MH_BR && t != MH_HR && t != MH_IMG &&
                t != MH_SCRIPT && t != MH_STYLE)
                css_depth--;
             
            if (t == MH_TITLE) in_title = 0;
            if (t == MH_FORM) cur_form = -1;
            while (*p && *p != '>') p++;
            if (*p) p++;
            continue;
        }
        if (t < 0) {                            /* unknown: skip the tag */
            while (*p && *p != '>') p++;
            if (*p) p++;
            continue;
        }

        /* Attributes. */
        char href[ED_PATH_MAX] = "", src[ED_PATH_MAX] = "", alt[48] = "";
        static char href_full[600], src_full[600]; href_full[0]=0; src_full[0]=0;
        int cls = 0;
         
        char cls_name[96] = "";
        char style_attr[128] = "";
        int  my_hidden = 0;
        /* The form-control attributes. Collected here and turned into a side
         * table entry when the element is emitted, because that is the only
         * point where it is known that this tag IS an input. */
        char aname[48] = "", avalue[64] = "", atype[12] = "", aplace[48] = "";
        char aaction[96] = "", amethod[8] = "", atitle[48] = "", arel[32] = "";
        char abgcolor[16] = "";
        char aalign[16] = "";
        int  asize = 0;
        for (;;) {
            const char *aprev = p;
            while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
            if (*p == '>' || *p == 0) break;
            if (*p == '/') { p++; continue; }
            char an[16]; int al = 0;
            while (*p && *p != '=' && *p != '>' && *p != ' ' && al < 15) {
                char c = *p++;
                if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
                an[al++] = c;
            }
            an[al] = 0;
            while (*p == ' ') p++;
            static char val[600]; int vl = 0;
            int vcap = (int)(sizeof(val)) - 1;
            if (*p == '=') {
                p++;
                while (*p == ' ') p++;
                char q = 0;
                if (*p == '"' || *p == '\'') { q = *p++; }
                while (*p && *p != '>' && vl < vcap) {
                    if (q && *p == q) { p++; break; }
                    if (!q && (*p == ' ' || *p == '\t')) break;
                    val[vl++] = *p++;
                }
                val[vl] = 0;
            }
             
            if (p == aprev) p++;
             
            decode_entities(val, vcap + 1);
            if (al == 4 && an[0]=='h' && an[1]=='r' && an[2]=='e' && an[3]=='f') {
                { int i=0; while (val[i] && i < 599) { href_full[i]=val[i]; i++; } href_full[i]=0; }
                int i=0; while (val[i] && i < ED_PATH_MAX-1) { href[i]=val[i]; i++; } href[i]=0;
            }
            else if (al == 3 && an[0]=='s' && an[1]=='r' && an[2]=='c') {
                { int i=0; while (val[i] && i < 599) { src_full[i]=val[i]; i++; } src_full[i]=0; }
                int i=0; while (val[i] && i < ED_PATH_MAX-1) { src[i]=val[i]; i++; } src[i]=0;
            }
            else if (al == 8 && an[0]=='d' && an[1]=='a' && an[2]=='t' && an[3]=='a' && an[4]=='-' && an[5]=='s' && an[6]=='r' && an[7]=='c') {
                if (!src[0]) { int i=0; while (val[i] && i < ED_PATH_MAX-1) { src[i]=val[i]; i++; } src[i]=0; }
            }
            else if (al == 3 && an[0]=='a' && an[1]=='l' && an[2]=='t')
                { int i=0; while (val[i] && i < 47) { alt[i]=val[i]; i++; } alt[i]=0; }
            else if (al == 4 && an[0]=='n' && an[1]=='a' && an[2]=='m' && an[3]=='e')
                { int i=0; while (val[i] && i < 47) { aname[i]=val[i]; i++; } aname[i]=0; }
            else if (al == 5 && an[0]=='v' && an[1]=='a' && an[2]=='l' && an[3]=='u' && an[4]=='e')
                { int i=0; while (val[i] && i < 63) { avalue[i]=val[i]; i++; } avalue[i]=0; }
            else if (al == 4 && an[0]=='t' && an[1]=='y' && an[2]=='p' && an[3]=='e')
                { int i=0; while (val[i] && i < 11) { atype[i]=val[i]; i++; } atype[i]=0; }
            else if (al == 11 && an[0]=='p' && an[1]=='l' && an[2]=='a' && an[3]=='c' &&
                     an[4]=='e' && an[5]=='h' && an[6]=='o' && an[7]=='l' && an[8]=='d' &&
                     an[9]=='e' && an[10]=='r')
                { int i=0; while (val[i] && i < 47) { aplace[i]=val[i]; i++; } aplace[i]=0; }
            else if (al == 6 && an[0]=='a' && an[1]=='c' && an[2]=='t' && an[3]=='i' &&
                     an[4]=='o' && an[5]=='n')
                { int i=0; while (val[i] && i < 95) { aaction[i]=val[i]; i++; } aaction[i]=0; }
            else if (al == 6 && an[0]=='m' && an[1]=='e' && an[2]=='t' && an[3]=='h' &&
                     an[4]=='o' && an[5]=='d')
                { int i=0; while (val[i] && i < 7) { amethod[i]=val[i]; i++; } amethod[i]=0; }
            else if (al == 3 && an[0]=='r' && an[1]=='e' && an[2]=='l')
                { int i=0; while (val[i] && i < 31) { char c=val[i]; if(c>='A'&&c<='Z') c=(char)(c-'A'+'a'); arel[i]=c; i++; } arel[i]=0; }
            else if (al == 5 && an[0]=='t' && an[1]=='i' && an[2]=='t' && an[3]=='l' && an[4]=='e')
                { int i=0; while (val[i] && i < 47) { atitle[i]=val[i]; i++; } atitle[i]=0; }
            else if (al == 4 && an[0]=='s' && an[1]=='i' && an[2]=='z' && an[3]=='e') {
                int sv = 0;
                for (int q = 0; val[q]; q++) if (val[q] >= '0' && val[q] <= '9') sv = sv*10 + (val[q]-'0');
                asize = sv;
            }
            else if (al == 7 && an[0]=='b' && an[1]=='g' && an[2]=='c' && an[3]=='o' && an[4]=='l' && an[5]=='o' && an[6]=='r') {
                int i=0; while (val[i] && i < 15) { abgcolor[i]=val[i]; i++; } abgcolor[i]=0;
            }
            else if (al == 5 && an[0]=='a' && an[1]=='l' && an[2]=='i' && an[3]=='g' && an[4]=='n') {
                int i=0; while (val[i] && i < 15) { char c=val[i]; if(c>='A'&&c<='Z') c=c-'A'+'a'; aalign[i]=c; i++; } aalign[i]=0;
            }
            else if (al == 2 && an[0]=='i' && an[1]=='d')
                mh_id_add(val, n);           
            else if (al == 4 && an[0]=='n' && an[1]=='a' && an[2]=='m' && an[3]=='e')
                mh_id_add(val, n);          /* the pre-HTML5 anchor spelling */
            else if (al == 5 && an[0]=='c' && an[1]=='l' && an[2]=='a' && an[3]=='s' && an[4]=='s') {
                if (val[0]=='c' || val[0]=='q') cls = (val[0]=='c') ? 2 : 1;
                 
                int ci = 0;
                while (val[ci] && ci < (int)sizeof(cls_name) - 1) {
                    cls_name[ci] = val[ci]; ci++;
                }
                cls_name[ci] = 0;
            }
            else if (al == 5 && an[0]=='s' && an[1]=='t' && an[2]=='y' && an[3]=='l' && an[4]=='e') {
                 
                int ci = 0;
                while (val[ci] && ci < (int)sizeof(style_attr) - 1) {
                    style_attr[ci] = val[ci]; ci++;
                }
                style_attr[ci] = 0;
            }
            else if (al == 6 && an[0]=='h' && an[1]=='i' && an[2]=='d' && an[3]=='d' && an[4]=='e' && an[5]=='n') {
                 
                my_hidden = 1;
            }
        }
        if (*p == '>') p++;

        if (t == MH_LINK) {
             
            if (!g_restyle) {
                int is_css = 0;
                for (int ri = 0; arel[ri]; ri++) {
                    if (arel[ri]=='s' && arel[ri+1]=='t' && arel[ri+2]=='y' &&
                        arel[ri+3]=='l' && arel[ri+4]=='e' && arel[ri+5]=='s' &&
                        arel[ri+6]=='h' && arel[ri+7]=='e' && arel[ri+8]=='e' && arel[ri+9]=='t') { is_css = 1; break; }
                }
                if (is_css && href_full[0]) ext_add_css(href_full);
            }
            continue;
        }

        if (t == MH_STYLE || t == MH_SCRIPT) {
             
            const char *body = p;
            int found = 0;
            while (*p) {
                if (*p == '<' && p[1] == '/') {
                    const char *q = p + 2;
                    int m = 0;
                    while (name[m] && q[m]) {
                        char a = name[m], b = q[m];
                        if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
                        if (a != b) break;
                        m++;
                    }
                    if (name[m] == 0 && (q[m] == '>' || q[m] == ' ' || q[m] == '\t' || q[m] == '\n' || q[m] == '\r')) {
                        if (t == MH_STYLE) { if (!g_restyle) css_parse(body, (int)(p - body)); }
                        else if (src_full[0]) { if (!g_restyle) ext_add_js(src_full); }
                        else               { if (!g_restyle) js_script_add(body, (int)(p - body)); }
                        while (*p && *p != '>') p++;
                        if (*p) p++;
                        found = 1;
                        break;
                    }
                }
                p++;
            }
             
            if (!found) {
                if (t == MH_STYLE) { if (!g_restyle) css_parse(body, (int)(p - body)); }
                else if (src_full[0]) { if (!g_restyle) ext_add_js(src_full); }
                else               { if (!g_restyle) js_script_add(body, (int)(p - body)); }
            }
            continue;
        }

         
        MHColor my_fg = css_lookup(t, cls_name, "color");
        MHColor my_bg = css_lookup(t, cls_name, "background-color");
        int my_bold   = css_lookup_int(t, cls_name, "font-weight", 0);
        int my_italic = css_lookup_int(t, cls_name, "font-style", 0);
        int my_under  = css_lookup_int(t, cls_name, "text-decoration", 0);
        int my_align  = css_lookup_int(t, cls_name, "text-align", 0);
        if (aalign[0]) {
            if (aalign[0]=='c') my_align = 1;
            else if (aalign[0]=='r') my_align = 2;
            else if (aalign[0]=='l') my_align = 0;
        }
         
        int my_w  = css_lookup_int(t, cls_name, "width", 0);
        int my_h  = css_lookup_int(t, cls_name, "height", 0);
        int my_bw = css_lookup_int(t, cls_name, "border-width", 0);
        int my_rad= css_lookup_int(t, cls_name, "border-radius", 0);
        MHColor my_bc = css_lookup(t, cls_name, "border-color");
        int my_bs   = css_lookup_int(t, cls_name, "border-style", 0);
        int my_pad  = css_lookup_int(t, cls_name, "padding", 0);
        int my_mar  = css_lookup_int(t, cls_name, "margin", 0);
        int my_disp = css_lookup_int(t, cls_name, "display", 1);
        int my_pos  = css_lookup_int(t, cls_name, "position", 0);
        int my_just = css_lookup_int(t, cls_name, "justify-content", 0);
        int my_ait  = css_lookup_int(t, cls_name, "align-items", 0);
        int my_fdir = css_lookup_int(t, cls_name, "flex-direction", 0);
        int my_gap  = css_lookup_int(t, cls_name, "gap", 0);
        int my_top  = css_lookup_int(t, cls_name, "top", 0);
        int my_left = css_lookup_int(t, cls_name, "left", 0);
        int my_right= css_lookup_int(t, cls_name, "right", 0);
        int my_bot  = css_lookup_int(t, cls_name, "bottom", 0);
        int my_maxw = css_lookup_int(t, cls_name, "max-width", 0);
        int my_minh = css_lookup_int(t, cls_name, "min-height", 0);
        int my_minw = css_lookup_int(t, cls_name, "min-width", 0);
        int my_grow = css_lookup_int(t, cls_name, "flex-grow", 0);
        int my_shrink = css_lookup_int(t, cls_name, "flex-shrink", 1);
        int my_basis = css_lookup_int(t, cls_name, "flex-basis", 0);
        int my_gcols = css_lookup_int(t, cls_name, "grid-template-columns", 0);
        int my_rgap = css_lookup_int(t, cls_name, "row-gap", 0);
        int my_cgap = css_lookup_int(t, cls_name, "column-gap", 0);
        int my_opacity = css_lookup_int(t, cls_name, "opacity", 100);
        int my_boxsizing = css_lookup_int(t, cls_name, "box-sizing", 0);
        int my_xf   = css_lookup_int(t, cls_name, "text-transform", 0);
        int my_lsp  = css_lookup_int(t, cls_name, "letter-spacing", 0);
        int my_lh   = css_lookup_int(t, cls_name, "line-height", 100);
        if (my_w < 0 || my_w > 2000) my_w = 0;
        if (my_h < 0 || my_h > 2000) my_h = 0;
        if (my_bw < 0 || my_bw > 32) my_bw = 0;
        if (my_rad < 0 || my_rad > 64) my_rad = 0;
        int my_size   = css_lookup_int(t, cls_name, "font-size", mh_tag_default_size(t));
        if (my_size < 1) my_size = 1;
        if (my_size > 3) my_size = 3;
         
        if (css_depth) {
            if (!my_fg)     my_fg   = stack_fg[css_depth-1];
            if (!my_bg)     my_bg   = stack_bg[css_depth-1];
             
            if (css_lookup_int(t, cls_name, "font-weight", -1) < 0) my_bold = stack_bold[css_depth-1];
            if (css_lookup_int(t, cls_name, "font-style", -1) < 0) my_italic = stack_italic[css_depth-1];
            if (css_lookup_int(t, cls_name, "text-decoration", -1) < 0) my_under = stack_under[css_depth-1];
            if (css_lookup_int(t, cls_name, "text-align", -1) < 0) my_align = stack_align[css_depth-1];
            if (css_lookup_int(t, cls_name, "font-size", -1) < 0) my_size = stack_size[css_depth-1];
            if (css_lookup_int(t, cls_name, "text-transform", -1) < 0) my_xf = stack_xform[css_depth-1];
            if (css_lookup_int(t, cls_name, "letter-spacing", -1) < 0) my_lsp = stack_lsp[css_depth-1];
            if (css_lookup_int(t, cls_name, "line-height", -1) < 0) my_lh = stack_lh[css_depth-1];
        }

         
        if (style_attr[0]) {
            int inl = 0;
             
            const char *cv = css_inline(style_attr, "background-color", &inl);
            if (!cv) cv = css_inline(style_attr, "background", &inl);
            if (cv) { MHColor c = css_colour(cv, inl); if (c) my_bg = c; }

            const char *fc = css_inline(style_attr, "color", &inl);
            if (fc) { MHColor c = css_colour(fc, inl); if (c) my_fg = c; }

            int d = css_inline_display(style_attr);
            if (d >= 0) my_disp = d;
            int vz = css_inline_visibility(style_attr);
            if (vz == 1) my_disp = 0;

            int fs = css_inline_num(style_attr, "font-size", 0);
            if (fs > 0) my_size = fs > 3 ? 3 : fs;
            int bw = css_inline_num(style_attr, "width", 0);
            if (bw > 0 && bw <= 2000) my_w = bw;
            int hh = css_inline_num(style_attr, "height", 0);
            if (hh > 0 && hh <= 2000) my_h = hh;
            int pd = css_inline_num(style_attr, "padding", 0);
            if (pd > 0) my_pad = pd;
            int mg = css_inline_num(style_attr, "margin", 0);
            if (mg > 0) my_mar = mg;
            int itop = css_inline_num(style_attr, "top", -99999);
            if (itop != -99999) my_top = itop;
            int ileft = css_inline_num(style_attr, "left", -99999);
            if (ileft != -99999) my_left = ileft;
            int iright = css_inline_num(style_attr, "right", -99999);
            if (iright != -99999) my_right = iright;
            int ibot = css_inline_num(style_attr, "bottom", -99999);
            if (ibot != -99999) my_bot = ibot;
            int igap = css_inline_num(style_attr, "gap", 0);
            if (igap > 0) my_gap = igap;
            int imw = css_inline_num(style_attr, "max-width", -1);
            if (imw >= 0) my_maxw = imw;
            int inw = css_inline_num(style_attr, "min-width", -1);
            if (inw >= 0) my_minw = inw;
            int igr = css_inline_num(style_attr, "flex-grow", -1);
            if (igr >= 0) my_grow = igr;
            int ibs = css_inline_num(style_attr, "flex-basis", -1);
            if (ibs >= 0) my_basis = ibs;
            int irg = css_inline_num(style_attr, "row-gap", -1);
            if (irg >= 0) my_rgap = irg;
            int icg = css_inline_num(style_attr, "column-gap", -1);
            if (icg >= 0) my_cgap = icg;
            int iop = css_inline_num(style_attr, "opacity", -1);
            if (iop >= 0) my_opacity = iop > 100 ? 100 : iop;
            {
                int pn=0; const char *pv = css_inline(style_attr, "box-sizing", &pn);
                if (pv && pn>0 && pv[0]=='b') my_boxsizing=1;
            }
            {
                int pn=0; const char *pv = css_inline(style_attr, "position", &pn);
                if (pv && pn>0){ if(pv[0]=='f') my_pos=3; else if(pv[0]=='a') my_pos=2; else if(pv[0]=='r') my_pos=1; else if(pv[0]=='s'&&pn>1&&pv[1]=='t') my_pos=4; else if(pv[0]=='s') my_pos=0; }
                pn=0; pv = css_inline(style_attr, "display", &pn);
                if (pv && pn>0){ if(pv[0]=='f'&&pn>4&&pv[5]=='g') my_disp=6; else if(pv[0]=='f') my_disp=3; else if(pv[0]=='n') my_disp=0; else if(pv[0]=='b') my_disp=1; else if(pv[0]=='i'&&pn>6) my_disp=4; else if(pv[0]=='i') my_disp=2; }
                pn=0; pv = css_inline(style_attr, "justify-content", &pn);
                if (pv && pn>0){ if(pv[0]=='c') my_just=1; else if(pv[0]=='f'&&pn>5&&pv[5]=='e') my_just=2; else if(pv[0]=='s'&&pn>6&&pv[6]=='b') my_just=3; else if(pv[0]=='s'&&pn>6&&pv[6]=='a') my_just=4; else my_just=0; }
                pn=0; pv = css_inline(style_attr, "align-items", &pn);
                if (pv && pn>0){ if(pv[0]=='c') my_ait=1; else if(pv[0]=='f'&&pn>5&&pv[5]=='e') my_ait=2; else if(pv[0]=='s') my_ait=3; else my_ait=0; }
            }

            my_bold   = css_inline_kw(style_attr, "font-weight",      "bold",      "normal", my_bold);
            my_under  = css_inline_kw(style_attr, "text-decoration", "underline", "none",    my_under);
            int it    = css_inline_kw(style_attr, "font-style",       "italic",    "normal", my_italic);
            if (it >= 0) my_italic = it;
            {
                int ta_n=0; const char *ta = css_inline(style_attr, "text-align", &ta_n);
                if (ta && ta_n>0) {
                    if (ta[0]=='c') my_align = 1;
                    else if (ta[0]=='r') my_align = 2;
                    else if (ta[0]=='l') my_align = 0;
                }
            }
        }
        if (my_hidden) my_disp = 0;

         
        if (t == MH_CENTER && my_align == 0) my_align = 1;

        MhEl *e = &out[n++];
        e->inp = -1;
        e->frm = -1;
        e->cell_x = 0;
        e->cell_w = 0;
        e->tag = t;
        e->depth = depth;
        e->text[0] = 0;
         
        { int i = 0; while (href[i] && i < ED_PATH_MAX-1) { e->href[i] = href[i]; i++; }
          e->href[i] = 0;
          i = 0; while (src[i] && i < ED_PATH_MAX-1) { e->src[i] = src[i]; i++; }
          e->src[i] = 0;
          i = 0; while (alt[i] && i < 47) { e->alt[i] = alt[i]; i++; }
          e->alt[i] = 0; }
        e->cls = cls;
        e->fg = my_fg;
        if (!my_bg && abgcolor[0]) {
            int bl=0; while(abgcolor[bl]) bl++;
            MHColor bc = css_colour(abgcolor, bl);
            if (bc) my_bg = bc;
        }
        e->bg = my_bg;
        e->bold = my_bold;
        e->italic = my_italic;
        e->underline = my_under;
        e->align = my_align;
        e->size = my_size;
        e->width = my_w; e->height = my_h; e->bw = my_bw;
        e->bc = my_bc; e->radius = my_rad;
        e->bstyle = my_bs; e->pad = my_pad; e->mar = my_mar;
        e->display = my_disp; e->xform = my_xf;
        e->pos = my_pos; e->justify = my_just; e->aitems = my_ait; e->flexdir = my_fdir; e->gap = my_gap;
        e->top_px = my_top; e->left_px = my_left; e->right_px = my_right; e->bottom_px = my_bot;
        e->maxw = my_maxw; e->minw = my_minw; e->minh = my_minh;
        e->grow = my_grow; e->shrink = my_shrink; e->basis = my_basis;
        e->grid_cols = my_gcols; e->rowgap = my_rgap; e->colgap = my_cgap;
        e->opacity = my_opacity; e->boxsizing = my_boxsizing;

         
        e->sh_dx = e->sh_dy = e->sh_blur = 0; e->sh_col = 0; e->sh_inset = 0;
        e->tsh_dx = e->tsh_dy = e->tsh_blur = 0; e->tsh_col = 0;
        e->grad = 0;
        {
            const char *sv = css_lookup_str(t, cls_name, "box-shadow");
            (void)sv;
            if (sv) {
                int L = (int)strlen(sv);
                mh_parse_shadow(sv, L, &e->sh_dx, &e->sh_dy, &e->sh_blur,
                                &e->sh_col, &e->sh_inset);
            }
            sv = css_lookup_str(t, cls_name, "text-shadow");
            if (sv) {
                int L = (int)strlen(sv);
                int tsh_inset = 0;
                mh_parse_shadow(sv, L, &e->tsh_dx, &e->tsh_dy, &e->tsh_blur,
                                &e->tsh_col, &tsh_inset);
            }
             
            sv = css_lookup_str(t, cls_name, "background-image");
            if (!sv) sv = css_lookup_str(t, cls_name, "background");
            if (sv) {
                int L = (int)strlen(sv);
                e->grad = mh_parse_grad(sv, L);
            }
        }
         
        if (0) {
            g_css_dbg_left--;
            fbcon_dbg("MYSTI: el ");
            fbcon_dbg(mh_tag_name(t));
            fbcon_dbg(" bs=[");
            { const char *q = css_lookup_str(t, cls_name, "box-shadow");
              if (q) fbcon_dbg(q); }
            fbcon_dbg("] ts=[");
            { const char *q = css_lookup_str(t, cls_name, "text-shadow");
              if (q) fbcon_dbg(q); }
            fbcon_dbg("] bg=[");
            { const char *q = css_lookup_str(t, cls_name, "background");
              if (!q) q = css_lookup_str(t, cls_name, "background-image");
              if (q) fbcon_dbg(q); }
            fbcon_dbg("]\n");
        }
        if (g_css_dbg_left > 0 && (e->grad || e->sh_col || e->tsh_col)) {
            g_css_dbg_left--;
            g_css_dbg_left--;
            fbcon_dbg("MYSTI: css ");
            if (e->grad) {
                fbcon_dbg("grad=");
                mh_dbg_int(e->grad);
                fbcon_dbg(" stops=");
                mh_dbg_int(g_mh_grad[e->grad - 1].n);
                fbcon_dbg(" ");
            }
            if (e->sh_col) {
                fbcon_dbg("shadow=");
                mh_dbg_int(e->sh_dx);
                fbcon_dbg(",");
                mh_dbg_int(e->sh_dy);
                fbcon_dbg(",");
                mh_dbg_int(e->sh_blur);
                fbcon_dbg(" ");
            }
            if (e->tsh_col) {
                fbcon_dbg("tshadow=");
                mh_dbg_int(e->tsh_dx);
                fbcon_dbg(",");
                mh_dbg_int(e->tsh_dy);
                fbcon_dbg(" ");
            }
            fbcon_dbg("\n");
        }
        e->lsp = my_lsp; e->lh = my_lh;
        e->close = is_block(t) ? 1 : 0;
        if (t == MH_TITLE) in_title = 1;

        /* ---- the form controls ----
         *
         * An <input> is a BOX with a name and a value, and a <form> is a
         * container that says where a submit goes. Neither was known to the
         * parser at all: an unknown tag is dropped whole, so every <input>
         * and every <form> in every document was removed from the page before
         * the renderer saw it -- which is why google.com's search box was not
         * merely unstyled, it was ABSENT, and no amount of CSS would have
         * brought it back. */
        if (t == MH_INPUT && g_mh_input_n < MH_INPUT_MAX) {
            MhInput *in = &g_mh_inputs[g_mh_input_n];
            memset(in, 0, sizeof *in);
            const char *ty = atype[0] ? atype : "text";
            int i = 0; while (ty[i] && i < 11) { in->type[i] = ty[i]; i++; }
            in->type[i] = 0;
            i = 0; while (aname[i] && i < 47) { in->name[i] = aname[i]; i++; }
            in->name[i] = 0;
            i = 0; while (avalue[i] && i < 63) { in->value[i] = avalue[i]; i++; }
            in->value[i] = 0;
            i = 0; while (aplace[i] && i < 47) { in->placeholder[i] = aplace[i]; i++; }
            in->placeholder[i] = 0;
             
            if (!in->placeholder[0]) {
                i = 0; while (atitle[i] && i < 47) { in->placeholder[i] = atitle[i]; i++; }
                in->placeholder[i] = 0;
            }
            in->size = asize;
            in->form = cur_form;
            e->inp = g_mh_input_n++;
            /* hidden inputs must not render */
            if ((in->type[0]=='h'||in->type[0]=='H') && (in->type[1]=='i'||in->type[1]=='I') && (in->type[2]=='d'||in->type[2]=='D') && (in->type[3]=='d'||in->type[3]=='D') && (in->type[4]=='e'||in->type[4]=='E') && (in->type[5]=='n'||in->type[5]=='N')) {
                e->display = 0;
            }
        }
        if (t == MH_FORM && g_mh_form_n < MH_FORM_MAX) {
            MhForm *fm = &g_mh_forms[g_mh_form_n];
            memset(fm, 0, sizeof *fm);
            int i = 0; while (aaction[i] && i < 95) { fm->action[i] = aaction[i]; i++; }
            fm->action[i] = 0;
            const char *me = amethod[0] ? amethod : "get";
            i = 0; while (me[i] && i < 7) { fm->method[i] = (char)(me[i] >= 'A' && me[i] <= 'Z' ? me[i] + 32 : me[i]); i++; }
            fm->method[i] = 0;
            e->frm = g_mh_form_n++;
            cur_form = e->frm;
        }

         
        if (is_nesting(t)) depth++;

         
        if (t == MH_A) {
            if (!my_fg) my_fg = 0xFF0050C8u;                     /* RGB(0,80,200) */
            if (css_lookup_int(t, cls_name, "text-decoration", -1) < 0) my_under = 1;
        }
        if (t == MH_TITLE) { /* title is metadata, not content */ n--; }

         
         
         
        if (my_disp == 0) {
            if (hidden_depth < 0) hidden_depth = depth;
        } else if (hidden_depth >= 0 && depth <= hidden_depth) {
            hidden_depth = -1;
        }
        if (t != MH_BR && t != MH_HR && t != MH_IMG &&
            t != MH_SCRIPT && t != MH_STYLE && css_depth < 32) {
            stack_fg[css_depth]   = my_fg;
            stack_bg[css_depth]   = my_bg;
            stack_bold[css_depth] = my_bold;
            stack_italic[css_depth] = my_italic;
            stack_under[css_depth] = my_under;
            stack_align[css_depth] = my_align;
            stack_size[css_depth] = my_size;
            stack_xform[css_depth] = my_xf;
            stack_lsp[css_depth]   = my_lsp;
            stack_lh[css_depth]    = my_lh;
            css_depth++;
        }
    }
    return n;
}
