#include "theme_sth.h"
#include "theme.h"
#include "../libc/string.h"
#include "../superanim/superanim.h"
#include "../../mem/heap.h"

 

static char lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

 
static int ci_contains(const char *hay, const char *needle) {
    if (!hay || !needle || !*needle) return 0;
    for (const char *h = hay; *h; h++) {
        const char *a = h, *b = needle;
        while (*a && *b && lower(*a) == lower(*b)) { a++; b++; }
        if (!*b) return 1;
    }
    return 0;
}

static int ci_eq(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        if (lower(*a) != lower(*b)) return 0;
        a++; b++;
    }
    return *a == 0 && *b == 0;
}

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

 
static int parse_colour(const char *s, UINT32 *out, UINT8 *alpha) {
    if (!s) return 0;
    if (*s == '#') s++;
    int n = 0;
    while (s[n] && hexval(s[n]) >= 0) n++;
    if (n != 6 && n != 8) return 0;
    int r = hexval(s[0]) * 16 + hexval(s[1]);
    int g = hexval(s[2]) * 16 + hexval(s[3]);
    int b = hexval(s[4]) * 16 + hexval(s[5]);
    if (alpha) *alpha = (n == 8) ? (UINT8)(hexval(s[6]) * 16 + hexval(s[7])) : 0xFF;
     
    *out = (UINT32)((b) | ((g) << 8) | ((r) << 16));
    return 1;
}

static int parse_int(const char *s, int *out) {
    if (!s || !*s) return 0;
    int sign = 1, v = 0, got = 0;
    if (*s == '-') { sign = -1; s++; }
    while (*s) {
        if (*s < '0' || *s > '9') break;
        v = v * 10 + (*s - '0');
        s++; got = 1;
    }
    if (!got) return 0;
    *out = v * sign;
    return 1;
}

 
static void copy_tok(char *dst, const char *src, int dstsz) {
    int i = 0;
    while (src[i] && i < dstsz - 1) { dst[i] = src[i]; i++; }
    dst[i] = 0;
}

 
static void parse_int2(const char *s, int *a, int *b) {
    int v[2] = {0, 0}, n = 0;
    while (*s && n < 2) {
        while (*s == ' ') s++;
        int sign = 1, got = 0;
        if (*s == '-') { sign = -1; s++; }
        while (*s >= '0' && *s <= '9') { v[n] = v[n] * 10 + (*s - '0'); s++; got = 1; }
        if (got) n++;
        else break;
        while (*s == ' ') s++;
    }
    *a = v[0];
    *b = (n > 1) ? v[1] : 0;
}

 
static int sth_get_on(const SthTheme *t, const char *section, const char *key,
                      int dflt) {
    const char *v = sth_get(t, section, key);
    if (!v) return dflt;
    if (ci_eq(v, "off") || ci_eq(v, "0") || ci_eq(v, "no")) return 0;
    return 1;
}

static SthEntry *add_entry(SthTheme *t) {
    if (t->n >= STH_MAX_RULES) return 0;
    return &t->e[t->n++];
}

 
static char *trim(char *s) {
    while (*s == ' ' || *s == '\t') s++;
    char *e = s;
    while (*e) e++;
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) e--;
    *e = 0;
    return s;
}

