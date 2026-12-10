/* css.c -- see css.h. */

#include "mysti_css.h"
#include "../../lib/console/fbcon.h"
#include "../../lib/libc/string.h"   /* memcmp, for the class-set test */

static CssRule g_rules[CSS_MAX_RULES];
static int     g_nrules;

void css_clear(void) { g_nrules = 0; }
int  css_rules(void) { return g_nrules; }
const CssRule *css_rule(int i) { return (i >= 0 && i < g_nrules) ? &g_rules[i] : 0; }

/* ---- colours ---- */

static int hexv(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

 
static const struct { const char *n; MHColor v; } NAMED[] = {
    { "black",   0xFF000000u }, { "white",   0xFFFFFFFFu },
    { "red",     0xFFB3261Eu }, { "green",   0xFF3FA34Du },
    { "blue",    0xFF1A73E8u }, { "yellow",  0xFFF9AB00u },
    { "orange",  0xFFE8710Au }, { "purple",  0xFF9334E6u },
    { "violet",  0xFFB47CFFu }, { "grey",    0xFF8C9196u },
    { "gray",    0xFF8C9196u }, { "cyan",    0xFF00ACC1u },
    { "magenta", 0xFFD9318Au }, { "brown",   0xFFA2603Fu },
    { "pink",    0xFFFF8ABDu }, { "silver",  0xFFC8C8C8u },
};

MHColor css_colour(const char *v, int n) {
    while (n > 0 && (*v == ' ' || *v == '\t')) { v++; n--; }
    while (n > 0 && (v[n-1] == ' ' || v[n-1] == '\t' || v[n-1] == ';')) n--;
    if (n <= 0) return 0;

    if (v[0] == '#') {
        int d[8], i, nd = n - 1;
        if (nd != 3 && nd != 4 && nd != 6 && nd != 8) return 0;
        for (i = 0; i < nd; i++) { d[i] = hexv(v[1+i]); if (d[i] < 0) return 0; }
        if (nd == 3) {
            return 0xFF000000u
                 | ((MHColor)(d[0]*17) << 16) | ((MHColor)(d[1]*17) << 8) | (MHColor)(d[2]*17);
        }
        if (nd == 4) {
            return ((MHColor)(d[3]*17) << 24)
                 | ((MHColor)(d[0]*17) << 16) | ((MHColor)(d[1]*17) << 8) | (MHColor)(d[2]*17);
        }
        if (nd == 6) {
            return 0xFF000000u
                 | ((MHColor)((d[0]<<4) | d[1]) << 16)
                 | ((MHColor)((d[2]<<4) | d[3]) << 8)
                 | ((MHColor)((d[4]<<4) | d[5]));
        }
        /* nd == 8: #RRGGBBAA */
        return ((MHColor)((d[6]<<4) | d[7]) << 24)
             | ((MHColor)((d[0]<<4) | d[1]) << 16)
             | ((MHColor)((d[2]<<4) | d[3]) << 8)
             | ((MHColor)((d[4]<<4) | d[5]));
    }
    /* rgb()/rgba() */
    if ((v[0]=='r'||v[0]=='R') && (v[1]=='g'||v[1]=='G') && (v[2]=='b'||v[2]=='B')) {
        int i = 3, has_a = 0;
        if (v[i]=='a' || v[i]=='A') { has_a = 1; i++; }
        while (i < n && (v[i]==' '||v[i]=='\t')) i++;
        if (i >= n || v[i] != '(') goto not_rgb;
        i++;
        int comps[4] = {0,0,0,255};
        int ci = 0;
        while (i < n && ci < (has_a ? 4 : 3)) {
            while (i < n && (v[i]==' '||v[i]=='\t'||v[i]==',')) i++;
            if (i >= n || v[i]==')') break;
            int val = 0, frac = 0, frac_div = 1, seen = 0, neg = 0;
            if (v[i]=='-') { neg = 1; i++; }
            if (v[i]=='.') {
                i++;
                while (i < n && v[i]>='0' && v[i]<='9') { if (frac_div < 1000) { frac = frac*10 + (v[i]-'0'); frac_div *= 10; } i++; seen=1; }
            } else {
                while (i < n && v[i]>='0' && v[i]<='9') { val = val*10 + (v[i]-'0'); i++; seen=1; }
                if (i < n && v[i]=='.') {
                    i++;
                    while (i < n && v[i]>='0' && v[i]<='9') { if (frac_div < 1000) { frac = frac*10 + (v[i]-'0'); frac_div *= 10; } i++; }
                }
            }
            if (!seen) break;
            int pct = 0;
            if (i < n && v[i]=='%') { pct = 1; i++; }
            int outv;
            if (ci == 3) {
                /* alpha: 0..1 or 0%..100% */
                if (pct) outv = val;
                else {
                     
                    long long num = (long long)val * frac_div + frac;
                    outv = (int)((num * 255 + frac_div/2) / frac_div);
                }
            } else {
                if (pct) outv = val * 255 / 100;
                else outv = val;
            }
            if (neg) outv = 0;
            if (outv < 0) outv = 0;
            if (ci < 3) { if (outv > 255) outv = 255; }
            else { if (outv > 255) outv = 255; }
            comps[ci++] = outv;
            while (i < n && (v[i]==' '||v[i]=='\t')) i++;
            if (i < n && (v[i]==','||v[i]=='/')) i++;
        }
        if (ci >= 3) {
            int a = (ci >= 4) ? comps[3] : 255;
             
            if (a < 255) {
                comps[0] = comps[0] * a / 255 + 255 * (255 - a) / 255;
                comps[1] = comps[1] * a / 255 + 255 * (255 - a) / 255;
                comps[2] = comps[2] * a / 255 + 255 * (255 - a) / 255;
                a = 255;
            }
            return ((MHColor)a << 24) | ((MHColor)comps[0] << 16) | ((MHColor)comps[1] << 8) | (MHColor)comps[2];
        }
        not_rgb:;
    }
    for (unsigned i = 0; i < sizeof(NAMED)/sizeof(NAMED[0]); i++) {
        int k = 0;
        while (NAMED[i].n[k] && k < n && NAMED[i].n[k] == v[k]) k++;
        if (NAMED[i].n[k] == 0 && k == n) return NAMED[i].v;
    }
    return 0;
}

/* ---- the rule table ---- */

static int is_ws(char c) { return c==' '||c=='\t'||c=='\n'||c=='\r'; }

 
/* Parse a CSS length into pixels.
 * Supports: px, em, rem, %, and unitless (treated as px).
 * `base` is the font size in px used for em/% (root size for rem).
 * Decimals handled by keeping a fixed-point fraction. Returns -1 on failure.
 * Shared by stylesheet values and inline styles so both agree on a unit. */
int css_len_px(const char *v, int n, int base) {
    int i = 0;
    while (i < n && is_ws(v[i])) i++;
    int sign = 1;
    if (i < n && (v[i] == '-' || v[i] == '+')) { if (v[i] == '-') sign = -1; i++; }
    int whole = 0, frac = 0, fracdiv = 1, any = 0;
    while (i < n && v[i] >= '0' && v[i] <= '9') { whole = whole*10 + (v[i]-'0'); i++; any = 1; }
    if (i < n && v[i] == '.') {
        i++;
        while (i < n && v[i] >= '0' && v[i] <= '9') { frac = frac*10 + (v[i]-'0'); fracdiv *= 10; i++; any = 1; }
    }
    if (!any) return -1;
    while (i < n && is_ws(v[i])) i++;
    int unit = 0; /* 0 px, 1 em, 2 rem, 3 % */
    if (i < n) {
        char c = v[i];
        if (c == 'e' || c == 'E') {
            if (i + 1 < n && (v[i+1]=='m'||v[i+1]=='M')) { unit = 1; i += 2; }
            else return -1;
        } else if (c == 'r' || c == 'R') {
            if (i + 2 < n && (v[i+1]=='e'||v[i+1]=='E') && (v[i+2]=='m'||v[i+2]=='M')) { unit = 2; i += 3; }
            else return -1;
        } else if (c == '%') { unit = 3; i++; }
        else if (c == 'p' || c == 'P') {
            if (i + 1 < n && (v[i+1]=='x'||v[i+1]=='X')) i += 2; else return -1;
        } else return -1;
    }
    while (i < n && is_ws(v[i])) i++;
    if (i != n) return -1;

    int scale = 1;
    if (unit == 1) scale = base > 0 ? base : 16;
    else if (unit == 2) scale = 16;              /* rem = root em */
    /* unit == 3 (%) handled separately below */

    long long num = (long long)whole * fracdiv + frac;
    long long px;
    if (unit == 3) {
        /* percent of base: value% * base / 100 */
        int b = base > 0 ? base : 16;
        px = (num * b + fracdiv * 50) / (fracdiv * 100);
    } else {
        px = (num * scale + fracdiv / 2) / fracdiv;
    }
    px *= sign;
    if (px > 100000) px = 100000;
    if (px < -100000) px = -100000;
    return (int)px;
}

static int css_px(const char *v, int n) {
    return css_len_px(v, n, 16);
}

 
static void css_border_parts(const char *v, int n, int *bw, MHColor *bc) {
    *bw = 0; *bc = 0;
     
    for (int i = 0; i < n && !*bw; i++) {
        if (v[i] < '0' || v[i] > '9') continue;
        int num = 0;
        while (i < n && v[i] >= '0' && v[i] <= '9') { num = num * 10 + (v[i] - '0'); i++; }
        if (num > 0 && num < 64) *bw = num;
    }
     
    for (int i = 0; i < n; i++) {
        if (v[i] != '#') continue;
        MHColor c = css_colour(v + i, n - i);
        if (c) { *bc = c; return; }
    }
}

/* Does `sel` match this element, and if so how specific is it?
 *
 * Returns -1 for no match, otherwise the specificity: 10 per class, 1 per tag,
 * 0 for `*`. That is real CSS specificity with ids omitted, and it is what makes
 * `.warn` beat `p` regardless of the order they were written in.
 *
 * The previous matcher had three ranks -- `*`, tag, class -- which is the same
 * idea with the arithmetic done by hand and only ever correct for one class and
 * one tag. There was no way to say `p.warn`, and no way to say `.a.b`.
 *
 * Returns -1 rather than 0 for "no match" because 0 is a legitimate
 * specificity and the caller has to be able to tell the two apart. */
 
static int name_is(const char *a, const char *b);

static int cls_has(const char *cls, const char *name, int nlen) {
    if (!cls || !name || nlen <= 0) return 0;
    for (const char *p = cls; *p; ) {
        while (*p == ' ' || *p == '\t') p++;
        const char *e = p;
        while (*e && *e != ' ' && *e != '\t') e++;
        if ((int)(e - p) == nlen && memcmp(p, name, (size_t)nlen) == 0) return 1;
        p = e;
    }
    return 0;
}

static int css_match(const char *sel, const char *tagname, const char *cls) {
    const char *p = sel;
    int spec = 0;
    if (!p || !*p) return -1;
    while (*p == ' ' || *p == '\t') p++;
    if (*p == '*') return (p[1] == 0 || p[1] == ' ') ? 0 : -1;
     
    if (p[0] == ':' && p[1] == 'r' && p[2] == 'o' && p[3] == 'o' && p[4] == 't' && (p[5] == 0 || p[5] == ' ')) {
        return (tagname && name_is(tagname, "html")) ? 1 : -1;
    }

    if (*p != '.') {                       /* an optional tag component */
        const char *t = tagname ? tagname : "";
        while (*p && *p != '.' && *t && *p == *t) { p++; t++; }
         
        if (*p != '.' && *p != 0) return -1;
        if (*t) return -1;                 /* the tag did not match */
        spec = 1;
    }
     
    while (*p == '.') {
        p++;
        const char *ns = p;
        while (*p && *p != '.') p++;
        if (!cls_has(cls, ns, (int)(p - ns))) return -1;
        spec += 10;
    }
    return *p ? -1 : spec;
}

 
static int css_box4(const char *v, int n, int out[4]) {
    int got = 0, seen[4] = {0,0,0,0};
    for (int i = 0; i < n && got < 4; ) {
        while (i < n && is_ws(v[i])) i++;
        if (i >= n) break;
        int j = i;
        while (j < n && !is_ws(v[j])) j++;
        int num;
        if (j - i == 4 && v[i]=='a' && v[i+1]=='u' && v[i+2]=='t' && v[i+3]=='o')
            num = 127;   /* auto margin marker */
        else {
            num = css_len_px(v + i, j - i, 16);
            if (num < 0) return 0;
            if (num > 400) num = 400;
            if (num < -400) num = -400;
        }
        seen[got++] = num;
        i = j;
    }
    if (!got) return 0;
    out[0] = seen[0];
    out[1] = (got == 1) ? seen[0] : seen[1];
    out[2] = (got == 1) ? seen[0] : (got == 2) ? seen[0] : seen[2];
    out[3] = (got == 1) ? seen[0] : (got == 2) ? seen[1] : seen[3];
    return 1;
}

 
static int css_pack4(const int a[4]) {
    return (a[0] & 0xFF) | ((a[1] & 0xFF) << 8) | ((a[2] & 0xFF) << 16) | ((a[3] & 0xFF) << 24);
}
static void css_unpack4(int v, int a[4]) {
    a[0] =  v        & 0xFF; a[1] = (v >> 8)  & 0xFF;
    a[2] = (v >> 16) & 0xFF; a[3] = (v >> 24) & 0xFF;
}

static int name_is(const char *a, const char *b) {
    int k = 0;
    while (a[k] && b[k] && a[k] == b[k]) k++;
    return a[k] == 0 && b[k] == 0;
}

 
static int css_str(const char *v, int n, const char *lit) {
    int i = 0;
    while (lit[i] && i < n) {
        char a = v[i], b = lit[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
        if (a != b) return 0;
        i++;
    }
    return lit[i] == 0 && i == n;
}

/* `sel{color:#fff;background:red}` -- declarations separated by ; or by the next
 * '{', because plenty of hand-written CSS omits the last semicolon. */
static void css_rule_block(const char *sel, int sl, const char *body, int bl) {
    if (g_nrules >= CSS_MAX_RULES) return;
     
    for (int si = 0; si < sl; si++) {
        if (sel[si] == ',') {
            css_rule_block(sel, si, body, bl);
            /* skip comma and whitespace */
            si++;
            while (si < sl && (sel[si] == ' ' || sel[si] == '\t' || sel[si] == '\n' || sel[si] == '\r')) si++;
            if (si < sl) css_rule_block(sel + si, sl - si, body, bl);
            return;
        }
    }

    while (sl > 0 && is_ws(sel[0])) { sel++; sl--; }
    while (sl > 0 && is_ws(sel[sl-1])) sl--;
    if (sl <= 0 || sl >= CSS_SEL_MAX) return;

    CssRule r;
    for (int i = 0; i < CSS_SEL_MAX; i++) r.sel[i] = 0;
    for (int i = 0; i < sl; i++) r.sel[i] = sel[i];
    r.name[0] = 0;
    r.v = 0;

    int i = 0;
    while (i < bl) {
        while (i < bl && (is_ws(body[i]) || body[i] == ';')) i++;
        int ns = i;
        while (i < bl && body[i] != ':' && body[i] != ';' && body[i] != '{') i++;
        if (i >= bl || body[i] != ':') break;
        int ne = i;
        while (ns < ne && is_ws(body[ns])) ns++;
        while (ne > ns && is_ws(body[ne-1])) ne--;
        i++;                                  /* past ':' */
        while (i < bl && is_ws(body[i])) i++;
        int vs = i;
        while (i < bl && body[i] != ';' && body[i] != '}') i++;
        int ve = i;
        while (ve > vs && is_ws(body[ve-1])) ve--;
        if (ve > vs && ne > ns) {
            int pn = ne - ns;
            if (pn < (int)sizeof(r.name)) {
                for (int k = 0; k < pn; k++) r.name[k] = body[ns+k];
                r.name[pn] = 0;
                MHColor v = css_colour(body + vs, ve - vs);
                int iv = 0, is_num = 0;
                 
                r.s[0] = 0;

                 
                if (r.name[0] == '-' && r.name[1] == '-') {
                    int cn = ve - vs;
                    if (cn > (int)sizeof(r.s) - 1) cn = (int)sizeof(r.s) - 1;
                    for (int k = 0; k < cn; k++) r.s[k] = body[vs + k];
                    r.s[cn] = 0;
                    r.v = css_colour(body + vs, ve - vs);
                    r.iv = 0;
                    g_rules[g_nrules++] = r;
                    if (g_nrules >= CSS_MAX_RULES) return;
                    continue;
                }

                /* `background` shorthand: normalize plain colours to
                 * background-color. For var()/keyword values that may resolve
                 * to a colour, keep raw string and also emit a background-color
                 * alias so lookups find it. */
                if (v && name_is(r.name, "background")) {
                    static const char kLong[] = "background-color";
                    for (int k = 0; k < (int)sizeof(kLong); k++) r.name[k] = kLong[k];
                }
                if (!v) {
                    if (name_is(r.name, "box-shadow") ||
                        name_is(r.name, "text-shadow") ||
                        name_is(r.name, "background") ||
                        name_is(r.name, "background-image")) {
                        int cn = ve - vs;
                        if (cn > (int)sizeof(r.s) - 1) cn = (int)sizeof(r.s) - 1;
                        for (int k = 0; k < cn; k++) r.s[k] = body[vs + k];
                        r.s[cn] = 0;
                    }
                }
                /* Emit background-color alias for background: var(...)/inherit/initial
                 * etc. (not url/none/gradients) so color lookups can resolve it. */
                if (!v && name_is(r.name, "background") && r.s[0]) {
                    int is_url  = (r.s[0]=='u' && r.s[1]=='r' && r.s[2]=='l');
                    int is_none = (r.s[0]=='n' && r.s[1]=='o' && r.s[2]=='n' && r.s[3]=='e' && (r.s[4]==0 || is_ws(r.s[4])));
                    int is_grad = ((r.s[0]=='l'||r.s[0]=='L') && (r.s[1]=='i'||r.s[1]=='I')) ||
                                  ((r.s[0]=='r'||r.s[0]=='R') && (r.s[1]=='a'||r.s[1]=='A'));
                    if (!is_url && !is_none && !is_grad) {
                        CssRule bc = r;
                        static const char kLong[] = "background-color";
                        for (int k = 0; k < (int)sizeof(kLong); k++) bc.name[k] = kLong[k];
                        bc.v = 0; bc.iv = 0;
                        /* copy string value */
                        for (int k = 0; k < (int)sizeof(bc.s); k++) { bc.s[k] = r.s[k]; if (!r.s[k]) break; }
                        if (g_nrules < CSS_MAX_RULES) g_rules[g_nrules++] = bc;
                    }
                }
                if (v) {
                    r.v = v;
                } else {
                     
                    const char *val = body + vs;
                    int vn = ve - vs;
                    if (name_is(r.name, "font-weight")) {
                        if (css_str(val, vn, "bold"))        { iv = 1; is_num = 1; }
                        else if (css_str(val, vn, "normal")) { iv = 0; is_num = 1; }
                        else if (css_str(val, vn, "lighter")) { iv = 1; is_num = 1; }
                    } else if (name_is(r.name, "font-style")) {
                        if (css_str(val, vn, "italic")) { iv = 1; is_num = 1; }
                        else if (css_str(val, vn, "normal")) { iv = 0; is_num = 1; }
                    } else if (name_is(r.name, "text-decoration")) {
                        if (css_str(val, vn, "underline")) { iv = 1; is_num = 1; }
                        else if (css_str(val, vn, "none"))  { iv = 0; is_num = 1; }
                    } else if (name_is(r.name, "text-align")) {
                        if (css_str(val, vn, "center")) { iv = 1; is_num = 1; }
                        else if (css_str(val, vn, "right")) { iv = 2; is_num = 1; }
                        else if (css_str(val, vn, "left"))  { iv = 0; is_num = 1; }
                    } else if (name_is(r.name, "padding") ||
                               name_is(r.name, "margin")) {
                        int q4[4];
                        if (css_box4(val, vn, q4)) { iv = css_pack4(q4); is_num = 1; }
                    } else if (name_is(r.name, "display")) {
                        if (css_str(val, vn, "none"))              { iv = 0; is_num = 1; }
                        else if (css_str(val, vn, "inline"))       { iv = 2; is_num = 1; }
                        else if (css_str(val, vn, "block"))        { iv = 1; is_num = 1; }
                        else if (css_str(val, vn, "flex"))         { iv = 3; is_num = 1; }
                        else if (css_str(val, vn, "inline-flex"))  { iv = 4; is_num = 1; }
                        else if (css_str(val, vn, "inline-block")) { iv = 5; is_num = 1; }
                        else if (css_str(val, vn, "grid"))         { iv = 6; is_num = 1; }
                        else if (css_str(val, vn, "inline-grid"))  { iv = 7; is_num = 1; }
                        else if (css_str(val, vn, "table"))        { iv = 8; is_num = 1; }
                        else if (css_str(val, vn, "table-row"))    { iv = 9; is_num = 1; }
                        else if (css_str(val, vn, "table-cell"))   { iv = 10; is_num = 1; }
                        else if (css_str(val, vn, "contents"))     { iv = 11; is_num = 1; }
                    } else if (name_is(r.name, "position")) {
                        if (css_str(val, vn, "static"))   { iv = 0; is_num = 1; }
                        else if (css_str(val, vn, "relative")) { iv = 1; is_num = 1; }
                        else if (css_str(val, vn, "absolute")) { iv = 2; is_num = 1; }
                        else if (css_str(val, vn, "fixed"))    { iv = 3; is_num = 1; }
                        else if (css_str(val, vn, "sticky"))   { iv = 4; is_num = 1; }
                    } else if (name_is(r.name, "flex-direction")) {
                        if (css_str(val, vn, "row"))            { iv = 0; is_num = 1; }
                        else if (css_str(val, vn, "column"))    { iv = 1; is_num = 1; }
                        else if (css_str(val, vn, "row-reverse"))    { iv = 2; is_num = 1; }
                        else if (css_str(val, vn, "column-reverse")) { iv = 3; is_num = 1; }
                    } else if (name_is(r.name, "justify-content")) {
                        if (css_str(val, vn, "flex-start")) { iv = 0; is_num = 1; }
                        else if (css_str(val, vn, "center")) { iv = 1; is_num = 1; }
                        else if (css_str(val, vn, "flex-end")) { iv = 2; is_num = 1; }
                        else if (css_str(val, vn, "space-between")) { iv = 3; is_num = 1; }
                        else if (css_str(val, vn, "space-around"))  { iv = 4; is_num = 1; }
                        else if (css_str(val, vn, "space-evenly"))  { iv = 5; is_num = 1; }
                    } else if (name_is(r.name, "align-items") || name_is(r.name, "align-self")) {
                        if (css_str(val, vn, "flex-start") || css_str(val, vn, "start")) { iv = 0; is_num = 1; }
                        else if (css_str(val, vn, "center")) { iv = 1; is_num = 1; }
                        else if (css_str(val, vn, "flex-end") || css_str(val, vn, "end")) { iv = 2; is_num = 1; }
                        else if (css_str(val, vn, "stretch")) { iv = 3; is_num = 1; }
                    } else if (name_is(r.name, "flex-wrap")) {
                        if (css_str(val, vn, "nowrap")) { iv = 0; is_num = 1; }
                        else if (css_str(val, vn, "wrap"))  { iv = 1; is_num = 1; }
                    } else if (name_is(r.name, "overflow") || name_is(r.name, "overflow-x") || name_is(r.name, "overflow-y")) {
                        if (css_str(val, vn, "visible")) { iv = 0; is_num = 1; }
                        else if (css_str(val, vn, "hidden")) { iv = 1; is_num = 1; }
                        else if (css_str(val, vn, "auto") || css_str(val, vn, "scroll")) { iv = 2; is_num = 1; }
                    } else if (name_is(r.name, "visibility")) {
                        if (css_str(val, vn, "visible")) { iv = 1; is_num = 1; }
                        else if (css_str(val, vn, "hidden")) { iv = 0; is_num = 1; }
                    } else if (name_is(r.name, "text-transform")) {
                        if (css_str(val, vn, "uppercase")) { iv = 1; is_num = 1; }
                        else if (css_str(val, vn, "lowercase")) { iv = 2; is_num = 1; }
                        else if (css_str(val, vn, "none")) { iv = 0; is_num = 1; }
                    } else if (name_is(r.name, "border-style")) {
                        if (css_str(val, vn, "solid"))  { iv = 0; is_num = 1; }
                        else if (css_str(val, vn, "dashed")) { iv = 1; is_num = 1; }
                        else if (css_str(val, vn, "dotted")) { iv = 2; is_num = 1; }
                        else if (css_str(val, vn, "double")) { iv = 3; is_num = 1; }
                    } else if (name_is(r.name, "max-width") || name_is(r.name, "min-width") ||
                               name_is(r.name, "min-height") || name_is(r.name, "max-height")) {
                        int q = css_len_px(val, vn, 16);
                        if (q >= 0 && q <= 4000) { iv = q; is_num = 1; }
                    } else if (name_is(r.name, "flex-grow") || name_is(r.name, "flex-shrink")) {
                        int q = css_len_px(val, vn, 1);
                        if (q >= 0 && q <= 100) { iv = q; is_num = 1; }
                    } else if (name_is(r.name, "flex-basis")) {
                        if (css_str(val, vn, "auto")) { iv = 0; is_num = 1; }
                        else { int q = css_len_px(val, vn, 16); if (q >= 0 && q <= 4000) { iv = q; is_num = 1; } }
                    } else if (name_is(r.name, "grid-template-columns") || name_is(r.name, "grid-template-rows")) {
                        /* count repeat() or 1fr tokens; cap at 12 */
                        int cnt = 0;
                        for (int z = 0; z < vn; z++) {
                            if (val[z] == 'f' && z+1 < vn && val[z+1] == 'r') cnt++;
                            else if (val[z] >= '0' && val[z] <= '9' && (z==0 || val[z-1]=='(' || val[z-1]==' ')) {
                                if (z+2<vn && val[z+1]=='f' && val[z+2]=='r') { int nn = val[z]-'0'; if (nn>0) cnt += nn; else cnt++; z+=2; }
                            }
                        }
                        if (cnt < 1) cnt = 1; if (cnt > 12) cnt = 12;
                        iv = cnt; is_num = 1;
                    } else if (name_is(r.name, "row-gap") || name_is(r.name, "column-gap")) {
                        int q = css_len_px(val, vn, 16);
                        if (q >= 0 && q <= 400) { iv = q; is_num = 1; }
                    } else if (name_is(r.name, "opacity")) {
                        /* 0..1 -> 0..100, or 0..100% */
                        int ip = 0, idiv = 1, pct = 0, any = 0;
                        for (int z = 0; z < vn && val[z] != '%'; z++) {
                            if (val[z]>='0'&&val[z]<='9') { ip=ip*10+(val[z]-'0'); any=1; }
                            else if (val[z]=='.' && !idiv) idiv=10;
                            else if (val[z]>='0'&&val[z]<='9' && idiv) { ip=ip*10+(val[z]-'0'); idiv*=10; }
                        }
                        if (vn>0 && val[vn-1]=='%') pct=1;
                        int o = pct ? ip : (any ? (idiv>1 ? ip*100/idiv : (ip<=1 ? ip*100 : ip)) : 100);
                        if (o<0) o=0; if(o>100)o=100;
                        iv=o; is_num=1;
                    } else if (name_is(r.name, "box-sizing")) {
                        if (css_str(val, vn, "border-box")) { iv=1; is_num=1; }
                        else if (css_str(val, vn, "content-box")) { iv=0; is_num=1; }
                    } else if (name_is(r.name, "letter-spacing")) {
                        int q = css_px(val, vn);
                        if (q >= 0 && q <= 32) { iv = q; is_num = 1; }
                    } else if (name_is(r.name, "line-height")) {
                         
                        int q2 = 0, qd = 0, i2 = 0, any2 = 0;
                        while (i2 < vn && val[i2] == ' ') i2++;
                        while (i2 < vn && val[i2] >= '0' && val[i2] <= '9') { q2 = q2*10 + (val[i2]-'0'); i2++; any2 = 1; }
                        if (i2 < vn && val[i2] == '.') { qd = 1; i2++;
                            while (i2 < vn && val[i2] >= '0' && val[i2] <= '9') { qd = qd*10 + (val[i2]-'0'); i2++; } }
                        while (i2 < vn && val[i2] == ' ') i2++;
                        if (any2 && i2 == vn && q2 > 0 && q2 <= 40) { iv = q2*100 + qd; is_num = 1; }
                    } else if (name_is(r.name, "width") ||
                               name_is(r.name, "height") ||
                               name_is(r.name, "border-width") ||
                               name_is(r.name, "border-radius")) {
                         
                        int q = css_px(val, vn);
                        if (q >= 0 && q <= 4000) { iv = q; is_num = 1; }
                    } else if (name_is(r.name, "border-color")) {
                        MHColor bc = css_colour(val, vn);
                        if (bc) { r.v = bc; r.iv = 1; is_num = 1; }
                    } else if (name_is(r.name, "font-size")) {
                        /* named sizes first, then css_len (px/em/rem/%/unitless) */
                        if (css_str(val, vn, "large") || css_str(val, vn, "medium")) { iv = 2; is_num = 1; }
                        else if (css_str(val, vn, "small")) { iv = 1; is_num = 1; }
                        else if (css_str(val, vn, "x-large") || css_str(val, vn, "larger")) { iv = 3; is_num = 1; }
                        else if (css_str(val, vn, "smaller") || css_str(val, vn, "x-small")) { iv = 1; is_num = 1; }
                        else {
                            int q = css_len_px(val, vn, 16);
                            if (q >= 0 && q <= 4000) { iv = q; is_num = 1; }
                        }
                    } else if (0) {
                         
                        if ((css_str(val, vn, "large") || css_str(val, vn, "medium"))) { iv = 2; is_num = 1; }
                        else if (css_str(val, vn, "small"))  { iv = 1; is_num = 1; }
                        else if (css_str(val, vn, "x-large")){ iv = 3; is_num = 1; }
                        else if (css_str(val, vn, "larger")) { iv = 3; is_num = 1; }
                    }
                }
                 
                int is_border_shorthand = name_is(r.name, "border");
                if (is_border_shorthand) {
                    const char *bv = body + vs; int bn = ve - vs;
                    int q = 0; MHColor bc = 0;
                    css_border_parts(bv, bn, &q, &bc);
                    int did = 0;
                    if (q > 0 && g_nrules < CSS_MAX_RULES) {
                        CssRule w2 = r;
                        w2.v = 0; w2.iv = q;
                        for (int k = 0; k < (int)sizeof(w2.name); k++) w2.name[k] = 0;
                        const char *nm = "border-width";
                        for (int k = 0; nm[k] && k < (int)sizeof(w2.name) - 1; k++) w2.name[k] = nm[k];
                        for (int k = 0; k < CSS_SEL_MAX; k++) w2.sel[k] = r.sel[k];
                        g_rules[g_nrules++] = w2;
                        did = 1;
                    }
                    if (bc && g_nrules < CSS_MAX_RULES) {
                        CssRule c2 = r;
                        c2.v = bc; c2.iv = 1;
                        for (int k = 0; k < (int)sizeof(c2.name); k++) c2.name[k] = 0;
                        const char *nm = "border-color";
                        for (int k = 0; nm[k] && k < (int)sizeof(c2.name) - 1; k++) c2.name[k] = nm[k];
                        for (int k = 0; k < CSS_SEL_MAX; k++) c2.sel[k] = r.sel[k];
                        g_rules[g_nrules++] = c2;
                        did = 1;
                    }
                     
                    if (did) continue;
                }

                 
                if (!v && !is_num && !r.s[0] && !is_border_shorthand) {
                    int cn = ve - vs;
                    if (cn > (int)sizeof(r.s) - 1) cn = (int)sizeof(r.s) - 1;
                    for (int k = 0; k < cn; k++) r.s[k] = body[vs + k];
                    r.s[cn] = 0;
                }
                 
                if (!is_border_shorthand && (v || is_num || r.s[0])) {
                    r.iv = iv;
                    g_rules[g_nrules++] = r;
                    if (g_nrules >= CSS_MAX_RULES) return;
                }
            }
        }
    }
}

 
void css_dump_rules(void) {
    for (int q = 0; q < g_nrules; q++) {
        fbcon_dbg("MYSTI: rule [");
        fbcon_dbg(g_rules[q].name);
        fbcon_dbg("]=[");
        fbcon_dbg(g_rules[q].s);
        fbcon_dbg("]\n");
    }
    fbcon_dbg("MYSTI: rules total=");
    {
        char b[16]; int n = 0, v = g_nrules;
        if (!v) b[n++] = '0';
        while (v) { b[n++] = (char)('0' + v % 10); v /= 10; }
        while (n) fbcon_dbg_ch(b[--n]);
    }
    fbcon_dbg("\n");
}

int css_parse(const char *css, int len) {
    int i = 0;
     
    int sel_start = 0;
    while (i < len) {
        /* skip comments, which are the one piece of CSS syntax that is not
         * just "text until a delimiter" */
        if (css[i] == '/' && i + 1 < len && css[i+1] == '*') {
            i += 2;
            while (i + 1 < len && !(css[i] == '*' && css[i+1] == '/')) i++;
            i = (i + 1 < len) ? i + 2 : len;
             
            sel_start = i;
            continue;
        }
        if (css[i] == '{') {
            int depth = 1, j = i + 1;
            while (j < len && depth) {
                if (css[j] == '{') depth++;
                else if (css[j] == '}') depth--;
                if (depth) j++;
            }
            /* Skip @media/@supports/@keyframes/@font-face blocks (nested or special). */
            int at = 0;
            for (int k = sel_start; k < i; k++) { char c = css[k]; if (c==' '||c=='\t'||c=='\r'||c=='\n') continue; at = (c=='@'); break; }
            if (!at && j > i + 1)
                css_rule_block(css + sel_start, i - sel_start,
                               css + i + 1, j - i - 1);
            i = (j < len) ? j + 1 : len;
            sel_start = i;
            continue;
        }
        i++;
    }
    return g_nrules;
}

 

static int css_name_eq_n(const char *a, int an, const char *b) {
    int i = 0;
    while (i < an && b[i] && a[i] == b[i]) i++;
    return i == an && b[i] == 0;
}

static const char *css_var_find(int tag, const char *cls, const char *vname, int vn) {
     
    int best = -1;
    const char *best_s = 0;
    const char *tagname = mh_tag_name(tag);
    for (int i = 0; i < g_nrules; i++) {
        if (g_rules[i].name[0] != '-' || g_rules[i].name[1] != '-') continue;
        if (!css_name_eq_n(vname, vn, g_rules[i].name)) continue;
        if (!g_rules[i].s[0]) continue;
        int spec = css_match(g_rules[i].sel, tagname, cls);
        if (spec < 0) continue;
        if (spec < best) continue;
        best = spec;
        best_s = g_rules[i].s;
    }
    if (best_s) return best_s;
    /* Fallback: :root, html, body, * */
    static const char *roots[] = { "html", "body", 0 };
    for (int r = 0; roots[r]; r++) {
        for (int i = 0; i < g_nrules; i++) {
            if (g_rules[i].name[0] != '-' || g_rules[i].name[1] != '-') continue;
            if (!css_name_eq_n(vname, vn, g_rules[i].name)) continue;
            if (!g_rules[i].s[0]) continue;
            const char *s = g_rules[i].sel;
            while (*s == ' ' || *s == '\t') s++;
            int match = 0;
            if (*s == '*' && (s[1] == 0 || s[1] == ' ')) match = 1;
            else if (s[0]==':' && s[1]=='r' && s[2]=='o' && s[3]=='o' && s[4]=='t') match = 1;
            else if (name_is(s, roots[r])) match = 1;
            if (!match) continue;
            return g_rules[i].s;
        }
    }
    return 0;
}

 
static int css_resolve_vars_buf(int tag, const char *cls, const char *in, char *out, int outsz, int depth) {
    if (!in || !out || outsz <= 0) return 0;
    out[0] = 0;
    if (depth > 4) {
        int i = 0; while (in[i] && i < outsz - 1) { out[i] = in[i]; i++; } out[i] = 0;
        return 0;
    }
    int i = 0, o = 0, changed = 0;
    while (in[i] && o < outsz - 1) {
        if (in[i] == 'v' && in[i+1] == 'a' && in[i+2] == 'r' && in[i+3] == '(') {
             
            int j = i + 4, par = 1;
            while (in[j] && par > 0) {
                if (in[j] == '(') par++;
                else if (in[j] == ')') par--;
                if (par > 0) j++;
            }
            if (par == 0) {
                /* content between i+4 .. j */
                const char *inner = in + i + 4;
                int ilen = j - (i + 4);
                 
                int comma = -1, pd = 0;
                for (int k = 0; k < ilen; k++) {
                    if (inner[k] == '(') pd++;
                    else if (inner[k] == ')') pd--;
                    else if (inner[k] == ',' && pd == 0) { comma = k; break; }
                }
                const char *vname = inner;
                int vn = (comma >= 0) ? comma : ilen;
                while (vn > 0 && (vname[0] == ' ' || vname[0] == '\t')) { vname++; vn--; }
                while (vn > 0 && (vname[vn-1] == ' ' || vname[vn-1] == '\t')) vn--;
                const char *val = css_var_find(tag, cls, vname, vn);
                if (!val && comma >= 0) {
                    const char *fb = inner + comma + 1;
                    int fn = ilen - comma - 1;
                    while (fn > 0 && (*fb == ' ' || *fb == '\t')) { fb++; fn--; }
                     
                    char fbtmp[128]; int fi = 0;
                    while (fi < fn && fi < 127) { fbtmp[fi] = fb[fi]; fi++; } fbtmp[fi] = 0;
                    char rfb[128];
                    css_resolve_vars_buf(tag, cls, fbtmp, rfb, sizeof(rfb), depth + 1);
                    const char *rs = rfb[0] ? rfb : fbtmp;
                    for (int k = 0; rs[k] && o < outsz - 1; k++) out[o++] = rs[k];
                    changed = 1;
                } else if (val) {
                    char rv[128];
                    css_resolve_vars_buf(tag, cls, val, rv, sizeof(rv), depth + 1);
                    const char *rs = rv[0] ? rv : val;
                    for (int k = 0; rs[k] && o < outsz - 1; k++) out[o++] = rs[k];
                    changed = 1;
                } else {
                    /* unresolved: drop var() */
                    changed = 1;
                }
                i = j + 1;
                continue;
            }
        }
        out[o++] = in[i++];
    }
    out[o] = 0;
    return changed;
}

 
static const char *css_resolve_str(int tag, const char *cls, const char *s) {
    static char buf[128];
    if (!s) return 0;
    /* quick check */
    const char *p = s;
    while (*p) { if (p[0]=='v' && p[1]=='a' && p[2]=='r' && p[3]=='(') break; p++; }
    if (!*p) return s;
    if (css_resolve_vars_buf(tag, cls, s, buf, sizeof(buf), 0)) return buf;
    return s;
}

 
static int css_scan(int tag, const char *cls, const char *prop,
                    MHColor *col, int *iv) {
    int best_spec = -1, found = 0;
    const char *tagname = mh_tag_name(tag);
    for (int i = 0; i < g_nrules; i++) {
        if (!name_is(g_rules[i].name, prop)) continue;
        int spec = css_match(g_rules[i].sel, tagname, cls);
        if (spec < 0) continue;
         
        if (spec < best_spec) continue;
        best_spec = spec;
        if (col) *col = g_rules[i].v;
        if (iv)  *iv  = g_rules[i].iv;
        found = 1;
    }
    return found;
}

MHColor css_lookup(int tag, const char *cls, const char *prop) {
    MHColor c = 0;
     
    const char *s = css_lookup_str(tag, cls, prop);
    if (s) {
        MHColor rc = css_colour(s, (int)strlen(s));
        if (rc) return rc;
    }
    css_scan(tag, cls, prop, &c, 0);
    return c;
}

int css_lookup_int(int tag, const char *cls, const char *prop, int dflt) {
    int v = dflt;
    css_scan(tag, cls, prop, 0, &v);
    return v;
}

 
const char *css_lookup_str(int tag, const char *cls, const char *prop) {
    int best_spec = -1;
    const char *best = 0;
    const char *tagname = mh_tag_name(tag);
    for (int i = 0; i < g_nrules; i++) {
        if (!name_is(g_rules[i].name, prop)) continue;
        if (!g_rules[i].s[0]) continue;
        int spec = css_match(g_rules[i].sel, tagname, cls);
        if (spec < 0) continue;
        if (spec < best_spec) continue;
        best_spec = spec;
        best = g_rules[i].s;
    }
    return css_resolve_str(tag, cls, best);
}