int sth_parse(SthTheme *t, const char *text) {
    if (!t || !text) return -1;
    t->n = 0;
    t->name[0] = 0;
    char section[STH_MAX_KEY] = "general";   /* lines before any [bracket] */

    const char *p = text;
    while (*p) {
        /* Extract one line. */
        char line[STH_MAX_LINE];
        int li = 0;
        while (*p && *p != '\n' && *p != '\r' && li < (int)sizeof(line) - 1)
            line[li++] = *p++;
        line[li] = 0;
        /* Skip the line terminator(s). */
        if (*p == '\r') p++;
        if (*p == '\n') p++;

         
        for (int i = 0; line[i]; i++) {
            if (line[i] == '#') { line[i] = 0; break; }
        }

        char *s = trim(line);
        if (!*s) continue;

        if (*s == '[') {
             
            char *close = s;
            while (*close && *close != ']') close++;
            *close = 0;
            copy_tok(section, s + 1, sizeof(section));
            continue;
        }

        char *eq = s;
        while (*eq && *eq != '=') eq++;
        if (*eq != '=') continue;    
        *eq = 0;
        char *key = trim(s);
        char *val = trim(eq + 1);

        SthEntry *e = add_entry(t);
        if (!e) break;              /* full: stop, keep what we have */
        copy_tok(e->section, section, sizeof(e->section));
        copy_tok(e->key, key, sizeof(e->key));
        copy_tok(e->val, val, sizeof(e->val));

         
        if (ci_eq(section, "general") && ci_eq(key, "name"))
            copy_tok(t->name, val, sizeof(t->name));
    }
    return t->n;
}

static const SthEntry *find(const SthTheme *t, const char *section,
                            const char *key) {
    if (!t) return 0;
    for (int i = t->n - 1; i >= 0; i--) {   /* last wins for the same key */
        if (ci_eq(t->e[i].section, section) && ci_eq(t->e[i].key, key))
            return &t->e[i];
    }
    return 0;
}

const char *sth_get(const SthTheme *t, const char *section, const char *key) {
    const SthEntry *e = find(t, section, key);
    return e ? e->val : 0;
}

int sth_get_colour(const SthTheme *t, const char *section,
                   const char *key, UINT32 *out) {
    const char *v = sth_get(t, section, key);
    return v ? parse_colour(v, out, 0) : 0;
}

int sth_get_colour_alpha(const SthTheme *t, const char *section,
                         const char *key, UINT32 *out, UINT8 *alpha) {
    const char *v = sth_get(t, section, key);
    return v ? parse_colour(v, out, alpha) : 0;
}

int sth_get_int(const SthTheme *t, const char *section,
                const char *key, int dflt) {
    const char *v = sth_get(t, section, key);
    int out;
    return (v && parse_int(v, &out)) ? out : dflt;
}

int sth_get_milli(const SthTheme *t, const char *section,
                  const char *key, int dflt_milli) {
    const char *v = sth_get(t, section, key);
    if (!v) return dflt_milli;
     
    int ip = 0, fp = 0, digits = 0, seen_dot = 0;
    const char *s = v;
    if (*s == '.') { seen_dot = 1; s++; }
    while (*s) {
        if (*s == '.') { if (seen_dot) break; seen_dot = 1; s++; continue; }
        if (*s < '0' || *s > '9') break;
        if (!seen_dot) ip = ip * 10 + (*s - '0');
        else if (digits < 2) { fp = fp * 10 + (*s - '0'); digits++; }
        s++;
    }
    while (digits < 2) { fp *= 10; digits++; }
    return ip * 1000 + fp * 10;
}

int sth_type_is(const SthTheme *t, const char *type) {
    const char *v = sth_get(t, "general", "type");
    return v ? ci_eq(v, type) : 0;
}

int sth_wallpaper_mode(const SthTheme *t) {
    const char *v = sth_get(t, "wallpaper", "mode");
    if (!v) return STH_WP_GRADIENT;
    if (ci_eq(v, "image")) return STH_WP_IMAGE;
    if (ci_eq(v, "solid")) return STH_WP_SOLID;
    return STH_WP_GRADIENT;
}

 
int sth_widget_count(const SthTheme *t) {
    int n = 0;
    if (!t) return 0;
    for (int i = 0; i < t->n; i++)
        if (ci_eq(t->e[i].section, "widgets") && ci_eq(t->e[i].key, "widget"))
            n++;
    return n;
}

static const SthEntry *widget_at(const SthTheme *t, int idx) {
    int n = 0;
    if (!t) return 0;
    for (int i = 0; i < t->n; i++) {
        if (ci_eq(t->e[i].section, "widgets") && ci_eq(t->e[i].key, "widget")) {
            if (n == idx) return &t->e[i];
            n++;
        }
    }
    return 0;
}

const char *sth_widget_type(const SthTheme *t, int idx) {
    const SthEntry *e = widget_at(t, idx);
    if (!e) return 0;
     
    static char type[STH_MAX_KEY];
    int i = 0;
    while (e->val[i] && e->val[i] != ' ' && i < (int)sizeof(type) - 1) {
        type[i] = e->val[i]; i++;
    }
    type[i] = 0;
    return type;
}

const char *sth_widget_opt(const SthTheme *t, int idx, const char *key) {
    const SthEntry *e = widget_at(t, idx);
    if (!e) return 0;
     
    const char *p = e->val;
    while (*p && *p != ' ') p++;       /* skip type */
    static char out[STH_MAX_VAL];
    while (*p) {
        while (*p == ' ') p++;
        if (!*p) break;
        const char *tok = p;
        while (*p && *p != ' ') p++;
        char save = (char)*p;
         
        const char *eq = tok;
        while (eq < p && *eq != '=') eq++;
        if (eq < p && *eq == '=') {
            int klen = (int)(eq - tok);
            int kmatch = ((int)strlen(key) == klen);
            for (int i = 0; kmatch && i < klen; i++)
                if (lower(tok[i]) != lower(key[i])) kmatch = 0;
            if (kmatch) {
                int i = 0;
                const char *v = eq + 1;
                while (v < p && i < (int)sizeof(out) - 1) { out[i] = *v; i++; }
                out[i] = 0;
                return out;
            }
        }
        if (save) { * (char *)p = save; }   /* restore (const cast, harmless) */
        while (*p && *p != ' ') p++;
    }
    return 0;
}

 

int sth_find_rule(const SthTheme *t, const char *class_name) {
    if (!t || !class_name) return -1;
    for (int i = 0; i < t->n; i++) {
        const SthEntry *e = &t->e[i];
        if (!ci_eq(e->section, "rule")) continue;
         
        if (ci_eq(e->key, "class") || ci_eq(e->key, "app_id") ||
            ci_eq(e->key, "title")) {
             
            char m[STH_MAX_KEY];
            int mi = 0;
            const char *p = e->val;
            while (*p && *p != ' ' && mi < (int)sizeof(m) - 1) { m[mi++] = *p++; }
            m[mi] = 0;
            if (ci_contains(class_name, m)) return i;
        }
    }
    return -1;
}

 
const char *sth_rule_get(const SthTheme *t, int rule_idx, const char *key) {
    if (!t || rule_idx < 0 || rule_idx >= t->n) return 0;
    const SthEntry *e = &t->e[rule_idx];
    static char out[STH_MAX_VAL];
    const char *base = e->val;
    int blen = 0;
    while (base[blen]) blen++;
    int mlen = 0;
    while (mlen < blen && base[mlen] && base[mlen] != ' ') mlen++;
    int o = mlen;
    if (o < blen && base[o]) o++;
    int s = o;
    while (s < blen) {
        int e2 = s;
        while (e2 < blen && base[e2] && base[e2] != ' ') e2++;
        int eq = s;
        while (eq < e2 && base[eq] && base[eq] != '=') eq++;
        if (eq < e2 && base[eq] == '=') {
            int klen = eq - s;
            int kmatch = 0;
            if (klen == (int)strlen(key)) {
                kmatch = 1;
                for (int i = 0; i < klen; i++) {
                    if (lower(base[s + i]) != lower(key[i])) { kmatch = 0; break; }
                }
            }
            if (kmatch) {
                int n = 0;
                int vi = eq + 1;
                while (vi < e2 && n < (int)sizeof(out) - 1) { out[n] = base[vi]; n++; vi++; }
                out[n] = 0;
                return out;
            }
        }
        if (e2 >= blen) break;
        s = e2 + 1;
        while (s < blen && base[s] == ' ') s++;
    }
    return 0;
}

int sth_rule_int(const SthTheme *t, int rule_idx, const char *key, int dflt) {
    const char *v = sth_rule_get(t, rule_idx, key);
    int out;
    return (v && parse_int(v, &out)) ? out : dflt;
}

int sth_rule_colour(const SthTheme *t, int rule_idx, const char *key,
                    UINT32 *out) {
    const char *v = sth_rule_get(t, rule_idx, key);
    return v ? parse_colour(v, out, 0) : 0;
}

 

 
static void seed_from_type(const SthTheme *t, Theme *o) {
    memset(o, 0, sizeof(*o));
    if (sth_type_is(t, STH_TYPE_UBUNTU)) {
        strcpy(o->name, "Ubuntu.sth");
        o->wall_style = 1;
        o->taskbar_style = 1;
        o->corner_radius = 10;
        o->titlebar_height = 36;
        o->wall_a = (UINT32)((50) | ((25) << 8) | ((30) << 16));
        o->accent = (UINT32)((32) | ((84) << 8) | ((233) << 16));
    } else if (sth_type_is(t, STH_TYPE_MAC)) {
        strcpy(o->name, "Mac.sth");
        o->wall_style = 2;
        o->taskbar_style = 0;
        o->corner_radius = 10;
        o->titlebar_height = 28;
        o->accent = (UINT32)((255) | ((160) << 8) | ((60) << 16));
    } else {
        strcpy(o->name, "Win11.sth");
        o->wall_style = 0;
        o->taskbar_style = 0;
        o->corner_radius = 8;
        o->titlebar_height = 32;
        o->accent = (UINT32)((212) | ((120) << 8) | ((0) << 16));
    }
     
    o->wall_b = o->wall_a; o->wall_c = o->wall_a; o->wall_bloom = o->accent;
    o->taskbar_bg = 0xF0F4FA; o->taskbar_bd = 0xC8D2E1;
    o->taskbar_icon = 0x1E2837; o->taskbar_text = 0x1E2837;
    o->panel_bg = 0xF3F6FA; o->panel_bd = 0xD2D8E1;
    o->panel_text = 0x1E2837; o->panel_text_dim = 0x646E7D;
    o->tile_bg = 0xFFFFFF; o->tile_focus = 0xD7E6FA;
    o->win_bg = 0xF8FAFD; o->win_title_bg = 0xEBF0F8;
    o->win_border = 0xB4C3D7; o->win_text = 0x1E2837; o->win_text_dim = 0x78828D;
     
    o->win_title_text = o->win_text;
    o->danger = 0xC0483C;
    o->border_size = 0;
    o->btn_style = 0;
    o->title_ticks = 0;
    o->shadow_on = 0; o->shadow_x = 0; o->shadow_y = 0; o->shadow_blur = 0;
    o->shadow_col = 0x1E2837;
    o->taskbar_h = 0; o->taskbar_bh = 0;
    o->taskbar_entry = o->tile_bg;
    o->wall_grid = 0; o->wall_grid_col = 0; o->wall_grid_a = 0;
    o->wall_crease = 0;
     
    o->login_bg           = o->wall_a ? o->wall_a : 0x3764A5;
    o->login_bg2          = o->wall_c ? o->wall_c : 0x193769;
    o->login_panel_bg     = o->panel_bg;
    o->login_panel_border = o->panel_bd;
    o->login_text         = o->panel_text;
    o->login_text_dim     = o->panel_text_dim;
    o->login_input_bg     = o->tile_bg;
    o->login_input_border = o->panel_bd;
    o->login_accent       = o->accent;
    strcpy(o->login_title, "StrangeOS");
    strcpy(o->login_subtitle, "Sign in");
    o->login_style        = 0;
    o->cursor_style       = 0;
    o->cursor_size        = 9;
    o->cursor_color       = o->panel_text;
    o->cursor_outline     = o->win_border ? o->win_border : 0x0F0F14;
    o->cursor_accent      = o->accent;
    o->cursor_anim        = 0;
    o->cursor_anim_speed  = 1000;
    o->cursor_cmd_n       = 0;
    o->login_card_radius  = 22;
    o->login_field_radius = 10;
    o->login_button_radius= 12;
    o->super_login_reveal[0] = 0;
    o->super_login_anim = 0;
    o->sth = 0;
    if (t->name[0]) { strncpy(o->name, t->name, sizeof(o->name) - 1);
                      o->name[sizeof(o->name) - 1] = 0; }
}

static int cursor_color_id(const char *s) {
    if (!s) return 0;
    if (ci_eq(s, "outline") || ci_eq(s, "border")) return 1;
    if (ci_eq(s, "accent")) return 2;
    return 0; /* fill */
}

static int parse_cursor_shape(const char *v, Theme *out) {
    if (!v || !*v || out->cursor_cmd_n >= CURSOR_CMD_MAX) return 0;
    char tok[12][24];
    int nt = 0;
    /* tokenize by spaces and commas */
    while (*v && nt < 12) {
        while (*v == ' ' || *v == '\t' || *v == ',') v++;
        if (!*v) break;
        int i = 0;
        while (*v && *v != ' ' && *v != '\t' && *v != ',' && i < 23) tok[nt][i++] = *v++;
        tok[nt][i] = 0;
        nt++;
    }
    if (nt < 1) return 0;
    int type = 0;
    if (ci_eq(tok[0], "pixel") || ci_eq(tok[0], "dot")) type = 1;
    else if (ci_eq(tok[0], "line")) type = 2;
    else if (ci_eq(tok[0], "rect")) type = 3;
    else if (ci_eq(tok[0], "fillrect")) type = 4;
    else if (ci_eq(tok[0], "circle")) type = 5;
    else if (ci_eq(tok[0], "fillcircle")) type = 6;
    else if (ci_eq(tok[0], "tri") || ci_eq(tok[0], "triangle")) type = 7;
    else if (ci_eq(tok[0], "filltri") || ci_eq(tok[0], "filltriangle")) type = 8;
    else return 0;
    int vals[8]; int nv = 0;
    int color = 0;
    for (int i = 1; i < nt; i++) {
        int vi;
        if (parse_int(tok[i], &vi)) { if (nv < 8) vals[nv++] = vi; }
        else color = cursor_color_id(tok[i]);
    }
     
    if (nt > 1) {
        int dummy;
        if (!parse_int(tok[nt-1], &dummy)) color = cursor_color_id(tok[nt-1]);
    }
    {
        int ci = out->cursor_cmd_n;
        out->cursor_cmds[ci].type = (UINT8)type;
        out->cursor_cmds[ci].x1=out->cursor_cmds[ci].y1=out->cursor_cmds[ci].x2=out->cursor_cmds[ci].y2=out->cursor_cmds[ci].x3=out->cursor_cmds[ci].y3=0;
        out->cursor_cmds[ci].color = (UINT8)color;
        if (type == 1 && nv >= 2) { out->cursor_cmds[ci].x1=(INT16)vals[0]; out->cursor_cmds[ci].y1=(INT16)vals[1]; if (nv>=3) out->cursor_cmds[ci].x2=(INT16)vals[2]; }
        else if (type == 2 && nv >= 4) { out->cursor_cmds[ci].x1=(INT16)vals[0]; out->cursor_cmds[ci].y1=(INT16)vals[1]; out->cursor_cmds[ci].x2=(INT16)vals[2]; out->cursor_cmds[ci].y2=(INT16)vals[3]; }
        else if ((type == 3 || type == 4) && nv >= 4) { out->cursor_cmds[ci].x1=(INT16)vals[0]; out->cursor_cmds[ci].y1=(INT16)vals[1]; out->cursor_cmds[ci].x2=(INT16)vals[2]; out->cursor_cmds[ci].y2=(INT16)vals[3]; }
        else if ((type == 5 || type == 6) && nv >= 3) { out->cursor_cmds[ci].x1=(INT16)vals[0]; out->cursor_cmds[ci].y1=(INT16)vals[1]; out->cursor_cmds[ci].x2=(INT16)vals[2]; }
        else if ((type == 7 || type == 8) && nv >= 6) { out->cursor_cmds[ci].x1=(INT16)vals[0]; out->cursor_cmds[ci].y1=(INT16)vals[1]; out->cursor_cmds[ci].x2=(INT16)vals[2]; out->cursor_cmds[ci].y2=(INT16)vals[3]; out->cursor_cmds[ci].x3=(INT16)vals[4]; out->cursor_cmds[ci].y3=(INT16)vals[5]; }
        else return 0;
        out->cursor_cmd_n++;
    }
    return 1;
}

void sth_apply(const SthTheme *t, Theme *out) {
    if (!t || !out) return;
    seed_from_type(t, out);
    out->sth = t;    

    /* [general] geometry */
    out->corner_radius   = sth_get_int(t, "decoration", "rounding",
                                       out->corner_radius);
    out->titlebar_height = sth_get_int(t, "window", "title_height",
                                       out->titlebar_height);

     
    sth_get_colour(t, "window", "col.active",     &out->accent);
    sth_get_colour(t, "window", "col.accent",     &out->accent);
    sth_get_colour(t, "window", "col.border",     &out->win_border);
    sth_get_colour(t, "window", "col.title_bg",   &out->win_title_bg);
    sth_get_colour(t, "window", "col.inactive",   &out->win_border);
    UINT32 c;
    int got_tt = sth_get_colour(t, "window", "col.title_text",
                                &out->win_title_text);
    if (sth_get_colour(t, "window", "col.bg",   &c)) out->win_bg = c;
    if (sth_get_colour(t, "window", "col.text", &c)) out->win_text = c;
    else if (got_tt) out->win_text = out->win_title_text;
     
    if (!got_tt) out->win_title_text = out->win_text;
    if (sth_get_colour(t, "window", "col.text_dim", &c)) out->win_text_dim = c;
    if (sth_get_colour(t, "window", "col.danger",   &c)) out->danger = c;

    /* [window] chrome decisions */
    out->border_size = sth_get_int(t, "window", "border_size",
                                   out->border_size);
    {
        const char *v = sth_get(t, "window", "button_style");
        if (v) out->btn_style = ci_eq(v, "square") ? 1 : 0;
    }
    out->title_ticks = sth_get_on(t, "window", "title_ticks",
                                  out->title_ticks);

     
    out->shadow_on = sth_get_on(t, "decoration", "shadow", out->shadow_on);
    sth_get_colour(t, "decoration", "shadow_color", &out->shadow_col);
    {
        const char *v = sth_get(t, "decoration", "shadow_offset");
        if (v) parse_int2(v, &out->shadow_x, &out->shadow_y);
    }
    out->shadow_blur = sth_get_int(t, "decoration", "shadow_blur",
                                   out->shadow_blur);

    /* [panel] */
    if (sth_get_colour(t, "panel", "col.bg",   &c)) out->panel_bg = c;
    if (sth_get_colour(t, "panel", "col.border", &c)) out->panel_bd = c;
    if (sth_get_colour(t, "panel", "col.text", &c)) out->panel_text = c;
    if (sth_get_colour(t, "panel", "col.text_dim", &c)) out->panel_text_dim = c;

    /* [tiles] */
    if (sth_get_colour(t, "tiles", "col.bg",    &c)) out->tile_bg = c;
    if (sth_get_colour(t, "tiles", "col.focus", &c)) out->tile_focus = c;

    /* [wallpaper] */
    int mode = sth_wallpaper_mode(t);
    if (mode == STH_WP_SOLID) {
        UINT32 sc;
        if (sth_get_colour(t, "wallpaper", "solid", &sc)) {
            out->wall_a = sc; out->wall_b = sc; out->wall_c = sc;
        }
    }
     
    if (mode == STH_WP_GRADIENT) {
        sth_get_colour(t, "wallpaper", "col.a", &out->wall_a);
        sth_get_colour(t, "wallpaper", "col.b", &out->wall_b);
        sth_get_colour(t, "wallpaper", "col.c", &out->wall_c);
    }
    sth_get_colour(t, "wallpaper", "col.bloom", &out->wall_bloom);
    sth_get_colour(t, "wallpaper", "tint", &out->wall_bloom);
    {
        const char *v = sth_get(t, "wallpaper", "style");
        if (v) {
            if (ci_eq(v, "bloom") || ci_eq(v, "win11")) out->wall_style = 0;
            else if (ci_eq(v, "flat") || ci_eq(v, "ubuntu")) out->wall_style = 1;
            else if (ci_eq(v, "dark")) out->wall_style = 2;
            else if (ci_eq(v, "ruled") || ci_eq(v, "paper"))
                out->wall_style = 3;
        }
    }
    out->wall_grid = sth_get_int(t, "wallpaper", "grid", out->wall_grid);
    {
        UINT8 a = 0xFF;
        if (sth_get_colour_alpha(t, "wallpaper", "col.grid", &c, &a)) {
            out->wall_grid_col = c;
            out->wall_grid_a = a;
        }
    }
    out->wall_crease = sth_get_on(t, "wallpaper", "crease",
                                  out->wall_crease);

     
    sth_get_colour(t, "taskbar", "col.bg",   &out->taskbar_bg);
    sth_get_colour(t, "taskbar", "col.border",&out->taskbar_bd);
    sth_get_colour(t, "taskbar", "col.icon", &out->taskbar_icon);
    sth_get_colour(t, "taskbar", "col.text", &out->taskbar_text);
    out->taskbar_h = sth_get_int(t, "taskbar", "height", out->taskbar_h);
    out->taskbar_bh = sth_get_int(t, "taskbar", "border_h", out->taskbar_bh);
    if (sth_get_colour(t, "taskbar", "col.entry", &c)) out->taskbar_entry = c;
    else out->taskbar_entry = out->tile_bg;   /* after [tiles], so it tracks */
    {
        const char *v = sth_get(t, "taskbar", "style");
        if (v) {
            if (ci_eq(v, "full") || ci_eq(v, "ubuntu") || ci_eq(v, "1")) out->taskbar_style = 1;
            else if (ci_eq(v, "centered") || ci_eq(v, "pill") || ci_eq(v, "win11") || ci_eq(v, "0")) out->taskbar_style = 0;
        }
    }

    /* [login] screen customization */
    sth_get_colour(t, "login", "col.bg",          &out->login_bg);
    sth_get_colour(t, "login", "col.bg2",         &out->login_bg2);
    sth_get_colour(t, "login", "col.panel_bg",    &out->login_panel_bg);
    sth_get_colour(t, "login", "col.panel_border",&out->login_panel_border);
    sth_get_colour(t, "login", "col.text",        &out->login_text);
    sth_get_colour(t, "login", "col.text_dim",    &out->login_text_dim);
    sth_get_colour(t, "login", "col.input_bg",    &out->login_input_bg);
    sth_get_colour(t, "login", "col.input_border",&out->login_input_border);
    sth_get_colour(t, "login", "col.accent",      &out->login_accent);
    out->login_style = sth_get_int(t, "login", "style", out->login_style);
    out->login_card_radius = sth_get_int(t, "login", "card_radius", out->login_card_radius);
    out->login_field_radius = sth_get_int(t, "login", "field_radius", out->login_field_radius);
    out->login_button_radius = sth_get_int(t, "login", "button_radius", out->login_button_radius);
    {
        const char *v = sth_get(t, "login", "title");
        if (v) { strncpy(out->login_title, v, sizeof(out->login_title)-1); out->login_title[sizeof(out->login_title)-1]=0; }
    }
    {
        const char *v = sth_get(t, "login", "subtitle");
        if (v) { strncpy(out->login_subtitle, v, sizeof(out->login_subtitle)-1); out->login_subtitle[sizeof(out->login_subtitle)-1]=0; }
    }

    /* [cursor] customization */
    {
        const char *v = sth_get(t, "cursor", "style");
        if (v) {
            if (ci_eq(v, "arrow")) out->cursor_style = 1;
            else if (ci_eq(v, "cross") || ci_eq(v, "crosshair")) out->cursor_style = 2;
            else if (ci_eq(v, "silverpoint") || ci_eq(v, "spiral") || ci_eq(v, "pen") || ci_eq(v, "nib") || ci_eq(v, "quill")) out->cursor_style = 3;
            else if (ci_eq(v, "hand") || ci_eq(v, "pointer")) out->cursor_style = 4;
            else if (ci_eq(v, "ibeam") || ci_eq(v, "text")) out->cursor_style = 5;
            else if (ci_eq(v, "custom") || ci_eq(v, "vector")) out->cursor_style = 6;
            else out->cursor_style = 0;
        }
        v = sth_get(t, "cursor", "anim");
        if (!v) v = sth_get(t, "cursor", "animation");
        if (v) {
            if (ci_eq(v, "pulse") || ci_eq(v, "breathe")) out->cursor_anim = 1;
            else if (ci_eq(v, "spin")) out->cursor_anim = 2;
            else if (ci_eq(v, "glow") || ci_eq(v, "trail")) out->cursor_anim = 3;
            else if (ci_eq(v, "ink") || ci_eq(v, "sway") || ci_eq(v, "drift")) out->cursor_anim = 4;
            else out->cursor_anim = 0;
        }
    }
    out->cursor_size = sth_get_int(t, "cursor", "size", out->cursor_size);
    out->cursor_anim_speed = sth_get_int(t, "cursor", "speed", out->cursor_anim_speed);
    if (out->cursor_anim_speed < 100) out->cursor_anim_speed = 100;
    sth_get_colour(t, "cursor", "color",   &out->cursor_color);
    sth_get_colour(t, "cursor", "outline", &out->cursor_outline);
    sth_get_colour(t, "cursor", "accent",  &out->cursor_accent);
     
    for (int i = 0; i < t->n; i++) {
        const SthEntry *e = &t->e[i];
        if (ci_eq(e->section, "cursor") &&
            (ci_eq(e->key, "shape") || ci_eq(e->key, "cmd") || ci_eq(e->key, "draw")))
            parse_cursor_shape(e->val, out);
    }
    if (out->cursor_cmd_n > 0 && out->cursor_style != 6) {
         
        const char *sv = sth_get(t, "cursor", "style");
        if (!sv) out->cursor_style = 6;
    }

     
    {
        const char *v = sth_get(t, "super_anim", "login_reveal");
        if (!v) v = sth_get(t, "super_anim", "login");
        if (v && v[0]) {
            strncpy(out->super_login_reveal, v, sizeof(out->super_login_reveal)-1);
            out->super_login_reveal[sizeof(out->super_login_reveal)-1] = 0;
             
            SuperAnim *sa = (SuperAnim *)kzalloc(sizeof(SuperAnim));
            if (sa) {
                if (superanim_load_path(out->super_login_reveal, sa)) {
                    out->super_login_anim = sa;
                } else {
                    /* Try themes/ prefix fallback */
                    char alt[96];
                    int i = 0; const char *pfx = "/THEMES/"; while (*pfx && i < 95) alt[i++] = *pfx++;
                    const char *q = out->super_login_reveal; while (*q && i < 95) alt[i++] = *q++; alt[i]=0;
                    if (superanim_load_path(alt, sa)) out->super_login_anim = sa;
                    else { kfree(sa); out->super_login_anim = 0; }
                }
            }
        }
    }
}
