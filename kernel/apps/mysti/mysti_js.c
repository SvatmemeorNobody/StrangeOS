 
#include "mysti_js.h"
#include "../app.h"
#include "../../mem/heap.h"
#include "../../lib/libc/stddef.h"
#include "../../lib/libc/string.h"
#include "../../lib/version.h"

 

typedef struct JEnv JEnv;    
typedef struct JObj JObj;   /* and a document */

typedef struct Chunk {
    struct Chunk *next;
    UINTN used, cap;
    unsigned char *data;
} Chunk;

 
typedef struct {
    int       id;
    JFn      *fn;
    long long due_ms;
    int       every_ms;
    int       dead;
} JsTimer;

#define MYST_JS_TIMERS_MAX 16

/* A promise reaction attached with .then()/.catch()/.finally(). */
typedef struct JReaction {
    JValue on_ok, on_err;
    JObj  *result;          /* promise returned by .then() */
    struct JReaction *next;
} JReaction;

/* A queued microtask: either a direct function call (queueMicrotask) or a
 * promise reaction being dispatched after its source promise settled. */
typedef struct JsMicrotask {
    int        kind;        /* 0 = call fn, 1 = promise reaction */
    JValue     fn, thisv;
    JValue    *args;
    int        nargs;
    JObj      *promise;
    JReaction *reaction;
    int        rejected;
    struct JsMicrotask *next;
} JsMicrotask;

struct MystiJSCtx {
    Chunk  *chunks;
    size_t  total;
    char   *out;            /* document.write sink */
    int     out_len, out_max;
    const char *err;
    char    errbuf[192];
    MystiJSEl *els; int n_els;
    MystiJSLog log; void *log_user;
    int     oom;

     
    JStr *ccache[257];
    JStr *kw[4];         

     
    JEnv *efree;

     
    JsTimer timers[MYST_JS_TIMERS_MAX];
    int     n_timers;
    int     next_timer_id;

    /* Microtask queue, drained when the JS stack unwinds. */
    JsMicrotask *mt_head, *mt_tail;

     
    JObj *loc;
    JObj *nav;
    JObj *store;

    /* The global scope and the document object, kept for mysti_js_tick().
     *
     * Until now `document` was not an object at all -- it was two strings the
     * call site was matched against, so `document.write(...)` worked and
     * `document.onkey = f` could not even be parsed. A page that could not
     * receive a keystroke was not a limitation anyone had written down; it was
     * simply that the thing a browser is FOR did not exist. */
    JEnv *g;
    JObj *doc;
    JObj *win;   /* window/globalThis object */

     
    long long now_ms;
     
    unsigned long long rng;
     
    char title[128];
};

static void *js_alloc(MystiJSCtx *c, size_t n) {
    n = (n + 15) & ~(size_t)15;
    if (c->total + n > MYST_JS_ARENA_MAX) { c->oom = 1; return 0; }
    if (!c->chunks || c->chunks->used + n > c->chunks->cap) {
         
        UINTN cap = 65536;
        while (cap < n && cap < 262144) cap *= 2;
        if (cap < n) cap = n;
        if (cap > 262144) cap = 262144;
        if (n > cap) cap = n;
         
        if (c->total + cap > MYST_JS_ARENA_MAX) cap = MYST_JS_ARENA_MAX - c->total;
        if (cap < n) { c->oom = 1; return 0; }
        Chunk *ch = (Chunk *)kzalloc((UINTN)sizeof(Chunk));
        if (!ch) { c->oom = 1; return 0; }
        ch->data = (unsigned char *)kzalloc(cap);
        if (!ch->data) { kfree(ch); c->oom = 1; return 0; }
        ch->cap = cap; ch->used = 0; ch->next = c->chunks; c->chunks = ch;
    }
    void *p = c->chunks->data + c->chunks->used;
    c->chunks->used += n;
    c->total += n;
    return p;
}

 
static long long g_js_now_ms = 0;
static unsigned long long g_js_seed = 0x9E3779B97F4A7C15ULL;

 
static MystiJSHost g_host;
static void        *g_host_user = 0;
static int          g_host_set = 0;
static char g_last_fetch_body[4096];
static int  g_last_fetch_body_len = 0;

 
static MystiJSLog g_log = 0;
static void      *g_log_user = 0;

void mysti_js_set_log(MystiJSLog log, void *user) { g_log = log; g_log_user = user; }

void mysti_js_set_now(long long ms) { g_js_now_ms = ms; }

int mysti_js_has_timers(MystiJSCtx *c) {
    if (!c) return 0;
    for (int i = 0; i < c->n_timers; i++)
        if (!c->timers[i].dead && c->timers[i].fn) return 1;
    return 0;
}

void mysti_js_set_host(const MystiJSHost *host, void *user) {
    if (host) { g_host = *host; g_host_set = 1; }
    else      { memset(&g_host, 0, sizeof g_host); g_host_set = 0; }
    g_host_user = user;
}

void mysti_js_set_clock(long long ms, unsigned long long seed) {
    g_js_now_ms = ms;
    g_js_seed = seed ? seed : 0x9E3779B97F4A7C15ULL;
}

MystiJSCtx *mysti_js_ctx_create(const MystiJSEl *els, int n_els) {
    MystiJSCtx *c = (MystiJSCtx *)kzalloc((UINTN)sizeof(MystiJSCtx));
    if (!c) return 0;
    c->els = (MystiJSEl *)els; c->n_els = n_els;
    c->now_ms = g_js_now_ms;
    c->rng = g_js_seed;
     
    c->log = g_log;
    c->log_user = g_log_user;
    return c;
}

void mysti_js_ctx_destroy(MystiJSCtx *c) {
    if (!c) return;
    for (Chunk *ch = c->chunks; ch;) { Chunk *n = ch->next; kfree(ch->data); kfree(ch); ch = n; }
    kfree(c);
}

static void js_err(MystiJSCtx *c, const char *msg, const char *detail) {
    if (c->err) return;
    int i = 0;
    while (msg[i] && i < 120) { c->errbuf[i] = msg[i]; i++; }
    int j = 0;
    while (detail && detail[j] && i < 180) { c->errbuf[i++] = detail[j++]; }
    c->errbuf[i] = 0;
    c->err = c->errbuf;
}

 

typedef struct JStr { int len; char s[1]; } JStr;

static JStr *js_strn(MystiJSCtx *c, const char *s, int n) {
    JStr *r = (JStr *)js_alloc(c, (size_t)sizeof(JStr) + (size_t)n);
    if (!r) return 0;
    r->len = n;
    for (int i = 0; i < n; i++) r->s[i] = s[i];
    r->s[n] = 0;
    return r;
}
static JStr *js_str(MystiJSCtx *c, const char *s) { return js_strn(c, s, (int)strlen(s)); }

static JValue jv_undef(void) { JValue v; v.kind = JV_UNDEF; v.v.n = 0; return v; }
static JValue jv_null(void)  { JValue v; v.kind = JV_NULL;  v.v.n = 0; return v; }
static JValue jv_bool(int b) { JValue v; v.kind = JV_BOOL;  v.v.b = b ? 1 : 0; return v; }
static JValue jv_num(long long scaled) { JValue v; v.kind = JV_NUM; v.v.n = scaled; return v; }
static JValue jv_str(JStr *s) {
     
    JValue v; v.kind = s ? JV_STR : JV_UNDEF; v.v.s = s; return v;
}

static int js_truthy(JValue v) {
    switch (v.kind) {
    case JV_UNDEF: case JV_NULL: return 0;
    case JV_BOOL:  return v.v.b;
    case JV_NUM:   return v.v.n != 0;
    case JV_STR:   return v.v.s && v.v.s->len != 0;
    default:       return 1;              /* every object and array is true */
    }
}

static int js_is_number(JValue v) { return v.kind == JV_NUM; }

 
static long long js_to_num(MystiJSCtx *c, JValue v) {
    if (v.kind == JV_NUM) return v.v.n;
    if (v.kind == JV_BOOL) return v.v.b ? JS_SCALE : 0;
    if (v.kind == JV_UNDEF || v.kind == JV_NULL) return 0;
    if (v.kind == JV_STR) {
        const char *s = v.v.s->s; int i = 0;
        while (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r') i++;
        int neg = 0;
        if (s[i] == '-') { neg = 1; i++; } else if (s[i] == '+') i++;
        long long ip = 0, fp = 0; int any = 0, d = 0;
        while (s[i] >= '0' && s[i] <= '9') { ip = ip * 10 + (s[i] - '0'); i++; any = 1; }
        if (s[i] == '.' && s[i+1] >= '0' && s[i+1] <= '9') {
            i++;
            while (s[i] >= '0' && s[i] <= '9') {
                if (d < 6) { fp = fp * 10 + (s[i] - '0'); d++; }
                i++; any = 1;
            }
        }
        if (!any) return 0;
        long long div = 1; for (int k = 0; k < d; k++) div *= 10;
        return neg ? -(ip * JS_SCALE + fp * (JS_SCALE / div))
                   :  (ip * JS_SCALE + fp * (JS_SCALE / div));
    }
    return 0;    
}

static int js_streq(JValue a, JValue b) {
    if (a.kind != JV_STR || b.kind != JV_STR) return 0;
    if (!a.v.s || !b.v.s) return 0;
    if (a.v.s->len != b.v.s->len) return 0;
    for (int i = 0; i < a.v.s->len; i++)
        if (a.v.s->s[i] != b.v.s->s[i]) return 0;
    return 1;
}

 
static JStr *js_num_to_str(MystiJSCtx *c, long long n) {
    char b[40];
    int neg = 0;
    unsigned long long a;
    if (n < 0) { neg = 1; a = (unsigned long long)(-(n + 1)) + 1ULL; }
    else       { a = (unsigned long long)n; }
    unsigned long long ip = a / (unsigned long long)JS_SCALE;
    unsigned long long fp = a % (unsigned long long)JS_SCALE;
    int i = 0;
    if (neg) b[i++] = '-';
    if (ip == 0) b[i++] = '0';
    else { char t[24]; int j = 0;
           while (ip) { t[j++] = (char)('0' + (int)(ip % 10)); ip /= 10; }
           while (j) b[i++] = t[--j]; }
    if (fp) {
        b[i++] = '.';
        for (int k = 5; k >= 0; k--) {
            unsigned long long d = 1;
            for (int q = 0; q < k; q++) d *= 10;
            b[i++] = (char)('0' + (int)((fp / d) % 10));
        }
        while (i > 0 && b[i-1] == '0') i--;   /* trim */
        if (i > 0 && b[i-1] == '.') i--;
    }
    return js_strn(c, b, i);
}

 
static JStr *js_char(MystiJSCtx *c, int ch);

 
static JStr *js_kw(MystiJSCtx *c, int slot, const char *text) {
    if (!c->kw[slot]) {
        JStr *k = js_str(c, text);
        if (!k) { js_err(c, "out of memory", 0); return 0; }
        c->kw[slot] = k;
    }
    return c->kw[slot];
}

static JStr *js_val_to_str(MystiJSCtx *c, JValue v) {
    if (v.kind == JV_STR && !v.v.s) return js_char(c, 256);
    switch (v.kind) {
    case JV_UNDEF: return js_kw(c, 0, "undefined");
    case JV_NULL:  return js_kw(c, 1, "null");
    case JV_BOOL:  return js_kw(c, v.v.b ? 2 : 3, v.v.b ? "true" : "false");
    case JV_NUM:   return js_num_to_str(c, v.v.n);
    case JV_STR:   return v.v.s;
    default:       return js_str(c, "[object Object]");
    }
}

 
static JValue js_add(MystiJSCtx *c, JValue a, JValue b) {
    if (a.kind == JV_STR || b.kind == JV_STR) {
        JStr *sa = js_val_to_str(c, a), *sb = js_val_to_str(c, b);
        if (!sa || !sb) return jv_undef();
         
        int total = sa->len + sb->len;
        JStr *r = (JStr *)js_alloc(c, (size_t)sizeof(JStr) + (size_t)total + 1);
        if (!r) { js_err(c, "out of memory", 0); return jv_undef(); }
        r->len = total;
        for (int i = 0; i < sa->len; i++) r->s[i] = sa->s[i];
        for (int i = 0; i < sb->len; i++) r->s[sa->len + i] = sb->s[i];
        r->s[total] = 0;
        return jv_str(r);
    }
    return jv_num(js_to_num(c, a) + js_to_num(c, b));
}

 

typedef enum {
    T_EOF, T_NUM, T_STR, T_IDENT, T_PUNCT, T_KEYWORD, T_REGEX
} TKind;

typedef struct {
    TKind      kind;
    long long  num;        /* T_NUM, scaled */
    char      *text;        
    int        len;
    char      *flags;
} Token;

static const char *JS_KEYWORDS[] = {
    "var","let","const","function","return","if","else","for","while","do",
    "break","continue","true","false","null","undefined","new","typeof",
    "delete","void","in","of","this","instanceof","switch","case","default", 0
};

static int js_is_ident_start(int ch) {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_' || ch == '$';
}
static int js_is_ident(int ch) { return js_is_ident_start(ch) || (ch >= '0' && ch <= '9'); }
static int js_is_digit(int ch) { return ch >= '0' && ch <= '9'; }
static int js_lex_eq(const char *lit, const char *p, int n) {
    for (int i = 0; i < n; i++) if (lit[i] != p[i]) return 0;
    return 1;
}

 
static const char *JS_PUNCT[] = {
    "===","!==","**=","...","<<=",">>=","&=","|=","^=","??=","||=","&&=",
    "==","!=","<=",">=","&&","||","++","--","+=","-=","*=","/=","%=","**",
    "=>","<<",">>","??","?.",
    "+","-","*","/","%","=","<",">","!","&","|","^","~","?",":",".","(",")",
    "[","]","{","}",",",";", 0
};

typedef struct {
    MystiJSCtx *c;
    const char *p, *end;
    Token      *tok;
    int         ntok, captok;
    int         bad;
} Lexer;

static int js_lex_push(Lexer *L, Token t) {
    if (L->ntok >= L->captok) {
        int cap = L->captok ? L->captok * 2 : 256;
        Token *nt = (Token *)js_alloc(L->c, (size_t)cap * sizeof(Token));
        if (!nt) return 0;
        for (int i = 0; i < L->ntok; i++) nt[i] = L->tok[i];
        L->tok = nt; L->captok = cap;
    }
    L->tok[L->ntok++] = t;
    return 1;
}

static void js_lex_skip(Lexer *L) {
    for (;;) {
        while (L->p < L->end && (*L->p == ' ' || *L->p == '\t' || *L->p == '\n' || *L->p == '\r')) L->p++;
         
        if (L->p + 1 < L->end && L->p[0] == '/' && L->p[1] == '/') {
            while (L->p < L->end && *L->p != '\n') L->p++;
            continue;
        }
        if (L->p + 1 < L->end && L->p[0] == '/' && L->p[1] == '*') {
            L->p += 2;
            while (L->p + 1 < L->end && !(L->p[0] == '*' && L->p[1] == '/')) L->p++;
            if (L->p + 1 < L->end) L->p += 2; else L->p = L->end;
            continue;
        }
        break;
    }
}

 
static char *js_lex_intern(Lexer *L, const char *s, int n) {
    char *r = (char *)js_alloc(L->c, (size_t)n + 1);
    if (!r) return 0;
    for (int i = 0; i < n; i++) r[i] = s[i];
    r[n] = 0;
    return r;
}

static int js_lex_template(Lexer *L);

static int js_lex(Lexer *L, const char *src, int len) {
    L->p = src; L->end = src + len;
    for (;;) {
        js_lex_skip(L);
        Token t; memset(&t, 0, sizeof t);
        if (L->p >= L->end) { t.kind = T_EOF; if (!js_lex_push(L, t)) return 0; return 1; }

        int ch = (unsigned char)*L->p;

        if (js_is_digit(ch) || (ch == '.' && L->p + 1 < L->end && js_is_digit((unsigned char)L->p[1]))) {
            const char *ns = L->p;
            if (ch == '0' && L->p + 1 < L->end &&
                (L->p[1] == 'x' || L->p[1] == 'X' || L->p[1] == 'b' || L->p[1] == 'B' || L->p[1] == 'o' || L->p[1] == 'O')) {
                int c1 = L->p[1];
                int base = (c1 == 'x' || c1 == 'X') ? 16 : ((c1 == 'b' || c1 == 'B') ? 2 : 8);
                L->p += 2;
                long long val = 0;
                while (L->p < L->end) {
                    int c = (unsigned char)*L->p, dv = -1;
                    if (c >= '0' && c <= '9') dv = c - '0';
                    else if (c >= 'a' && c <= 'f') dv = c - 'a' + 10;
                    else if (c >= 'A' && c <= 'F') dv = c - 'A' + 10;
                    else if (c == '_' ) { L->p++; continue; }
                    if (dv < 0 || dv >= base) break;
                    val = val * base + dv; L->p++;
                }
                t.kind = T_NUM;
                t.num = val * JS_SCALE;
                t.text = js_lex_intern(L, ns, (int)(L->p - ns));
                t.len  = (int)(L->p - ns);
                if (!t.text || !js_lex_push(L, t)) return 0;
                continue;
            }
            long long digits = 0; int frac_digits = 0; int is_float = 0;
            while (L->p < L->end) {
                int c = (unsigned char)*L->p;
                if (js_is_digit(c)) { digits = digits * 10 + (c - '0'); L->p++; }
                else if (c == '_' && L->p + 1 < L->end && js_is_digit((unsigned char)L->p[1])) L->p++;
                else break;
            }
            if (L->p < L->end && *L->p == '.') {
                is_float = 1; L->p++;
                while (L->p < L->end) {
                    int c = (unsigned char)*L->p;
                    if (js_is_digit(c)) { if (frac_digits < 9) { digits = digits * 10 + (c - '0'); frac_digits++; } L->p++; }
                    else if (c == '_' && L->p + 1 < L->end && js_is_digit((unsigned char)L->p[1])) L->p++;
                    else break;
                }
            }
            int exp10 = 0;
            if (L->p < L->end && (*L->p == 'e' || *L->p == 'E')) {
                const char *ep = L->p; L->p++;
                int esign = 1, ev = 0, any = 0;
                if (L->p < L->end && (*L->p == '+' || *L->p == '-')) { if (*L->p == '-') esign = -1; L->p++; }
                while (L->p < L->end && js_is_digit((unsigned char)*L->p)) { any = 1; if (ev < 10000) ev = ev * 10 + (*L->p - '0'); L->p++; }
                if (any) { exp10 = esign * ev; is_float = 1; } else L->p = ep;
            }
            int shift = exp10 - frac_digits + 6;
            long long val;
            if (!is_float && exp10 == 0) {
                val = digits * JS_SCALE;
            } else if (shift >= 0) {
                val = digits;
                for (int k = 0; k < shift; k++) {
                    if (val > (long long)9000000000000000LL) { val = (long long)9000000000000000LL; break; }
                    val *= 10;
                }
            } else {
                val = digits;
                for (int k = 0; k < -shift; k++) val /= 10;
            }
            t.kind = T_NUM;
            t.num = val;
            t.text = js_lex_intern(L, ns, (int)(L->p - ns));
            t.len  = (int)(L->p - ns);
            if (!t.text || !js_lex_push(L, t)) return 0;
            continue;
        }

        if (ch == '`') {
            if (!js_lex_template(L)) return 0;
            continue;
        }
        if (ch == '"' || ch == '\'') {
            int q = ch; L->p++;
             
            static char buf[4096]; int n = 0;
            while (L->p < L->end && *L->p != q && n < 4000) {
                if (*L->p == '\\' && L->p + 1 < L->end) {
                    L->p++;
                    int e = (unsigned char)*L->p++;
                    int out;
                    switch (e) {
                    case 'n': out = '\n'; break;  case 't': out = '\t'; break;
                    case 'r': out = '\r'; break;  case '0': out = 0; break;
                    case '\\':out = '\\'; break; case '\'':out = '\''; break;
                    case '"': out = '"';  break;  case '`': out = '`';  break;
                    default:  out = e;    break;
                    }
                    buf[n++] = (char)out;
                } else buf[n++] = *L->p++;
            }
            if (L->p < L->end && *L->p == q) L->p++;
            t.kind = T_STR;
            t.text = js_lex_intern(L, buf, n);
            t.len  = n;
            if (!t.text || !js_lex_push(L, t)) return 0;
            continue;
        }

        if (js_is_ident_start(ch)) {
            const char *s = L->p;
            while (L->p < L->end && js_is_ident((unsigned char)*L->p)) L->p++;
            int n = (int)(L->p - s);
            t.kind = T_IDENT;
            for (int i = 0; JS_KEYWORDS[i]; i++)
                if ((int)strlen(JS_KEYWORDS[i]) == n && js_lex_eq(JS_KEYWORDS[i], s, n)) { t.kind = T_KEYWORD; break; }
            t.text = js_lex_intern(L, s, n);
            t.len  = n;
            if (!t.text || !js_lex_push(L, t)) return 0;
            continue;
        }

        /* Regex literal: a '/' where an expression may start. We don't implement
         * regex semantics, but consuming it as an opaque string keeps real-world
         * scripts (which use /re/.test(...) for feature detection) parseable. */
        if (ch == '/' && L->ntok > 0) {
            Token *prev = &L->tok[L->ntok - 1];
            int expr_start = 0;
            if (prev->kind == T_PUNCT) {
                const char *q = prev->text;
                expr_start = (q[0]=='(' || q[0]==',' || q[0]=='=' || q[0]==':' ||
                              q[0]=='[' || q[0]=='!' || q[0]=='?' || q[0]=='{' ||
                              q[0]==';' || q[0]=='+' || q[0]=='-' || q[0]=='*' ||
                              q[0]=='%' || q[0]=='&' || q[0]=='|' || q[0]=='^');
            } else if (prev->kind == T_KEYWORD) {
                static const char *kw[] = {"return","typeof","case","delete","void","new","in","of",0};
                for (int k=0; kw[k]; k++) if (js_lex_eq(kw[k], prev->text, prev->len) && (int)strlen(kw[k])==prev->len) { expr_start=1; break; }
            }
            if (expr_start) {
                const char *ps = L->p + 1;
                const char *pp = ps;
                while (pp < L->end && *pp != '/') { if (*pp=='\\' && pp+1<L->end) pp++; pp++; }
                if (pp < L->end) {
                    const char *pe = pp;
                    pp++;
                    const char *fs = pp;
                    while (pp < L->end && js_is_ident((unsigned char)*pp)) pp++;
                    t.kind = T_REGEX;
                    t.text = js_lex_intern(L, ps, (int)(pe - ps));
                    t.len = (int)(pe - ps);
                    t.flags = js_lex_intern(L, fs, (int)(pp - fs));
                    L->p = pp;
                    if (!t.text || !t.flags || !js_lex_push(L, t)) return 0;
                    continue;
                }
            }
        }

        int matched = 0;
        for (int i = 0; JS_PUNCT[i]; i++) {
            int n = (int)strlen(JS_PUNCT[i]);
            if (L->end - L->p >= n && js_lex_eq(JS_PUNCT[i], L->p, n)) {
                t.kind = T_PUNCT;
                t.text = js_lex_intern(L, L->p, n);
                t.len  = n;
                L->p += n;
                matched = 1;
                break;
            }
        }
        if (matched) { if (!t.text || !js_lex_push(L, t)) return 0; continue; }

         
        L->p++;
    }
}

static int js_tpl_push_str(Lexer *L, const char *s, int n) {
    Token t; memset(&t, 0, sizeof t);
    t.kind = T_STR;
    t.text = js_lex_intern(L, s, n);
    t.len = n;
    return t.text ? js_lex_push(L, t) : 0;
}
static int js_tpl_push_punct(Lexer *L, const char *p) {
    Token t; memset(&t, 0, sizeof t);
    t.kind = T_PUNCT;
    t.text = js_lex_intern(L, p, 1);
    t.len = 1;
    return t.text ? js_lex_push(L, t) : 0;
}
static int js_lex_template(Lexer *L) {
    L->p++;   /* opening ` */
    char *chunk = (char *)js_alloc(L->c, 4096);
    if (!chunk) return 0;
    int cn = 0, pieces = 0;
    for (;;) {
        if (cn == 0 && pieces > 0) {
            /* nothing yet */
        }
        while (L->p < L->end && *L->p != '`' &&
               !(L->p + 1 < L->end && L->p[0] == '$' && L->p[1] == '{')) {
            if (*L->p == '\\' && L->p + 1 < L->end) {
                L->p++;
                int e = (unsigned char)*L->p++;
                int out;
                switch (e) {
                case 'n': out = '\n'; break; case 't': out = '\t'; break;
                case 'r': out = '\r'; break; case '0': out = 0; break;
                case '\\': out = '\\'; break; case '`': out = '`'; break;
                case '$': out = '$'; break;
                default: out = e; break;
                }
                if (cn < 4000) chunk[cn++] = (char)out;
            } else {
                if (cn < 4000) chunk[cn++] = *L->p;
                L->p++;
            }
        }
        if (pieces == 0) {
            if (!js_tpl_push_str(L, chunk, cn)) return 0;
        } else {
            if (!js_tpl_push_punct(L, "+")) return 0;
            if (!js_tpl_push_str(L, chunk, cn)) return 0;
        }
        if (L->p >= L->end) break;
        if (*L->p == '`') { L->p++; break; }
        if (L->p + 1 < L->end && L->p[0] == '$' && L->p[1] == '{') {
            L->p += 2;
            const char *start = L->p;
            const char *p = L->p;
            int depth = 1;
            while (p < L->end && depth > 0) {
                char c = *p;
                if (c == '"' || c == '\'' || c == '`') {
                    char qq = c; p++;
                    while (p < L->end && *p != qq) {
                        if (*p == '\\' && p + 1 < L->end) p++;
                        p++;
                    }
                    if (p < L->end) p++;
                    continue;
                }
                if (c == '/' && p + 1 < L->end && p[1] == '/') {
                    while (p < L->end && *p != '\n') p++;
                    continue;
                }
                if (c == '/' && p + 1 < L->end && p[1] == '*') {
                    p += 2;
                    while (p + 1 < L->end && !(p[0] == '*' && p[1] == '/')) p++;
                    if (p + 1 < L->end) p += 2;
                    continue;
                }
                if (c == '{') { depth++; p++; continue; }
                if (c == '}') { depth--; if (depth == 0) break; p++; continue; }
                p++;
            }
            int elen = (int)(p - start);
            if (!js_tpl_push_punct(L, "+")) return 0;
            if (!js_tpl_push_punct(L, "(")) return 0;
            Lexer T; memset(&T, 0, sizeof T); T.c = L->c;
            if (!js_lex(&T, start, elen)) return 0;
            for (int i = 0; i < T.ntok; i++) {
                if (T.tok[i].kind == T_EOF) continue;
                if (!js_lex_push(L, T.tok[i])) return 0;
            }
            if (!js_tpl_push_punct(L, ")")) return 0;
            L->p = (p < L->end && *p == '}') ? p + 1 : p;
            pieces++;
            cn = 0;
            continue;
        }
        break;
    }
    return 1;
}
 

typedef enum {
    /* expressions */
    N_NUM, N_STR, N_TRUE, N_FALSE, N_NULL, N_UNDEF, N_IDENT, N_THIS,
    N_BIN, N_LOGAND, N_LOGOR, N_UNARY, N_POSTFIX, N_ASSIGN, N_COND,
    N_CALL, N_MEMBER, N_INDEX, N_ARRAY, N_OBJECT, N_FUNC, N_NEW, N_PREOP,
    N_CLASS, N_AWAIT, N_NULLISH, N_SPREAD, N_DEFPARAM, N_REGEX,
    /* statements */
    N_PROGRAM, N_BLOCK, N_VAR, N_EXPRSTMT, N_IF, N_FOR, N_FOROF, N_WHILE,
    N_DOWHILE, N_BREAK, N_CONT, N_RET, N_EMPTY, N_SWITCH, N_TRY, N_THROW, N_LABEL
} NdKind;

typedef struct Node Node;

typedef struct {
    char *name;
    int   kind;   /* 0 method, 1 constructor, 2 getter, 3 setter, bit 8 static, 5 field */
    Node *fn;     /* N_FUNC for methods, init expression for fields */
} ClassMethod;

typedef struct {
    char   *key;          /* set when the key is a literal */
    int     computed;      
    int     kind;         /* 0 normal, 2 getter, 3 setter */
    Node   *val;
    Node   *keyexpr;
} PropDef;

typedef struct {
    Node **v; int n, cap;
} NodeList;

typedef struct Node {
    NdKind kind;
    int    line;
    char  *label;          /* N_LABEL / N_BREAK / N_CONT label */
    int    no_scope;       /* N_BLOCK used as a declaration group, not a lexical block */
     
    JStr  *lit;
    union {
        long long num;                     /* N_NUM, scaled */
        char    *str;                      /* N_STR, N_IDENT */
        struct { int op; Node *a, *b, *c; } bin;
        struct { char *name; Node *init; int is_const; Node *pat; int decl_kind; } var;
        struct { Node *cond, *then, *els; } ifn;
        struct { Node *init, *test, *update, *body; } forn;
        struct { Node *left; char *kind; /* "in" or "of" */
                 Node *right, *body; int decl; } forof;
        struct { Node *test, *body; } whilen;
        struct { Node *body, *test; } dowhile;
        struct { Node *callee; Node **args; int nargs; char *meth; int optional; } call;
        struct { Node *obj; char *name; int optional; } member;
        struct { Node *obj; Node *idx; int optional; } index;
        struct { Node **items; int n; } arr;
        struct { PropDef *props; int n; } obj;
        struct { char *name; NodeList params; Node *body; JEnv *env; int is_arrow; int is_async; } fn;
        struct { Node *arg; } ret;
        struct { Node *expr; Node **cases; Node **bodies; int n; int defidx; } sw;
        struct { Node *trys; char *param; Node *catchbody; Node *finally_body; } trycatch;
        struct { char *name; Node *super; ClassMethod *methods; int nmethods; } cls;
        struct { Node *body; } labeled;
    } u;
} Node;

 
static JValue eval(MystiJSCtx *c, Node *n, JEnv *env, int depth);
static const char *js_path_of(MystiJSCtx *c, Node *cal);
 
static JStr *js_char(MystiJSCtx *c, int ch) {
    if (!c->ccache[ch]) {
        JStr *one = (JStr *)js_alloc(c, sizeof(JStr) + 2);
        if (!one) { js_err(c, "out of memory", 0); return 0; }
        one->len = (ch == 256) ? 0 : 1;
        if (ch != 256) one->s[0] = (char)ch;
        one->s[one->len] = 0;
        c->ccache[ch] = one;
    }
    return c->ccache[ch];
}

static JValue js_method(MystiJSCtx *c, JValue recv, const char *name, JValue *args, int na);
static JValue js_builtin(MystiJSCtx *c, const char *path, JValue *args, int nargs);
static JValue js_regex_make_obj(MystiJSCtx *c, JStr *pat, JStr *fl);

static Node *js_node(MystiJSCtx *c, NdKind k) {
    Node *n = (Node *)js_alloc(c, sizeof(Node));
    if (!n) return 0;
    memset(n, 0, sizeof(Node));
    n->kind = k;
    return n;
}

static int js_list_push(MystiJSCtx *c, NodeList *l, Node *n) {
    if (l->n >= l->cap) {
        int cap = l->cap ? l->cap * 2 : 8;
        Node **nv = (Node **)js_alloc(c, (size_t)cap * sizeof(Node *));
        if (!nv) return 0;
        for (int i = 0; i < l->n; i++) nv[i] = l->v[i];
        l->v = nv; l->cap = cap;
    }
    l->v[l->n++] = n;
    return 1;
}

 

typedef struct {
    MystiJSCtx *c;
    Token *tok; int n, i;
} Parser;

static Token *pk(Parser *P, int off) {
    int j = P->i + off;
    if (j >= P->n) j = P->n - 1;
    return &P->tok[j];
}
static int  is_p(Parser *P, const char *s) {
    Token *t = pk(P, 0);
    return (t->kind == T_PUNCT || t->kind == T_KEYWORD) && js_lex_eq(s, t->text, t->len) && (int)strlen(s) == t->len;
}
static int  is_kw(Parser *P, const char *s) {
    Token *t = pk(P, 0);
    return t->kind == T_KEYWORD && js_lex_eq(s, t->text, t->len) && (int)strlen(s) == t->len;
}
static int  is_ident(Parser *P, const char *s) {
    Token *t = pk(P, 0);
    return (t->kind == T_IDENT || t->kind == T_KEYWORD) &&
           t->len == (int)strlen(s) && js_lex_eq(s, t->text, t->len);
}
static int  is_p(Parser *P, const char *s);
static int  eat_p(Parser *P, const char *s) { if (is_p(P, s)) { P->i++; return 1; } return 0; }
static int  eat_kw(Parser *P, const char *s) { if (is_kw(P, s)) { P->i++; return 1; } return 0; }
static Node *parse_stmt(Parser *P);
static Node *parse_expr(Parser *P);
static Node *parse_assign(Parser *P);
static Node *parse_block(Parser *P);
static Node *parse_params(Parser *P, NodeList *out);
static Node *parse_class(Parser *P);

static Node *parse_primary(Parser *P) {
    Token *t = pk(P, 0);
    if (t->kind == T_REGEX) {
        P->i++;
        Node *n = js_node(P->c, N_REGEX);
        if (n) { n->lit = js_str(P->c, t->text ? t->text : ""); n->u.str = t->flags ? t->flags : ""; }
        return n;
    }
    if (t->kind == T_NUM)  { P->i++; Node *n = js_node(P->c, N_NUM); if(n) n->u.num = t->num; return n; }
    if (t->kind == T_STR)  {
        P->i++;
        Node *n = js_node(P->c, N_STR);
        if (n) { n->u.str = t->text; n->lit = js_str(P->c, t->text); }
        return n;
    }
    if (is_kw(P, "true"))    { P->i++; return js_node(P->c, N_TRUE); }
    if (is_kw(P, "false"))   { P->i++; return js_node(P->c, N_FALSE); }
    if (is_kw(P, "null"))    { P->i++; return js_node(P->c, N_NULL); }
    if (is_kw(P, "undefined")){P->i++; return js_node(P->c, N_UNDEF); }
    if (is_kw(P, "this"))    { P->i++; return js_node(P->c, N_THIS); }
    if (is_p(P, "(")) {
        P->i++;
        Node *e = parse_expr(P);
        if (!eat_p(P, ")")) { js_err(P->c, "expected )", 0); return 0; }
        return e;
    }
    if (is_p(P, "[")) {
        P->i++;
        Node *n = js_node(P->c, N_ARRAY);
        if (!n) return 0;
        NodeList items = {0,0,0};
        while (!is_p(P, "]") && pk(P,0)->kind != T_EOF) {
            if (is_p(P, ",")) {
                P->i++;
                Node *hole = js_node(P->c, N_UNDEF);
                if (!hole || !js_list_push(P->c, &items, hole)) return 0;
                continue;
            }
            if (is_p(P, "...")) {
                P->i++;
                Node *se = parse_assign(P);
                if (!se) return 0;
                Node *sp = js_node(P->c, N_SPREAD);
                if (!sp) return 0;
                sp->u.bin.a = se;
                if (!js_list_push(P->c, &items, sp)) return 0;
            } else {
                Node *e = parse_assign(P);
                if (!e || !js_list_push(P->c, &items, e)) return 0;
            }
            if (!eat_p(P, ",")) break;
            if (is_p(P, "]")) break;
        }
        if (!eat_p(P, "]")) { js_err(P->c, "expected ]", 0); return 0; }
        n->u.arr.items = items.v; n->u.arr.n = items.n;
        return n;
    }
    if (is_kw(P, "function")) {
         
        P->i++;
        Node *n = js_node(P->c, N_FUNC);
        if (!n) return 0;
        if (pk(P,0)->kind == T_IDENT) { n->u.fn.name = pk(P,0)->text; P->i++; }
        else n->u.fn.name = "";
        if (!parse_params(P, &n->u.fn.params)) return 0;
        n->u.fn.body = parse_block(P);
        return n->u.fn.body ? n : 0;
    }
    if (is_ident(P, "class")) return parse_class(P);
    if (is_ident(P, "async") && pk(P,1) && pk(P,1)->kind == T_KEYWORD &&
        pk(P,1)->len == 8 && js_lex_eq("function", pk(P,1)->text, 8)) {
        P->i += 2;
        Node *n = js_node(P->c, N_FUNC);
        if (!n) return 0;
        n->u.fn.is_async = 1;
        if (pk(P,0)->kind == T_IDENT) { n->u.fn.name = pk(P,0)->text; P->i++; }
        else n->u.fn.name = "";
        if (!parse_params(P, &n->u.fn.params)) return 0;
        n->u.fn.body = parse_block(P);
        return n->u.fn.body ? n : 0;
    }
    if (is_p(P, "{")) {
        P->i++;
        Node *n = js_node(P->c, N_OBJECT);
        if (!n) return 0;
        PropDef *props = 0; int np = 0, cap = 0;
        while (!is_p(P, "}") && pk(P,0)->kind != T_EOF) {
            char *key = 0; int computed = 0; Node *keyexpr = 0;
            int pkind = 0, is_async = 0;
            if (is_p(P, "...")) {
                P->i++;
                Node *se = parse_assign(P);
                if (!se) return 0;
                if (np >= cap) {
                    int nc = cap ? cap * 2 : 8;
                    PropDef *np_ = (PropDef *)js_alloc(P->c, (size_t)nc * sizeof(PropDef));
                    if (!np_) return 0;
                    for (int i2 = 0; i2 < np; i2++) np_[i2] = props[i2];
                    props = np_; cap = nc;
                }
                props[np].key = 0; props[np].computed = 0; props[np].kind = 4;
                props[np].val = se; props[np].keyexpr = 0;
                np++;
                if (!eat_p(P, ",")) break;
                continue;
            }
            {
                Token *nx = pk(P, 1);
                int sep = !nx || nx->kind == T_EOF ||
                    (nx->kind == T_PUNCT && nx->len == 1 &&
                     (nx->text[0] == ':' || nx->text[0] == '(' || nx->text[0] == ',' || nx->text[0] == '}'));
                if (is_ident(P, "get") && !sep) { pkind = 2; P->i++; }
                else if (is_ident(P, "set") && !sep) { pkind = 3; P->i++; }
                else if (is_ident(P, "async") && !sep) { is_async = 1; P->i++; }
            }
            Token *kt = pk(P, 0);
            if (kt->kind == T_STR || kt->kind == T_IDENT || kt->kind == T_KEYWORD || kt->kind == T_NUM) { key = kt->text; P->i++; }
            else if (is_p(P, "[")) {
                P->i++;
                Node *k = parse_assign(P);
                if (!eat_p(P, "]")) { js_err(P->c, "expected ]", 0); return 0; }
                 
                computed = 1;
                key = 0;
                keyexpr = k;
            } else { js_err(P->c, "bad object key", 0); return 0; }
            Node *v = 0;
            if (is_p(P, "(")) {
                Node *fn = js_node(P->c, N_FUNC);
                if (!fn) return 0;
                fn->u.fn.name = key ? key : "";
                fn->u.fn.is_async = is_async;
                if (!parse_params(P, &fn->u.fn.params)) return 0;
                fn->u.fn.body = parse_block(P);
                if (!fn->u.fn.body) return 0;
                v = fn;
            } else if (eat_p(P, ":")) {
                v = parse_assign(P);
            } else {
                v = js_node(P->c, N_IDENT); if (v) v->u.str = key;
            }
            if (!v) return 0;
            if (np >= cap) {
                int nc = cap ? cap * 2 : 8;
                PropDef *np_ = (PropDef *)js_alloc(P->c, (size_t)nc * sizeof(PropDef));
                if (!np_) return 0;
                for (int i2 = 0; i2 < np; i2++) np_[i2] = props[i2];
                props = np_; cap = nc;
            }
            props[np].key = key; props[np].computed = computed;
            props[np].kind = pkind;
            props[np].val = v; props[np].keyexpr = keyexpr;
            np++;
            if (!eat_p(P, ",")) break;
            if (is_p(P, "}")) break;   /* trailing comma */
        }
        if (!eat_p(P, "}")) { js_err(P->c, "expected }", 0); return 0; }
        n->u.obj.props = props; n->u.obj.n = np;
        return n;
    }
    if (t->kind == T_IDENT) {
        P->i++;
        Node *n = js_node(P->c, N_IDENT);
        if (n) n->u.str = t->text;
        return n;
    }
    js_err(P->c, "unexpected token", t->text);
    return 0;
}

static Node *parse_call_node(Parser *P, Node *callee, int optional) {
    if (!eat_p(P, "(")) { js_err(P->c, "expected (", 0); return 0; }
    Node *n = js_node(P->c, N_CALL);
    if (!n) return 0;
    n->u.call.callee = callee; n->u.call.meth = 0;
    n->u.call.optional = optional;
    NodeList args = {0,0,0};
    while (!is_p(P, ")") && pk(P,0)->kind != T_EOF) {
        Node *a;
        if (is_p(P, "...")) {
            P->i++;
            Node *se = parse_assign(P);
            if (!se) return 0;
            a = js_node(P->c, N_SPREAD);
            if (a) a->u.bin.a = se;
        } else a = parse_assign(P);
        if (!a || !js_list_push(P->c, &args, a)) return 0;
        if (!eat_p(P, ",")) break;
        if (is_p(P, ")")) break;
    }
    n->u.call.args = args.v; n->u.call.nargs = args.n;
    if (!eat_p(P, ")")) { js_err(P->c, "expected )", 0); return 0; }
    return n;
}

static Node *parse_postfix_from(Parser *P, Node *e) {
    for (;;) {
        if (is_p(P, "?.")) {
            P->i++;
            if (is_p(P, "(")) {
                Node *n = parse_call_node(P, e, 1);
                if (!n) return 0;
                e = n;
            } else if (is_p(P, "[")) {
                P->i++;
                Node *idx = parse_expr(P);
                if (!eat_p(P, "]")) { js_err(P->c, "expected ]", 0); return 0; }
                Node *n = js_node(P->c, N_INDEX);
                if (!n) return 0;
                n->u.index.obj = e; n->u.index.idx = idx; n->u.index.optional = 1;
                e = n;
            } else {
                Token *nt = pk(P, 0);
                if (nt->kind != T_IDENT && nt->kind != T_KEYWORD) { js_err(P->c, "expected name after ?.", 0); return 0; }
                P->i++;
                Node *n = js_node(P->c, N_MEMBER);
                if (!n) return 0;
                n->u.member.obj = e; n->u.member.name = nt->text; n->u.member.optional = 1;
                e = n;
            }
        } else if (is_p(P, ".")) {
            P->i++;
            Token *nt = pk(P, 0);
            if (nt->kind != T_IDENT && nt->kind != T_KEYWORD) { js_err(P->c, "expected name after .", 0); return 0; }
            P->i++;
            Node *n = js_node(P->c, N_MEMBER);
            if (!n) return 0;
            n->u.member.obj = e; n->u.member.name = nt->text;
            e = n;
        } else if (is_p(P, "[")) {
            P->i++;
            Node *idx = parse_expr(P);
            if (!eat_p(P, "]")) { js_err(P->c, "expected ]", 0); return 0; }
            Node *n = js_node(P->c, N_INDEX);
            if (!n) return 0;
            n->u.index.obj = e; n->u.index.idx = idx;
            e = n;
        } else if (is_p(P, "(")) {
            Node *n = parse_call_node(P, e, 0);
            if (!n) return 0;
            e = n;
        } else if (is_p(P, "++") || is_p(P, "--")) {
            int plus = is_p(P, "++");
            P->i++;
            Node *n = js_node(P->c, N_POSTFIX);
            if (!n) return 0;
            n->u.bin.op = plus ? 1 : -1;
            n->u.bin.a = e;
            e = n;
        } else break;
    }
    return e;
}

static Node *parse_postfix(Parser *P) {
    return parse_postfix_from(P, parse_primary(P));
}

static Node *parse_unary(Parser *P) {
    if (is_ident(P, "await")) {
        P->i++;
        Node *a = parse_unary(P);
        if (!a) return 0;
        Node *n = js_node(P->c, N_AWAIT);
        if (!n) return 0;
        n->u.bin.a = a;
        return n;
    }
    if (is_p(P, "++") || is_p(P, "--")) {
        int plus = is_p(P, "++");
        P->i++;
        Node *t = parse_unary(P);
        if (!t) return 0;
        Node *n = js_node(P->c, N_PREOP);
        if (!n) return 0;
        n->u.bin.op = plus ? 1 : -1;
        n->u.bin.a = t;
        return n;
    }
    if (is_p(P, "!") || is_p(P, "-") || is_p(P, "+") || is_p(P, "~") || is_kw(P, "typeof") || is_kw(P, "void")) {
        int op = is_p(P,"!") ? 1 : is_p(P,"-") ? 2 : is_p(P,"+") ? 3 : is_p(P,"~") ? 4 : is_kw(P,"void") ? 6 : 5;
        P->i++;
        Node *n = js_node(P->c, N_UNARY);
        if (!n) return 0;
        n->u.bin.op = op;
        n->u.bin.a = parse_unary(P);
        return n->u.bin.a ? n : 0;
    }
    if (is_kw(P, "delete")) {
        P->i++;
        Node *n = js_node(P->c, N_UNARY);
        if (!n) return 0;
        n->u.bin.op = 7;
        n->u.bin.a = parse_unary(P);
        return n->u.bin.a ? n : 0;
    }
    /* `new Foo(args)` / `new a.b(args)` */
    if (is_kw(P, "new")) {
        P->i++;
        Node *callee = parse_primary(P);
        if (!callee) return 0;
        /* member chain without consuming call parentheses */
        for (;;) {
            if (is_p(P, ".")) {
                P->i++;
                Token *nt = pk(P, 0);
                if (nt->kind != T_IDENT && nt->kind != T_KEYWORD) { js_err(P->c, "expected name after .", 0); return 0; }
                P->i++;
                Node *m = js_node(P->c, N_MEMBER);
                if (!m) return 0;
                m->u.member.obj = callee; m->u.member.name = nt->text;
                callee = m;
            } else if (is_p(P, "[")) {
                P->i++;
                Node *idx = parse_expr(P);
                if (!eat_p(P, "]")) { js_err(P->c, "expected ]", 0); return 0; }
                Node *m = js_node(P->c, N_INDEX);
                if (!m) return 0;
                m->u.index.obj = callee; m->u.index.idx = idx;
                callee = m;
            } else break;
        }
        Node *n = js_node(P->c, N_NEW);
        if (!n) return 0;
        n->u.call.callee = callee;
        NodeList args = {0,0,0};
        if (is_p(P, "(")) {
            P->i++;
            while (!is_p(P, ")") && pk(P,0)->kind != T_EOF) {
                Node *a;
                if (is_p(P, "...")) {
                    P->i++;
                    Node *se = parse_assign(P);
                    if (!se) return 0;
                    a = js_node(P->c, N_SPREAD);
                    if (a) a->u.bin.a = se;
                } else a = parse_assign(P);
                if (!a || !js_list_push(P->c, &args, a)) return 0;
                if (!eat_p(P, ",")) break;
                if (is_p(P, ")")) break;
            }
            if (!eat_p(P, ")")) { js_err(P->c, "expected )", 0); return 0; }
        }
        n->u.call.args = args.v; n->u.call.nargs = args.n;
        return parse_postfix_from(P, n);
    }
    return parse_postfix(P);
}

 
static Node *parse_binary(Parser *P, int min) {
    Node *lhs = parse_unary(P);
    if (!lhs) return 0;
    for (;;) {
        Token *t = pk(P, 0);
        /* `in` / `instanceof` as relational binary operators */
        if (t->kind == T_KEYWORD && (is_kw(P, "in") || is_kw(P, "instanceof"))) {
            int isinst = is_kw(P, "instanceof");
            if (7 < min) break;
            P->i++;
            Node *rhs = parse_binary(P, 8);
            if (!rhs) return 0;
            Node *n = js_node(P->c, N_BIN);
            if (!n) return 0;
            n->u.bin.a = lhs; n->u.bin.b = rhs;
            n->u.bin.op = isinst ? 301 : 300;
            lhs = n;
            continue;
        }
        if (t->kind != T_PUNCT) break;
        const char *op = t->text; int olen = t->len;
        int prec = 0;
        if (olen==2 && js_lex_eq("**",op,2)) prec = 11;
        else if (olen==1 && (op[0]=='*'||op[0]=='/'||op[0]=='%')) prec = 10;
        else if (olen==1 && (op[0]=='+'||op[0]=='-')) prec = 9;
        else if (olen==2 && js_lex_eq("<<",op,2)) prec = 8;
        else if (olen==2 && js_lex_eq(">>",op,2)) prec = 8;
        else if (olen==2 && js_lex_eq("<=",op,2)) prec = 7;
        else if (olen==2 && js_lex_eq(">=",op,2)) prec = 7;
        else if (olen==1 && op[0]=='<') prec = 7;
        else if (olen==1 && op[0]=='>') prec = 7;
        else if (olen==3 && js_lex_eq("===",op,3)) prec = 6;
        else if (olen==3 && js_lex_eq("!==",op,3)) prec = 6;
        else if (olen==2 && js_lex_eq("==",op,2)) prec = 6;
        else if (olen==2 && js_lex_eq("!=",op,2)) prec = 6;
        else if (olen==1 && op[0]=='&') prec = 5;
        else if (olen==1 && op[0]=='^') prec = 4;
        else if (olen==1 && op[0]=='|') prec = 3;
        else if (olen==2 && js_lex_eq("&&",op,2)) prec = 2;
        else if (olen==2 && js_lex_eq("||",op,2)) prec = 1;
        else if (olen==2 && js_lex_eq("??",op,2)) prec = 1;
        if (prec == 0 || prec < min) break;
        int is_and = (olen==2 && js_lex_eq("&&",op,2));
        int is_or  = (olen==2 && js_lex_eq("||",op,2));
        int is_nul = (olen==2 && js_lex_eq("??",op,2));
        P->i++;
         
        Node *rhs = parse_binary(P, prec + 1);
        if (!rhs) return 0;
        Node *n = js_node(P->c, is_and ? N_LOGAND : is_or ? N_LOGOR : is_nul ? N_NULLISH : N_BIN);
        if (!n) return 0;
        n->u.bin.a = lhs; n->u.bin.b = rhs;
        n->u.bin.op = olen==2 ? 100+olen : (int)(unsigned char)op[0];
        if (olen==2) n->u.bin.op = 200 + op[0];   /* distinguish two-char ops */
        lhs = n;
    }
    return lhs;
}

static Node *parse_cond(Parser *P) {
    Node *c = parse_binary(P, 1);
    if (!c) return 0;
    if (is_p(P, "?")) {
        P->i++;
        Node *a = parse_assign(P);
        if (!eat_p(P, ":")) { js_err(P->c, "expected :", 0); return 0; }
        Node *b = parse_assign(P);
        Node *n = js_node(P->c, N_COND);
        if (!n) return 0;
        n->u.ifn.cond = c; n->u.ifn.then = a; n->u.ifn.els = b;
        return n;
    }
    return c;
}

static Node *parse_assign(Parser *P) {
    /* Arrow functions: (a,b) => expr, (a) => {..}, x => expr.
     * Try a lookahead before falling back to a normal assignment expression. */
    {
        int save = P->i;
        const char *save_err = P->c->err;
        NodeList ap = {0};
        int ok = 0, is_async = 0;
        if (is_ident(P, "async")) { is_async = 1; P->i++; }
        if (is_p(P, "(")) {
            if (parse_params(P, &ap) && is_p(P, "=>")) ok = 1;
        } else if (pk(P,0)->kind == T_IDENT && pk(P,1) && pk(P,1)->kind == T_PUNCT
                   && js_lex_eq("=>", pk(P,1)->text, pk(P,1)->len) && pk(P,1)->len == 2) {
            Node *p = js_node(P->c, N_IDENT);
            if (p) { p->u.str = pk(P,0)->text; if (js_list_push(P->c, &ap, p)) { P->i++; ok = 1; } }
        }
        if (ok) {
            P->i++;  /* past => */
            Node *fn = js_node(P->c, N_FUNC);
            if (fn) {
                fn->u.fn.name = "";
                fn->u.fn.is_arrow = 1;
                fn->u.fn.is_async = is_async;
                fn->u.fn.params = ap;
                if (is_p(P, "{")) fn->u.fn.body = parse_block(P);
                else {
                    Node *expr = parse_assign(P);
                    Node *blk = js_node(P->c, N_BLOCK);
                    if (blk && expr) {
                        Node *ret = js_node(P->c, N_RET);
                        if (ret) { ret->u.ret.arg = expr; js_list_push(P->c, (NodeList *)&blk->u.arr.items, ret); }
                        fn->u.fn.body = blk;
                    }
                }
                if (fn->u.fn.body) return fn;
            }
        }
        P->i = save;
        if (!ok && !P->c->err) P->c->err = save_err;
        else if (!ok) P->c->err = save_err;
    }
    /* left = ... */
    Node *lhs = parse_cond(P);
    if (!lhs) return 0;
    static const char *A[] = {"=","+=","-=","*=","/=","%=","**=",
                              "&=","|=","^=","<<=",">>=","||=","&&=","??=",0};
    Token *t = pk(P, 0);
    if (t->kind == T_PUNCT) for (int i = 0; A[i]; i++)
        if ((int)strlen(A[i]) == t->len && js_lex_eq(A[i], t->text, t->len)) {
            P->i++;
            Node *rhs = parse_assign(P);
            if (!rhs) return 0;
            Node *n = js_node(P->c, N_ASSIGN);
            if (!n) return 0;
            n->u.bin.a = lhs; n->u.bin.b = rhs;
            n->u.bin.op = i;          
            return n;
        }
    return lhs;
}

 
static Node *parse_expr(Parser *P) {
    Node *e = parse_assign(P);
    if (!e) return 0;
    /* comma operator: a, b, c (common in minified code) */
    while (is_p(P, ",")) {
        P->i++;
        if (is_p(P, ")") || is_p(P, "]") || is_p(P, "}") || is_p(P, ";")) break; /* trailing comma */
        Node *r = parse_assign(P);
        if (!r) return 0;
        Node *n = js_node(P->c, N_BIN);
        if (!n) return 0;
        n->u.bin.a = e; n->u.bin.b = r; n->u.bin.op = (int)(unsigned char)',';
        e = n;
    }
    return e;
}

static Node *parse_block(Parser *P) {
    if (!eat_p(P, "{")) { js_err(P->c, "expected {", 0); return 0; }
    Node *n = js_node(P->c, N_BLOCK);
    if (!n) return 0;
    while (!is_p(P, "}") && pk(P,0)->kind != T_EOF) {
        Node *s = parse_stmt(P);
        if (!s) return 0;
        if (!js_list_push(P->c, (NodeList *)&n->u.arr.items, s)) return 0;
    }
    if (!eat_p(P, "}")) { js_err(P->c, "expected }", 0); return 0; }
    return n;
}

static Node *parse_pattern_base(Parser *P) {
    if (is_p(P, "[")) {
        P->i++;
        Node *n = js_node(P->c, N_ARRAY);
        if (!n) return 0;
        NodeList items = {0,0,0};
        while (!is_p(P, "]") && pk(P,0)->kind != T_EOF) {
            if (is_p(P, ",")) {
                P->i++;
                Node *hole = js_node(P->c, N_UNDEF);
                if (!hole || !js_list_push(P->c, &items, hole)) return 0;
                continue;
            }
            Node *item;
            if (is_p(P, "...")) {
                P->i++;
                Node *t = parse_pattern_base(P);
                if (!t) return 0;
                item = js_node(P->c, N_SPREAD);
                if (!item) return 0;
                item->u.bin.a = t;
            } else {
                item = parse_pattern_base(P);
                if (!item) return 0;
                if (eat_p(P, "=")) {
                    Node *def = parse_assign(P);
                    if (!def) return 0;
                    Node *dp = js_node(P->c, N_DEFPARAM);
                    if (!dp) return 0;
                    dp->u.bin.a = item; dp->u.bin.b = def;
                    item = dp;
                }
            }
            if (!js_list_push(P->c, &items, item)) return 0;
            if (!eat_p(P, ",")) break;
            if (is_p(P, "]")) break;
        }
        if (!eat_p(P, "]")) { js_err(P->c, "expected ] in pattern", 0); return 0; }
        n->u.arr.items = items.v; n->u.arr.n = items.n;
        return n;
    }
    if (is_p(P, "{")) {
        P->i++;
        Node *n = js_node(P->c, N_OBJECT);
        if (!n) return 0;
        PropDef *props = 0; int np = 0, cap = 0;
        while (!is_p(P, "}") && pk(P,0)->kind != T_EOF) {
            if (is_p(P, "...")) {
                P->i++;
                Node *t = parse_pattern_base(P);
                if (!t) return 0;
                if (np >= cap) {
                    int nc = cap ? cap * 2 : 8;
                    PropDef *nps = (PropDef *)js_alloc(P->c, (size_t)nc * sizeof(PropDef));
                    if (!nps) return 0;
                    for (int q = 0; q < np; q++) nps[q] = props[q];
                    props = nps; cap = nc;
                }
                props[np].key = 0; props[np].computed = 0; props[np].kind = 4;
                props[np].val = t; props[np].keyexpr = 0;
                np++;
                if (!eat_p(P, ",")) break;
                continue;
            }
            char *key = 0; int computed = 0; Node *keyexpr = 0;
            Token *kt = pk(P, 0);
            if (kt->kind == T_STR || kt->kind == T_IDENT || kt->kind == T_KEYWORD) {
                key = kt->text; P->i++;
            } else if (is_p(P, "[")) {
                P->i++;
                keyexpr = parse_assign(P);
                if (!keyexpr || !eat_p(P, "]")) { js_err(P->c, "expected ] in pattern", 0); return 0; }
                computed = 1;
            } else { js_err(P->c, "bad object pattern key", 0); return 0; }
            Node *val = 0;
            if (eat_p(P, ":")) {
                val = parse_pattern_base(P);
                if (!val) return 0;
                if (eat_p(P, "=")) {
                    Node *def = parse_assign(P);
                    if (!def) return 0;
                    Node *dp = js_node(P->c, N_DEFPARAM);
                    if (!dp) return 0;
                    dp->u.bin.a = val; dp->u.bin.b = def;
                    val = dp;
                }
            } else {
                val = js_node(P->c, N_IDENT);
                if (!val) return 0;
                val->u.str = key;
                if (eat_p(P, "=")) {
                    Node *def = parse_assign(P);
                    if (!def) return 0;
                    Node *dp = js_node(P->c, N_DEFPARAM);
                    if (!dp) return 0;
                    dp->u.bin.a = val; dp->u.bin.b = def;
                    val = dp;
                }
            }
            if (np >= cap) {
                int nc = cap ? cap * 2 : 8;
                PropDef *nps = (PropDef *)js_alloc(P->c, (size_t)nc * sizeof(PropDef));
                if (!nps) return 0;
                for (int q = 0; q < np; q++) nps[q] = props[q];
                props = nps; cap = nc;
            }
            props[np].key = key; props[np].computed = computed; props[np].kind = 0;
            props[np].val = val; props[np].keyexpr = keyexpr;
            np++;
            if (!eat_p(P, ",")) break;
            if (is_p(P, "}")) break;
        }
        if (!eat_p(P, "}")) { js_err(P->c, "expected } in pattern", 0); return 0; }
        n->u.obj.props = props; n->u.obj.n = np;
        return n;
    }
    Token *t = pk(P, 0);
    if (t->kind == T_IDENT) {
        P->i++;
        Node *n = js_node(P->c, N_IDENT);
        if (n) n->u.str = t->text;
        return n;
    }
    js_err(P->c, "expected binding pattern", t->text);
    return 0;
}

static Node *parse_pattern(Parser *P) {
    Node *p = parse_pattern_base(P);
    if (!p) return 0;
    if (eat_p(P, "=")) {
        Node *def = parse_assign(P);
        if (!def) return 0;
        Node *dp = js_node(P->c, N_DEFPARAM);
        if (!dp) return 0;
        dp->u.bin.a = p; dp->u.bin.b = def;
        return dp;
    }
    return p;
}

static Node *parse_params(Parser *P, NodeList *out) {
    if (!eat_p(P, "(")) return 0;
    while (!is_p(P, ")") && pk(P,0)->kind != T_EOF) {
        Node *p;
        if (is_p(P, "...")) {
            P->i++;
            Node *pat = parse_pattern(P);
            if (!pat) return 0;
            p = js_node(P->c, N_SPREAD);
            if (!p) return 0;
            p->u.bin.a = pat;
        } else {
            p = parse_pattern(P);
            if (!p) return 0;
        }
        if (!js_list_push(P->c, out, p)) return 0;
        if (!eat_p(P, ",")) break;
        if (is_p(P, ")")) break;
    }
    return eat_p(P, ")") ? (Node *)(out ? (void*)out : 0) : 0;
}

static Node *parse_class(Parser *P) {
    P->i++;  /* class */
    Node *n = js_node(P->c, N_CLASS);
    if (!n) return 0;
    n->u.cls.name = "";
    if (pk(P,0)->kind == T_IDENT && !is_ident(P, "extends")) {
        n->u.cls.name = pk(P,0)->text; P->i++;
    }
    if (is_ident(P, "extends")) {
        P->i++;
        Node *sup = parse_primary(P);
        if (!sup) return 0;
        for (;;) {
            if (is_p(P, ".")) {
                P->i++;
                Token *nt = pk(P,0);
                if (nt->kind != T_IDENT && nt->kind != T_KEYWORD) { js_err(P->c, "expected name", 0); return 0; }
                P->i++;
                Node *m = js_node(P->c, N_MEMBER);
                if (!m) return 0;
                m->u.member.obj = sup; m->u.member.name = nt->text;
                sup = m;
            } else break;
        }
        n->u.cls.super = sup;
    }
    if (!eat_p(P, "{")) { js_err(P->c, "expected { after class", 0); return 0; }
    ClassMethod *ms = 0; int nm = 0, cap = 0;
    while (!is_p(P, "}") && pk(P,0)->kind != T_EOF) {
        if (is_p(P, ";")) { P->i++; continue; }
        int is_static = 0, is_async = 0, kind = 0;
        #define NEXT_PAREN() (pk(P,1) && pk(P,1)->kind == T_PUNCT && pk(P,1)->len == 1 && pk(P,1)->text[0] == '(')
        if (is_ident(P, "static") && !NEXT_PAREN()) { is_static = 1; P->i++; }
        if (is_ident(P, "async") && !NEXT_PAREN()) { is_async = 1; P->i++; }
        if (is_ident(P, "get") && !NEXT_PAREN()) { kind = 2; P->i++; }
        else if (is_ident(P, "set") && !NEXT_PAREN()) { kind = 3; P->i++; }
        #undef NEXT_PAREN
        if (is_p(P, "*")) P->i++;
        char *name = "";
        Token *nt = pk(P, 0);
        if (nt->kind == T_IDENT || nt->kind == T_KEYWORD || nt->kind == T_STR) {
            name = nt->text; P->i++;
        } else if (is_p(P, "[")) {
            P->i++;
            Node *ke = parse_assign(P);
            if (!ke) return 0;
            if (!eat_p(P, "]")) { js_err(P->c, "expected ]", 0); return 0; }
            name = "";
        } else {
            js_err(P->c, "bad class member", nt->text);
            return 0;
        }
        Node *member = 0;
        int mk = kind | (is_static ? 8 : 0);
        if (is_p(P, "(")) {
            Node *fn = js_node(P->c, N_FUNC);
            if (!fn) return 0;
            fn->u.fn.name = name;
            fn->u.fn.is_async = is_async;
            if (!parse_params(P, &fn->u.fn.params)) return 0;
            fn->u.fn.body = parse_block(P);
            if (!fn->u.fn.body) return 0;
            if (!is_static && kind == 0 && name[0] == 'c' && name[1] == 'o' &&
                js_lex_eq("constructor", name, 11) && name[11] == 0) mk = 1;
            member = fn;
        } else if (eat_p(P, "=")) {
            Node *init = parse_assign(P);
            if (!init) return 0;
            member = init;
            mk = 5 | (is_static ? 8 : 0);
            eat_p(P, ";");
        } else if (eat_p(P, ";")) {
            continue;
        } else {
            js_err(P->c, "expected ( or = in class", 0);
            return 0;
        }
        if (nm >= cap) {
            int nc = cap ? cap * 2 : 8;
            ClassMethod *nms = (ClassMethod *)js_alloc(P->c, (size_t)nc * sizeof(ClassMethod));
            if (!nms) return 0;
            for (int i = 0; i < nm; i++) nms[i] = ms[i];
            ms = nms; cap = nc;
        }
        ms[nm].name = name; ms[nm].kind = mk; ms[nm].fn = member; nm++;
    }
    if (!eat_p(P, "}")) { js_err(P->c, "expected } after class", 0); return 0; }
    n->u.cls.methods = ms; n->u.cls.nmethods = nm;
    return n;
}

static Node *parse_stmt(Parser *P) {
    Token *t = pk(P, 0);

    if (is_ident(P, "class")) {
        Node *cl = parse_class(P);
        if (!cl) return 0;
        Node *d = js_node(P->c, N_VAR);
        if (!d) return 0;
        d->u.var.name = cl->u.cls.name; d->u.var.init = cl; d->u.var.is_const = 0;
        d->u.var.decl_kind = 1;
        return d;
    }
    if (is_ident(P, "async") && pk(P,1) && pk(P,1)->kind == T_KEYWORD &&
        pk(P,1)->len == 8 && js_lex_eq("function", pk(P,1)->text, 8)) {
        P->i += 2;
        Token *nm = pk(P, 0);
        if (nm->kind != T_IDENT) { js_err(P->c, "expected a function name", 0); return 0; }
        P->i++;
        Node *fn = js_node(P->c, N_FUNC);
        if (!fn) return 0;
        fn->u.fn.name = nm->text;
        fn->u.fn.is_async = 1;
        if (!parse_params(P, &fn->u.fn.params)) return 0;
        fn->u.fn.body = parse_block(P);
        if (!fn->u.fn.body) return 0;
        Node *d = js_node(P->c, N_VAR);
        if (!d) return 0;
        d->u.var.name = nm->text; d->u.var.init = fn; d->u.var.is_const = 0;
        d->u.var.decl_kind = 3;
        return d;
    }

    if (is_p(P, ";")) { P->i++; return js_node(P->c, N_EMPTY); }
    if (is_p(P, "{")) return parse_block(P);

    if (is_ident(P, "throw")) {
        P->i++;
        Node *n = js_node(P->c, N_THROW);
        if (!n) return 0;
        n->u.ret.arg = parse_assign(P);
        if (!n->u.ret.arg) return 0;
        eat_p(P, ";");
        return n;
    }
    if (is_ident(P, "try")) {
        P->i++;
        Node *n = js_node(P->c, N_TRY);
        if (!n) return 0;
        n->u.trycatch.trys = parse_block(P);
        if (!n->u.trycatch.trys) return 0;
        if (is_ident(P, "catch")) {
            P->i++;
            n->u.trycatch.param = 0;
            if (eat_p(P, "(")) {
                Token *id = pk(P, 0);
                if (id->kind == T_IDENT) { n->u.trycatch.param = id->text; P->i++; }
                if (!eat_p(P, ")")) { js_err(P->c, "expected ) after catch", 0); return 0; }
            }
            n->u.trycatch.catchbody = parse_block(P);
            if (!n->u.trycatch.catchbody) return 0;
        }
        if (is_ident(P, "finally")) {
            P->i++;
            n->u.trycatch.finally_body = parse_block(P);
            if (!n->u.trycatch.finally_body) return 0;
        }
        if (!n->u.trycatch.catchbody && !n->u.trycatch.finally_body) {
            js_err(P->c, "try without catch/finally", 0); return 0;
        }
        return n;
    }

    /* labeled statement: `name: stmt` (used by minified Google code) */
    if (t->kind == T_IDENT && pk(P,1) && pk(P,1)->kind == T_PUNCT
        && js_lex_eq(":", pk(P,1)->text, pk(P,1)->len) && pk(P,1)->len == 1) {
        char *lname = t->text;
        P->i += 2;
        Node *lb = js_node(P->c, N_LABEL);
        if (!lb) return 0;
        lb->label = lname;
        lb->u.labeled.body = parse_stmt(P);
        return lb->u.labeled.body ? lb : 0;
    }

    if (is_kw(P, "var") || is_kw(P, "let") || is_kw(P, "const")) {
        int isconst = is_kw(P, "const");
        int dkind = is_kw(P, "var") ? 0 : (is_kw(P, "let") ? 1 : 2);
        P->i++;
        Node *blk = js_node(P->c, N_BLOCK);
        if (!blk) return 0;
        blk->no_scope = 1;
        while (pk(P,0)->kind != T_EOF) {
            Node *d = js_node(P->c, N_VAR);
            if (!d) return 0;
            if (is_p(P, "[") || is_p(P, "{")) {
                Node *pat = parse_pattern(P);
                if (!pat) return 0;
                d->u.var.name = ""; d->u.var.pat = pat;
            } else {
                Token *nm = pk(P, 0);
                if (nm->kind != T_IDENT) { js_err(P->c, "expected a name", 0); return 0; }
                P->i++;
                d->u.var.name = nm->text; d->u.var.pat = 0;
            }
            Node *init = 0;
            if (eat_p(P, "=")) { init = parse_assign(P); if (!init) return 0; }
            d->u.var.init = init; d->u.var.is_const = isconst; d->u.var.decl_kind = dkind;
            if (!js_list_push(P->c, (NodeList *)&blk->u.arr.items, d)) return 0;
            if (!eat_p(P, ",")) break;
            if (is_p(P, ";") || is_p(P, ")")) break;
        }
        eat_p(P, ";");
        return blk;
    }

    if (is_kw(P, "function")) {
        P->i++;
        Token *nm = pk(P, 0);
        if (nm->kind != T_IDENT) { js_err(P->c, "expected a function name", 0); return 0; }
        P->i++;
        Node *fn = js_node(P->c, N_FUNC);
        if (!fn) return 0;
        fn->u.fn.name = nm->text;
        if (!parse_params(P, &fn->u.fn.params)) return 0;
        fn->u.fn.body = parse_block(P);
        if (!fn->u.fn.body) return 0;
         
        Node *d = js_node(P->c, N_VAR);
        if (!d) return 0;
        d->u.var.name = nm->text; d->u.var.init = fn; d->u.var.is_const = 0;
        d->u.var.decl_kind = 3;
        return d;
    }

    if (is_kw(P, "if")) {
        P->i++;
        Node *n = js_node(P->c, N_IF);
        if (!n || !eat_p(P, "(")) { js_err(P->c, "expected ( after if", 0); return 0; }
        n->u.ifn.cond = parse_expr(P);
        if (!eat_p(P, ")")) { js_err(P->c, "expected )", 0); return 0; }
        n->u.ifn.then = parse_stmt(P);
        if (is_kw(P, "else")) { P->i++; n->u.ifn.els = parse_stmt(P); }
        return n;
    }

    if (is_kw(P, "switch")) {
        P->i++;
        Node *n = js_node(P->c, N_SWITCH);
        if (!n || !eat_p(P, "(")) { js_err(P->c, "expected ( after switch", 0); return 0; }
        n->u.sw.expr = parse_expr(P);
        if (!eat_p(P, ")") || !eat_p(P, "{")) { js_err(P->c, "expected ) { after switch", 0); return 0; }
        Node **cases = 0, **bodies = 0; int nc = 0, cap = 0, defidx = -1;
        while (!is_p(P, "}") && pk(P,0)->kind != T_EOF) {
            if (is_kw(P, "case")) {
                P->i++;
                Node *ce = parse_expr(P);
                if (!eat_p(P, ":")) { js_err(P->c, "expected : after case", 0); return 0; }
                Node *body = js_node(P->c, N_BLOCK);
                if (!ce || !body) return 0;
                while (!is_p(P, "}") && !is_kw(P,"case") && !is_kw(P,"default") && pk(P,0)->kind != T_EOF) {
                    Node *st = parse_stmt(P); if (!st) return 0;
                    if (!js_list_push(P->c, (NodeList *)&body->u.arr.items, st)) return 0;
                }
                if (nc >= cap) { int nn = cap ? cap*2 : 4;
                    Node **c2 = js_alloc(P->c, (size_t)nn*sizeof(Node*)); Node **b2 = js_alloc(P->c, (size_t)nn*sizeof(Node*));
                    if (!c2 || !b2) return 0;
                    for(int q=0;q<nc;q++){c2[q]=cases[q];b2[q]=bodies[q];}
                    cases=c2; bodies=b2; cap=nn; }
                cases[nc] = ce; bodies[nc] = body; nc++;
            } else if (is_kw(P, "default")) {
                P->i++; if (!eat_p(P, ":")) return 0;
                defidx = nc;
                Node *body = js_node(P->c, N_BLOCK); if (!body) return 0;
                while (!is_p(P, "}") && !is_kw(P,"case") && !is_kw(P,"default") && pk(P,0)->kind != T_EOF) {
                    Node *st = parse_stmt(P); if (!st) return 0;
                    if (!js_list_push(P->c, (NodeList *)&body->u.arr.items, st)) return 0;
                }
                if (nc >= cap) { int nn = cap ? cap*2 : 4;
                    Node **c2 = js_alloc(P->c, (size_t)nn*sizeof(Node*)); Node **b2 = js_alloc(P->c, (size_t)nn*sizeof(Node*));
                    if (!c2 || !b2) return 0;
                    for(int q=0;q<nc;q++){c2[q]=cases[q];b2[q]=bodies[q];}
                    cases=c2; bodies=b2; cap=nn; }
                cases[nc] = 0; bodies[nc] = body; nc++;
            } else { js_err(P->c, "expected case or default", 0); return 0; }
        }
        if (!eat_p(P, "}")) return 0;
        n->u.sw.cases = cases; n->u.sw.bodies = bodies; n->u.sw.n = nc; n->u.sw.defidx = defidx;
        return n;
    }

    if (is_kw(P, "while")) {
        P->i++;
        Node *n = js_node(P->c, N_WHILE);
        if (!n || !eat_p(P, "(")) { js_err(P->c, "expected ( after while", 0); return 0; }
        n->u.whilen.test = parse_expr(P);
        if (!eat_p(P, ")")) { js_err(P->c, "expected )", 0); return 0; }
        n->u.whilen.body = parse_stmt(P);
        return n;
    }

    if (is_kw(P, "do")) {
        P->i++;
        Node *n = js_node(P->c, N_DOWHILE);
        if (!n) return 0;
        n->u.dowhile.body = parse_stmt(P);
        if (!eat_kw(P, "while")) { js_err(P->c, "expected while", 0); return 0; }
        if (!eat_p(P, "(")) { js_err(P->c, "expected (", 0); return 0; }
        n->u.dowhile.test = parse_expr(P);
        eat_p(P, ")"); eat_p(P, ";");
        return n;
    }

    if (is_kw(P, "for")) {
        P->i++;
        if (!eat_p(P, "(")) { js_err(P->c, "expected ( after for", 0); return 0; }
        /* for (x of y) / for (x in y) */
        int save = P->i;
        Node *first = 0;
        int declkind = 3;
        if (is_kw(P,"var")) declkind = 0;
        else if (is_kw(P,"let")) declkind = 1;
        else if (is_kw(P,"const")) declkind = 2;
        if (declkind != 3) P->i++;
        if (is_p(P, "[") || is_p(P, "{")) {
            first = parse_pattern_base(P);
        } else if (pk(P,0)->kind == T_IDENT) {
            first = js_node(P->c, N_IDENT);
            if (first) first->u.str = pk(P,0)->text;
            P->i++;
        }
        if (first && (is_kw(P, "of") || is_kw(P, "in"))) {
             
            int is_of = is_kw(P, "of");
            P->i++;
            Node *n = js_node(P->c, N_FOROF);
            if (!n) return 0;
            n->u.forof.left = first;
            n->u.forof.decl = declkind;
            n->u.forof.kind = is_of ? "of" : "in";
            n->u.forof.right = parse_expr(P);
            if (!eat_p(P, ")")) { js_err(P->c, "expected )", 0); return 0; }
            n->u.forof.body = parse_stmt(P);
            return n;
        }
        P->i = save;
        Node *n = js_node(P->c, N_FOR);
        if (!n) return 0;
         
        if (is_kw(P, "var") || is_kw(P, "let") || is_kw(P, "const")) {
            Node *blk = js_node(P->c, N_BLOCK);
            if (!blk) return 0;
            blk->no_scope = 1;
            int dk = is_kw(P, "var") ? 0 : (is_kw(P, "let") ? 1 : 2);
            P->i++;
            while (pk(P,0)->kind != T_EOF) {
                Token *nm = pk(P, 0);
                if (nm->kind != T_IDENT) { js_err(P->c, "expected a name", 0); return 0; }
                P->i++;
                Node *init = 0;
                if (eat_p(P, "=")) { init = parse_expr(P); if (!init) return 0; }
                Node *d = js_node(P->c, N_VAR);
                if (!d) return 0;
                d->u.var.name = nm->text; d->u.var.init = init; d->u.var.decl_kind = dk; d->u.var.is_const = (dk == 2);
                if (!js_list_push(P->c, (NodeList *)&blk->u.arr.items, d)) return 0;
                if (!eat_p(P, ",")) break;
            }
            n->u.forn.init = blk;
        } else if (!is_p(P, ";")) {
            Node *e = parse_expr(P);
            if (!e) return 0;
            n->u.forn.init = js_node(P->c, N_EXPRSTMT);
            if (!n->u.forn.init) return 0;
            n->u.forn.init->u.bin.a = e;
        }
        if (!eat_p(P, ";")) { js_err(P->c, "expected ;", 0); return 0; }
        n->u.forn.test  = is_p(P, ";") ? 0 : parse_expr(P);
        if (!eat_p(P, ";")) { js_err(P->c, "expected ;", 0); return 0; }
        n->u.forn.update = is_p(P, ")") ? 0 : parse_expr(P);
        if (!eat_p(P, ")")) { js_err(P->c, "expected )", 0); return 0; }
        n->u.forn.body = parse_stmt(P);
        return n;
    }

    if (is_kw(P, "break")) {
        P->i++;
        Node *n = js_node(P->c, N_BREAK);
        if (n && pk(P,0)->kind == T_IDENT) { n->label = pk(P,0)->text; P->i++; }
        eat_p(P, ";");
        return n;
    }
    if (is_kw(P, "continue")) {
        P->i++;
        Node *n = js_node(P->c, N_CONT);
        if (n && pk(P,0)->kind == T_IDENT) { n->label = pk(P,0)->text; P->i++; }
        eat_p(P, ";");
        return n;
    }

    if (is_kw(P, "return")) {
        P->i++;
        Node *n = js_node(P->c, N_RET);
        if (!n) return 0;
        n->u.ret.arg = (is_p(P, ";") || is_p(P, "}") || pk(P,0)->kind == T_EOF)
                     ? 0 : parse_expr(P);
        eat_p(P, ";");
        return n;
    }

    Node *e = parse_expr(P);
    if (!e) return 0;
    eat_p(P, ";");
    Node *n = js_node(P->c, N_EXPRSTMT);
    if (!n) return 0;
    n->u.bin.a = e;
    return n;
}

 

typedef struct Prop {
    char  *key;
    JValue v;
    int    is_fn;       
    JValue getter, setter;
    int    has_get, has_set;
} Prop;

 
#define JOBJ_PLAIN 0
#define JOBJ_DOM   1
#define JOBJ_PROMISE 2
#define JOBJ_RESPONSE 3
#define JOBJ_DATE 4
#define JOBJ_REGEXP 5
#define JOBJ_MAP 6
#define JOBJ_SET 7
#define JOBJ_XHR 8
#define JOBJ_HEADERS 9
struct JObj {
    Prop *p; int n, cap; int kind; int frozen;
    struct JObj *proto;        /* prototype object for `new` / class instances */
    /* Promise state */
    int      pstate;           /* 0 pending, 1 fulfilled, 2 rejected */
    JValue   pvalue;
    JReaction *rh, *rt;
    /* Map / Set entry storage: pairs for Map, single values for Set */
    JValue  *ent; int nent, entcap;
};

 
typedef struct {
    int         kind;          /* JOBJ_DOM */
    MystiJSCtx *c;
    void       *el;
    char        id[64];
} DomEl;
struct JFn  {
    Node *decl; JEnv *env;
    int   is_arrow;
    int   is_async;
    int   native_id;           /* >0: native callback */
    JValue native_data;
    JObj *props;               /* own properties (prototype, static props) */
    JObj *proto;               /* .prototype object for constructors */
    JValue super_ctor;         /* for classes with extends */
    struct JFn *bound_target;  /* Function.prototype.bind */
    JValue bound_this;
    JValue *bound_args; int bound_n;
};

struct JEnv {
    JEnv *up;
    Prop *p; int n, cap;
    int   is_fn_scope;
    int   captured;      
};

 
static void env_capture(JEnv *e) { for (; e; e = e->up) e->captured = 1; }

static JEnv *env_new(MystiJSCtx *c, JEnv *up) {
    JEnv *e = c->efree;
    if (e) { c->efree = e->up; }         
    else {
        e = (JEnv *)js_alloc(c, sizeof(JEnv));
        if (!e) return 0;
    }
    e->up = up;
    e->n = 0;
    e->captured = 0;
    e->is_fn_scope = 0;
    return e;
}

 
static void env_release(MystiJSCtx *c, JEnv *e) {
    if (!e || e->captured) return;
    e->up = c->efree;
    c->efree = e;
}

static Prop *env_find(JEnv *e, const char *k, int klen) {
    for (; e; e = e->up)
        for (int i = 0; i < e->n; i++)
            if ((int)strlen(e->p[i].key) == klen && js_lex_eq(e->p[i].key, k, klen))
                return &e->p[i];
    return 0;
}
static Prop *env_find_here(JEnv *e, const char *k, int klen) {
    for (int i = 0; i < e->n; i++)
        if ((int)strlen(e->p[i].key) == klen && js_lex_eq(e->p[i].key, k, klen))
            return &e->p[i];
    return 0;
}
static int env_set(MystiJSCtx *c, JEnv *e, const char *k, JValue v) {
    int klen = (int)strlen(k);
    Prop *p = env_find_here(e, k, klen);
    if (p) { p->v = v; return 1; }
    if (e->n >= e->cap) {
        int cap = e->cap ? e->cap * 2 : 8;
        Prop *np = (Prop *)js_alloc(c, (size_t)cap * sizeof(Prop));
        if (!np) return 0;
        for (int i = 0; i < e->n; i++) np[i] = e->p[i];
        e->p = np; e->cap = cap;
    }
    e->p[e->n].key = k; e->p[e->n].v = v;
    e->n++;
    return 1;
}

 
static int env_declare(MystiJSCtx *c, JEnv *e, const char *k, JValue v) {
    int klen = (int)strlen(k);
    Prop *p = env_find_here(e, k, klen);
    if (p) { p->v = v; return 1; }
    return env_set(c, e, k, v);
}
static JEnv *env_fn_scope(JEnv *e) {
    JEnv *x = e;
    while (x && !x->is_fn_scope && x->up) x = x->up;
    return x ? x : e;
}
static int env_assign(MystiJSCtx *c, JEnv *e, const char *k, JValue v) {
    int klen = (int)strlen(k);
    for (JEnv *x = e; x; x = x->up) {
        Prop *p = env_find_here(x, k, klen);
        if (p) { p->v = v; return 1; }
    }
    JEnv *root = e;
    while (root && root->up) root = root->up;
    return root ? env_set(c, root, k, v) : 0;
}
static int obj_delete(MystiJSCtx *c, JObj *o, const char *k) {
    (void)c;
    if (!o) return 1;
    if (o->frozen) return 0;
    if (o->kind != JOBJ_PLAIN) return 1;
    int klen = (int)strlen(k);
    for (int i = 0; i < o->n; i++) {
        if ((int)strlen(o->p[i].key) == klen && js_lex_eq(o->p[i].key, k, klen)) {
            for (int j = i; j + 1 < o->n; j++) o->p[j] = o->p[j + 1];
            o->n--;
            return 1;
        }
    }
    return 1;
}

static JValue eval(MystiJSCtx *c, Node *n, JEnv *env, int depth);
static JValue call_fn(MystiJSCtx *c, JFn *f, JValue *args, int nargs, int depth);

 
typedef struct { int depth, steps, done; JValue ret; char *label; } Flow;
static Flow g_flow;
static const char *g_loop_labels[16];
static int g_loop_label_n;

static JObj *new_obj(MystiJSCtx *c) {
    JObj *o = (JObj *)js_alloc(c, sizeof(JObj));
    if (o) o->kind = JOBJ_PLAIN;
    return o;
}
static Prop *obj_set(MystiJSCtx *c, JObj *o, const char *k, JValue v) {
     
    if (o->kind == JOBJ_DOM) {
        DomEl *de = (DomEl *)o;
        if (js_lex_eq("textContent", k, 11) || js_lex_eq("innerHTML", k, 9)) {
            JStr *t = js_val_to_str(c, v);
            if (!t) return 0;
            for (int i = 0; i < c->n_els; i++) {
                if (c->els[i].el != de->el) continue;
                if (c->els[i].set_text) c->els[i].set_text(c->els[i].el, t->s);
                return 0;
            }
        }
        return 0;
    }
    int klen = (int)strlen(k);
    for (int i = 0; i < o->n; i++)
        if ((int)strlen(o->p[i].key) == klen && js_lex_eq(o->p[i].key, k, klen)) {
            o->p[i].v = v;
            return &o->p[i];
        }
    if (o->n >= o->cap) {
        int cap = o->cap ? o->cap * 2 : 8;
        Prop *np = (Prop *)js_alloc(c, (size_t)cap * sizeof(Prop));
        if (!np) return 0;
        for (int i = 0; i < o->n; i++) np[i] = o->p[i];
        o->p = np; o->cap = cap;
    }
    o->p[o->n].key = k; o->p[o->n].v = v; o->p[o->n].is_fn = 0;
    o->p[o->n].has_get = 0; o->p[o->n].has_set = 0;
    o->p[o->n].getter = jv_undef(); o->p[o->n].setter = jv_undef();
    return &o->p[o->n++];
}
static Prop *obj_own(JObj *o, const char *k) {
    if (!o) return 0;
    int klen = (int)strlen(k);
    for (int i = 0; i < o->n; i++)
        if ((int)strlen(o->p[i].key) == klen && js_lex_eq(o->p[i].key, k, klen))
            return &o->p[i];
    return 0;
}
static Prop *obj_get(JObj *o, const char *k) {
    int klen = (int)strlen(k);
    for (JObj *cur = o; cur; cur = cur->proto) {
        for (int i = 0; i < cur->n; i++)
            if ((int)strlen(cur->p[i].key) == klen && js_lex_eq(cur->p[i].key, k, klen))
                return &cur->p[i];
    }
    return 0;
}

static JValue jv_obj(JObj *o) { JValue v; v.kind = JV_OBJ; v.v.o = o; return v; }
static JObj *new_obj_kind(MystiJSCtx *c, int kind) {
    JObj *o = new_obj(c);
    if (o) o->kind = kind;
    return o;
}
static JObj *fn_proto(MystiJSCtx *c, JFn *f) {
    if (!f) return 0;
    if (!f->props) f->props = new_obj(c);
    if (!f->props) return 0;
    Prop *p = obj_get(f->props, "prototype");
    if (p && p->v.kind == JV_OBJ && p->v.v.o) return p->v.v.o;
    JObj *o = new_obj(c);
    if (o) {
        f->proto = o;
        obj_set(c, f->props, "prototype", jv_obj(o));
    }
    return o;
}
static JValue mk_native(MystiJSCtx *c, int id, JValue data) {
    JFn *f = (JFn *)js_alloc(c, sizeof(JFn));
    if (!f) return jv_undef();
    memset(f, 0, sizeof(*f));
    f->native_id = id; f->native_data = data;
    JValue v; v.kind = JV_FUN; v.v.f = f;
    return v;
}
static JValue mk_builtin_fn(MystiJSCtx *c, const char *path) {
    return mk_native(c, 100, jv_str(js_str(c, path)));
}
static JValue mk_method_fn(MystiJSCtx *c, const char *name) {
    return mk_native(c, 50, jv_str(js_str(c, name)));
}

static JValue call_fn_this(MystiJSCtx *c, JFn *f, JValue *args, int nargs, int depth, JValue thisv);
static JValue native_call(MystiJSCtx *c, JFn *f, JValue *args, int nargs, JValue thisv);
static JObj *new_promise(MystiJSCtx *c);
static void promise_fulfill(MystiJSCtx *c, JObj *p, JValue v);
static void promise_reject(MystiJSCtx *c, JObj *p, JValue v);
static void promise_resolve_value(MystiJSCtx *c, JObj *p, JValue v);
static JValue promise_rejected(MystiJSCtx *c, JValue v);
static void promise_attach(MystiJSCtx *c, JObj *p, JValue ok, JValue err, JObj *result);
static JValue promise_then(MystiJSCtx *c, JObj *p, JValue ok, JValue err);
static void js_drain_microtasks(MystiJSCtx *c);
static void js_queue_call(MystiJSCtx *c, JValue fn, JValue thisv, JValue *args, int nargs);
static void js_timers_fire(MystiJSCtx *c);
static void js_log(MystiJSCtx *c, const char *s);

 
typedef struct { JValue *v; int n, cap; } Arr;
static Arr *as_arr(JValue v) { return (Arr *)v.v.a; }

static JValue arr_new(MystiJSCtx *c, int cap) {
    Arr *a = (Arr *)js_alloc(c, sizeof(Arr));
    if (!a) return jv_undef();
    if (cap < 4) cap = 4;
    a->v = (JValue *)js_alloc(c, (size_t)cap * sizeof(JValue));
    if (!a->v) return jv_undef();
    a->n = 0; a->cap = cap;
    JValue v; v.kind = JV_ARR; v.v.a = a;
    return v;
}
static int arr_push(MystiJSCtx *c, Arr *a, JValue x) {
     
    if (!a) { js_err(c, c->oom ? "out of memory" : "array is not an array", 0); return 0; }
    if (a->n >= a->cap) {
        int cap = a->cap * 2;
        JValue *nv = (JValue *)js_alloc(c, (size_t)cap * sizeof(JValue));
        if (!nv) return 0;
        for (int i = 0; i < a->n; i++) nv[i] = a->v[i];
        a->v = nv; a->cap = cap;
    }
    a->v[a->n++] = x;
    return 1;
}

 
static long long js_div(MystiJSCtx *c, long long a, long long b) {
    if (b == 0) { js_err(c, "division by zero", 0); return 0; }
    (void)0;
     
    long long q = a / b;
    long long r = a % b;
    long long frac = r ? (r * JS_SCALE) / b : 0;
    if (frac && ((a < 0) != (b < 0))) { q--; frac = JS_SCALE - frac; }
    return q * JS_SCALE + frac;
}

static JValue binop(MystiJSCtx *c, int op, JValue a, JValue b) {
     
    int two = op >= 200;
    int o = two ? (op - 200) : op;

    if (op == 300) {   /* in */
        if (b.kind == JV_OBJ) {
            JStr *ks = js_val_to_str(c, a);
            return jv_bool(ks && obj_get(b.v.o, ks->s) != 0);
        }
        if (b.kind == JV_ARR) {
            long long i = js_to_num(c, a) / JS_SCALE;
            return jv_bool(i >= 0 && i < as_arr(b)->n);
        }
        return jv_bool(0);
    }
    if (op == 301) {   /* instanceof */
        if (a.kind != JV_OBJ || b.kind != JV_FUN || !b.v.f) return jv_bool(0);
        JObj *want = fn_proto(c, b.v.f);
        if (!want) return jv_bool(0);
        for (JObj *o = a.v.o; o; o = o->proto) if (o == want) return jv_bool(1);
        return jv_bool(0);
    }
    if (!two && o == ',') return b;   /* comma operator: value of rhs */
    if (two && o == '&') return jv_bool(js_truthy(a) && js_truthy(b));
    if (two && o == '|') return jv_bool(js_truthy(a) || js_truthy(b));
    if (two && o == '*' ) {  /* ** */
        long long x = js_to_num(c, a);
         
        long long y = js_to_num(c, b) / JS_SCALE;
        long long r = JS_SCALE;                 /* 1.0, not 1 */
        for (long long i = 0; i < y && i < 1024; i++) r = (r * x) / JS_SCALE;
        return jv_num(r);
    }
    if (two && (o=='=' || o=='!')) {
        int eq = js_streq(a, b) || (a.kind == b.kind && a.v.n == b.v.n &&
             (a.kind == JV_NUM || a.kind == JV_UNDEF || a.kind == JV_NULL || a.kind == JV_BOOL));
        if (a.kind == JV_OBJ || b.kind == JV_OBJ || a.kind == JV_ARR || b.kind == JV_ARR)
            eq = (a.kind == b.kind) && (a.v.a == b.v.a || a.v.o == b.v.o);
        if (a.kind == JV_FUN || b.kind == JV_FUN) eq = (a.kind == b.kind && a.v.f == b.v.f);
        return jv_bool(o == '=' ? eq : !eq);
    }
    if (two && (o=='<' || o=='>')) {
        long long x = js_to_num(c, a), y = js_to_num(c, b);
        return jv_bool(o == '<' ? x << 1 < y << 1 : x << 1 > y << 1);
    }

    if (o == '+') return js_add(c, a, b);
    long long x = js_to_num(c, a), y = js_to_num(c, b);
    switch (o) {
    case '-': return jv_num(x - y);
    case '*': return jv_num((x * y) / JS_SCALE);
    case '/': return jv_num(js_div(c, x, y));
    case '%': if (!y) { js_err(c, "division by zero", 0); return jv_num(0); }
              { long long r = x % y; if (r && ((r < 0) != (y < 0))) r += y; return jv_num(r); }
    case '<': return jv_bool(x << 1 < y << 1);
    case '>': return jv_bool(x << 1 > y << 1);
    case '=': return jv_bool(x == y);
    case '!': return jv_bool(x != y);
    case '&': return jv_num(x & y);
    case '|': return jv_num(x | y);
    case '^': return jv_num(x ^ y);
    default:  return jv_num(0);
    }
}

 
static JValue get_member(MystiJSCtx *c, JValue base, const char *name);

static JValue index_of(MystiJSCtx *c, JValue base, JValue idx) {
    if (base.kind == JV_ARR) {
        Arr *a = as_arr(base);
         
        long long i = js_to_num(c, idx) / JS_SCALE;
        if (i < 0 || i >= a->n) return jv_undef();
        return a->v[i];
    }
    if (base.kind == JV_STR) {
        long long i = js_to_num(c, idx) / JS_SCALE;   /* a count */
        JStr *s = base.v.s;
        if (i < 0 || i >= s->len) return jv_undef();
        return jv_str(js_strn(c, s->s + i, 1));
    }
    if (base.kind == JV_OBJ) {
        Prop *p = obj_get(base.v.o, js_val_to_str(c, idx)->s);
        return p ? p->v : jv_undef();
    }
    return jv_undef();
}

static int set_index(MystiJSCtx *c, JValue base, JValue idx, JValue v) {
    if (base.kind == JV_ARR) {
        Arr *a = as_arr(base);
        long long i = js_to_num(c, idx) / JS_SCALE;   /* a count */
        if (i < 0) return 0;
        while (a->n <= i) arr_push(c, a, jv_undef());
        a->v[i] = v;
        return 1;
    }
    if (base.kind == JV_OBJ) { obj_set(c, base.v.o, js_val_to_str(c, idx)->s, v); return 1; }
    return 0;
}

static JValue *resolve_lvalue(MystiJSCtx *c, Node *lhs, JEnv *env, int depth) {
    if (!lhs) { js_err(c, "incomplete assignment target", 0); return 0; }
    if (lhs->kind == N_IDENT) {
        Prop *p = env_find(env, lhs->u.str, (int)strlen(lhs->u.str));
        return p ? &p->v : 0;
    }
    if (lhs->kind == N_MEMBER) {
        JValue o = eval(c, lhs->u.member.obj, env, depth);
        if (o.kind == JV_FUN && o.v.f) {
            JFn *f = o.v.f;
            if (!f->props) f->props = new_obj(c);
            if (!f->props) return 0;
            if (js_lex_eq("prototype", lhs->u.member.name, 9)) fn_proto(c, f);
            Prop *p = obj_get(f->props, lhs->u.member.name);
            if (!p) p = obj_set(c, f->props, lhs->u.member.name, jv_undef());
            return p ? &p->v : 0;
        }
        if (o.kind != JV_OBJ) return 0;
        Prop *p = obj_get(o.v.o, lhs->u.member.name);
        if (!p) p = obj_set(c, o.v.o, lhs->u.member.name, jv_undef());
        return p ? &p->v : 0;
    }
    if (lhs->kind == N_INDEX) {
        JValue o = eval(c, lhs->u.index.obj, env, depth);
        JValue i = eval(c, lhs->u.index.idx, env, depth);
        if (o.kind == JV_OBJ) {
            Prop *p = obj_get(o.v.o, js_val_to_str(c, i)->s);
            if (!p) p = obj_set(c, o.v.o, js_val_to_str(c, i)->s, jv_undef());
            return p ? &p->v : 0;
        }
        return 0;    
    }
    return 0;
}

static int eval_arglist(MystiJSCtx *c, Node *calln, JEnv *env, int depth, JValue **out) {
    int cap = calln->u.call.nargs > 4 ? calln->u.call.nargs : 4;
    JValue *a = (JValue *)js_alloc(c, (size_t)cap * sizeof(JValue));
    if (!a) { *out = 0; return 0; }
    int n = 0;
    for (int i = 0; i < calln->u.call.nargs; i++) {
        Node *an = calln->u.call.args[i];
        if (an->kind == N_SPREAD) {
            JValue v = eval(c, an->u.bin.a, env, depth);
            if (c->err) break;
            if (v.kind == JV_ARR && v.v.o) {
                Arr *ar = as_arr(v);
                for (int k = 0; k < ar->n; k++) {
                    if (n >= cap) {
                        int nc = cap * 2;
                        JValue *na = (JValue *)js_alloc(c, (size_t)nc * sizeof(JValue));
                        if (!na) break;
                        for (int q = 0; q < n; q++) na[q] = a[q];
                        a = na; cap = nc;
                    }
                    a[n++] = ar->v[k];
                }
            } else if (v.kind == JV_STR && v.v.s) {
                for (int k = 0; k < v.v.s->len; k++) {
                    if (n >= cap) {
                        int nc = cap * 2;
                        JValue *na = (JValue *)js_alloc(c, (size_t)nc * sizeof(JValue));
                        if (!na) break;
                        for (int q = 0; q < n; q++) na[q] = a[q];
                        a = na; cap = nc;
                    }
                    a[n++] = jv_str(js_strn(c, &v.v.s->s[k], 1));
                }
            } else if (v.kind == JV_OBJ && v.v.o) {
                for (int k = 0; k < v.v.o->n; k++) {
                    if (n >= cap) {
                        int nc = cap * 2;
                        JValue *na = (JValue *)js_alloc(c, (size_t)nc * sizeof(JValue));
                        if (!na) break;
                        for (int q = 0; q < n; q++) na[q] = a[q];
                        a = na; cap = nc;
                    }
                    a[n++] = v.v.o->p[k].v;
                }
            }
        } else {
            if (n >= cap) {
                int nc = cap * 2;
                JValue *na = (JValue *)js_alloc(c, (size_t)nc * sizeof(JValue));
                if (!na) break;
                for (int q = 0; q < n; q++) na[q] = a[q];
                a = na; cap = nc;
            }
            a[n++] = eval(c, an, env, depth);
            if (c->err) break;
        }
    }
    *out = a;
    return n;
}

static JValue assign_lhs(MystiJSCtx *c, Node *lhs, JValue v, JEnv *env, int depth) {
    if (!lhs) return v;
    if (lhs->kind == N_MEMBER) {
        JValue o = eval(c, lhs->u.member.obj, env, depth);
        if (o.kind == JV_OBJ && o.v.o) {
            Prop *p = obj_get(o.v.o, lhs->u.member.name);
            if (p && p->has_set && p->setter.kind == JV_FUN && p->setter.v.f) {
                JValue av = v;
                call_fn_this(c, p->setter.v.f, &av, 1, depth, o);
                return v;
            }
            if (!p) p = obj_set(c, o.v.o, lhs->u.member.name, v);
            else p->v = v;
            return v;
        }
        if (o.kind == JV_FUN && o.v.f) {
            JFn *f = o.v.f;
            if (!f->props) f->props = new_obj(c);
            if (f->props) {
                Prop *p = obj_get(f->props, lhs->u.member.name);
                if (!p) p = obj_set(c, f->props, lhs->u.member.name, v);
                else p->v = v;
            }
            return v;
        }
        return v;
    }
    if (lhs->kind == N_INDEX) {
        JValue o = eval(c, lhs->u.index.obj, env, depth);
        JValue i = eval(c, lhs->u.index.idx, env, depth);
        set_index(c, o, i, v);
        return v;
    }
    JValue *slot = resolve_lvalue(c, lhs, env, depth);
    if (slot) *slot = v;
    else if (lhs->kind == N_IDENT) env_assign(c, env, lhs->u.str, v);
    return v;
}

static void bind_pattern(MystiJSCtx *c, JEnv *env, Node *pat, JValue v,
                         int is_const, int assign_existing, int depth) {
    if (!pat || c->err) return;
    if (pat->kind == N_DEFPARAM) {
        JValue dv = v;
        if (dv.kind == JV_UNDEF) dv = eval(c, pat->u.bin.b, env, depth);
        bind_pattern(c, env, pat->u.bin.a, dv, is_const, assign_existing, depth);
        return;
    }
    if (pat->kind == N_ASSIGN && pat->u.bin.op == 0) {
        JValue dv = v;
        if (dv.kind == JV_UNDEF) dv = eval(c, pat->u.bin.b, env, depth);
        bind_pattern(c, env, pat->u.bin.a, dv, is_const, assign_existing, depth);
        return;
    }
    if (pat->kind == N_SPREAD) {
        bind_pattern(c, env, pat->u.bin.a, v, is_const, assign_existing, depth);
        return;
    }
    if (pat->kind == N_IDENT) {
        if (assign_existing) {
            JValue *slot = resolve_lvalue(c, pat, env, depth);
            if (slot) *slot = v;
            else env_assign(c, env, pat->u.str, v);
        } else if (is_const) env_declare(c, env, pat->u.str, v);
        else env_declare(c, env, pat->u.str, v);
        return;
    }
    if (pat->kind == N_MEMBER || pat->kind == N_INDEX) {
        assign_lhs(c, pat, v, env, depth);
        return;
    }
    if (pat->kind == N_ARRAY) {
        int idx = 0;
        for (int i = 0; i < pat->u.arr.n; i++) {
            Node *it = pat->u.arr.items[i];
            if (it->kind == N_SPREAD) {
                JValue rest = arr_new(c, 8);
                if (v.kind == JV_ARR && v.v.o) {
                    Arr *ar = as_arr(v);
                    for (int k = idx; k < ar->n; k++) arr_push(c, as_arr(rest), ar->v[k]);
                } else if (v.kind == JV_STR && v.v.s) {
                    for (int k = idx; k < v.v.s->len; k++)
                        arr_push(c, as_arr(rest), jv_str(js_strn(c, &v.v.s->s[k], 1)));
                }
                bind_pattern(c, env, it->u.bin.a, rest, is_const, assign_existing, depth);
                return;
            }
            if (it->kind == N_UNDEF) { idx++; continue; }
            JValue ev = jv_undef();
            if (v.kind == JV_ARR && v.v.o) {
                Arr *ar = as_arr(v);
                if (idx < ar->n) ev = ar->v[idx];
            } else if (v.kind == JV_STR && v.v.s) {
                if (idx < v.v.s->len)
                    ev = jv_str(js_strn(c, &v.v.s->s[idx], 1));
            } else if (v.kind == JV_OBJ && v.v.o) {
                ev = index_of(c, v, jv_num((long long)idx * JS_SCALE));
            }
            bind_pattern(c, env, it, ev, is_const, assign_existing, depth);
            idx++;
        }
        return;
    }
    if (pat->kind == N_OBJECT) {
        char *keys[32];
        for (int i = 0; i < 32; i++) keys[i] = 0;
        for (int i = 0; i < pat->u.obj.n && i < 32; i++) {
            PropDef *pd = &pat->u.obj.props[i];
            if (pd->kind == 4) continue;
            if (pd->computed) {
                if (pd->keyexpr) {
                    JValue kv = eval(c, pd->keyexpr, env, depth);
                    JStr *ks = js_val_to_str(c, kv);
                    if (ks) keys[i] = ks->s;
                }
            } else keys[i] = pd->key;
        }
        for (int i = 0; i < pat->u.obj.n; i++) {
            PropDef *pd = &pat->u.obj.props[i];
            if (pd->kind == 4) {
                JObj *rest = new_obj(c);
                if (!rest) return;
                if (v.kind == JV_OBJ && v.v.o) {
                    for (int k = 0; k < v.v.o->n; k++) {
                        int skip = 0;
                        for (int q = 0; q < pat->u.obj.n && q < 32; q++)
                            if (keys[q] && q < pat->u.obj.n && pd != &pat->u.obj.props[q] &&
                                (int)strlen(keys[q]) == (int)strlen(v.v.o->p[k].key) &&
                                js_lex_eq(keys[q], v.v.o->p[k].key, (int)strlen(keys[q]))) { skip = 1; break; }
                        if (!skip) obj_set(c, rest, v.v.o->p[k].key, v.v.o->p[k].v);
                    }
                }
                bind_pattern(c, env, pd->val, jv_obj(rest), is_const, assign_existing, depth);
                continue;
            }
            char *k = (i < 32) ? keys[i] : 0;
            JValue ev = k ? get_member(c, v, k) : jv_undef();
            bind_pattern(c, env, pd->val, ev, is_const, assign_existing, depth);
        }
        return;
    }
}

static void js_pattern_hoist_var(MystiJSCtx *c, Node *pat, JEnv *fenv) {
    if (!pat) return;
    switch (pat->kind) {
    case N_IDENT: env_declare(c, fenv, pat->u.str, jv_undef()); break;
    case N_DEFPARAM: case N_ASSIGN: case N_SPREAD: js_pattern_hoist_var(c, pat->u.bin.a, fenv); break;
    case N_ARRAY:
        for (int i = 0; i < pat->u.arr.n; i++) js_pattern_hoist_var(c, pat->u.arr.items[i], fenv);
        break;
    case N_OBJECT:
        for (int i = 0; i < pat->u.obj.n; i++) {
            if (pat->u.obj.props[i].kind == 4 || pat->u.obj.props[i].val)
                js_pattern_hoist_var(c, pat->u.obj.props[i].val, fenv);
        }
        break;
    default: break;
    }
}
static void js_pattern_copy(MystiJSCtx *c, Node *pat, JEnv *from, JEnv *to, int forward, int depth) {
    (void)depth;
    if (!pat) return;
    switch (pat->kind) {
    case N_IDENT: {
        int nl = (int)strlen(pat->u.str);
        if (forward) {
            Prop *p = env_find(from, pat->u.str, nl);
            env_declare(c, to, pat->u.str, p ? p->v : jv_undef());
        } else {
            Prop *p = env_find_here(to, pat->u.str, nl);
            if (p) {
                Prop *bp = env_find_here(from, pat->u.str, nl);
                if (bp) bp->v = p->v; else env_declare(c, from, pat->u.str, p->v);
            }
        }
        break;
    }
    case N_DEFPARAM: case N_ASSIGN: case N_SPREAD:
        js_pattern_copy(c, pat->u.bin.a, from, to, forward, depth); break;
    case N_ARRAY:
        for (int i = 0; i < pat->u.arr.n; i++) js_pattern_copy(c, pat->u.arr.items[i], from, to, forward, depth);
        break;
    case N_OBJECT:
        for (int i = 0; i < pat->u.obj.n; i++)
            if (pat->u.obj.props[i].val) js_pattern_copy(c, pat->u.obj.props[i].val, from, to, forward, depth);
        break;
    default: break;
    }
}
static void js_hoist_vars(MystiJSCtx *c, Node *n, JEnv *fenv) {
    if (!n) return;
    switch (n->kind) {
    case N_PROGRAM: case N_BLOCK:
        for (int i = 0; i < n->u.arr.n; i++) js_hoist_vars(c, n->u.arr.items[i], fenv);
        break;
    case N_VAR:
        if (n->u.var.decl_kind != 0) break;
        if (n->u.var.pat) js_pattern_hoist_var(c, n->u.var.pat, fenv);
        else if (n->u.var.name && n->u.var.name[0]) env_declare(c, fenv, n->u.var.name, jv_undef());
        break;
    case N_IF:
        js_hoist_vars(c, n->u.ifn.then, fenv);
        js_hoist_vars(c, n->u.ifn.els, fenv);
        break;
    case N_FOR:
        js_hoist_vars(c, n->u.forn.init, fenv);
        js_hoist_vars(c, n->u.forn.body, fenv);
        break;
    case N_FOROF:
        if (n->u.forof.decl == 0) {
            if (n->u.forof.left && n->u.forof.left->kind == N_IDENT)
                env_declare(c, fenv, n->u.forof.left->u.str, jv_undef());
            else if (n->u.forof.left) js_pattern_hoist_var(c, n->u.forof.left, fenv);
        }
        js_hoist_vars(c, n->u.forof.body, fenv);
        break;
    case N_WHILE: js_hoist_vars(c, n->u.whilen.body, fenv); break;
    case N_DOWHILE: js_hoist_vars(c, n->u.dowhile.body, fenv); break;
    case N_SWITCH:
        for (int i = 0; i < n->u.sw.n; i++) js_hoist_vars(c, n->u.sw.bodies[i], fenv);
        break;
    case N_TRY:
        js_hoist_vars(c, n->u.trycatch.trys, fenv);
        js_hoist_vars(c, n->u.trycatch.catchbody, fenv);
        js_hoist_vars(c, n->u.trycatch.finally_body, fenv);
        break;
    case N_LABEL: js_hoist_vars(c, n->u.labeled.body, fenv); break;
    default: break;
    }
}
static JValue js_make_fn(MystiJSCtx *c, Node *fn, JEnv *env) {
    JFn *f = (JFn *)js_alloc(c, sizeof(JFn));
    if (!f) return jv_undef();
    memset(f, 0, sizeof(*f));
    env_capture(env);
    f->decl = fn; f->env = env;
    f->is_arrow = fn->u.fn.is_arrow;
    f->is_async = fn->u.fn.is_async;
    JValue v; v.kind = JV_FUN; v.v.f = f;
    return v;
}
static void js_hoist_block(MystiJSCtx *c, Node *n, JEnv *env) {
    if (!n || (n->kind != N_BLOCK && n->kind != N_PROGRAM)) return;
    for (int i = 0; i < n->u.arr.n; i++) {
        Node *st = n->u.arr.items[i];
        if (st && st->kind == N_VAR && st->u.var.decl_kind == 3 &&
            st->u.var.init && st->u.var.init->kind == N_FUNC) {
            JValue fv = js_make_fn(c, st->u.var.init, env);
            env_declare(c, env, st->u.var.name, fv);
        }
    }
}
static int js_node_is_loop(Node *n) {
    return n && (n->kind == N_FOR || n->kind == N_FOROF || n->kind == N_WHILE || n->kind == N_DOWHILE);
}
static int js_label_chain_is_loop(Node *n) {
    while (n && n->kind == N_LABEL) n = n->u.labeled.body;
    return js_node_is_loop(n);
}
static int js_label_on(const char *const *labels, int n, const char *name) {
    if (!name) return 1;
    for (int i = 0; i < n; i++)
        if (labels[i] && strcmp(labels[i], name) == 0) return 1;
    return 0;
}
static int js_loop_save_labels(const char **out) {
    int n = g_loop_label_n > 16 ? 16 : g_loop_label_n;
    for (int i = 0; i < n; i++) out[i] = g_loop_labels[i];
    g_loop_label_n = 0;
    return n;
}
static void js_loop_restore_labels(const char **in, int n) {
    for (int i = 0; i < n && i < 16; i++) g_loop_labels[i] = in[i];
    g_loop_label_n = n;
}

/* ---- the evaluator ---- */
static JValue eval(MystiJSCtx *c, Node *n, JEnv *env, int depth) {
    if (!n) { js_err(c, "incomplete expression", 0); return jv_undef(); }
    if (g_flow.done == 4) return jv_undef();
    if (++depth > MYST_JS_DEPTH_MAX) { js_err(c, "too deeply nested", 0); return jv_undef(); }
    if (++g_flow.steps > MYST_JS_STEPS_MAX) { g_flow.done = 1; js_err(c, "script ran too long", 0); return jv_undef(); }

    switch (n->kind) {
    case N_NUM:  return jv_num(n->u.num);
    case N_STR:   
        if (!n->lit) { js_err(c, "out of memory", 0); return jv_undef(); }
        return jv_str(n->lit);
    case N_REGEX: {
        JObj *o = new_obj_kind(c, JOBJ_REGEXP);
        if (!o) return jv_null();
        obj_set(c, o, "source", jv_str(n->lit ? n->lit : js_str(c, "")));
        JStr *fl = js_str(c, n->u.str ? n->u.str : "");
        obj_set(c, o, "flags", jv_str(fl));
        obj_set(c, o, "lastIndex", jv_num(0));
        int glob = 0;
        if (fl) for (int i = 0; i < fl->len; i++) if (fl->s[i] == 'g') glob = 1;
        obj_set(c, o, "global", jv_bool(glob));
        return jv_obj(o);
    }
    case N_TRUE: return jv_bool(1);
    case N_FALSE:return jv_bool(0);
    case N_NULL: return jv_null();
    case N_UNDEF:return jv_undef();
    case N_THIS: {
        Prop *p = env_find(env, "this", 4);
        return p ? p->v : jv_undef();
    }

    case N_IDENT: {
        Prop *p = env_find(env, n->u.str, (int)strlen(n->u.str));
        return p ? p->v : jv_undef();
    }

    case N_BIN: {
        JValue a = eval(c, n->u.bin.a, env, depth);
        if (g_flow.done == 4) return jv_undef();
        JValue b = eval(c, n->u.bin.b, env, depth);
        if (g_flow.done == 4) return jv_undef();
        return binop(c, n->u.bin.op, a, b);
    }
    case N_LOGAND: {
        JValue a = eval(c, n->u.bin.a, env, depth);
        if (!js_truthy(a)) return a;
        return eval(c, n->u.bin.b, env, depth);
    }
    case N_LOGOR: {
        JValue a = eval(c, n->u.bin.a, env, depth);
        if (js_truthy(a)) return a;
        return eval(c, n->u.bin.b, env, depth);
    }
    case N_NULLISH: {
        JValue a = eval(c, n->u.bin.a, env, depth);
        if (a.kind != JV_NULL && a.kind != JV_UNDEF) return a;
        return eval(c, n->u.bin.b, env, depth);
    }
    case N_SWITCH: {
        JValue sv = eval(c, n->u.sw.expr, env, depth);
        if (g_flow.done == 4) return jv_undef();
        int pick = -1;
        for (int i = 0; i < n->u.sw.n; i++) {
            if (!n->u.sw.cases[i]) continue;
            JValue cv = eval(c, n->u.sw.cases[i], env, depth);
            if (js_truthy(binop(c, 200 + (int)(unsigned char)'=', cv, sv))) { pick = i; break; }
        }
        if (pick < 0) pick = n->u.sw.defidx;
        if (pick >= 0) {
            for (int i = pick; i < n->u.sw.n; i++) {
                if (n->u.sw.bodies[i]) eval(c, n->u.sw.bodies[i], env, depth);
                if (g_flow.done == 1 && !g_flow.label) { g_flow.done = 0; break; }
                if (g_flow.done) break;
            }
        }
        return jv_undef();
    }
    case N_UNARY: {
        JValue a = eval(c, n->u.bin.a, env, depth);
        switch (n->u.bin.op) {
        case 1: return jv_bool(!js_truthy(a));
        case 2: return jv_num(-js_to_num(c, a));
        case 3: return jv_num(js_to_num(c, a));
        case 4: return jv_num(~js_to_num(c, a));
        case 6: return jv_undef();   /* void x */
        case 7: {                    /* delete operand */
            Node *opd = n->u.bin.a;
            if (opd && opd->kind == N_MEMBER) {
                JValue o = eval(c, opd->u.member.obj, env, depth);
                if (o.kind == JV_OBJ && o.v.o) return jv_bool(obj_delete(c, o.v.o, opd->u.member.name));
                if (o.kind == JV_FUN && o.v.f && o.v.f->props) return jv_bool(obj_delete(c, o.v.f->props, opd->u.member.name));
                return jv_bool(1);
            }
            if (opd && opd->kind == N_INDEX) {
                JValue o = eval(c, opd->u.index.obj, env, depth);
                JValue idx = eval(c, opd->u.index.idx, env, depth);
                if (o.kind == JV_OBJ && o.v.o) {
                    JStr *ks = js_val_to_str(c, idx);
                    return jv_bool(obj_delete(c, o.v.o, ks ? ks->s : ""));
                }
                if (o.kind == JV_ARR && o.v.o) {
                    long long ii = js_to_num(c, idx) / JS_SCALE;
                    Arr *ar = as_arr(o);
                    if (ii >= 0 && ii < ar->n) ar->v[ii] = jv_undef();
                    return jv_bool(1);
                }
                return jv_bool(1);
            }
            if (opd) eval(c, opd, env, depth);
            return jv_bool(1);
        }
        default: {
            JValue r = jv_undef();
            if (a.kind == JV_STR) r = jv_str(js_str(c, "string"));
            else if (a.kind == JV_NUM) r = jv_str(js_str(c, "number"));
            else if (a.kind == JV_BOOL) r = jv_str(js_str(c, "boolean"));
            else if (a.kind == JV_FUN) r = jv_str(js_str(c, "function"));
            else if (a.kind == JV_OBJ || a.kind == JV_ARR || a.kind == JV_NULL) r = jv_str(js_str(c, "object"));
            else r = jv_str(js_str(c, "undefined"));
            return r;
        }
        }
    }
    case N_PREOP: {
        JValue *slot = resolve_lvalue(c, n->u.bin.a, env, depth);
        if (!slot) return jv_undef();
        *slot = jv_num(js_to_num(c, *slot) + n->u.bin.op * JS_SCALE);
        return *slot;                       
    }
    case N_POSTFIX: {
        JValue *slot = resolve_lvalue(c, n->u.bin.a, env, depth);
        if (!slot) { eval(c, n->u.bin.a, env, depth); return jv_undef(); }
        JValue old = *slot;
        *slot = jv_num(js_to_num(c, old) + n->u.bin.op * JS_SCALE);
        return old;
    }
    case N_COND:
        return js_truthy(eval(c, n->u.ifn.cond, env, depth))
             ? eval(c, n->u.ifn.then, env, depth)
             : eval(c, n->u.ifn.els, env, depth);

    case N_ASSIGN: {
         
        if (n->u.bin.op == 0) {
            JValue v = eval(c, n->u.bin.b, env, depth);
            if (g_flow.done == 4) return jv_undef();
            Node *lhs = n->u.bin.a;
            if (lhs && (lhs->kind == N_ARRAY || lhs->kind == N_OBJECT)) {
                bind_pattern(c, env, lhs, v, 0, 1, depth);
                return v;
            }
            return assign_lhs(c, lhs, v, env, depth);
        }
        if (n->u.bin.op >= 12) {
            Node *lhs = n->u.bin.a;
            JValue cur = jv_undef();
            if (lhs->kind == N_IDENT) {
                Prop *p = env_find(env, lhs->u.str, (int)strlen(lhs->u.str));
                if (p) cur = p->v;
            } else if (lhs->kind == N_MEMBER) {
                JValue o = eval(c, lhs->u.member.obj, env, depth);
                cur = get_member(c, o, lhs->u.member.name);
            } else if (lhs->kind == N_INDEX) {
                JValue o = eval(c, lhs->u.index.obj, env, depth);
                JValue i = eval(c, lhs->u.index.idx, env, depth);
                cur = index_of(c, o, i);
            }
            int op = n->u.bin.op;
            if (op == 12) { if (js_truthy(cur)) return cur; }      /* ||= */
            else if (op == 13) { if (!js_truthy(cur)) return cur; } /* &&= */
            else { if (cur.kind != JV_NULL && cur.kind != JV_UNDEF) return cur; } /* ??= */
            JValue v = eval(c, n->u.bin.b, env, depth);
            return assign_lhs(c, lhs, v, env, depth);
        }
        static const char *OPS[] = {"+","-","*","/","%","**","&","|","^","<<",">>"};
        int oi = n->u.bin.op - 1;
        JValue cur;
        Node *lhs = n->u.bin.a;
        if (lhs->kind == N_INDEX) {
            JValue o = eval(c, lhs->u.index.obj, env, depth);
            JValue i = eval(c, lhs->u.index.idx, env, depth);
            cur = index_of(c, o, i);
            JValue r = binop(c, OPS[oi][0] == '*' && OPS[oi][1] ? 200 + '*' : (int)(unsigned char)OPS[oi][0],
                             cur, eval(c, n->u.bin.b, env, depth));
            set_index(c, o, i, r);
            return r;
        }
        JValue *slot = resolve_lvalue(c, lhs, env, depth);
        if (!slot) return jv_undef();
        int opc = OPS[oi][1] ? (200 + OPS[oi][0]) : (int)(unsigned char)OPS[oi][0];
        *slot = binop(c, opc, *slot, eval(c, n->u.bin.b, env, depth));
        return *slot;
    }

    case N_ARRAY: {
        JValue a = arr_new(c, n->u.arr.n + 1);
        for (int i = 0; i < n->u.arr.n; i++) {
            Node *it = n->u.arr.items[i];
            if (it->kind == N_SPREAD) {
                JValue sv = eval(c, it->u.bin.a, env, depth);
                if (sv.kind == JV_ARR && sv.v.o) {
                    Arr *ar = as_arr(sv);
                    for (int k = 0; k < ar->n; k++) if (!arr_push(c, as_arr(a), ar->v[k])) return jv_undef();
                } else if (sv.kind == JV_STR && sv.v.s) {
                    for (int k = 0; k < sv.v.s->len; k++)
                        if (!arr_push(c, as_arr(a), jv_str(js_strn(c, &sv.v.s->s[k], 1)))) return jv_undef();
                }
                continue;
            }
            JValue x = eval(c, it, env, depth);
            if (c->err) return jv_undef();
            if (!arr_push(c, as_arr(a), x)) return jv_undef();
        }
        return a;
    }
    case N_OBJECT: {
        JObj *o = new_obj(c);
        JValue v; v.kind = JV_OBJ; v.v.o = o;
        for (int i = 0; i < n->u.obj.n; i++) {
            PropDef *pd = &n->u.obj.props[i];
            if (pd->kind == 4) {
                JValue sv = eval(c, pd->val, env, depth);
                if (sv.kind == JV_OBJ && sv.v.o) {
                    for (int k = 0; k < sv.v.o->n; k++)
                        obj_set(c, o, sv.v.o->p[k].key, sv.v.o->p[k].v);
                } else if (sv.kind == JV_ARR && sv.v.o) {
                    Arr *ar = as_arr(sv);
                    for (int k = 0; k < ar->n; k++) {
                        char ib[16]; int q = 0; long long num = k; char tmp[16]; int tn = 0;
                        if (num == 0) tmp[tn++] = '0';
                        while (num > 0) { tmp[tn++] = (char)('0' + num % 10); num /= 10; }
                        while (tn > 0) ib[q++] = tmp[--tn];
                        ib[q] = 0;
                        JStr *ks = js_str(c, ib);
                        if (ks) obj_set(c, o, ks->s, ar->v[k]);
                    }
                }
                continue;
            }
            char *k = pd->computed
                    ? js_val_to_str(c, eval(c, pd->keyexpr, env, depth))->s
                    : pd->key;
            JValue pv = eval(c, pd->val, env, depth);
            if (k && (pd->kind == 2 || pd->kind == 3)) {
                Prop *p = obj_own(o, k);
                if (!p) p = obj_set(c, o, k, jv_undef());
                if (p) {
                    if (pd->kind == 2) { p->getter = pv; p->has_get = 1; }
                    else { p->setter = pv; p->has_set = 1; }
                }
            } else obj_set(c, o, k, pv);
        }
        return v;
    }
    case N_FUNC: {
        return js_make_fn(c, n, env);
    }

    case N_AWAIT: {
        JValue v = eval(c, n->u.bin.a, env, depth);
        for (int tries = 0; tries < 8 && v.kind == JV_OBJ && v.v.o &&
             v.v.o->kind == JOBJ_PROMISE && v.v.o->pstate == 0; tries++) {
            js_drain_microtasks(c);
            if (c->err) return jv_undef();
            if (v.kind == JV_OBJ && v.v.o && v.v.o->kind == JOBJ_PROMISE && v.v.o->pstate == 0) {
                js_timers_fire(c);
                js_drain_microtasks(c);
            }
            if (c->err) return jv_undef();
        }
        if (v.kind == JV_OBJ && v.v.o && v.v.o->kind == JOBJ_PROMISE) {
            if (v.v.o->pstate == 1) return v.v.o->pvalue;
            if (v.v.o->pstate == 2) {
                g_flow.ret = v.v.o->pvalue;
                g_flow.done = 4;
                return jv_undef();
            }
            if (v.v.o->pstate == 0) return jv_undef();
        }
        return v;
    }

    case N_CLASS: {
        Node *ctornode = 0;
        for (int i = 0; i < n->u.cls.nmethods; i++)
            if (n->u.cls.methods[i].kind == 1) { ctornode = n->u.cls.methods[i].fn; break; }
        env_capture(env);
        Node *wrap = js_node(c, N_FUNC);
        if (!wrap) return jv_undef();
        wrap->u.fn.name = n->u.cls.name ? n->u.cls.name : "";
        wrap->u.fn.is_async = ctornode ? ctornode->u.fn.is_async : 0;
        if (ctornode) wrap->u.fn.params = ctornode->u.fn.params;
        Node *body = js_node(c, N_BLOCK);
        if (!body) return jv_undef();
        NodeList items = {0,0,0};
        for (int i = 0; i < n->u.cls.nmethods; i++) {
            ClassMethod *m = &n->u.cls.methods[i];
            if ((m->kind & 7) == 5 && !(m->kind & 8)) {
                Node *th = js_node(c, N_THIS);
                Node *mem = js_node(c, N_MEMBER);
                Node *ass = js_node(c, N_ASSIGN);
                if (!th || !mem || !ass) break;
                mem->u.member.obj = th; mem->u.member.name = m->name;
                ass->u.bin.op = 0; ass->u.bin.a = mem; ass->u.bin.b = m->fn;
                js_list_push(c, &items, ass);
            }
        }
        if (ctornode && ctornode->u.fn.body && ctornode->u.fn.body->kind == N_BLOCK) {
            for (int i = 0; i < ctornode->u.fn.body->u.arr.n; i++)
                js_list_push(c, &items, ctornode->u.fn.body->u.arr.items[i]);
        }
        body->u.arr.items = items.v; body->u.arr.n = items.n;
        wrap->u.fn.body = body;
        JFn *ctor = (JFn *)js_alloc(c, sizeof(JFn));
        if (!ctor) return jv_undef();
        memset(ctor, 0, sizeof(*ctor));
        ctor->decl = wrap; ctor->env = env; ctor->is_async = wrap->u.fn.is_async;
        JObj *proto = fn_proto(c, ctor);
        if (n->u.cls.super) {
            JValue sv = eval(c, n->u.cls.super, env, depth);
            if (sv.kind == JV_FUN && sv.v.f) {
                ctor->super_ctor = sv;
                JObj *sp = fn_proto(c, sv.v.f);
                if (proto && sp) proto->proto = sp;
                if (!ctor->props) ctor->props = new_obj(c);
                if (ctor->props) {
                    if (!sv.v.f->props) sv.v.f->props = new_obj(c);
                    if (sv.v.f->props) ctor->props->proto = sv.v.f->props;
                }
            }
        }
        for (int i = 0; i < n->u.cls.nmethods; i++) {
            ClassMethod *m = &n->u.cls.methods[i];
            int k = m->kind;
            if ((k & 7) == 5) {   /* class field */
                if (k & 8) {      /* static field */
                    JValue v = eval(c, m->fn, env, depth);
                    if (!ctor->props) ctor->props = new_obj(c);
                    if (ctor->props) obj_set(c, ctor->props, m->name, v);
                }
                continue;
            }
            int base = k & 3;
            int is_static = (k & 8) ? 1 : 0;
            if (base == 1) continue;   /* constructor handled above */
            JValue fv = eval(c, m->fn, env, depth);
            if (fv.kind == JV_FUN && fv.v.f) fv.v.f->super_ctor = ctor->super_ctor;
            if (is_static) {
                if (!ctor->props) ctor->props = new_obj(c);
                if (!ctor->props) continue;
                if (base == 2 || base == 3) {
                    Prop *p = obj_own(ctor->props, m->name);
                    if (!p) p = obj_set(c, ctor->props, m->name, jv_undef());
                    if (p) { if (base == 2) { p->getter = fv; p->has_get = 1; } else { p->setter = fv; p->has_set = 1; } }
                } else obj_set(c, ctor->props, m->name, fv);
            } else if (proto) {
                if (base == 2 || base == 3) {
                    Prop *p = obj_own(proto, m->name);
                    if (!p) p = obj_set(c, proto, m->name, jv_undef());
                    if (p) { if (base == 2) { p->getter = fv; p->has_get = 1; } else { p->setter = fv; p->has_set = 1; } }
                } else obj_set(c, proto, m->name, fv);
            }
        }
        JValue r; r.kind = JV_FUN; r.v.f = ctor;
        return r;
    }

    case N_NEW: {
        Node *cal = n->u.call.callee;
        JValue *args = 0;
        int na = eval_arglist(c, n, env, depth, &args);
        if (g_flow.done == 4) return jv_undef();
        if (cal->kind == N_IDENT) {
            const char *nm = cal->u.str;
            static char pbuf[32];
            const char *known[] = {"Promise","Error","TypeError","RangeError","SyntaxError",
                                   "Map","Set","WeakMap","WeakSet","Date","RegExp",
                                   "Array","Object","Number","String","Boolean","XMLHttpRequest",0};
            for (int i = 0; known[i]; i++)
                if (js_lex_eq(known[i], nm, (int)strlen(nm)) && (int)strlen(known[i]) == (int)strlen(nm)) {
                    int o=0; pbuf[o++]='n'; pbuf[o++]='e'; pbuf[o++]='w'; pbuf[o++]=' ';
                    for (int k=0; nm[k] && o<30; k++) pbuf[o++]=nm[k]; pbuf[o]=0;
                    return js_builtin(c, pbuf, args, na);
                }
        }
        JValue callee = eval(c, cal, env, depth);
        if (callee.kind != JV_FUN || !callee.v.f) { js_err(c, "not a constructor", 0); return jv_undef(); }
        JObj *inst = new_obj(c);
        if (!inst) return jv_undef();
        inst->proto = fn_proto(c, callee.v.f);
        JValue iv = jv_obj(inst);
        JValue r = call_fn_this(c, callee.v.f, args, na, depth, iv);
        if (r.kind == JV_OBJ || r.kind == JV_ARR || r.kind == JV_FUN) return r;
        return iv;
    }

    case N_CALL: {
        Node *cal = n->u.call.callee;

        if (cal->kind == N_MEMBER && cal->u.member.optional) {
            JValue recv = eval(c, cal->u.member.obj, env, depth);
            if (recv.kind == JV_NULL || recv.kind == JV_UNDEF) return jv_undef();
            JValue *oargs = 0;
            int ona = eval_arglist(c, n, env, depth, &oargs);
            const char *opath = js_path_of(c, cal);
            if (opath) return js_builtin(c, opath, oargs, ona);
            JValue r = js_method(c, recv, cal->u.member.name, oargs, ona);
            JValue fv = get_member(c, recv, cal->u.member.name);
            if (fv.kind == JV_FUN && fv.v.f) return call_fn_this(c, fv.v.f, oargs, ona, depth, recv);
            return r;
        }
        if (n->u.call.optional && cal->kind != N_MEMBER) {
            JValue fv = eval(c, cal, env, depth);
            if (fv.kind == JV_NULL || fv.kind == JV_UNDEF) return jv_undef();
            JValue *oargs = 0;
            int ona = eval_arglist(c, n, env, depth, &oargs);
            if (fv.kind != JV_FUN || !fv.v.f) return jv_undef();
            return call_fn_this(c, fv.v.f, oargs, ona, depth, jv_undef());
        }

        JValue *args = 0;
        int na = eval_arglist(c, n, env, depth, &args);
        if (g_flow.done == 4) return jv_undef();

        const char *path = js_path_of(c, cal);
        if (path) return js_builtin(c, path, args, na);

        if (cal->kind == N_MEMBER && cal->u.member.obj->kind == N_IDENT &&
            cal->u.member.obj->u.str && cal->u.member.obj->u.str[5] == 0 &&
            js_lex_eq("super", cal->u.member.obj->u.str, 5)) {
            Prop *sp = env_find(env, "super", 5);
            if (sp && sp->v.kind == JV_FUN && sp->v.v.f && sp->v.v.f->native_id == 101 &&
                sp->v.v.f->native_data.kind == JV_OBJ && sp->v.v.f->native_data.v.o) {
                JObj *ss = sp->v.v.f->native_data.v.o;
                Prop *fp = obj_get(ss, "fn");
                Prop *tp = obj_get(ss, "this");
                if (fp && fp->v.kind == JV_FUN && fp->v.v.f) {
                    JObj *sproto = fn_proto(c, fp->v.v.f);
                    Prop *mp = obj_get(sproto, cal->u.member.name);
                    if (mp && mp->v.kind == JV_FUN && mp->v.v.f)
                        return call_fn_this(c, mp->v.v.f, args, na, depth, tp ? tp->v : jv_undef());
                }
            }
            return jv_undef();
        }

         
        if (cal->kind == N_MEMBER) {
            JValue recv = eval(c, cal->u.member.obj, env, depth);
            if (n->u.call.optional && (recv.kind == JV_NULL || recv.kind == JV_UNDEF)) return jv_undef();
            JValue r = js_method(c, recv, cal->u.member.name, args, na);
            JValue fv = get_member(c, recv, cal->u.member.name);
            if (n->u.call.optional && (fv.kind == JV_NULL || fv.kind == JV_UNDEF)) return jv_undef();
            if (fv.kind == JV_FUN && fv.v.f) return call_fn_this(c, fv.v.f, args, na, depth, recv);
            return r;
        }

        JValue fv = eval(c, cal, env, depth);
        if (fv.kind != JV_FUN || !fv.v.f) { js_err(c, "not a function", 0); return jv_undef(); }
        return call_fn_this(c, fv.v.f, args, na, depth, jv_undef());
    }

    case N_MEMBER: {
        JValue o = eval(c, n->u.member.obj, env, depth);
        if (n->u.member.optional && (o.kind == JV_NULL || o.kind == JV_UNDEF)) return jv_undef();
        return get_member(c, o, n->u.member.name);
    }
    case N_INDEX: {
        JValue o = eval(c, n->u.index.obj, env, depth);
        if (n->u.index.optional && (o.kind == JV_NULL || o.kind == JV_UNDEF)) return jv_undef();
        JValue i = eval(c, n->u.index.idx, env, depth);
        return index_of(c, o, i);
    }

    /* ---- statements ---- */
    case N_EMPTY: return jv_undef();

    case N_BLOCK: case N_PROGRAM: {
        JEnv *benv = env;
        int made = 0;
        if (n->kind == N_BLOCK && !n->no_scope) {
            benv = env_new(c, env);
            if (!benv) return jv_undef();
            made = 1;
            js_hoist_block(c, n, benv);
        } else if (n->kind == N_PROGRAM) {
            js_hoist_vars(c, n, env_fn_scope(env));
            js_hoist_block(c, n, env);
        }
        for (int i = 0; i < n->u.arr.n; i++) {
            eval(c, n->u.arr.items[i], benv, depth);
            if (g_flow.done) break;
        }
        if (made) env_release(c, benv);
        return jv_undef();
    }
    case N_VAR: {
        int dk = n->u.var.decl_kind;
        if (dk == 3) return jv_undef();      /* hoisted function declaration */
        JEnv *target = (dk == 0) ? env_fn_scope(env) : env;
        if (n->u.var.init) {
            JValue v = eval(c, n->u.var.init, env, depth);
            if (g_flow.done == 4) return jv_undef();
            if (n->u.var.pat) {
                if (dk == 0) bind_pattern(c, target, n->u.var.pat, v, 0, 1, depth);
                else bind_pattern(c, target, n->u.var.pat, v, dk == 2, 0, depth);
            } else if (dk == 0) env_set(c, target, n->u.var.name, v);
            else env_declare(c, target, n->u.var.name, v);
        } else if (dk != 0) {
            if (n->u.var.pat) bind_pattern(c, target, n->u.var.pat, jv_undef(), dk == 2, 0, depth);
            else env_declare(c, target, n->u.var.name, jv_undef());
        }
        return jv_undef();
    }
    case N_EXPRSTMT: return eval(c, n->u.bin.a, env, depth);
    case N_IF: {
        if (js_truthy(eval(c, n->u.ifn.cond, env, depth))) eval(c, n->u.ifn.then, env, depth);
        else if (n->u.ifn.els) eval(c, n->u.ifn.els, env, depth);
        return jv_undef();
    }
    case N_WHILE: {
        const char *my_labels[16]; int my_n = js_loop_save_labels(my_labels);
        while (js_truthy(eval(c, n->u.whilen.test, env, depth))) {
            if (g_flow.done) break;
            g_loop_label_n = 0;
            eval(c, n->u.whilen.body, env, depth);
            js_loop_restore_labels(my_labels, my_n);
            if (g_flow.done == 3 || g_flow.done == 4) break;
            if (g_flow.done == 1 || g_flow.done == 2) {
                if (g_flow.label && !js_label_on(my_labels, my_n, g_flow.label)) break;
                int brk = g_flow.done == 1;
                g_flow.done = 0; g_flow.label = 0;
                if (brk) break;
            }
        }
        return jv_undef();
    }
    case N_DOWHILE: {
        const char *my_labels[16]; int my_n = js_loop_save_labels(my_labels);
        do {
            g_loop_label_n = 0;
            eval(c, n->u.dowhile.body, env, depth);
            js_loop_restore_labels(my_labels, my_n);
            if (g_flow.done == 3 || g_flow.done == 4) break;
            if (g_flow.done == 1 || g_flow.done == 2) {
                if (g_flow.label && !js_label_on(my_labels, my_n, g_flow.label)) break;
                int brk = g_flow.done == 1;
                g_flow.done = 0; g_flow.label = 0;
                if (brk) break;
            }
        } while (js_truthy(eval(c, n->u.dowhile.test, env, depth)));
        return jv_undef();
    }
    case N_FOR: {
        Node *init = n->u.forn.init;
        int lexical = 0;
        if (init && init->kind == N_BLOCK)
            for (int i = 0; i < init->u.arr.n; i++)
                if (init->u.arr.items[i] && init->u.arr.items[i]->kind == N_VAR) {
                    int dk = init->u.arr.items[i]->u.var.decl_kind;
                    if (dk == 1 || dk == 2) lexical = 1;
                }
        JEnv *lenv = 0; JEnv *base = env;
        if (lexical) {
            lenv = env_new(c, env); if (!lenv) return jv_undef();
            env_declare(c, lenv, "this", env_find(env, "this", 4) ? env_find(env, "this", 4)->v : jv_undef());
            base = lenv;
        }
        if (init) eval(c, init, base, depth);
        if (g_flow.done) { if (lenv) env_release(c, lenv); return jv_undef(); }
        const char *my_labels[16]; int my_n = js_loop_save_labels(my_labels);
        for (;;) {
            if (n->u.forn.test && !js_truthy(eval(c, n->u.forn.test, base, depth))) break;
            if (g_flow.done) break;
            JEnv *iter = base; int made = 0;
            if (lexical) {
                iter = env_new(c, base); if (!iter) break;
                made = 1;
                for (int i = 0; i < init->u.arr.n; i++) {
                    Node *d = init->u.arr.items[i];
                    if (!d || d->kind != N_VAR) continue;
                    if (d->u.var.pat) js_pattern_copy(c, d->u.var.pat, base, iter, 1, depth);
                    else {
                        Prop *p = env_find_here(base, d->u.var.name, (int)strlen(d->u.var.name));
                        env_declare(c, iter, d->u.var.name, p ? p->v : jv_undef());
                    }
                }
            }
            g_loop_label_n = 0;
            eval(c, n->u.forn.body, iter, depth);
            js_loop_restore_labels(my_labels, my_n);
            int done = g_flow.done;
            if (lexical && made) {
                for (int i = 0; i < init->u.arr.n; i++) {
                    Node *d = init->u.arr.items[i];
                    if (!d || d->kind != N_VAR) continue;
                    if (d->u.var.pat) js_pattern_copy(c, d->u.var.pat, base, iter, 0, depth);
                    else {
                        Prop *p = env_find_here(iter, d->u.var.name, (int)strlen(d->u.var.name));
                        if (p) env_declare(c, base, d->u.var.name, p->v);
                    }
                }
                env_release(c, iter);
            }
            if (done == 3 || done == 4) break;
            if (done == 1 || done == 2) {
                if (g_flow.label && !js_label_on(my_labels, my_n, g_flow.label)) break;
                int brk = done == 1;
                g_flow.done = 0; g_flow.label = 0;
                if (brk) break;
            }
            if (n->u.forn.update) eval(c, n->u.forn.update, base, depth);
            if (g_flow.done) break;
        }
        if (lenv) env_release(c, lenv);
        return jv_undef();
    }
    case N_FOROF: {
        JValue coll = eval(c, n->u.forof.right, env, depth);
        if (g_flow.done == 4) return jv_undef();
        int isof = js_lex_eq("of", n->u.forof.kind, 2);
        int count = 0;
        if (isof) {
            if (coll.kind == JV_ARR && coll.v.o) count = as_arr(coll)->n;
            else if (coll.kind == JV_STR && coll.v.s) count = coll.v.s->len;
            else if (coll.kind == JV_OBJ && coll.v.o) {
                if (coll.v.o->kind == JOBJ_MAP) count = coll.v.o->nent / 2;
                else if (coll.v.o->kind == JOBJ_SET) count = coll.v.o->nent;
            }
        } else {
            if (coll.kind == JV_OBJ && coll.v.o) count = coll.v.o->n;
            else if (coll.kind == JV_ARR && coll.v.o) count = as_arr(coll)->n;
        }
        const char *my_labels[16]; int my_n = js_loop_save_labels(my_labels);
        for (int i = 0; i < count; i++) {
            JValue item = jv_undef();
            if (isof) {
                if (coll.kind == JV_OBJ && coll.v.o && coll.v.o->kind == JOBJ_MAP) {
                    item = arr_new(c, 2);
                    arr_push(c, as_arr(item), coll.v.o->ent[i * 2]);
                    arr_push(c, as_arr(item), coll.v.o->ent[i * 2 + 1]);
                } else if (coll.kind == JV_OBJ && coll.v.o && coll.v.o->kind == JOBJ_SET) {
                    item = coll.v.o->ent[i];
                } else item = index_of(c, coll, jv_num((long long)i * JS_SCALE));
            } else {
                if (coll.kind == JV_OBJ && coll.v.o)
                    item = jv_str(js_str(c, coll.v.o->p[i].key));
                else item = jv_num((long long)i * JS_SCALE);
            }
            Node *lt = n->u.forof.left;
            int dk = n->u.forof.decl;
            JEnv *ienv = env; int made = 0;
            if (dk == 1 || dk == 2) {
                ienv = env_new(c, env);
                if (!ienv) break;
                made = 1;
                bind_pattern(c, ienv, lt, item, dk == 2, 0, depth);
            } else if (dk == 0) {
                JEnv *fe = env_fn_scope(env);
                if (lt->kind == N_IDENT) env_set(c, fe, lt->u.str, item);
                else bind_pattern(c, fe, lt, item, 0, 1, depth);
            } else {
                if (lt->kind == N_IDENT) env_assign(c, env, lt->u.str, item);
                else bind_pattern(c, env, lt, item, 0, 1, depth);
            }
            if (g_flow.done == 4) { if (made) env_release(c, ienv); break; }
            g_loop_label_n = 0;
            eval(c, n->u.forof.body, ienv, depth);
            js_loop_restore_labels(my_labels, my_n);
            if (made) env_release(c, ienv);
            if (g_flow.done == 3 || g_flow.done == 4) break;
            if (g_flow.done == 1 || g_flow.done == 2) {
                if (g_flow.label && !js_label_on(my_labels, my_n, g_flow.label)) break;
                int brk = g_flow.done == 1;
                g_flow.done = 0; g_flow.label = 0;
                if (brk) break;
            }
        }
        return jv_undef();
    }
    case N_BREAK:    g_flow.done = 1; g_flow.label = n->label; return jv_undef();
    case N_CONT:     g_flow.done = 2; g_flow.label = n->label; return jv_undef();
    case N_RET: {
        JValue v = n->u.ret.arg ? eval(c, n->u.ret.arg, env, depth) : jv_undef();
        if (g_flow.done == 4) return jv_undef();
        g_flow.ret = v;
        g_flow.done = 3;
        g_flow.label = 0;
        return v;
    }
    case N_THROW: {
        JValue tv = n->u.ret.arg ? eval(c, n->u.ret.arg, env, depth) : jv_undef();
        if (g_flow.done != 4) { g_flow.ret = tv; g_flow.done = 4; g_flow.label = 0; }
        return jv_undef();
    }
    case N_LABEL: {
        int pushed = 0;
        if (g_loop_label_n < 16 && js_label_chain_is_loop(n->u.labeled.body)) {
            g_loop_labels[g_loop_label_n++] = n->label;
            pushed = 1;
        }
        int save_n = g_loop_label_n;
        eval(c, n->u.labeled.body, env, depth);
        if (pushed) g_loop_label_n = save_n - 1;
        if (g_flow.done == 1 && g_flow.label && strcmp(g_flow.label, n->label) == 0) {
            g_flow.done = 0; g_flow.label = 0;
        }
        return jv_undef();
    }
    case N_TRY: {
        int end = 0; JValue val = jv_undef(); char *lbl = 0;
        g_flow.done = 0; g_flow.ret = jv_undef(); g_flow.label = 0;
        eval(c, n->u.trycatch.trys, env, depth);
        end = g_flow.done; val = g_flow.ret; lbl = g_flow.label;
        if (end == 4 && n->u.trycatch.catchbody) {
            JEnv *cenv = env_new(c, env);
            if (cenv) {
                if (n->u.trycatch.param && n->u.trycatch.param[0])
                    env_set(c, cenv, n->u.trycatch.param, val);
                g_flow.done = 0; g_flow.ret = jv_undef(); g_flow.label = 0;
                eval(c, n->u.trycatch.catchbody, cenv, depth);
                end = g_flow.done; val = g_flow.ret; lbl = g_flow.label;
                env_release(c, cenv);
            } else { end = 4; }
        }
        if (n->u.trycatch.finally_body) {
            int pend = end; JValue pval = val; char *plbl = lbl;
            g_flow.done = 0; g_flow.ret = jv_undef(); g_flow.label = 0;
            eval(c, n->u.trycatch.finally_body, env, depth);
            if (g_flow.done) { end = g_flow.done; val = g_flow.ret; lbl = g_flow.label; }
            else { end = pend; val = pval; lbl = plbl; }
        }
        g_flow.done = end;
        g_flow.ret = end ? val : jv_undef();
        g_flow.label = end ? lbl : 0;
        return jv_undef();
    }
    default: return jv_undef();
    }
}

 
static JValue call_value(MystiJSCtx *c, JValue v, JValue *args, int nargs) {
    if (v.kind != JV_FUN || !v.v.f) return jv_undef();
    return call_fn(c, v.v.f, args, nargs, 1);
}

 
static JValue doc_handler(MystiJSCtx *c, const char *name) {
    Prop *p = c->doc ? obj_get(c->doc, name) : 0;
    return p ? p->v : jv_undef();
}

static void js_queue_microtask(MystiJSCtx *c, JsMicrotask *m) {
    if (!m) return;
    m->next = 0;
    if (c->mt_tail) c->mt_tail->next = m; else c->mt_head = m;
    c->mt_tail = m;
}

static void js_queue_call(MystiJSCtx *c, JValue fn, JValue thisv, JValue *args, int nargs) {
    JsMicrotask *m = (JsMicrotask *)js_alloc(c, sizeof(JsMicrotask));
    if (!m) return;
    memset(m, 0, sizeof(*m));
    m->kind = 0; m->fn = fn; m->thisv = thisv; m->nargs = nargs;
    if (nargs > 0) {
        m->args = (JValue *)js_alloc(c, (size_t)nargs * sizeof(JValue));
        if (!m->args) return;
        for (int i = 0; i < nargs; i++) m->args[i] = args[i];
    }
    js_queue_microtask(c, m);
}

static void js_queue_reaction(MystiJSCtx *c, JObj *p, JReaction *r, int rejected) {
    JsMicrotask *m = (JsMicrotask *)js_alloc(c, sizeof(JsMicrotask));
    if (!m) return;
    memset(m, 0, sizeof(*m));
    m->kind = 1; m->promise = p; m->reaction = r; m->rejected = rejected;
    js_queue_microtask(c, m);
}

static JObj *new_promise(MystiJSCtx *c) {
    JObj *o = new_obj(c);
    if (o) { o->kind = JOBJ_PROMISE; o->pstate = 0; }
    return o;
}

static void promise_attach(MystiJSCtx *c, JObj *p, JValue ok, JValue err, JObj *result) {
    if (!p || p->kind != JOBJ_PROMISE) return;
    JReaction *r = (JReaction *)js_alloc(c, sizeof(JReaction));
    if (!r) return;
    r->on_ok = ok; r->on_err = err; r->result = result; r->next = 0;
    if (p->pstate == 1) js_queue_reaction(c, p, r, 0);
    else if (p->pstate == 2) js_queue_reaction(c, p, r, 1);
    else {
        if (p->rt) p->rt->next = r; else p->rh = r;
        p->rt = r;
    }
}

static void promise_flush(MystiJSCtx *c, JObj *p, int rejected) {
    for (JReaction *r = p->rh; r; r = r->next) js_queue_reaction(c, p, r, rejected);
    p->rh = p->rt = 0;
}

static void promise_fulfill(MystiJSCtx *c, JObj *p, JValue v) {
    if (!p || p->kind != JOBJ_PROMISE || p->pstate) return;
    p->pstate = 1; p->pvalue = v;
    promise_flush(c, p, 0);
}

static void promise_reject(MystiJSCtx *c, JObj *p, JValue v) {
    if (!p || p->kind != JOBJ_PROMISE || p->pstate) return;
    p->pstate = 2; p->pvalue = v;
    promise_flush(c, p, 1);
}

static void promise_resolve_value(MystiJSCtx *c, JObj *p, JValue v) {
    if (!p || p->kind != JOBJ_PROMISE || p->pstate) return;
    if (v.kind == JV_OBJ && v.v.o && v.v.o->kind == JOBJ_PROMISE) {
        JObj *q = v.v.o;
        if (q == p) { promise_reject(c, p, jv_str(js_str(c, "TypeError: promise cycle"))); return; }
        if (q->pstate == 1) { promise_resolve_value(c, p, q->pvalue); return; }
        if (q->pstate == 2) { promise_reject(c, p, q->pvalue); return; }
        promise_attach(c, q, mk_native(c, 1, jv_obj(p)), mk_native(c, 2, jv_obj(p)), 0);
        return;
    }
    if (v.kind == JV_OBJ || v.kind == JV_FUN) {
        JValue thenv = get_member(c, v, "then");
        if (g_flow.done == 4) {
            JValue thrown = g_flow.ret;
            g_flow.done = 0; g_flow.ret = jv_undef(); g_flow.label = 0;
            promise_reject(c, p, thrown);
            return;
        }
        if (thenv.kind == JV_FUN && thenv.v.f) {
            JObj *st = new_obj(c);
            if (st) {
                obj_set(c, st, "p", jv_obj(p));
                obj_set(c, st, "thenfn", thenv);
                obj_set(c, st, "thenable", v);
                js_queue_call(c, mk_native(c, 11, jv_obj(st)), v, 0, 0);
                return;
            }
        }
    }
    promise_fulfill(c, p, v);
}

static JValue promise_then(MystiJSCtx *c, JObj *p, JValue ok, JValue err) {
    JObj *res = new_promise(c);
    if (!res) return jv_undef();
    promise_attach(c, p, ok, err, res);
    return jv_obj(res);
}

static JValue promise_resolved(MystiJSCtx *c, JValue v) {
    JObj *p = new_promise(c);
    if (!p) return jv_undef();
    promise_resolve_value(c, p, v);
    return jv_obj(p);
}

static JValue promise_rejected(MystiJSCtx *c, JValue v) {
    JObj *p = new_promise(c);
    if (!p) return jv_undef();
    promise_reject(c, p, v);
    return jv_obj(p);
}

static JValue promise_to_array(MystiJSCtx *c, JValue iterable) {
    if (iterable.kind == JV_ARR) return iterable;
    if (iterable.kind == JV_STR && iterable.v.s) {
        JValue out = arr_new(c, iterable.v.s->len);
        for (int i = 0; i < iterable.v.s->len; i++)
            arr_push(c, as_arr(out), jv_str(js_strn(c, &iterable.v.s->s[i], 1)));
        return out;
    }
    if (iterable.kind == JV_OBJ && iterable.v.o) {
        JObj *o = iterable.v.o;
        if (o->kind == JOBJ_SET) {
            JValue out = arr_new(c, o->nent);
            for (int i = 0; i < o->nent; i++) arr_push(c, as_arr(out), o->ent[i]);
            return out;
        }
        if (o->kind == JOBJ_MAP) {
            JValue out = arr_new(c, o->nent / 2);
            for (int i = 0; i + 1 < o->nent; i += 2) {
                JValue pair = arr_new(c, 2);
                arr_push(c, as_arr(pair), o->ent[i]);
                arr_push(c, as_arr(pair), o->ent[i + 1]);
                arr_push(c, as_arr(out), pair);
            }
            return out;
        }
        Prop *lp = obj_get(o, "length");
        if (lp) {
            int len = (int)(js_to_num(c, lp->v) / JS_SCALE);
            JValue out = arr_new(c, len > 0 ? len : 4);
            for (int i = 0; i < len; i++) {
                char ib[24]; int p2 = 0; int x = i; char t[24]; int tn = 0;
                if (!x) ib[p2++] = '0';
                while (x) { t[tn++] = (char)('0' + x % 10); x /= 10; }
                while (tn) ib[p2++] = t[--tn];
                ib[p2] = 0;
                arr_push(c, as_arr(out), get_member(c, iterable, ib));
            }
            return out;
        }
    }
    return jv_undef();
}

static JValue promise_all_array(MystiJSCtx *c, JValue iterable, int settled) {
    JValue result = jv_undef();
    JObj *rp = new_promise(c);
    if (!rp) return result;
    result = jv_obj(rp);
    JValue arr = promise_to_array(c, iterable);
    if (arr.kind != JV_ARR) {
        promise_reject(c, rp, jv_str(js_str(c, "TypeError: not iterable")));
        return result;
    }
    int n = as_arr(arr)->n;
    JValue values = arr_new(c, n > 0 ? n : 4);
    Arr *va = as_arr(values);
    for (int i = 0; i < n; i++) arr_push(c, va, jv_undef());
    JObj *st = new_obj(c);
    if (!st) return result;
    obj_set(c, st, "result", result);
    obj_set(c, st, "values", values);
    obj_set(c, st, "remaining", jv_num((long long)n * JS_SCALE));
    obj_set(c, st, "settled", jv_bool(settled));
    long long rem = n;
    for (int i = 0; i < n; i++) {
        JValue item = as_arr(arr)->v[i];
        JValue pi = promise_resolved(c, item);
        JObj *po = (pi.kind == JV_OBJ && pi.v.o && pi.v.o->kind == JOBJ_PROMISE) ? pi.v.o : 0;
        if (po && po->pstate == 1) {
            JValue stored = po->pvalue;
            if (settled) {
                JObj *w = new_obj(c);
                if (w) { obj_set(c, w, "status", jv_str(js_str(c, "fulfilled"))); obj_set(c, w, "value", po->pvalue); stored = jv_obj(w); }
            }
            va->v[i] = stored;
            rem--;
        } else if (po && po->pstate == 2) {
            if (!settled) { promise_reject(c, rp, po->pvalue); return result; }
            JObj *w = new_obj(c);
            if (w) { obj_set(c, w, "status", jv_str(js_str(c, "rejected"))); obj_set(c, w, "reason", po->pvalue); va->v[i] = jv_obj(w); }
            rem--;
        } else if (po) {
            JObj *e = new_obj(c);
            if (!e) break;
            obj_set(c, e, "state", jv_obj(st));
            obj_set(c, e, "index", jv_num((long long)i * JS_SCALE));
            promise_attach(c, po, mk_native(c, 3, jv_obj(e)), mk_native(c, 4, jv_obj(e)), 0);
        } else {
            va->v[i] = item;
            rem--;
        }
    }
    if (rem <= 0) promise_resolve_value(c, rp, values);
    else obj_set(c, st, "remaining", jv_num(rem * JS_SCALE));
    return result;
}

static JValue promise_race_array(MystiJSCtx *c, JValue iterable) {
    JObj *rp = new_promise(c);
    if (!rp) return jv_undef();
    JValue result = jv_obj(rp);
    JValue arr = promise_to_array(c, iterable);
    if (arr.kind != JV_ARR) { promise_reject(c, rp, jv_str(js_str(c, "TypeError: not iterable"))); return result; }
    int n = as_arr(arr)->n;
    for (int i = 0; i < n; i++) {
        JValue item = as_arr(arr)->v[i];
        JValue pi = promise_resolved(c, item);
        if (pi.kind == JV_OBJ && pi.v.o && pi.v.o->kind == JOBJ_PROMISE)
            promise_attach(c, pi.v.o, mk_native(c, 1, result), mk_native(c, 2, result), 0);
    }
    return result;
}

static JValue promise_any_array(MystiJSCtx *c, JValue iterable) {
    JObj *rp = new_promise(c);
    if (!rp) return jv_undef();
    JValue result = jv_obj(rp);
    JValue arr = promise_to_array(c, iterable);
    if (arr.kind != JV_ARR) { promise_reject(c, rp, jv_str(js_str(c, "TypeError: not iterable"))); return result; }
    int n = as_arr(arr)->n;
    if (n == 0) {
        promise_reject(c, rp, jv_str(js_str(c, "AggregateError: no promises")));
        return result;
    }
    JValue errors = arr_new(c, n);
    Arr *ea = as_arr(errors);
    for (int i = 0; i < n; i++) arr_push(c, ea, jv_undef());
    JObj *st = new_obj(c);
    if (!st) return result;
    obj_set(c, st, "result", result);
    obj_set(c, st, "errors", errors);
    obj_set(c, st, "remaining", jv_num((long long)n * JS_SCALE));
    long long rem = n;
    for (int i = 0; i < n; i++) {
        JValue item = as_arr(arr)->v[i];
        JValue pi = promise_resolved(c, item);
        JObj *po = (pi.kind == JV_OBJ && pi.v.o && pi.v.o->kind == JOBJ_PROMISE) ? pi.v.o : 0;
        if (po) {
            JObj *e = new_obj(c);
            if (!e) break;
            obj_set(c, e, "state", jv_obj(st));
            obj_set(c, e, "index", jv_num((long long)i * JS_SCALE));
            promise_attach(c, po, mk_native(c, 9, jv_obj(e)), mk_native(c, 10, jv_obj(e)), 0);
        }
    }
    (void)rem;
    return result;
}

static JValue native_call(MystiJSCtx *c, JFn *f, JValue *args, int nargs, JValue thisv) {
    int id = f->native_id;
    JValue a0 = nargs > 0 ? args[0] : jv_undef();
    JValue data = f->native_data;
    if (id == 50) {   /* generic prototype method: dispatch by name from native_data */
        if (data.kind == JV_STR && data.v.s) return js_method(c, thisv, data.v.s->s, args, nargs);
        return jv_undef();
    }
    if (id == 1) {   /* resolve(thenable) with data = promise */
        if (data.kind == JV_OBJ && data.v.o && data.v.o->kind == JOBJ_PROMISE)
            promise_resolve_value(c, data.v.o, a0);
        return jv_undef();
    }
    if (id == 2) {   /* reject with data = promise */
        if (data.kind == JV_OBJ && data.v.o && data.v.o->kind == JOBJ_PROMISE)
            promise_reject(c, data.v.o, a0);
        return jv_undef();
    }
    if (id == 3 || id == 4) {   /* Promise.all / allSettled element; data = {state,index} */
        if (data.kind == JV_OBJ && data.v.o) {
            Prop *sp = obj_get(data.v.o, "state");
            Prop *ip = obj_get(data.v.o, "index");
            if (sp && sp->v.kind == JV_OBJ && sp->v.v.o && ip) {
                JObj *st = sp->v.v.o;
                Prop *rp = obj_get(st, "result");
                Prop *vp = obj_get(st, "values");
                Prop *remp = obj_get(st, "remaining");
                Prop *settled = obj_get(st, "settled");
                int is_settled = settled && js_truthy(settled->v);
                if (id == 4 && !is_settled) {
                    if (rp && rp->v.kind == JV_OBJ && rp->v.v.o && rp->v.v.o->kind == JOBJ_PROMISE)
                        promise_reject(c, rp->v.v.o, a0);
                    return jv_undef();
                }
                int idx = (int)(js_to_num(c, ip->v) / JS_SCALE);
                JValue stored = a0;
                if (is_settled) {
                    JObj *w = new_obj(c);
                    if (w) {
                        obj_set(c, w, "status", jv_str(js_str(c, id == 3 ? "fulfilled" : "rejected")));
                        obj_set(c, w, id == 3 ? "value" : "reason", a0);
                        stored = jv_obj(w);
                    }
                }
                if (vp && vp->v.kind == JV_ARR) {
                    Arr *va = as_arr(vp->v);
                    if (idx >= 0 && idx < va->n) va->v[idx] = stored;
                }
                long long rem = remp ? (js_to_num(c, remp->v) / JS_SCALE) : 0;
                rem--;
                obj_set(c, st, "remaining", jv_num(rem * JS_SCALE));
                if (rem <= 0 && rp && rp->v.kind == JV_OBJ && rp->v.v.o && rp->v.v.o->kind == JOBJ_PROMISE)
                    promise_resolve_value(c, rp->v.v.o, vp ? vp->v : jv_undef());
            }
        }
        return jv_undef();
    }
    if (id == 9 || id == 10) {   /* Promise.any element; data = {state,index} */
        if (data.kind == JV_OBJ && data.v.o) {
            Prop *sp = obj_get(data.v.o, "state");
            Prop *ip = obj_get(data.v.o, "index");
            if (sp && sp->v.kind == JV_OBJ && sp->v.v.o && ip) {
                JObj *st = sp->v.v.o;
                Prop *rp = obj_get(st, "result");
                if (id == 9) {
                    if (rp && rp->v.kind == JV_OBJ && rp->v.v.o && rp->v.v.o->kind == JOBJ_PROMISE)
                        promise_resolve_value(c, rp->v.v.o, a0);
                    return jv_undef();
                }
                Prop *ep = obj_get(st, "errors");
                Prop *remp = obj_get(st, "remaining");
                int idx = (int)(js_to_num(c, ip->v) / JS_SCALE);
                if (ep && ep->v.kind == JV_ARR) {
                    Arr *ea = as_arr(ep->v);
                    if (idx >= 0 && idx < ea->n) ea->v[idx] = a0;
                }
                long long rem = remp ? (js_to_num(c, remp->v) / JS_SCALE) : 0;
                rem--;
                obj_set(c, st, "remaining", jv_num(rem * JS_SCALE));
                if (rem <= 0 && rp && rp->v.kind == JV_OBJ && rp->v.v.o && rp->v.v.o->kind == JOBJ_PROMISE)
                    promise_reject(c, rp->v.v.o, ep ? ep->v : jv_undef());
            }
        }
        return jv_undef();
    }
    if (id == 11) {  /* asynchronous thenable assimilation */
        if (data.kind == JV_OBJ && data.v.o) {
            Prop *pp = obj_get(data.v.o, "p");
            Prop *tp = obj_get(data.v.o, "thenfn");
            Prop *tv = obj_get(data.v.o, "thenable");
            if (pp && pp->v.kind == JV_OBJ && pp->v.v.o && pp->v.v.o->kind == JOBJ_PROMISE &&
                tp && tp->v.kind == JV_FUN && tp->v.v.f) {
                JObj *p = pp->v.v.o;
                JValue res = mk_native(c, 1, jv_obj(p));
                JValue rej = mk_native(c, 2, jv_obj(p));
                JValue ca[2]; ca[0] = res; ca[1] = rej;
                call_fn_this(c, tp->v.v.f, ca, 2, 1, tv ? tv->v : thisv);
                if (g_flow.done == 4) {
                    JValue thrown = g_flow.ret;
                    g_flow.done = 0; g_flow.ret = jv_undef(); g_flow.label = 0;
                    if (p->pstate == 0) promise_reject(c, p, thrown);
                }
            }
        }
        return jv_undef();
    }
    if (id == 5) {   /* finally wrapper: call cb, pass value through */
        if (data.kind == JV_FUN && data.v.f) call_fn_this(c, data.v.f, 0, 0, 1, jv_undef());
        return a0;
    }
    if (id == 6) {   /* finally wrapper on rejection: call cb, return rejected promise */
        if (data.kind == JV_FUN && data.v.f) call_fn_this(c, data.v.f, 0, 0, 1, jv_undef());
        return promise_rejected(c, a0);
    }
    if (id == 101) { /* super(...) constructor call; data = {fn, this} */
        if (data.kind == JV_OBJ && data.v.o) {
            Prop *fp = obj_get(data.v.o, "fn");
            Prop *tp = obj_get(data.v.o, "this");
            if (fp && fp->v.kind == JV_FUN && fp->v.v.f)
                return call_fn_this(c, fp->v.v.f, args, nargs, 1, tp ? tp->v : thisv);
        }
        return jv_undef();
    }
    if (id == 100) { /* generic builtin dispatcher, data = path string */
        if (data.kind == JV_STR && data.v.s) return js_builtin(c, data.v.s->s, args, nargs);
        return jv_undef();
    }
    return jv_undef();
}

static void js_drain_microtasks(MystiJSCtx *c) {
    int guard = 0;
    while (c->mt_head && guard++ < 10000) {
        JsMicrotask *m = c->mt_head;
        c->mt_head = m->next;
        if (!c->mt_head) c->mt_tail = 0;
        if (m->kind == 0) {
            if (m->fn.kind == JV_FUN && m->fn.v.f) {
                call_fn_this(c, m->fn.v.f, m->args, m->nargs, 0, m->thisv);
                if (g_flow.done == 4) {
                    JValue thrown = g_flow.ret;
                    g_flow.done = 0; g_flow.ret = jv_undef();
                    JStr *ts = js_val_to_str(c, thrown);
                    if (ts) js_log(c, ts->s);
                }
            }
        } else if (m->kind == 1) {
            JReaction *r = m->reaction;
            JValue val = (m->promise && m->promise->pstate) ? m->promise->pvalue : jv_undef();
            JValue handler = m->rejected ? r->on_err : r->on_ok;
            if (handler.kind == JV_FUN && handler.v.f) {
                JValue a = val;
                JValue res = call_fn_this(c, handler.v.f, &a, 1, 0, jv_undef());
                if (g_flow.done == 4) {
                    JValue thrown = g_flow.ret;
                    g_flow.done = 0; g_flow.ret = jv_undef();
                    if (r->result) promise_reject(c, r->result, thrown);
                } else if (r->result) promise_resolve_value(c, r->result, res);
            } else if (r->result) {
                if (m->rejected) promise_reject(c, r->result, val);
                else promise_resolve_value(c, r->result, val);
            }
        }
        if (c->err) return;
    }
}

static JValue call_fn(MystiJSCtx *c, JFn *f, JValue *args, int nargs, int depth) {
    return call_fn_this(c, f, args, nargs, depth, jv_undef());
}

static JValue call_fn_this(MystiJSCtx *c, JFn *f, JValue *args, int nargs, int depth, JValue thisv) {
    if (!f) return jv_undef();
    if (f->native_id) return native_call(c, f, args, nargs, thisv);
    if (f->bound_target) {
        int total = f->bound_n + nargs;
        JValue *all = (JValue *)js_alloc(c, (size_t)(total > 0 ? total : 1) * sizeof(JValue));
        if (!all) return jv_undef();
        for (int i = 0; i < f->bound_n; i++) all[i] = f->bound_args[i];
        for (int i = 0; i < nargs; i++) all[f->bound_n + i] = args[i];
        return call_fn_this(c, f->bound_target, all, total, depth + 1, f->bound_this);
    }
    if (!f->decl) return jv_undef();
    if (++depth > MYST_JS_DEPTH_MAX) { js_err(c, "call stack too deep", 0); return jv_undef(); }
     
    JEnv *env = env_new(c, f->env);
    if (!env) return jv_undef();
    env->is_fn_scope = 1;
    JValue bind_this = thisv;
    if (f->is_arrow) {
        Prop *tp = env_find(f->env, "this", 4);
        bind_this = tp ? tp->v : jv_undef();
    }
    env_set(c, env, "this", bind_this);
    if (f->super_ctor.kind == JV_FUN && f->super_ctor.v.f) {
        JObj *ss = new_obj(c);
        if (ss) {
            obj_set(c, ss, "fn", f->super_ctor);
            obj_set(c, ss, "this", bind_this);
            env_set(c, env, "super", mk_native(c, 101, jv_obj(ss)));
        }
    }
    {
        JValue argv = arr_new(c, nargs);
        for (int i = 0; i < nargs; i++) arr_push(c, as_arr(argv), args[i]);
        env_set(c, env, "arguments", argv);
    }
    NodeList *ps = &f->decl->u.fn.params;
    for (int i = 0; i < ps->n; i++) {
        Node *p = ps->v[i];
        if (p->kind == N_SPREAD) {
            JValue rest = arr_new(c, nargs > i ? nargs - i : 1);
            for (int k = i; k < nargs; k++) arr_push(c, as_arr(rest), args[k]);
            bind_pattern(c, env, p->u.bin.a, rest, 0, 0, 1);
            break;
        }
        bind_pattern(c, env, p, i < nargs ? args[i] : jv_undef(), 0, 0, 1);
    }

    int save = g_flow.done;
    JValue saved_ret = g_flow.ret;
    char *saved_lbl = g_flow.label;
    g_flow.done = 0;
    g_flow.ret = jv_undef();
    g_flow.label = 0;
    js_hoist_vars(c, f->decl->u.fn.body, env);
    eval(c, f->decl->u.fn.body, env, depth);
    int end = g_flow.done;
    JValue r = (end == 3) ? g_flow.ret : jv_undef();
    JValue thrown = (end == 4) ? g_flow.ret : jv_undef();
    g_flow.done = save;
    g_flow.ret  = saved_ret;
    g_flow.label = saved_lbl;
    env_release(c, env);              /* no-op if a closure took it */
    if (f->is_async) {
        if (end == 4) return promise_rejected(c, thrown);
        return promise_resolved(c, r);
    }
    if (end == 4) { g_flow.done = 4; g_flow.ret = thrown; return jv_undef(); }
    return r;
}

 

static void js_log(MystiJSCtx *c, const char *s) {
    if (c->log) c->log(c->log_user, s);
}

 
static void js_doc_write(MystiJSCtx *c, const char *s) {
    if (!c->out || c->out_len >= c->out_max - 1) return;
    int n = (int)strlen(s);
    for (int i = 0; i < n && c->out_len < c->out_max - 1; i++) c->out[c->out_len++] = s[i];
    c->out[c->out_len] = 0;
}

 

static JValue get_member(MystiJSCtx *c, JValue base, const char *name) {
    if (base.kind == JV_OBJ) {
         
        if (base.v.o->kind == JOBJ_DOM) {
            DomEl *de = (DomEl *)base.v.o;
            if (js_lex_eq("id", name, 2)) return jv_str(js_strn(c, de->id, (int)strlen(de->id)));
            if (js_lex_eq("textContent", name, 11) ||
                js_lex_eq("innerHTML", name, 9)) {
                 
                return jv_str(js_strn(c, "", 0));
            }
            return jv_undef();
        }
        if (base.v.o->kind == JOBJ_MAP && js_lex_eq("size", name, 4))
            return jv_num((long long)(base.v.o->nent / 2) * JS_SCALE);
        if (base.v.o->kind == JOBJ_SET && js_lex_eq("size", name, 4))
            return jv_num((long long)base.v.o->nent * JS_SCALE);
        Prop *p = obj_get(base.v.o, name);
        if (p) {
            if (p->has_get && p->getter.kind == JV_FUN && p->getter.v.f)
                return call_fn_this(c, p->getter.v.f, 0, 0, 1, base);
            return p->v;
        }
        return jv_undef();
    }
    if (base.kind == JV_FUN && base.v.f) {
        JFn *f = base.v.f;
        if (js_lex_eq("prototype", name, 9)) return jv_obj(fn_proto(c, f));
        if (js_lex_eq("name", name, 4)) {
            const char *nm = (f->decl && f->decl->u.fn.name) ? f->decl->u.fn.name : "";
            return jv_str(js_str(c, nm));
        }
        if (js_lex_eq("length", name, 6)) {
            int n = (f->decl && f->decl->u.fn.params.v) ? f->decl->u.fn.params.n : 0;
            return jv_num((long long)n * JS_SCALE);
        }
        if (f->props) {
            Prop *p = obj_get(f->props, name);
            if (p) return p->v;
        }
        return jv_undef();
    }
    if (base.kind == JV_ARR) {
        Arr *a = as_arr(base);
        if (js_lex_eq("length", name, 6)) return jv_num(a->n * JS_SCALE);
        if (js_lex_eq("push", name, 4))   { /* returns the new length */ return jv_undef(); }
        if (js_lex_eq("join", name, 4))   return jv_undef();
        return jv_undef();
    }
    if (base.kind == JV_STR) {
        JStr *s = base.v.s;
        if (js_lex_eq("length", name, 6)) return jv_num(s->len * JS_SCALE);
        /* The string methods a page actually calls. Each returns a plain value,
         * so they are not first-class functions in this subset -- which is a
         * real limitation and the first thing to add. */
        if (js_lex_eq("toUpperCase", name, 11)) {
            JStr *r = js_strn(c, s->s, s->len);
            for (int i = 0; i < r->len; i++)
                if (r->s[i] >= 'a' && r->s[i] <= 'z') r->s[i] -= 32;
            return jv_str(r);
        }
        if (js_lex_eq("toLowerCase", name, 11)) {
            JStr *r = js_strn(c, s->s, s->len);
            for (int i = 0; i < r->len; i++)
                if (r->s[i] >= 'A' && r->s[i] <= 'Z') r->s[i] += 32;
            return jv_str(r);
        }
        if (js_lex_eq("indexOf", name, 7)) {
            JStr *q = js_str(c, "");
            (void)q;
            return jv_undef();
        }
        return jv_undef();
    }
    return jv_undef();
}

 

 
static int js_json_str(char *out, int cap, const char *s, int len) {
    int o = 0;
    static const char hex[] = "0123456789abcdef";
    if (o < cap - 1) out[o++] = '"';
    for (int i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)s[i];
        const char *esc = 0;
        switch (ch) {
        case '"':  esc = "\\\""; break;
        case '\\': esc = "\\\\"; break;
        case '\n': esc = "\\n";  break;
        case '\r': esc = "\\r";  break;
        case '\t': esc = "\\t";  break;
        case '\b': esc = "\\b";  break;
        case '\f': esc = "\\f";  break;
        default: break;
        }
        if (esc) {
            for (const char *p = esc; *p; p++) if (o < cap - 1) out[o++] = *p;
        } else if (ch < 0x20) {
            if (o < cap - 6) {
                out[o++] = '\\'; out[o++] = 'u'; out[o++] = '0'; out[o++] = '0';
                out[o++] = hex[(ch >> 4) & 15];
                out[o++] = hex[ch & 15];
            }
        } else {
            if (o < cap - 1) out[o++] = (char)ch;
        }
    }
    if (o < cap - 1) out[o++] = '"';
    if (o < cap) out[o] = 0;
    return o;
}

 
static int js_json_num(long long scaled, char *out, int cap) {
    int o = 0;
    int neg = 0;
    unsigned long long v;
    if (scaled < 0) { neg = 1; v = (unsigned long long)(-scaled); }
    else             { v = (unsigned long long)scaled; }
    unsigned long long ip = v / (unsigned long long)JS_SCALE;
    unsigned long long fp = v % (unsigned long long)JS_SCALE;
    char tmp[32]; int t = 0;
    if (!ip) tmp[t++] = '0';
    while (ip) { tmp[t++] = (char)('0' + ip % 10); ip /= 10; }
    if (neg && o < cap - 1) out[o++] = '-';
    while (t) { if (o < cap - 1) out[o++] = tmp[--t]; }
    if (fp) {
        char frac[8]; int f = 0;
        for (int i = 0; i < 6; i++) { frac[f++] = (char)('0' + fp % 10); fp /= 10; }
        while (f > 1 && frac[f - 1] == '0') f--;      /* 3.140000 -> 3.14 */
        if (o < cap - 1) out[o++] = '.';
        for (int i = f - 1; i >= 0; i--) if (o < cap - 1) out[o++] = frac[i];
    }
    if (o < cap) out[o] = 0;
    return o;
}

/* One value, serialized. Objects and arrays recurse; a function or undefined
 * is OMITTED, which is what JSON.stringify does. */
static int js_json_value(MystiJSCtx *c, JValue v, char *out, int cap, int depth) {
    if (depth > 24) { if (cap > 0) out[0] = 0; return 0; }
    int o = 0;
    switch (v.kind) {
    case JV_NULL: {
        const char *n = "null";
        for (const char *p = n; *p; p++) if (o < cap - 1) out[o++] = *p;
        break;
    }
    case JV_BOOL: {
        const char *n = v.v.b ? "true" : "false";
        for (const char *p = n; *p; p++) if (o < cap - 1) out[o++] = *p;
        break;
    }
    case JV_NUM:
        return js_json_num(v.v.n, out, cap);
    case JV_STR: {
        JStr *js = v.v.s;
        return js_json_str(out, cap, js->s, js->len);
    }
    case JV_ARR: {
        Arr *a = as_arr(v);
        if (o < cap - 1) out[o++] = '[';
        if (a) for (int i = 0; i < a->n; i++) {
            if (i) { if (o < cap - 1) out[o++] = ','; }
            JValue e = a->v[i];
            if (e.kind == JV_UNDEF || e.kind == JV_FUN) continue;
            o += js_json_value(c, e, out + o, cap - o, depth + 1);
            if (o >= cap - 1) break;
        }
        if (o < cap - 1) out[o++] = ']';
        break;
    }
    case JV_OBJ: {
        JObj *ob = (JObj *)v.v.o;
        if (ob && ob->kind == 0) {
            if (o < cap - 1) out[o++] = '{';
            int first = 1;
            for (int i = 0; i < ob->n; i++) {
                Prop *pr = &ob->p[i];
                if (!pr->key) continue;
                if (pr->v.kind == JV_UNDEF || pr->v.kind == JV_FUN) continue;
                if (!first) { if (o < cap - 1) out[o++] = ','; }
                first = 0;
                o += js_json_str(out + o, cap - o, pr->key, (int)strlen(pr->key));
                if (o < cap - 1) out[o++] = ':';
                o += js_json_value(c, pr->v, out + o, cap - o, depth + 1);
                if (o >= cap - 1) break;
            }
            if (o < cap - 1) out[o++] = '}';
        }
        break;
    }
    default:
        break;
    }
    if (o < cap) out[o] = 0;
    return o;
}

 

typedef struct {
    MystiJSCtx *c;
    const char *s;
    int len;
    int i;
    int bad;
} JsonP;

static void json_ws(JsonP *p) {
    while (p->i < p->len) {
        char ch = p->s[p->i];
        if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r') p->i++;
        else break;
    }
}

static JValue json_value(JsonP *p);

static JValue json_string(JsonP *p) {
    /* The opening quote. */
    p->i++;
    char buf[1024];
    int o = 0;
    while (p->i < p->len) {
        char ch = p->s[p->i++];
        if (ch == '"') {
            if (o < (int)sizeof buf) buf[o] = 0; else o = (int)sizeof buf - 1;
            JStr *js = js_strn(p->c, buf, o);
            if (!js) { p->bad = 1; return jv_undef(); }
            JValue v; v.kind = JV_STR; v.v.s = js;
            return v;
        }
        if (ch == '\\') {
            if (p->i >= p->len) break;
            char e = p->s[p->i++];
            char r = e;
            if (e == 'n') r = '\n';
            else if (e == 't') r = '\t';
            else if (e == 'r') r = '\r';
            else if (e == 'b') r = '\b';
            else if (e == 'f') r = '\f';
            else if (e == 'u') {
                 
                int cp = 0;
                for (int k = 0; k < 4 && p->i < p->len; k++) {
                    char h = p->s[p->i++];
                    int d = (h >= '0' && h <= '9') ? h - '0'
                          : (h >= 'a' && h <= 'f') ? h - 'a' + 10
                          : (h >= 'A' && h <= 'F') ? h - 'A' + 10 : -1;
                    if (d < 0) { p->bad = 1; return jv_undef(); }
                    cp = cp * 16 + d;
                }
                if (cp < 0x80) r = (char)cp;
                else if (cp < 0x800) {
                    if (o < (int)sizeof buf - 2) {
                        buf[o++] = (char)(0xC0 | (cp >> 6));
                        buf[o++] = (char)(0x80 | (cp & 0x3F));
                    }
                    continue;
                } else {
                    if (o < (int)sizeof buf - 3) {
                        buf[o++] = (char)(0xE0 | (cp >> 12));
                        buf[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                        buf[o++] = (char)(0x80 | (cp & 0x3F));
                    }
                    continue;
                }
            }
            if (o < (int)sizeof buf - 1) buf[o++] = r;
            continue;
        }
        if (o < (int)sizeof buf - 1) buf[o++] = ch;
    }
    p->bad = 1;
    return jv_undef();
}

static JValue json_number(JsonP *p) {
    int start = p->i;
    if (p->i < p->len && (p->s[p->i] == '-' || p->s[p->i] == '+')) p->i++;
    int digits = 0;
    while (p->i < p->len && p->s[p->i] >= '0' && p->s[p->i] <= '9') { p->i++; digits++; }
    int frac_digits = 0;
    if (p->i < p->len && p->s[p->i] == '.') {
        p->i++;
        while (p->i < p->len && p->s[p->i] >= '0' && p->s[p->i] <= '9') { p->i++; frac_digits++; digits++; }
    }
    if (!digits) { p->bad = 1; return jv_undef(); }
     
    long long exp = 0;
    if (p->i < p->len && (p->s[p->i] == 'e' || p->s[p->i] == 'E')) {
        p->i++;
        int eneg = 0;
        if (p->i < p->len && (p->s[p->i] == '-' || p->s[p->i] == '+')) { eneg = (p->s[p->i] == '-'); p->i++; }
        int ed = 0;
        while (p->i < p->len && p->s[p->i] >= '0' && p->s[p->i] <= '9') { exp = exp * 10 + (p->s[p->i++] - '0'); ed++; }
        if (!ed) { p->bad = 1; return jv_undef(); }
        if (eneg) exp = -exp;
    }
     
    long long ip = 0;
    int seen_dot = 0;
    long long fp = 0;
    int fp_digits = 0;
    for (int k = start; k < p->i; k++) {
        char ch = p->s[k];
        if (ch == '.') { seen_dot = 1; continue; }
        if (ch == 'e' || ch == 'E' || ch == '-' || ch == '+') break;
        if (ch < '0' || ch > '9') continue;
        if (!seen_dot) {
            if (ip < 900000000000LL) ip = ip * 10 + (ch - '0');
        } else {
            if (fp_digits < 18) { fp = fp * 10 + (ch - '0'); fp_digits++; }
        }
    }
    long long scaled = ip * JS_SCALE;
    /* The fractional digits, scaled. */
    long long fscale = JS_SCALE;
    for (int k = 0; k < fp_digits; k++) fscale /= 10;
    if (fp_digits) scaled += fp * fscale;
    if (exp > 0) for (long long k = 0; k < exp && scaled < JS_NUM_MAX / 10; k++) scaled *= 10;
    if (exp < 0) for (long long k = 0; k < -exp && scaled > -JS_NUM_MAX / 10; k++) scaled /= 10;
    return jv_num(scaled);
}

static JValue json_value(JsonP *p) {
    json_ws(p);
    if (p->i >= p->len) { p->bad = 1; return jv_undef(); }
    char ch = p->s[p->i];
    if (ch == '"') return json_string(p);
    if (ch == '{') {
        p->i++;
        JObj *o = new_obj(p->c);
        if (!o) { p->bad = 1; return jv_undef(); }
        JValue ov; ov.kind = JV_OBJ; ov.v.o = o;
        json_ws(p);
        if (p->i < p->len && p->s[p->i] == '}') { p->i++; return ov; }
        for (;;) {
            json_ws(p);
            if (p->i >= p->len || p->s[p->i] != '"') { p->bad = 1; return jv_undef(); }
            JValue k = json_string(p);
            if (p->bad) return jv_undef();
            json_ws(p);
            if (p->i >= p->len || p->s[p->i] != ':') { p->bad = 1; return jv_undef(); }
            p->i++;
            JValue v = json_value(p);
            if (p->bad) return jv_undef();
            obj_set(p->c, o, k.v.s->s, v);
            json_ws(p);
            if (p->i < p->len && p->s[p->i] == ',') { p->i++; continue; }
            if (p->i < p->len && p->s[p->i] == '}') { p->i++; return ov; }
            p->bad = 1;
            return jv_undef();
        }
    }
    if (ch == '[') {
        p->i++;
        JValue av = arr_new(p->c, 4);
        if (av.kind != JV_ARR) { p->bad = 1; return jv_undef(); }
        Arr *a = as_arr(av);
        json_ws(p);
        if (p->i < p->len && p->s[p->i] == ']') { p->i++; return av; }
        for (;;) {
            JValue v = json_value(p);
            if (p->bad) return jv_undef();
            if (!arr_push(p->c, a, v)) { p->bad = 1; return jv_undef(); }
            json_ws(p);
            if (p->i < p->len && p->s[p->i] == ',') { p->i++; continue; }
            if (p->i < p->len && p->s[p->i] == ']') { p->i++; return av; }
            p->bad = 1;
            return jv_undef();
        }
    }
    if (ch == 't' && p->len - p->i >= 4 && memcmp(p->s + p->i, "true", 4) == 0) {
        p->i += 4; JValue v; v.kind = JV_BOOL; v.v.b = 1; return v;
    }
    if (ch == 'f' && p->len - p->i >= 5 && memcmp(p->s + p->i, "false", 5) == 0) {
        p->i += 5; JValue v; v.kind = JV_BOOL; v.v.b = 0; return v;
    }
    if (ch == 'n' && p->len - p->i >= 4 && memcmp(p->s + p->i, "null", 4) == 0) {
        p->i += 4; return jv_null();
    }
    if (ch == '-' || (ch >= '0' && ch <= '9')) return json_number(p);
    p->bad = 1;
    return jv_undef();
}

 
static JValue js_builtin(MystiJSCtx *c, const char *path, JValue *args, int nargs) {
    /* ---- JSON ---- */
    if (js_lex_eq("JSON.stringify", path, 13)) {
        if (nargs < 1) return jv_undef();
         
        static char buf[8192];
        buf[0] = 0;
        js_json_value(c, args[0], buf, (int)sizeof buf, 0);
        JStr *s = js_strn(c, buf, (int)strlen(buf));
        if (!s) { js_err(c, "out of memory", 0); return jv_undef(); }
        JValue v; v.kind = JV_STR; v.v.s = s;
        return v;
    }
    if (js_lex_eq("JSON.parse", path, 10)) {
        if (nargs < 1) { js_err(c, "JSON.parse: no argument", 0); return jv_undef(); }
        JStr *src = js_val_to_str(c, args[0]);
        if (!src) { js_err(c, "JSON.parse: bad argument", 0); return jv_undef(); }
        JsonP p;
        p.c = c; p.s = src->s; p.len = src->len; p.i = 0; p.bad = 0;
        JValue v = json_value(&p);
        if (p.bad) { js_err(c, "JSON.parse: bad JSON", 0); return jv_undef(); }
        return v;
    }

    /* ---- location ---- */
    if (js_lex_eq("location.reload", path, 15)) {
        if (g_host_set && g_host.reload) g_host.reload(g_host_user);
        return jv_undef();
    }
    if (js_lex_eq("location.assign", path, 15) || js_lex_eq("location.replace", path, 16)) {
        if (nargs < 1) return jv_undef();
        JStr *u = js_val_to_str(c, args[0]);
        if (!u) return jv_undef();
        if (g_host_set && g_host.navigate) g_host.navigate(g_host_user, u->s);
        return jv_undef();
    }
    /* common DOM no-op methods */
    if (path && (js_lex_eq("appendChild", path, 11) || js_lex_eq("removeChild", path, 11) || js_lex_eq("insertBefore", path, 12) ||
                 js_lex_eq("replaceChild", path, 12) || js_lex_eq("setAttribute", path, 12) || js_lex_eq("getAttribute", path, 12) ||
                 js_lex_eq("removeAttribute", path, 15) || js_lex_eq("hasAttribute", path, 12) || js_lex_eq("querySelector", path, 13) ||
                 js_lex_eq("querySelectorAll", path, 16) || js_lex_eq("getBoundingClientRect", path, 21) ||
                 js_lex_eq("scrollIntoView", path, 14) || js_lex_eq("focus", path, 5) || js_lex_eq("blur", path, 4) ||
                 js_lex_eq("click", path, 5) || js_lex_eq("addEventListener", path, 16) || js_lex_eq("removeEventListener", path, 19) ||
                 js_lex_eq("dispatchEvent", path, 13) || js_lex_eq("preventDefault", path, 14) || js_lex_eq("stopPropagation", path, 15) ||
                 js_lex_eq("stopImmediatePropagation", path, 24) || js_lex_eq("toString", path, 8) ||
                 js_lex_eq("text", path, 4) || js_lex_eq("json", path, 4) || js_lex_eq("arrayBuffer", path, 11) || js_lex_eq("blob", path, 4) || js_lex_eq("clone", path, 5) ||
                 js_lex_eq("forEach", path, 7) || js_lex_eq("map", path, 3) || js_lex_eq("filter", path, 6) || js_lex_eq("reduce", path, 6) || js_lex_eq("some", path, 4) || js_lex_eq("every", path, 5) || js_lex_eq("find", path, 4) || js_lex_eq("findIndex", path, 9) || js_lex_eq("includes", path, 8) || js_lex_eq("indexOf", path, 7) || js_lex_eq("slice", path, 5) || js_lex_eq("concat", path, 6) || js_lex_eq("join", path, 4) || js_lex_eq("push", path, 4) || js_lex_eq("pop", path, 3) || js_lex_eq("shift", path, 5) || js_lex_eq("unshift", path, 7) || js_lex_eq("splice", path, 6))) {
        if (js_lex_eq("getAttribute", path, 12) || js_lex_eq("hasAttribute", path, 12)) { JValue b; b.kind=JV_BOOL; b.v.b=0; return b; }
        if (js_lex_eq("querySelectorAll", path, 16)) return arr_new(c,0);
        if (js_lex_eq("hasOwnProperty", path, 14)) { JValue b; b.kind=JV_BOOL; b.v.b=0; return b; }
        if (js_lex_eq("text", path, 4) || js_lex_eq("json", path, 4) || js_lex_eq("toString", path, 8) || js_lex_eq("join", path, 4) || js_lex_eq("valueOf", path, 7)) {
            if ((js_lex_eq("text", path, 4) || js_lex_eq("json", path, 4)) && g_last_fetch_body_len > 0) { JValue r; r.kind=JV_STR; r.v.s=js_strn(c,g_last_fetch_body,g_last_fetch_body_len); return r; }
            JValue r; r.kind=JV_STR; r.v.s=js_str(c,""); return r;
        }
        if (js_lex_eq("map", path, 3) || js_lex_eq("filter", path, 6) || js_lex_eq("slice", path, 5) || js_lex_eq("concat", path, 6) || js_lex_eq("splice", path, 6)) return arr_new(c,0);
        if (js_lex_eq("includes", path, 8) || js_lex_eq("some", path, 4) || js_lex_eq("every", path, 5)) { JValue b; b.kind=JV_BOOL; b.v.b=0; return b; }
        if (js_lex_eq("indexOf", path, 7) || js_lex_eq("findIndex", path, 9)) { JValue n; n.kind=JV_NUM; n.v.n=-1*JS_SCALE; return n; }
        if (js_lex_eq("getBoundingClientRect", path, 21) || js_lex_eq("getClientRects", path, 14)) {
            JObj *r=new_obj(c); if(!r) return jv_null();
            JValue z; z.kind=JV_NUM; z.v.n=0;
            obj_set(c,r,"top",z); obj_set(c,r,"left",z); obj_set(c,r,"right",z); obj_set(c,r,"bottom",z);
            obj_set(c,r,"width",z); obj_set(c,r,"height",z); obj_set(c,r,"x",z); obj_set(c,r,"y",z);
            JValue rv; rv.kind=JV_OBJ; rv.v.o=r; return rv;
        }
        return jv_null();
    }
    if (js_lex_eq("location.toString", path, 17)) {
        if (g_host_set && g_host.get_url) { const char *u=g_host.get_url(g_host_user); if(u){ JStr*s=js_str(c,u); if(s){JValue r; r.kind=JV_STR; r.v.s=s; return r;} } }
        return jv_null();
    }

    /* ---- localStorage / sessionStorage ---- */
    if (js_lex_eq("localStorage.getItem", path, 19) || js_lex_eq("sessionStorage.getItem", path, 21)) {
        if (!g_host_set || !g_host.storage_get || nargs < 1) return jv_null();
        JStr *k = js_val_to_str(c, args[0]);
        if (!k) return jv_null();
        const char *v = g_host.storage_get(g_host_user, k->s);
        if (!v) return jv_null();
        JStr *s = js_strn(c, v, (int)strlen(v));
        if (!s) return jv_null();
        JValue r; r.kind = JV_STR; r.v.s = s;
        return r;
    }
    if (js_lex_eq("localStorage.setItem", path, 19) || js_lex_eq("sessionStorage.setItem", path, 21)) {
        if (!g_host_set || !g_host.storage_set || nargs < 2) return jv_undef();
        JStr *k = js_val_to_str(c, args[0]);
        JStr *v = js_val_to_str(c, args[1]);
        if (!k || !v) return jv_undef();
        g_host.storage_set(g_host_user, k->s, v->s);
        return jv_undef();
    }
    if (js_lex_eq("localStorage.removeItem", path, 22) || js_lex_eq("sessionStorage.removeItem", path, 24)) {
        if (!g_host_set || !g_host.storage_del || nargs < 1) return jv_undef();
        JStr *k = js_val_to_str(c, args[0]);
        if (!k) return jv_undef();
        g_host.storage_del(g_host_user, k->s);
        return jv_undef();
    }
    if (js_lex_eq("localStorage.clear", path, 17) || js_lex_eq("sessionStorage.clear", path, 19)) {
        if (g_host_set && g_host.storage_clear) g_host.storage_clear(g_host_user);
        return jv_undef();
    }
    if (js_lex_eq("localStorage.key", path, 15) || js_lex_eq("sessionStorage.key", path, 17)) {
        if (!g_host_set || !g_host.storage_key || nargs < 1) return jv_null();
        JStr *i = js_val_to_str(c, args[0]);
        if (!i) return jv_null();
         
        int idx = 0;
        for (int q = 0; i->s[q] >= '0' && i->s[q] <= '9'; q++) idx = idx * 10 + (i->s[q] - '0');
        const char *v = g_host.storage_key(g_host_user, idx);
        if (!v) return jv_null();
        JStr *s = js_strn(c, v, (int)strlen(v));
        if (!s) return jv_null();
        JValue r; r.kind = JV_STR; r.v.s = s;
        return r;
    }

    /* ---- timers ---- */
    if (js_lex_eq("setTimeout", path, 10) || js_lex_eq("setInterval", path, 11)) {
        int every = (path[3] == 'I');
        if (nargs < 1) return jv_undef();
        if (args[0].kind != JV_FUN) { js_err(c, "setTimeout: not a function", 0); return jv_undef(); }
        long long ms = 0;
        if (nargs >= 2 && args[1].kind == JV_NUM) ms = args[1].v.n / JS_SCALE;
        if (ms < 0) ms = 0;
        if (c->n_timers >= MYST_JS_TIMERS_MAX) { js_err(c, "too many timers", 0); return jv_undef(); }
        JsTimer *t = &c->timers[c->n_timers++];
        t->id = ++c->next_timer_id;
        t->fn = args[0].v.f;
        t->due_ms = c->now_ms + ms;
        t->every_ms = every ? (int)(ms > 0 ? ms : 16) : 0;
        t->dead = 0;
        JValue v; v.kind = JV_NUM; v.v.n = (long long)t->id * JS_SCALE;
        return v;
    }
    if (js_lex_eq("clearTimeout", path, 12) || js_lex_eq("clearInterval", path, 13)) {
        if (nargs < 1 || args[0].kind != JV_NUM) return jv_undef();
        int id = (int)(args[0].v.n / JS_SCALE);
        for (int i = 0; i < c->n_timers; i++) if (c->timers[i].id == id) c->timers[i].dead = 1;
        return jv_undef();
    }

    if (js_lex_eq("getComputedStyle", path, 16)) {
        JObj *o=new_obj(c); if(!o) return jv_null();
        JValue v; v.kind=JV_STR; v.v.s=js_str(c,""); obj_set(c,o,"display",v); obj_set(c,o,"position",v); obj_set(c,o,"visibility",v);
        v.kind=JV_FUN; v.v.f=0; obj_set(c,o,"getPropertyValue",v);
        JValue r; r.kind=JV_OBJ; r.v.o=o; return r;
    }
    if (js_lex_eq("matchMedia", path, 10)) {
        JObj *o=new_obj(c); if(!o) return jv_null();
        JValue v; v.kind=JV_BOOL; v.v.b=0; obj_set(c,o,"matches",v);
        v.kind=JV_STR; v.v.s=(nargs>0&&args[0].kind==JV_STR)?args[0].v.s:js_str(c,""); obj_set(c,o,"media",v);
        v.kind=JV_FUN; v.v.f=0; obj_set(c,o,"addListener",v); obj_set(c,o,"removeListener",v); obj_set(c,o,"addEventListener",v); obj_set(c,o,"removeEventListener",v);
        JValue r; r.kind=JV_OBJ; r.v.o=o; return r;
    }
    if (js_lex_eq("URL.createObjectURL", path, 19) || js_lex_eq("URL.revokeObjectURL", path, 20)) {
        JValue r; r.kind=JV_STR; r.v.s=js_str(c,"blob:null"); return r;
    }
    if (js_lex_eq("encodeURIComponent", path, 18) || js_lex_eq("decodeURIComponent", path, 18) || js_lex_eq("encodeURI", path, 9) || js_lex_eq("decodeURI", path, 9)) {
        if (nargs>0 && args[0].kind==JV_STR && args[0].v.s) return args[0];
        JValue r; r.kind=JV_STR; r.v.s=js_str(c,""); return r;
    }
    if (js_lex_eq("isNaN", path, 5)) { JValue b; b.kind=JV_BOOL; b.v.b=0; return b; }
    if (js_lex_eq("isFinite", path, 8)) { JValue b; b.kind=JV_BOOL; b.v.b=1; return b; }
    if (js_lex_eq("Number.isNaN", path, 12)) return jv_bool(0);
    if (js_lex_eq("Number.isFinite", path, 15)) return jv_bool(nargs > 0 && args[0].kind == JV_NUM);
    if (js_lex_eq("Number.parseInt", path, 15) || js_lex_eq("Number.parseFloat", path, 17))
        return jv_num(nargs > 0 ? js_to_num(c, args[0]) : 0);
    if (js_lex_eq("parseInt", path, 8) || js_lex_eq("parseFloat", path, 10)) { JValue r; r.kind=JV_NUM; r.v.n=(nargs>0)?js_to_num(c,args[0]):0; return r; }
    if (js_lex_eq("String.fromCharCode", path, 18)) {
        char b[64]; int n = 0;
        for (int i = 0; i < nargs && n < 60; i++) {
            long long ch = js_to_num(c, args[i]) / JS_SCALE;
            if (ch > 0 && ch < 128) b[n++] = (char)ch;
        }
        return jv_str(js_strn(c, b, n));
    }
    if (js_lex_eq("Symbol", path, 6)) {
        char b[96]; int n = 0;
        const char *pre = "Symbol(";
        for (int i = 0; pre[i]; i++) b[n++] = pre[i];
        if (nargs > 0) {
            JStr *d = js_val_to_str(c, args[0]);
            if (d) for (int i = 0; i < d->len && n < 88; i++) b[n++] = d->s[i];
        }
        b[n++] = ')'; b[n] = 0;
        return jv_str(js_strn(c, b, n));
    }
    if (js_lex_eq("Promise.resolve", path, 15)) {
        if (nargs > 0 && args[0].kind == JV_OBJ && args[0].v.o && args[0].v.o->kind == JOBJ_PROMISE)
            return args[0];
        return promise_resolved(c, nargs > 0 ? args[0] : jv_undef());
    }
    if (js_lex_eq("Promise.reject", path, 14)) {
        return promise_rejected(c, nargs > 0 ? args[0] : jv_undef());
    }
    if (js_lex_eq("Promise.allSettled", path, 18)) {
        return promise_all_array(c, nargs > 0 ? args[0] : jv_undef(), 1);
    }
    if (js_lex_eq("Promise.all", path, 11)) {
        return promise_all_array(c, nargs > 0 ? args[0] : jv_undef(), 0);
    }
    if (js_lex_eq("Promise.race", path, 12)) {
        return promise_race_array(c, nargs > 0 ? args[0] : jv_undef());
    }
    if (js_lex_eq("Promise.any", path, 11)) {
        return promise_any_array(c, nargs > 0 ? args[0] : jv_undef());
    }
    if (js_lex_eq("new Promise", path, 11)) {
        JObj *p = new_promise(c);
        if (!p) return jv_null();
        JValue rv = jv_obj(p);
        JValue res = mk_native(c, 1, rv);
        JValue rej = mk_native(c, 2, rv);
        if (nargs > 0 && args[0].kind == JV_FUN && args[0].v.f) {
            JValue exargs[2]; exargs[0] = res; exargs[1] = rej;
            call_fn_this(c, args[0].v.f, exargs, 2, 1, jv_undef());
            if (g_flow.done == 4) {
                JValue thrown = g_flow.ret;
                g_flow.done = 0; g_flow.ret = jv_undef(); g_flow.label = 0;
                if (p->pstate == 0) promise_reject(c, p, thrown);
            }
        }
        return rv;
    }
    if (js_lex_eq("new Error", path, 9) || js_lex_eq("new TypeError", path, 13) ||
        js_lex_eq("new RangeError", path, 13) || js_lex_eq("new SyntaxError", path, 14) ||
        js_lex_eq("new ReferenceError", path, 16)) {
        const char *nm = "Error";
        if (js_lex_eq("new TypeError", path, 13)) nm = "TypeError";
        else if (js_lex_eq("new RangeError", path, 13)) nm = "RangeError";
        else if (js_lex_eq("new SyntaxError", path, 14)) nm = "SyntaxError";
        else if (js_lex_eq("new ReferenceError", path, 16)) nm = "ReferenceError";
        JObj *o = new_obj(c);
        if (!o) return jv_null();
        obj_set(c, o, "name", jv_str(js_str(c, nm)));
        JStr *msg = nargs > 0 ? js_val_to_str(c, args[0]) : js_str(c, "");
        obj_set(c, o, "message", jv_str(msg ? msg : js_str(c, "")));
        char sb[160]; int p2 = 0;
        for (const char *q = nm; *q && p2 < 140; q++) sb[p2++] = *q;
        if (msg) { const char *q = ": "; for (; *q && p2 < 150; q++) sb[p2++] = *q; for (int k = 0; k < msg->len && p2 < 150; k++) sb[p2++] = msg->s[k]; }
        sb[p2] = 0;
        obj_set(c, o, "stack", jv_str(js_str(c, sb)));
        return jv_obj(o);
    }
    if (js_lex_eq("new Array", path, 9)) {
        if (nargs == 1 && args[0].kind == JV_NUM) {
            long long n = js_to_num(c, args[0]) / JS_SCALE;
            if (n < 0) n = 0; if (n > 100000) n = 100000;
            JValue a = arr_new(c, (int)n + 1);
            for (long long i = 0; i < n; i++) arr_push(c, as_arr(a), jv_undef());
            return a;
        }
        JValue a = arr_new(c, nargs + 1);
        for (int i = 0; i < nargs; i++) arr_push(c, as_arr(a), args[i]);
        return a;
    }
    if (js_lex_eq("new Number", path, 10)) {
        if (nargs < 1) return jv_num(0);
        return jv_num(js_to_num(c, args[0]));
    }
    if (js_lex_eq("new String", path, 10)) {
        if (nargs < 1) return jv_str(js_str(c, ""));
        JStr *sv = js_val_to_str(c, args[0]);
        return jv_str(sv ? sv : js_str(c, ""));
    }
    if (js_lex_eq("new Boolean", path, 11)) {
        return jv_bool(nargs > 0 && js_truthy(args[0]));
    }
    if (js_lex_eq("new Object", path, 10)) {
        if (nargs > 0 && (args[0].kind == JV_OBJ || args[0].kind == JV_ARR || args[0].kind == JV_FUN)) return args[0];
        JObj *o = new_obj(c); return o ? jv_obj(o) : jv_null();
    }
    if (js_lex_eq("new Date", path, 8)) {
        JObj *o = new_obj_kind(c, JOBJ_DATE);
        if (!o) return jv_null();
        long long ts = c->now_ms;
        if (nargs >= 3 && args[0].kind == JV_NUM && args[1].kind == JV_NUM) {
            /* Date(y, m, d, ...) */
            int y = (int)(js_to_num(c, args[0]) / JS_SCALE);
            int m = (int)(js_to_num(c, args[1]) / JS_SCALE); if (m < 0) m = 0; if (m > 11) m = 11;
            int d = (nargs > 2) ? (int)(js_to_num(c, args[2]) / JS_SCALE) : 1;
            int hh = (nargs > 3) ? (int)(js_to_num(c, args[3]) / JS_SCALE) : 0;
            int mi = (nargs > 4) ? (int)(js_to_num(c, args[4]) / JS_SCALE) : 0;
            int ss = (nargs > 5) ? (int)(js_to_num(c, args[5]) / JS_SCALE) : 0;
            ts = (long long)y * 3652500000LL + (long long)m * 30 * 86400000LL + (long long)(d - 1) * 86400000LL
               + (long long)hh * 3600000LL + (long long)mi * 60000LL + (long long)ss * 1000LL;
        } else if (nargs > 0) {
            if (args[0].kind == JV_NUM) ts = js_to_num(c, args[0]) / JS_SCALE;
            else if (args[0].kind == JV_STR) {
                JStr *s = args[0].v.s; long long v = 0; int any = 0;
                for (int i = 0; i < s->len; i++) if (s->s[i] >= '0' && s->s[i] <= '9') { v = v * 10 + (s->s[i] - '0'); any = 1; } else if (any && s->s[i] != '-') break;
                if (any) ts = v;
            }
        }
        obj_set(c, o, "_ts", jv_num(ts * JS_SCALE));
        return jv_obj(o);
    }
    if (js_lex_eq("new RegExp", path, 10)) {
        JStr *src = nargs > 0 ? js_val_to_str(c, args[0]) : js_str(c, "");
        JStr *fl = nargs > 1 ? js_val_to_str(c, args[1]) : js_str(c, "");
        if (nargs > 0 && args[0].kind == JV_OBJ && args[0].v.o && args[0].v.o->kind == JOBJ_REGEXP) {
            Prop *pp = obj_get(args[0].v.o, "source");
            Prop *fp = obj_get(args[0].v.o, "flags");
            if (pp) src = js_val_to_str(c, pp->v);
            if (nargs < 2 && fp) fl = js_val_to_str(c, fp->v);
        }
        return js_regex_make_obj(c, src ? src : js_str(c, ""), fl ? fl : js_str(c, ""));
    }
    if (js_lex_eq("new Map", path, 7) || js_lex_eq("new WeakMap", path, 11)) {
        JObj *o = new_obj_kind(c, JOBJ_MAP);
        if (!o) return jv_null();
        if (nargs > 0 && args[0].kind == JV_ARR) {
            Arr *ia = as_arr(args[0]);
            for (int i = 0; i < ia->n; i++) {
                JValue e = ia->v[i];
                if (e.kind == JV_ARR && as_arr(e)->n >= 2) {
                    if (o->nent + 2 > o->entcap) {
                        int nc = o->entcap ? o->entcap * 2 : 8;
                        while (nc < o->nent + 2) nc *= 2;
                        JValue *ne = (JValue *)js_alloc(c, (size_t)nc * sizeof(JValue));
                        if (!ne) break;
                        for (int k = 0; k < o->nent; k++) ne[k] = o->ent[k];
                        o->ent = ne; o->entcap = nc;
                    }
                    o->ent[o->nent++] = as_arr(e)->v[0];
                    o->ent[o->nent++] = as_arr(e)->v[1];
                }
            }
        }
        return jv_obj(o);
    }
    if (js_lex_eq("new Set", path, 7) || js_lex_eq("new WeakSet", path, 11)) {
        JObj *o = new_obj_kind(c, JOBJ_SET);
        if (!o) return jv_null();
        if (nargs > 0 && args[0].kind == JV_ARR) {
            Arr *ia = as_arr(args[0]);
            for (int i = 0; i < ia->n; i++) {
                if (o->nent + 1 > o->entcap) {
                    int nc = o->entcap ? o->entcap * 2 : 8;
                    if (nc < o->nent + 1) nc *= 2;
                    JValue *ne = (JValue *)js_alloc(c, (size_t)nc * sizeof(JValue));
                    if (!ne) break;
                    for (int k = 0; k < o->nent; k++) ne[k] = o->ent[k];
                    o->ent = ne; o->entcap = nc;
                }
                o->ent[o->nent++] = ia->v[i];
            }
        }
        return jv_obj(o);
    }
    if (js_lex_eq("new XMLHttpRequest", path, 17)) {
        JObj *o = new_obj_kind(c, JOBJ_XHR);
        if (!o) return jv_null();
        obj_set(c, o, "readyState", jv_num(0));
        obj_set(c, o, "status", jv_num(0));
        obj_set(c, o, "statusText", jv_str(js_str(c, "")));
        obj_set(c, o, "responseText", jv_str(js_str(c, "")));
        obj_set(c, o, "response", jv_str(js_str(c, "")));
        obj_set(c, o, "responseType", jv_str(js_str(c, "")));
        obj_set(c, o, "responseURL", jv_str(js_str(c, "")));
        obj_set(c, o, "withCredentials", jv_bool(0));
        obj_set(c, o, "timeout", jv_num(0));
        return jv_obj(o);
    }
    if (js_lex_eq("Object.assign", path, 13)) {
        if (nargs < 1) return jv_undef();
        JValue target = args[0];
        if (target.kind != JV_OBJ) { JObj *o = new_obj(c); if (!o) return jv_undef(); target = jv_obj(o); }
        for (int k = 1; k < nargs; k++) {
            if (args[k].kind == JV_OBJ && args[k].v.o) {
                JObj *src = args[k].v.o;
                for (int i = 0; i < src->n; i++) {
                    Prop *p = obj_get(target.v.o, src->p[i].key);
                    if (p) p->v = src->p[i].v; else obj_set(c, target.v.o, src->p[i].key, src->p[i].v);
                }
            } else if (args[k].kind == JV_ARR) {
                Arr *ar = as_arr(args[k]);
                for (int i = 0; i < ar->n; i++) {
                    char ib[24]; int p2 = 0; int x = i; char t[24]; int tn = 0;
                    if (!x) ib[p2++] = '0';
                    while (x) { t[tn++] = (char)('0' + x % 10); x /= 10; }
                    while (tn) ib[p2++] = t[--tn];
                    ib[p2] = 0;
                    obj_set(c, target.v.o, js_str(c, ib)->s, ar->v[i]);
                }
            }
        }
        return target;
    }
    if (js_lex_eq("Object.create", path, 13)) {
        JObj *o = new_obj(c);
        if (!o) return jv_undef();
        if (nargs > 0 && args[0].kind == JV_OBJ) o->proto = args[0].v.o;
        return jv_obj(o);
    }
    if (js_lex_eq("Object.defineProperty", path, 21)) {
        if (nargs < 3 || args[0].kind != JV_OBJ || !args[0].v.o) return nargs ? args[0] : jv_undef();
        JObj *o = args[0].v.o;
        JStr *ks = js_val_to_str(c, args[1]);
        if (!ks) return args[0];
        Prop *p = obj_get(o, ks->s);
        if (!p) p = obj_set(c, o, js_strn(c, ks->s, ks->len)->s, jv_undef());
        if (p && args[2].kind == JV_OBJ && args[2].v.o) {
            JObj *d = args[2].v.o;
            Prop *vp = obj_get(d, "value");
            Prop *gp = obj_get(d, "get");
            Prop *sp = obj_get(d, "set");
            if (vp) p->v = vp->v;
            if (gp && gp->v.kind == JV_FUN) { p->getter = gp->v; p->has_get = 1; }
            if (sp && sp->v.kind == JV_FUN) { p->setter = sp->v; p->has_set = 1; }
        }
        return args[0];
    }
    if (js_lex_eq("Object.freeze", path, 13) || js_lex_eq("Object.seal", path, 11)) {
        if (nargs > 0 && args[0].kind == JV_OBJ && args[0].v.o) args[0].v.o->frozen = 1;
        return nargs ? args[0] : jv_undef();
    }
    if (js_lex_eq("Object.keys", path, 11) || js_lex_eq("Object.values", path, 13) || js_lex_eq("Object.entries", path, 14)) {
        JValue out = arr_new(c, 8);
        if (nargs > 0 && args[0].kind == JV_OBJ && args[0].v.o) {
            JObj *o = args[0].v.o;
            for (int i = 0; i < o->n; i++) {
                if (js_lex_eq("Object.keys", path, 11)) arr_push(c, as_arr(out), jv_str(js_str(c, o->p[i].key)));
                else if (js_lex_eq("Object.values", path, 13)) arr_push(c, as_arr(out), o->p[i].v);
                else {
                    JValue pair = arr_new(c, 2);
                    arr_push(c, as_arr(pair), jv_str(js_str(c, o->p[i].key)));
                    arr_push(c, as_arr(pair), o->p[i].v);
                    arr_push(c, as_arr(out), pair);
                }
            }
        } else if (nargs > 0 && args[0].kind == JV_ARR) {
            Arr *ar = as_arr(args[0]);
            for (int i = 0; i < ar->n; i++) {
                char ib[24]; int p2 = 0; int x = i; char t[24]; int tn = 0;
                if (!x) ib[p2++] = '0';
                while (x) { t[tn++] = (char)('0' + x % 10); x /= 10; }
                while (tn) ib[p2++] = t[--tn];
                ib[p2] = 0;
                JStr *ks = js_strn(c, ib, p2);
                if (js_lex_eq("Object.keys", path, 11)) arr_push(c, as_arr(out), jv_str(ks));
                else if (js_lex_eq("Object.values", path, 13)) arr_push(c, as_arr(out), ar->v[i]);
                else {
                    JValue pair = arr_new(c, 2);
                    arr_push(c, as_arr(pair), jv_str(ks));
                    arr_push(c, as_arr(pair), ar->v[i]);
                    arr_push(c, as_arr(out), pair);
                }
            }
        }
        return out;
    }
    if (js_lex_eq("Array.isArray", path, 13)) { JValue b; b.kind=JV_BOOL; b.v.b=(nargs>0 && args[0].kind==JV_ARR); return b; }
    if (js_lex_eq("Array.from", path, 10)) {
        JValue out = arr_new(c, 8);
        if (nargs > 0) {
            JValue src = args[0];
            int idx = 0;
            if (src.kind == JV_ARR && src.v.o) {
                Arr *ar = as_arr(src);
                for (int i = 0; i < ar->n; i++) {
                    JValue val = ar->v[i];
                    if (nargs > 1 && args[1].kind == JV_FUN) {
                        JValue ca[2]; ca[0] = val; ca[1] = jv_num(idx * JS_SCALE);
                        val = call_fn(c, args[1].v.f, ca, 2, 1);
                        if (g_flow.done == 4) return jv_undef();
                    }
                    arr_push(c, as_arr(out), val); idx++;
                }
            } else if (src.kind == JV_STR && src.v.s) {
                for (int i = 0; i < src.v.s->len; i++) {
                    JValue val = jv_str(js_strn(c, &src.v.s->s[i], 1));
                    if (nargs > 1 && args[1].kind == JV_FUN) {
                        JValue ca[2]; ca[0] = val; ca[1] = jv_num(idx * JS_SCALE);
                        val = call_fn(c, args[1].v.f, ca, 2, 1);
                        if (g_flow.done == 4) return jv_undef();
                    }
                    arr_push(c, as_arr(out), val); idx++;
                }
            } else if (src.kind == JV_OBJ && src.v.o && src.v.o->kind == JOBJ_MAP) {
                JObj *m = src.v.o;
                for (int i = 0; i + 1 < m->nent; i += 2) {
                    JValue pair = arr_new(c, 2);
                    arr_push(c, as_arr(pair), m->ent[i]);
                    arr_push(c, as_arr(pair), m->ent[i + 1]);
                    JValue val = pair;
                    if (nargs > 1 && args[1].kind == JV_FUN) {
                        JValue ca[2]; ca[0] = val; ca[1] = jv_num(idx * JS_SCALE);
                        val = call_fn(c, args[1].v.f, ca, 2, 1);
                        if (g_flow.done == 4) return jv_undef();
                    }
                    arr_push(c, as_arr(out), val); idx++;
                }
            } else if (src.kind == JV_OBJ && src.v.o && src.v.o->kind == JOBJ_SET) {
                JObj *m = src.v.o;
                for (int i = 0; i < m->nent; i++) {
                    JValue val = m->ent[i];
                    if (nargs > 1 && args[1].kind == JV_FUN) {
                        JValue ca[2]; ca[0] = val; ca[1] = jv_num(idx * JS_SCALE);
                        val = call_fn(c, args[1].v.f, ca, 2, 1);
                        if (g_flow.done == 4) return jv_undef();
                    }
                    arr_push(c, as_arr(out), val); idx++;
                }
            } else if (src.kind == JV_OBJ && src.v.o) {
                Prop *lp = obj_get(src.v.o, "length");
                int len = lp ? (int)(js_to_num(c, lp->v) / JS_SCALE) : 0;
                for (int i = 0; i < len; i++) {
                    char ib[24]; int p2 = 0; int x = i; char t[24]; int tn = 0;
                    if (!x) ib[p2++] = '0';
                    while (x) { t[tn++] = (char)('0' + x % 10); x /= 10; }
                    while (tn) ib[p2++] = t[--tn];
                    ib[p2] = 0;
                    JValue val = jv_undef();
                    Prop *ip = obj_get(src.v.o, js_strn(c, ib, p2)->s);
                    if (ip) val = ip->v;
                    if (nargs > 1 && args[1].kind == JV_FUN) {
                        JValue ca[2]; ca[0] = val; ca[1] = jv_num(idx * JS_SCALE);
                        val = call_fn(c, args[1].v.f, ca, 2, 1);
                        if (g_flow.done == 4) return jv_undef();
                    }
                    arr_push(c, as_arr(out), val); idx++;
                }
            }
        }
        return out;
    }
    if (js_lex_eq("Array.of", path, 8)) {
        JValue out = arr_new(c, nargs);
        for (int i = 0; i < nargs; i++) arr_push(c, as_arr(out), args[i]);
        return out;
    }
    if (js_lex_eq("String.fromCharCode", path, 19)) { char ch[2]; ch[0]=(nargs>0)?(char)(js_to_num(c,args[0])/JS_SCALE):0; ch[1]=0; JStr*s=js_strn(c,ch,1); JValue r; r.kind=JV_STR; r.v.s=s; return r; }
    if (js_lex_eq("Number.isNaN", path, 12)) { JValue b; b.kind=JV_BOOL; b.v.b=0; return b; }
    if (js_lex_eq("Number.isFinite", path, 15)) { JValue b; b.kind=JV_BOOL; b.v.b=(nargs>0 && args[0].kind==JV_NUM); return b; }
    if (js_lex_eq("Number.parseInt", path, 15) || js_lex_eq("Number.parseFloat", path, 17)) { JValue r; r.kind=JV_NUM; r.v.n=(nargs>0)?js_to_num(c,args[0]):0; return r; }
    /* Promise-like then/catch/finally shim: call callback immediately with a response-like object. */
    if (js_lex_eq("then", path, 4)) {
        if (nargs > 0 && args[0].kind == JV_FUN) {
            JObj *o=new_obj(c); JValue a0;
            if(o){ JValue v; v.kind=JV_BOOL; v.v.b=1; obj_set(c,o,"ok",v); v.kind=JV_NUM; v.v.n=200*JS_SCALE; obj_set(c,o,"status",v); v.kind=JV_STR; v.v.s=js_str(c,""); obj_set(c,o,"_body",v); v.kind=JV_FUN; v.v.f=0; obj_set(c,o,"text",v); obj_set(c,o,"json",v); a0.kind=JV_OBJ; a0.v.o=o; }
            else a0=jv_null();
            call_fn(c, args[0].v.f, &a0, 1, 1);
        }
        JObj *o2=new_obj(c); JValue r; if(o2){ JValue v; v.kind=JV_FUN; v.v.f=0; obj_set(c,o2,"then",v); obj_set(c,o2,"catch",v); r.kind=JV_OBJ; r.v.o=o2; return r; }
        return jv_null();
    }
    if (js_lex_eq("catch", path, 5) || js_lex_eq("finally", path, 7)) {
        if (js_lex_eq("finally", path, 7) && nargs > 0 && args[0].kind == JV_FUN) call_fn(c, args[0].v.f, 0, 0, 1);
        JObj *o2=new_obj(c); JValue r; if(o2){ JValue v; v.kind=JV_FUN; v.v.f=0; obj_set(c,o2,"then",v); obj_set(c,o2,"catch",v); r.kind=JV_OBJ; r.v.o=o2; return r; }
        return jv_null();
    }
    if (js_lex_eq("Object.getPrototypeOf", path, 19)) {
        if (nargs < 1) return jv_null();
        JValue v = args[0];
        if (v.kind == JV_OBJ && v.v.o) {
            if (v.v.o->proto) return jv_obj(v.v.o->proto);
            if (c->win) {
                Prop *cp = obj_get(c->win, "Object");
                if (cp && cp->v.kind == JV_FUN && cp->v.v.f) {
                    JObj *op = fn_proto(c, cp->v.v.f);
                    if (op) return jv_obj(op);
                }
            }
            return jv_null();
        }
        if (v.kind == JV_ARR && c->win) {
            Prop *cp = obj_get(c->win, "Array");
            if (cp && cp->v.kind == JV_FUN && cp->v.v.f) {
                JObj *ap = fn_proto(c, cp->v.v.f);
                if (ap) return jv_obj(ap);
            }
        }
        return jv_null();
    }
    if (js_lex_eq("Object.setPrototypeOf", path, 22)) {
        if (nargs >= 2 && args[0].kind == JV_OBJ && args[0].v.o) {
            args[0].v.o->proto = (args[1].kind == JV_OBJ) ? args[1].v.o : 0;
            return args[0];
        }
        return nargs ? args[0] : jv_undef();
    }
    if (js_lex_eq("Object.getOwnPropertyNames", path, 26)) {
        JValue out = arr_new(c, 8);
        if (nargs > 0 && args[0].kind == JV_OBJ && args[0].v.o) {
            JObj *o = args[0].v.o;
            for (int i = 0; i < o->n; i++) arr_push(c, as_arr(out), jv_str(js_str(c, o->p[i].key)));
        } else if (nargs > 0 && args[0].kind == JV_ARR && args[0].v.o) {
            Arr *ar = as_arr(args[0]);
            for (int i = 0; i < ar->n; i++) {
                char b[24]; int p2 = 0; int x = i;
                if (!x) b[p2++] = '0';
                char t[24]; int tn = 0;
                while (x) { t[tn++] = (char)('0' + x % 10); x /= 10; }
                while (tn) b[p2++] = t[--tn];
                b[p2] = 0;
                arr_push(c, as_arr(out), jv_str(js_strn(c, b, p2)));
            }
            arr_push(c, as_arr(out), jv_str(js_str(c, "length")));
        }
        return out;
    }
    if (js_lex_eq("Object.isFrozen", path, 15)) {
        if (nargs > 0 && args[0].kind == JV_OBJ && args[0].v.o) return jv_bool(args[0].v.o->frozen);
        return jv_bool(0);
    }
    if (js_lex_eq("Object.isSealed", path, 15)) {
        if (nargs > 0 && args[0].kind == JV_OBJ && args[0].v.o) return jv_bool(args[0].v.o->frozen);
        return jv_bool(0);
    }
    if (js_lex_eq("queueMicrotask", path, 14)) {
        if (nargs > 0 && args[0].kind == JV_FUN && args[0].v.f)
            js_queue_call(c, args[0], jv_undef(), 0, 0);
        return jv_undef();
    }
    if (js_lex_eq("performance.now", path, 15) || js_lex_eq("now", path, 3)) {
        return jv_num(c->now_ms * JS_SCALE);
    }
    if (js_lex_eq("requestAnimationFrame", path, 21) || js_lex_eq("requestIdleCallback", path, 19)) {
        if (nargs > 0 && args[0].kind == JV_FUN) {
            JObj *d=new_obj(c); JValue arg;
            if(d){ JValue v; v.kind=JV_NUM; v.v.n=50*JS_SCALE; obj_set(c,d,"timeRemaining",v); v.kind=JV_BOOL; v.v.b=0; obj_set(c,d,"didTimeout",v); arg.kind=JV_OBJ; arg.v.o=d; }
            else arg=jv_num(c->now_ms*JS_SCALE);
            call_fn(c,args[0].v.f,&arg,1,1);
        }
        JValue id; id.kind=JV_NUM; id.v.n=1*JS_SCALE; return id;
    }
    if (js_lex_eq("addEventListener", path, 16) || js_lex_eq("document.addEventListener", path, 24) || js_lex_eq("window.addEventListener", path, 22)) {
        /* fire load/DOMContentLoaded immediately for simple pages */
        if (nargs > 1 && args[1].kind == JV_FUN) {
            int fire = 0;
            if (nargs > 0 && args[0].kind == JV_STR && args[0].v.s) {
                const char *ev=args[0].v.s->s;
                if (js_lex_eq(ev,"load",4) || js_lex_eq(ev,"DOMContentLoaded",16) || js_lex_eq(ev,"readystatechange",16)) fire=1;
            }
            if (fire) call_fn(c, args[1].v.f, 0, 0, 1);
        }
        return jv_undef();
    }
    if (js_lex_eq("cancelAnimationFrame", path, 20) || js_lex_eq("cancelIdleCallback", path, 18)) return jv_undef();
    if (js_lex_eq("__httpGet", path, 9) || js_lex_eq("fetchSync", path, 9) || js_lex_eq("fetch", path, 5)) {
        int is_fetch = js_lex_eq("fetch", path, 5);
        if (nargs < 1 || args[0].kind != JV_STR || !args[0].v.s) {
            if (is_fetch) return promise_rejected(c, jv_str(js_str(c, "TypeError: invalid URL")));
            return jv_null();
        }
        if (!g_host_set || !g_host.http_get) {
            if (is_fetch) return promise_rejected(c, jv_str(js_str(c, "TypeError: network unavailable")));
            return jv_null();
        }
        int cap = 256*1024;
        char *buf = (char*)js_alloc(c, (size_t)cap);
        if(!buf) {
            if (is_fetch) return promise_rejected(c, jv_str(js_str(c, "RangeError: out of memory")));
            return jv_null();
        }
        int len=0; int rc = g_host.http_get(g_host_user, args[0].v.s->s, buf, cap, &len);
        if(rc!=0 || len<0) {
            if (is_fetch) return promise_rejected(c, jv_str(js_str(c, "TypeError: Failed to fetch")));
            return jv_null();
        }
        buf[len]=0;
        { int ncopy=len; if(ncopy>4095) ncopy=4095; for(int i=0;i<ncopy;i++) g_last_fetch_body[i]=buf[i]; g_last_fetch_body[ncopy]=0; g_last_fetch_body_len=ncopy; }
        JStr *s = js_strn(c, buf, len);
        if(!s) {
            if (is_fetch) return promise_rejected(c, jv_str(js_str(c, "RangeError: out of memory")));
            return jv_null();
        }
        if (is_fetch) {
            JObj *o = new_obj_kind(c, JOBJ_RESPONSE);
            if (!o) return promise_rejected(c, jv_str(js_str(c, "RangeError: out of memory")));
            obj_set(c, o, "ok", jv_bool(1));
            obj_set(c, o, "status", jv_num(200 * JS_SCALE));
            obj_set(c, o, "statusText", jv_str(js_str(c, "OK")));
            obj_set(c, o, "url", args[0]);
            obj_set(c, o, "type", jv_str(js_str(c, "basic")));
            obj_set(c, o, "redirected", jv_bool(0));
            obj_set(c, o, "bodyUsed", jv_bool(0));
            obj_set(c, o, "_body", jv_str(s));
            obj_set(c, o, "body", jv_str(s));
            JObj *hd = new_obj_kind(c, JOBJ_HEADERS);
            if (hd) {
                obj_set(c, hd, "content-type", jv_str(js_str(c, "text/html; charset=utf-8")));
                obj_set(c, o, "headers", jv_obj(hd));
            }
            return promise_resolved(c, jv_obj(o));
        }
        JValue r; r.kind=JV_STR; r.v.s=s; return r;
    }

    if (js_lex_eq("console.log", path, 11)) {
        char line[256]; int o = 0;
        line[0] = 0;
        for (int i = 0; i < nargs && o < 240; i++) {
            if (i > 0 && o < 248) line[o++] = ' ';
            JStr *s = js_val_to_str(c, args[i]);
            if (!s) continue;
            for (int k = 0; k < s->len && o < 250; k++) line[o++] = s->s[k];
        }
        line[o] = 0;
        js_log(c, line);
        return jv_undef();
    }
    if (js_lex_eq("console.warn", path, 12) || js_lex_eq("console.error", path, 13) || js_lex_eq("console.info", path, 12) || js_lex_eq("console.debug", path, 13) || js_lex_eq("console.table", path, 13) || js_lex_eq("console.assert", path, 14) || js_lex_eq("console.dir", path, 11) || js_lex_eq("console.time", path, 12) || js_lex_eq("console.timeEnd", path, 15) || js_lex_eq("console.group", path, 13) || js_lex_eq("console.groupEnd", path, 16)) {
        char line[256]; int o = 0; line[0] = 0;
        for (int i = 0; i < nargs && o < 240; i++) {
            JStr *s = js_val_to_str(c, args[i]);
            for (int k = 0; k < s->len && o < 250; k++) line[o++] = s->s[k];
        }
        line[o] = 0;
        js_log(c, line);
        return jv_undef();
    }
    if (js_lex_eq("document.write", path, 14)) {
        for (int i = 0; i < nargs; i++) {
             
            JStr *w = js_val_to_str(c, args[i]);
            if (!w) { js_err(c, c->oom ? "out of memory" : "document.write: bad value", 0); break; }
            js_doc_write(c, w->s);
        }
        return jv_undef();
    }
    if (js_lex_eq("document.getElementById", path, 22)) {
        if (nargs < 1) return jv_null();
        JStr *want = js_val_to_str(c, args[0]);
        if (!want) return jv_null();
        for (int i = 0; i < c->n_els; i++)
            if ((int)strlen(c->els[i].id) == want->len && js_lex_eq(c->els[i].id, want->s, want->len)) {
                DomEl *de = (DomEl *)js_alloc(c, sizeof(DomEl));
                if (!de) return jv_null();
                de->kind = JOBJ_DOM; de->c = c; de->el = (void *)c->els[i].el;
                for (int k = 0; k < want->len && k < 63; k++) de->id[k] = want->s[k];
                de->id[63] = 0;
                JValue v; v.kind = JV_OBJ; v.v.o = (JObj *)de;
                return v;
            }
        return jv_null();
    }
     
    if (js_lex_eq("document.querySelector", path, 22)) {
        if (nargs > 0 && args[0].kind == JV_STR && args[0].v.s) {
            const char *sel = args[0].v.s->s;
            if (sel && (js_lex_eq(sel,"body",4) || js_lex_eq(sel,"html",4) || js_lex_eq(sel,"head",4))) {
                /* return a simple element object */
                JObj *o=new_obj(c); if(!o) return jv_null();
                JValue v; v.kind=JV_STR; v.v.s=js_str(c, sel); obj_set(c,o,"tagName",v);
                v.v.s=js_str(c,""); obj_set(c,o,"id",v); obj_set(c,o,"className",v); obj_set(c,o,"innerHTML",v); obj_set(c,o,"textContent",v);
                { JObj *st=new_obj(c); if(st){ JValue sv; sv.kind=JV_OBJ; sv.v.o=st; obj_set(c,o,"style",sv);} }
                { JObj *cl=new_obj(c); if(cl){ JValue fv; fv.kind=JV_FUN; fv.v.f=0; obj_set(c,cl,"add",fv); obj_set(c,cl,"remove",fv); obj_set(c,cl,"contains",fv); obj_set(c,cl,"toggle",fv); fv.kind=JV_OBJ; fv.v.o=cl; obj_set(c,o,"classList",fv);} }
                v.kind=JV_FUN; v.v.f=0; obj_set(c,o,"appendChild",v); obj_set(c,o,"removeChild",v); obj_set(c,o,"setAttribute",v); obj_set(c,o,"getAttribute",v); obj_set(c,o,"addEventListener",v); obj_set(c,o,"removeEventListener",v); obj_set(c,o,"querySelector",v); obj_set(c,o,"querySelectorAll",v);
                JValue r; r.kind=JV_OBJ; r.v.o=o; return r;
            }
        }
        return jv_null();
    }
    if (js_lex_eq("document.getElementsByTagName", path, 28) || js_lex_eq("document.getElementsByClassName", path, 30)) {
        JObj *o=new_obj(c); if(!o) return jv_null();
        JValue len; len.kind=JV_NUM; len.v.n=0; obj_set(c,o,"length",len);
        JValue v; v.kind=JV_OBJ; v.v.o=o; return v;
    }
    if (js_lex_eq("document.querySelectorAll", path, 24)) {
        JValue a = arr_new(c, 0);
        return a;
    }
    if (js_lex_eq("document.createTextNode", path, 23) || js_lex_eq("document.createDocumentFragment", path, 31) || js_lex_eq("document.createComment", path, 22)) {
        JObj *o=new_obj(c); if(!o) return jv_null();
        JValue v; v.kind=JV_OBJ; v.v.o=o; return v;
    }
    if (js_lex_eq("document.createElement", path, 21)) {
        JObj *o = new_obj(c); if(!o) return jv_null();
        JValue v; v.kind=JV_STR; v.v.s=(nargs>0&&args[0].kind==JV_STR)?args[0].v.s:js_str(c,"div"); obj_set(c,o,"tagName",v);
        v.kind=JV_STR; v.v.s=js_str(c,""); obj_set(c,o,"id",v); obj_set(c,o,"className",v); obj_set(c,o,"innerHTML",v); obj_set(c,o,"textContent",v);
        { JObj *st=new_obj(c); if(st){ JValue sv; sv.kind=JV_OBJ; sv.v.o=st; obj_set(c,o,"style",sv);} }
        { JObj *cl=new_obj(c); if(cl){ JValue fv; fv.kind=JV_FUN; fv.v.f=0; obj_set(c,cl,"add",fv); obj_set(c,cl,"remove",fv); obj_set(c,cl,"contains",fv); obj_set(c,cl,"toggle",fv); fv.kind=JV_OBJ; fv.v.o=cl; obj_set(c,o,"classList",fv);} }
        v.kind=JV_FUN; v.v.f=0; obj_set(c,o,"appendChild",v); obj_set(c,o,"removeChild",v); obj_set(c,o,"setAttribute",v); obj_set(c,o,"getAttribute",v); obj_set(c,o,"addEventListener",v); obj_set(c,o,"removeEventListener",v); obj_set(c,o,"getContext",v); obj_set(c,o,"play",v); obj_set(c,o,"pause",v); obj_set(c,o,"load",v);
        JValue r; r.kind = JV_OBJ; r.v.o = o;
        return r;
    }
    if (js_lex_eq("document.addEventListener", path, 24) ||
        js_lex_eq("document.removeEventListener", path, 27) ||
        js_lex_eq("window.addEventListener", path, 22) ||
        js_lex_eq("window.removeEventListener", path, 25)) {
        return jv_undef();
    }
     
    if (js_lex_eq("Math.random", path, 11)) {
        unsigned long long x = c->rng;
        x ^= x << 13; x ^= x >> 7; x ^= x << 17;
        c->rng = x;
         
        return jv_num((long long)((x >> 11) * JS_SCALE / 9007199254740992LL));
    }
     
    if (js_lex_eq("Date.now", path, 8)) return jv_num(c->now_ms * JS_SCALE);
    if (js_lex_eq("Math.floor", path, 10)) {
        long long n = nargs ? js_to_num(c, args[0]) : 0;
        if (n < 0) { long long q = n / JS_SCALE; return jv_num((q - 1) * JS_SCALE); }
        return jv_num((n / JS_SCALE) * JS_SCALE);
    }
    if (js_lex_eq("Math.abs", path, 8)) {
        long long n = nargs ? js_to_num(c, args[0]) : 0;
        return jv_num(n < 0 ? -n : n);
    }
    if (js_lex_eq("Math.max", path, 8) || js_lex_eq("Math.min", path, 8)) {
        if (!nargs) return jv_num(0);
        int mx = js_lex_eq("Math.max", path, 8);
        long long best = js_to_num(c, args[0]);
        for (int i = 1; i < nargs; i++) {
            long long x = js_to_num(c, args[i]);
            if (mx ? x > best : x < best) best = x;
        }
        return jv_num(best);
    }
    if (js_lex_eq("Math.round", path, 10) || js_lex_eq("Math.ceil", path, 9) || js_lex_eq("Math.trunc", path, 10) || js_lex_eq("Math.sign", path, 9)) {
        long long n = nargs?js_to_num(c,args[0]):0;
        if (js_lex_eq("Math.sign", path, 9)) return jv_num(n>0?JS_SCALE:(n<0?-JS_SCALE:0));
        if (js_lex_eq("Math.trunc", path, 10)) return jv_num((n/JS_SCALE)*JS_SCALE);
        if (js_lex_eq("Math.ceil", path, 9)) { long long q=n/JS_SCALE; if(n%JS_SCALE!=0 && n>0) q++; return jv_num(q*JS_SCALE); }
        long long q=n/JS_SCALE; long long rem=n%JS_SCALE; if(rem>=JS_SCALE/2) q++; if(rem<=-(JS_SCALE/2)) q--; return jv_num(q*JS_SCALE);
    }
    if (js_lex_eq("Math.pow", path, 8)) { long long b=nargs>0?js_to_num(c,args[0])/JS_SCALE:0; long long e=nargs>1?js_to_num(c,args[1])/JS_SCALE:0; long long r=1; for(long long i=0;i<e && i<31;i++) r*=b; return jv_num(r*JS_SCALE); }
    if (js_lex_eq("Math.sqrt", path, 9)) { long long n=nargs>0?js_to_num(c,args[0]):0; if(n<=0) return jv_num(0); long long x=n/JS_SCALE; long long r=0; while((r+1)*(r+1)<=x) r++; return jv_num(r*JS_SCALE); }
    return jv_undef();
}

 
static void js_xhr_queue_event(MystiJSCtx *c, JObj *o, const char *type) {
    if (!o) return;
    JObj *ev = new_obj(c);
    if (!ev) return;
    obj_set(c, ev, "type", jv_str(js_str(c, type)));
    obj_set(c, ev, "target", jv_obj(o));
    obj_set(c, ev, "currentTarget", jv_obj(o));
    obj_set(c, ev, "lengthComputable", jv_bool(1));
    obj_set(c, ev, "loaded", jv_num(0));
    obj_set(c, ev, "total", jv_num(0));
    JValue evv = jv_obj(ev);
    char onname[48]; int k = 0;
    onname[k++] = 'o'; onname[k++] = 'n';
    for (int i = 0; type[i] && k < 46; i++) onname[k++] = type[i];
    onname[k] = 0;
    Prop *p = obj_get(o, onname);
    if (p && p->v.kind == JV_FUN && p->v.v.f) js_queue_call(c, p->v, jv_obj(o), &evv, 1);
    Prop *ep = obj_get(o, "_ev");
    if (ep && ep->v.kind == JV_ARR) {
        Arr *ea = as_arr(ep->v);
        for (int i = 0; i < ea->n; i++) {
            JValue it = ea->v[i];
            if (it.kind != JV_OBJ || !it.v.o) continue;
            Prop *tp = obj_get(it.v.o, "type");
            Prop *fp = obj_get(it.v.o, "fn");
            if (!fp || fp->v.kind != JV_FUN || !fp->v.v.f) continue;
            int match = 0;
            if (tp && tp->v.kind == JV_STR && tp->v.v.s) {
                JStr *ts = tp->v.v.s;
                int ll = 0; while (type[ll]) ll++;
                if (ts->len == ll) { match = 1; for (int q = 0; q < ll; q++) if (ts->s[q] != type[q]) { match = 0; break; } }
            }
            if (match) { JValue av = evv; js_queue_call(c, fp->v, jv_obj(o), &av, 1); }
        }
    }
}

static int js_strict_eq(JValue a, JValue b) {
    if (a.kind != b.kind) return 0;
    switch (a.kind) {
    case JV_UNDEF: case JV_NULL: return 1;
    case JV_BOOL: return a.v.b == b.v.b;
    case JV_NUM: return a.v.n == b.v.n;
    case JV_STR:
        if (!a.v.s || !b.v.s) return a.v.s == b.v.s;
        if (a.v.s->len != b.v.s->len) return 0;
        for (int i = 0; i < a.v.s->len; i++) if (a.v.s->s[i] != b.v.s->s[i]) return 0;
        return 1;
    case JV_OBJ: return a.v.o == b.v.o;
    case JV_ARR: return a.v.a == b.v.a;
    case JV_FUN: return a.v.f == b.v.f;
    }
    return 0;
}

static void js_civil_from_days(long long z, int *y, int *m, int *d) {
    z += 719468;
    long long era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned long long doe = (unsigned long long)(z - era * 146097);
    unsigned long long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long long yy = (long long)yoe + era * 400;
    unsigned long long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned long long mp = (5 * doy + 2) / 153;
    unsigned long long dd = doy - (153 * mp + 2) / 5 + 1;
    unsigned long long mm = mp + (mp < 10 ? 3 : (unsigned long long)-9);
    *y = (int)(yy + (mm <= 2));
    *m = (int)mm;
    *d = (int)dd;
}

static void js_iso_string(long long ts, char *out, int cap) {
    long long days = ts / 86400000LL;
    long long rem = ts % 86400000LL;
    if (rem < 0) { rem += 86400000LL; days--; }
    int h = (int)(rem / 3600000LL); rem %= 3600000LL;
    int mi = (int)(rem / 60000LL); rem %= 60000LL;
    int se = (int)(rem / 1000LL);
    int ms = (int)(rem % 1000LL);
    int y, mo, d;
    js_civil_from_days(days, &y, &mo, &d);
    char tmp[16];
    int o = 0;
    /* YYYY-MM-DDTHH:MM:SS.sssZ */
    #define PUTN(v, w) do { int n_=(v); char b_[8]; for (int i_=0;i_<w;i_++){ b_[w-1-i_]=(char)('0'+n_%10); n_/=10; } for (int i_=0;i_<w && o<cap-1;i_++) out[o++]=b_[i_]; } while(0)
    PUTN(y, 4); if (o < cap-1) out[o++]='-';
    PUTN(mo, 2); if (o < cap-1) out[o++]='-';
    PUTN(d, 2); if (o < cap-1) out[o++]='T';
    PUTN(h, 2); if (o < cap-1) out[o++]=':';
    PUTN(mi, 2); if (o < cap-1) out[o++]=':';
    PUTN(se, 2); if (o < cap-1) out[o++]='.';
    PUTN(ms, 3); if (o < cap-1) out[o++]='Z';
    #undef PUTN
    if (cap > 0) out[o < cap ? o : cap-1] = 0;
    (void)tmp;
}

static JValue js_json_parse_value(MystiJSCtx *c, JStr *src, int *ok) {
    JsonP p;
    p.c = c; p.s = src ? src->s : ""; p.len = src ? src->len : 0; p.i = 0; p.bad = 0;
    JValue v = json_value(&p);
    if (p.bad) { if (ok) *ok = 0; return jv_undef(); }
    if (ok) *ok = 1;
    return v;
}


/* ---- small backtracking regular expression engine ---- */
#define RE_MAX_INST 256
#define RE_MAX_GROUP 9
enum { RE_LIT, RE_CLASS, RE_ANY, RE_BOL, RE_EOL, RE_WB, RE_NWB, RE_SEQ, RE_ALT, RE_REP, RE_GROUP, RE_EMPTY };
enum { RI_CHAR, RI_CLASS, RI_ANY, RI_BOL, RI_EOL, RI_WB, RI_NWB, RI_SAVE, RI_SPLIT, RI_JMP, RI_MATCH };
typedef struct ReNode ReNode;
struct ReNode {
    int type;
    int ch;
    int min, max, lazy;
    unsigned char cls[32];
    ReNode *a, *b;
};
typedef struct {
    MystiJSCtx *c;
    const char *p;
    int len, pos;
    int ngroups;
    int bad;
    int icase;
} ReParser;
typedef struct {
    int op, a, b;
    unsigned char cls[32];
} ReInst;
typedef struct {
    ReInst *ins;
    int n;
    int icase, multiline, dotall;
} ReProg;

static ReNode *re_new(MystiJSCtx *c, int type) {
    ReNode *n = (ReNode *)js_alloc(c, sizeof(ReNode));
    if (!n) return 0;
    memset(n, 0, sizeof(*n));
    n->type = type;
    return n;
}
static void re_set_range(unsigned char *cls, int lo, int hi) {
    for (int i = lo; i <= hi && i < 256; i++) cls[i >> 3] |= (unsigned char)(1u << (i & 7));
}
static void re_set_char(unsigned char *cls, int ch) {
    if (ch >= 0 && ch < 256) cls[ch >> 3] |= (unsigned char)(1u << (ch & 7));
}
static int re_has_char(const unsigned char *cls, int ch) {
    if (ch < 0 || ch >= 256) return 0;
    return (cls[ch >> 3] >> (ch & 7)) & 1;
}
static void re_class_escape(unsigned char *cls, int e) {
    unsigned char tmp[32];
    memset(tmp, 0, 32);
    int lower = e;
    if (e >= 'A' && e <= 'Z') lower = e + 32;
    if (lower == 'd') re_set_range(tmp, '0', '9');
    else if (lower == 'w') { re_set_range(tmp, '0', '9'); re_set_range(tmp, 'A', 'Z'); re_set_range(tmp, 'a', 'z'); re_set_char(tmp, '_'); }
    else if (lower == 's') { re_set_char(tmp, ' '); re_set_char(tmp, '\t'); re_set_char(tmp, '\n'); re_set_char(tmp, '\r'); re_set_char(tmp, '\f'); re_set_char(tmp, '\v'); }
    else if (lower == 'n') re_set_char(tmp, '\n');
    else if (lower == 'r') re_set_char(tmp, '\r');
    else if (lower == 't') re_set_char(tmp, '\t');
    if (e != lower) {
        for (int i = 0; i < 32; i++) tmp[i] = (unsigned char)~tmp[i];
    } else if (lower != 'd' && lower != 'w' && lower != 's' && lower != 'n' && lower != 'r' && lower != 't') {
        re_set_char(tmp, e);
    }
    for (int i = 0; i < 32; i++) cls[i] |= tmp[i];
}
static ReNode *re_parse_alt(ReParser *P);
static ReNode *re_parse_atom(ReParser *P) {
    if (P->pos >= P->len) return 0;
    int ch = (unsigned char)P->p[P->pos];
    if (ch == '(') {
        P->pos++;
        int cap = 1;
        if (P->pos < P->len && P->p[P->pos] == '?') {
            cap = 0;
            P->pos++;
            if (P->pos < P->len && (P->p[P->pos] == '=' || P->p[P->pos] == '!')) P->pos++;
            else if (P->pos < P->len && P->p[P->pos] == ':') P->pos++;
        }
        int idx = 0;
        if (cap) {
            if (P->ngroups < RE_MAX_GROUP) idx = ++P->ngroups;
            else idx = 0;
        }
        ReNode *sub = re_parse_alt(P);
        if (P->pos < P->len && P->p[P->pos] == ')') P->pos++;
        if (idx) {
            ReNode *g = re_new(P->c, RE_GROUP);
            if (!g) return 0;
            g->ch = idx; g->a = sub;
            return g;
        }
        return sub ? sub : re_new(P->c, RE_EMPTY);
    }
    if (ch == '[') {
        P->pos++;
        ReNode *n = re_new(P->c, RE_CLASS);
        if (!n) return 0;
        int neg = 0;
        if (P->pos < P->len && P->p[P->pos] == '^') { neg = 1; P->pos++; }
        int first = 1;
        while (P->pos < P->len && (P->p[P->pos] != ']' || first)) {
            first = 0;
            int c = (unsigned char)P->p[P->pos++];
            if (c == '\\' && P->pos < P->len) {
                int e = (unsigned char)P->p[P->pos++];
                if (e == 'd' || e == 'D' || e == 'w' || e == 'W' || e == 's' || e == 'S') {
                    re_class_escape(n->cls, e);
                    continue;
                }
                if (e == 'n') c = '\n'; else if (e == 'r') c = '\r'; else if (e == 't') c = '\t'; else c = e;
            }
            if (P->pos + 1 < P->len && P->p[P->pos] == '-' && P->p[P->pos + 1] != ']') {
                P->pos++;
                int c2 = (unsigned char)P->p[P->pos++];
                if (c2 == '\\' && P->pos < P->len) {
                    int e = (unsigned char)P->p[P->pos++];
                    if (e == 'n') c2 = '\n'; else if (e == 'r') c2 = '\r'; else if (e == 't') c2 = '\t'; else c2 = e;
                }
                if (P->icase) {
                    int lo = c < c2 ? c : c2, hi = c < c2 ? c2 : c;
                    for (int x = lo; x <= hi; x++) {
                        re_set_char(n->cls, x);
                        if (x >= 'a' && x <= 'z') re_set_char(n->cls, x - 32);
                        if (x >= 'A' && x <= 'Z') re_set_char(n->cls, x + 32);
                    }
                } else re_set_range(n->cls, c < c2 ? c : c2, c < c2 ? c2 : c);
            } else {
                re_set_char(n->cls, c);
                if (P->icase) {
                    if (c >= 'a' && c <= 'z') re_set_char(n->cls, c - 32);
                    if (c >= 'A' && c <= 'Z') re_set_char(n->cls, c + 32);
                }
            }
        }
        if (P->pos < P->len && P->p[P->pos] == ']') P->pos++;
        if (neg) for (int i = 0; i < 32; i++) n->cls[i] = (unsigned char)~n->cls[i];
        return n;
    }
    if (ch == '.') { P->pos++; return re_new(P->c, RE_ANY); }
    if (ch == '^') { P->pos++; return re_new(P->c, RE_BOL); }
    if (ch == '$') { P->pos++; return re_new(P->c, RE_EOL); }
    if (ch == '\\') {
        P->pos++;
        if (P->pos >= P->len) return re_new(P->c, RE_LIT);
        int e = (unsigned char)P->p[P->pos++];
        if (e == 'd' || e == 'D' || e == 'w' || e == 'W' || e == 's' || e == 'S') {
            ReNode *n = re_new(P->c, RE_CLASS);
            if (n) re_class_escape(n->cls, e);
            return n;
        }
        if (e == 'b') return re_new(P->c, RE_WB);
        if (e == 'B') return re_new(P->c, RE_NWB);
        if (e == 'n') e = '\n'; else if (e == 'r') e = '\r'; else if (e == 't') e = '\t';
        ReNode *n = re_new(P->c, RE_LIT);
        if (n) n->ch = e;
        return n;
    }
    P->pos++;
    ReNode *n = re_new(P->c, RE_LIT);
    if (n) n->ch = ch;
    return n;
}
static ReNode *re_parse_quant(ReParser *P, ReNode *atom) {
    if (!atom || P->pos >= P->len) return atom;
    int min = -1, max = -1;
    int ch = P->p[P->pos];
    if (ch == '*') { P->pos++; min = 0; max = -1; }
    else if (ch == '+') { P->pos++; min = 1; max = -1; }
    else if (ch == '?') { P->pos++; min = 0; max = 1; }
    else if (ch == '{') {
        int save = P->pos;
        P->pos++;
        int a = 0, any = 0;
        while (P->pos < P->len && P->p[P->pos] >= '0' && P->p[P->pos] <= '9') { a = a * 10 + (P->p[P->pos++] - '0'); any = 1; }
        if (!any) { P->pos = save; return atom; }
        int b = a;
        if (P->pos < P->len && P->p[P->pos] == ',') {
            P->pos++;
            if (P->pos < P->len && P->p[P->pos] == '}') b = -1;
            else {
                b = 0; int any2 = 0;
                while (P->pos < P->len && P->p[P->pos] >= '0' && P->p[P->pos] <= '9') { b = b * 10 + (P->p[P->pos++] - '0'); any2 = 1; }
                if (!any2) { P->pos = save; return atom; }
            }
        }
        if (P->pos >= P->len || P->p[P->pos] != '}') { P->pos = save; return atom; }
        P->pos++;
        min = a; max = b;
    }
    if (min < 0) return atom;
    ReNode *r = re_new(P->c, RE_REP);
    if (!r) return atom;
    r->a = atom; r->min = min; r->max = max;
    if (P->pos < P->len && P->p[P->pos] == '?') { P->pos++; r->lazy = 1; }
    return r;
}
static ReNode *re_parse_seq(ReParser *P) {
    ReNode *head = 0;
    while (P->pos < P->len && P->p[P->pos] != '|' && P->p[P->pos] != ')') {
        ReNode *atom = re_parse_atom(P);
        if (!atom) break;
        atom = re_parse_quant(P, atom);
        if (!head) head = atom;
        else {
            ReNode *seq = re_new(P->c, RE_SEQ);
            if (!seq) break;
            seq->a = head; seq->b = atom;
            head = seq;
        }
    }
    return head ? head : re_new(P->c, RE_EMPTY);
}
static ReNode *re_parse_alt(ReParser *P) {
    ReNode *left = re_parse_seq(P);
    while (P->pos < P->len && P->p[P->pos] == '|') {
        P->pos++;
        ReNode *right = re_parse_seq(P);
        ReNode *alt = re_new(P->c, RE_ALT);
        if (!alt) break;
        alt->a = left; alt->b = right;
        left = alt;
    }
    return left;
}
static int re_emit(ReProg *g, int op, int a, int b, const unsigned char *cls) {
    if (g->n >= RE_MAX_INST) return -1;
    ReInst *in = &g->ins[g->n];
    memset(in, 0, sizeof(*in));
    in->op = op; in->a = a; in->b = b;
    if (cls) for (int i = 0; i < 32; i++) in->cls[i] = cls[i];
    return g->n++;
}
static void re_emit_node(ReProg *g, ReNode *n) {
    if (!n || g->n >= RE_MAX_INST - 4) return;
    switch (n->type) {
    case RE_EMPTY: break;
    case RE_LIT: re_emit(g, RI_CHAR, n->ch, 0, 0); break;
    case RE_CLASS: re_emit(g, RI_CLASS, 0, 0, n->cls); break;
    case RE_ANY: re_emit(g, RI_ANY, 0, 0, 0); break;
    case RE_BOL: re_emit(g, RI_BOL, 0, 0, 0); break;
    case RE_EOL: re_emit(g, RI_EOL, 0, 0, 0); break;
    case RE_WB: re_emit(g, RI_WB, 0, 0, 0); break;
    case RE_NWB: re_emit(g, RI_NWB, 0, 0, 0); break;
    case RE_SEQ: re_emit_node(g, n->a); re_emit_node(g, n->b); break;
    case RE_GROUP:
        re_emit(g, RI_SAVE, 2 * n->ch, 0, 0);
        re_emit_node(g, n->a);
        re_emit(g, RI_SAVE, 2 * n->ch + 1, 0, 0);
        break;
    case RE_ALT: {
        int sp = re_emit(g, RI_SPLIT, 0, 0, 0);
        if (sp < 0) return;
        g->ins[sp].a = g->n;
        re_emit_node(g, n->a);
        int jm = re_emit(g, RI_JMP, 0, 0, 0);
        if (jm < 0) return;
        g->ins[sp].b = g->n;
        re_emit_node(g, n->b);
        g->ins[jm].a = g->n;
        break;
    }
    case RE_REP: {
        int min = n->min, max = n->max;
        if (min > 64) min = 64;
        if (max > 64) max = 64;
        for (int i = 0; i < min; i++) re_emit_node(g, n->a);
        if (max < 0) {
            int sp = re_emit(g, RI_SPLIT, 0, 0, 0);
            if (sp < 0) return;
            int body = g->n;
            re_emit_node(g, n->a);
            int jm = re_emit(g, RI_JMP, sp, 0, 0);
            int after = g->n;
            if (jm < 0) return;
            if (n->lazy) { g->ins[sp].a = after; g->ins[sp].b = body; }
            else { g->ins[sp].a = body; g->ins[sp].b = after; }
        } else {
            int skips[64]; int ns = 0;
            for (int i = min; i < max && ns < 64; i++) {
                int sp = re_emit(g, RI_SPLIT, 0, 0, 0);
                if (sp < 0) return;
                skips[ns++] = sp;
                int body = g->n;
                re_emit_node(g, n->a);
                int after = g->n;
                if (n->lazy) { g->ins[sp].a = after; g->ins[sp].b = body; }
                else { g->ins[sp].a = body; g->ins[sp].b = after; }
            }
            /* for finite {m,n}, skipping one optional copy stops the repetition */
            for (int i = 0; i < ns - 1; i++) {
                if (n->lazy) g->ins[skips[i]].a = g->n;
                else g->ins[skips[i]].b = g->n;
            }
        }
        break;
    }
    }
}
static int re_isword(int ch) {
    return (ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || ch == '_';
}
static int re_match_here(ReProg *g, const char *s, int slen, int pc, int si, int *caps, int *steps) {
    if (++(*steps) > 40000 || pc < 0 || pc >= g->n) return -1;
    ReInst *in = &g->ins[pc];
    switch (in->op) {
    case RI_CHAR: {
        if (si >= slen) return -1;
        int a = (unsigned char)s[si], b = in->a;
        if (g->icase) {
            if (a >= 'A' && a <= 'Z') a += 32;
            if (b >= 'A' && b <= 'Z') b += 32;
        }
        return a == b ? re_match_here(g, s, slen, pc + 1, si + 1, caps, steps) : -1;
    }
    case RI_CLASS: {
        if (si >= slen) return -1;
        if (!re_has_char(in->cls, (unsigned char)s[si])) return -1;
        return re_match_here(g, s, slen, pc + 1, si + 1, caps, steps);
    }
    case RI_ANY: {
        if (si >= slen) return -1;
        if (!g->dotall && (s[si] == '\n' || s[si] == '\r')) return -1;
        return re_match_here(g, s, slen, pc + 1, si + 1, caps, steps);
    }
    case RI_BOL:
        if (si == 0 || (g->multiline && si > 0 && s[si-1] == '\n'))
            return re_match_here(g, s, slen, pc + 1, si, caps, steps);
        return -1;
    case RI_EOL:
        if (si == slen || (g->multiline && si < slen && s[si] == '\n'))
            return re_match_here(g, s, slen, pc + 1, si, caps, steps);
        return -1;
    case RI_WB: case RI_NWB: {
        int left = si > 0 && re_isword((unsigned char)s[si-1]);
        int right = si < slen && re_isword((unsigned char)s[si]);
        int b = left != right;
        if ((in->op == RI_WB) != (b != 0)) return -1;
        return re_match_here(g, s, slen, pc + 1, si, caps, steps);
    }
    case RI_SAVE: {
        int slot = in->a;
        int old = caps[slot];
        caps[slot] = si;
        int r = re_match_here(g, s, slen, pc + 1, si, caps, steps);
        if (r < 0) caps[slot] = old;
        return r;
    }
    case RI_JMP:
        return re_match_here(g, s, slen, in->a, si, caps, steps);
    case RI_SPLIT: {
        int save[2 * (RE_MAX_GROUP + 1)];
        memcpy(save, caps, sizeof save);
        int r = re_match_here(g, s, slen, in->a, si, caps, steps);
        if (r >= 0) return r;
        memcpy(caps, save, sizeof save);
        return re_match_here(g, s, slen, in->b, si, caps, steps);
    }
    case RI_MATCH: return si;
    }
    return -1;
}
static int js_regex_find(MystiJSCtx *c, JStr *pat, JStr *flags, const char *s, int slen,
                         int start, int *out_start, int *out_end, int *caps_out, int *ncaps_out) {
    if (!pat) return 0;
    if (slen < 0) slen = 0;
    int icase = 0, multi = 0, dotall = 0, global = 0, sticky = 0;
    if (flags) for (int i = 0; i < flags->len; i++) {
        char f = flags->s[i];
        if (f == 'i') icase = 1; else if (f == 'm') multi = 1;
        else if (f == 's') dotall = 1; else if (f == 'g') global = 1;
        else if (f == 'y') sticky = 1;
    }
    (void)global;
    ReParser P;
    memset(&P, 0, sizeof P);
    P.c = c; P.p = pat->s; P.len = pat->len; P.pos = 0; P.icase = icase;
    ReNode *ast = re_parse_alt(&P);
    if (!ast) return 0;
    ReProg g;
    g.ins = (ReInst *)js_alloc(c, (size_t)RE_MAX_INST * sizeof(ReInst));
    if (!g.ins) return 0;
    g.n = 0; g.icase = icase; g.multiline = multi; g.dotall = dotall;
    re_emit(&g, RI_SAVE, 0, 0, 0);
    re_emit_node(&g, ast);
    re_emit(&g, RI_SAVE, 1, 0, 0);
    re_emit(&g, RI_MATCH, 0, 0, 0);
    if (g.n >= RE_MAX_INST) return 0;
    if (start < 0) start = 0;
    if (start > slen) start = slen;
    for (int pos = start; pos <= slen; pos++) {
        int caps[2 * (RE_MAX_GROUP + 1)];
        for (int i = 0; i < 2 * (RE_MAX_GROUP + 1); i++) caps[i] = -1;
        int steps = 0;
        int end = re_match_here(&g, s, slen, 0, pos, caps, &steps);
        if (end >= 0) {
            if (out_start) *out_start = caps[0] >= 0 ? caps[0] : pos;
            if (out_end) *out_end = end;
            if (caps_out) {
                int total = 2 * (P.ngroups + 1);
                for (int i = 0; i < total; i++) caps_out[i] = caps[i];
                if (ncaps_out) *ncaps_out = P.ngroups + 1;
            }
            return 1;
        }
        if (sticky) break;
    }
    return 0;
}
static void js_buf_add(MystiJSCtx *c, char **buf, int *n, int *cap, const char *s, int len) {
    if (len <= 0) return;
    if (*n + len + 1 > *cap) {
        int nc = *cap ? *cap * 2 : 64;
        while (nc < *n + len + 1) nc *= 2;
        char *nb = (char *)js_alloc(c, (size_t)nc);
        if (!nb) return;
        if (*buf) for (int i = 0; i < *n; i++) nb[i] = (*buf)[i];
        *buf = nb; *cap = nc;
    }
    for (int i = 0; i < len; i++) (*buf)[(*n)++] = s[i];
    (*buf)[*n] = 0;
}
static JStr *js_regex_replace_str(MystiJSCtx *c, JStr *s, JStr *rep, int caps[20], int ng,
                                  JValue fn, JStr *full) {
    if (fn.kind == JV_FUN && fn.v.f) {
        JValue ca[12]; int nc = ng < 12 ? ng : 12;
        if (nc < 1) nc = 1;
        ca[0] = jv_str(full);
        for (int i = 1; i < nc; i++) {
            if (caps[2*i] >= 0 && caps[2*i+1] >= 0)
                ca[i] = jv_str(js_strn(c, s->s + caps[2*i], caps[2*i+1] - caps[2*i]));
            else ca[i] = jv_undef();
        }
        JValue rv = call_fn(c, fn.v.f, ca, nc, 1);
        if (g_flow.done == 4) return 0;
        return js_val_to_str(c, rv);
    }
    char *buf = 0; int n = 0, cap = 0;
    for (int i = 0; i < rep->len; i++) {
        if (rep->s[i] == '$' && i + 1 < rep->len) {
            char d = rep->s[i+1];
            if (d == '$') { js_buf_add(c, &buf, &n, &cap, "$", 1); i++; continue; }
            if (d == '&') { js_buf_add(c, &buf, &n, &cap, full->s, full->len); i++; continue; }
            if (d >= '0' && d <= '9') {
                int g = d - '0';
                if (g < ng && caps[2*g] >= 0 && caps[2*g+1] >= 0) {
                    int st = caps[2*g], en = caps[2*g+1];
                    js_buf_add(c, &buf, &n, &cap, s->s + st, en - st);
                }
                i++; continue;
            }
        }
        js_buf_add(c, &buf, &n, &cap, &rep->s[i], 1);
    }
    if (!buf) return js_str(c, "");
    return js_strn(c, buf, n);
}
static JValue js_regex_make_obj(MystiJSCtx *c, JStr *pat, JStr *fl) {
    JObj *o = new_obj_kind(c, JOBJ_REGEXP);
    if (!o) return jv_null();
    obj_set(c, o, "source", jv_str(pat ? pat : js_str(c, "")));
    obj_set(c, o, "flags", jv_str(fl ? fl : js_str(c, "")));
    obj_set(c, o, "lastIndex", jv_num(0));
    int glob = 0, ig = 0, multi = 0;
    if (fl) for (int i = 0; i < fl->len; i++) {
        if (fl->s[i] == 'g') glob = 1;
        if (fl->s[i] == 'i') ig = 1;
        if (fl->s[i] == 'm') multi = 1;
    }
    obj_set(c, o, "global", jv_bool(glob));
    obj_set(c, o, "ignoreCase", jv_bool(ig));
    obj_set(c, o, "multiline", jv_bool(multi));
    return jv_obj(o);
}

static void js_flatten_into(MystiJSCtx *c, Arr *out, JValue v, int depth) {
    if (v.kind == JV_ARR && depth > 0) {
        Arr *sub = as_arr(v);
        for (int i = 0; i < sub->n; i++) js_flatten_into(c, out, sub->v[i], depth - 1);
    } else {
        arr_push(c, out, v);
    }
}

static JValue js_method(MystiJSCtx *c, JValue recv, const char *name,
                        JValue *args, int na) {
    if (recv.kind == JV_NUM) {
        if (js_lex_eq("valueOf", name, 7)) return recv;
        if (js_lex_eq("toString", name, 8)) {
            if (na > 0 && args[0].kind == JV_NUM) {
                long long radix = js_to_num(c, args[0]) / JS_SCALE;
                if (radix >= 2 && radix <= 36) {
                    long long v = recv.v.n / JS_SCALE;
                    int neg = v < 0; unsigned long long a = neg ? (unsigned long long)(-v) : (unsigned long long)v;
                    char buf[80]; int pos = 0;
                    char tmp[80]; int tn = 0;
                    if (!a) tmp[tn++] = '0';
                    while (a) { int d = (int)(a % (unsigned long long)radix); tmp[tn++] = (char)(d < 10 ? '0' + d : 'a' + d - 10); a /= (unsigned long long)radix; }
                    if (neg) buf[pos++] = '-';
                    while (tn) buf[pos++] = tmp[--tn];
                    buf[pos] = 0;
                    return jv_str(js_strn(c, buf, pos));
                }
            }
            return jv_str(js_num_to_str(c, recv.v.n));
        }
        if (js_lex_eq("toFixed", name, 7)) {
            long long dec = na > 0 ? js_to_num(c, args[0]) / JS_SCALE : 0;
            if (dec < 0) dec = 0; if (dec > 6) dec = 6;
            JStr *ns = js_num_to_str(c, recv.v.n);
            long long v = recv.v.n;
            int neg = v < 0; unsigned long long a = neg ? (unsigned long long)(-v) : (unsigned long long)v;
            unsigned long long ip = a / (unsigned long long)JS_SCALE;
            unsigned long long fp = a % (unsigned long long)JS_SCALE;
            char buf[80]; int pos = 0;
            if (neg) buf[pos++] = '-';
            char t[32]; int tn = 0;
            if (!ip) t[tn++] = '0';
            while (ip) { t[tn++] = (char)('0' + (int)(ip % 10)); ip /= 10; }
            while (tn) buf[pos++] = t[--tn];
            if (dec > 0) {
                buf[pos++] = '.';
                unsigned long long div = 1;
                for (long long k = 0; k < dec; k++) div *= 10;
                /* round to dec digits from scaled fraction */
                unsigned long long scaled = (fp * div + (unsigned long long)(JS_SCALE / 2)) / (unsigned long long)JS_SCALE;
                if (scaled >= div) { /* carry */ 
                    /* rebuild integer +1 is complex; approximate by incrementing last digit */
                }
                for (long long k = dec; k >= 1; k--) {
                    unsigned long long d = 1; for (long long q = 1; q < k; q++) d *= 10;
                    buf[pos++] = (char)('0' + (int)((scaled / d) % 10));
                }
            }
            buf[pos] = 0;
            return jv_str(js_strn(c, buf, pos));
        }
        if (js_lex_eq("toExponential", name, 13) || js_lex_eq("toPrecision", name, 11)) {
            return jv_str(js_num_to_str(c, recv.v.n));
        }
        return jv_str(js_num_to_str(c, recv.v.n));
    }
    if (recv.kind == JV_BOOL) {
        if (js_lex_eq("toString", name, 8)) return jv_str(js_str(c, recv.v.b ? "true" : "false"));
        if (js_lex_eq("valueOf", name, 7)) return recv;
        return jv_undef();
    }
    if (recv.kind == JV_STR) {
        JStr *s = recv.v.s;
        if (js_lex_eq("toUpperCase", name, 11)) {
            JStr *r = js_strn(c, s->s, s->len);
            if (!r) return jv_undef();
            for (int i = 0; i < r->len; i++)
                if (r->s[i] >= 'a' && r->s[i] <= 'z') r->s[i] -= 32;
            return jv_str(r);
        }
        if (js_lex_eq("toLowerCase", name, 11)) {
            JStr *r = js_strn(c, s->s, s->len);
            if (!r) return jv_undef();
            for (int i = 0; i < r->len; i++)
                if (r->s[i] >= 'A' && r->s[i] <= 'Z') r->s[i] += 32;
            return jv_str(r);
        }
        if (js_lex_eq("charAt", name, 6) && na >= 1) {
            long long i = js_to_num(c, args[0]) / JS_SCALE;
            return jv_str(js_char(c, i >= 0 && i < s->len
                                  ? (unsigned char)s->s[i] : 256));
        }
        if (js_lex_eq("charCodeAt", name, 10)) {
            long long i = na>=1 ? js_to_num(c, args[0]) / JS_SCALE : 0;
            if (i<0 || i>=s->len) return jv_num(0);
            return jv_num(((unsigned char)s->s[i]) * JS_SCALE);
        }
        if (js_lex_eq("indexOf", name, 7) && na >= 1) {
            JStr *w = js_val_to_str(c, args[0]);
            long long from = na > 1 ? js_to_num(c, args[1]) / JS_SCALE : 0;
            if (from < 0) from = 0;
            if (from > s->len) return jv_num(-JS_SCALE);
            if (w->len > s->len) return jv_num(-JS_SCALE);
            for (int i = (int)from; i + w->len <= s->len; i++) {
                int m = 0;
                while (m < w->len && s->s[i+m] == w->s[m]) m++;
                if (m == w->len) return jv_num(i * JS_SCALE);
            }
            return jv_num(-JS_SCALE);
        }
        if (js_lex_eq("lastIndexOf", name, 11) && na >= 1) {
            JStr *w = js_val_to_str(c, args[0]);
            long long from = na > 1 ? js_to_num(c, args[1]) / JS_SCALE : s->len;
            if (from > s->len - w->len) from = s->len - w->len;
            if (from < 0) return jv_num(-JS_SCALE);
            for (long long i = from; i >= 0; i--) {
                int m = 0;
                while (m < w->len && s->s[(int)i + m] == w->s[m]) m++;
                if (m == w->len) return jv_num(i * JS_SCALE);
            }
            return jv_num(-JS_SCALE);
        }
        if ((js_lex_eq("includes", name, 8) || js_lex_eq("startsWith", name, 10) || js_lex_eq("endsWith", name, 8)) && na >= 1) {
            JStr *w = js_val_to_str(c, args[0]);
            int ok=0;
            if (js_lex_eq("startsWith", name, 10)) {
                long long pos = na > 1 ? js_to_num(c, args[1]) / JS_SCALE : 0;
                if (pos < 0) pos = 0;
                ok = (pos + w->len <= s->len);
                for (int i = 0; i < w->len && ok; i++) if (s->s[(int)pos + i] != w->s[i]) ok = 0;
            } else if (js_lex_eq("endsWith", name, 8)) {
                long long end = na > 1 ? js_to_num(c, args[1]) / JS_SCALE : s->len;
                if (end < 0) end = 0; if (end > s->len) end = s->len;
                ok = (w->len <= end);
                int off = (int)end - w->len;
                for (int i = 0; i < w->len && ok; i++) if (s->s[off + i] != w->s[i]) ok = 0;
            } else {
                long long pos = na > 1 ? js_to_num(c, args[1]) / JS_SCALE : 0;
                if (pos < 0) pos = 0;
                for (int i = (int)pos; i + w->len <= s->len; i++) {
                    int m = 0; while (m < w->len && s->s[i+m] == w->s[m]) m++;
                    if (m == w->len) { ok = 1; break; }
                }
            }
            JValue b; b.kind=JV_BOOL; b.v.b=ok; return b;
        }
        if (js_lex_eq("at", name, 2)) {
            long long i = na > 0 ? js_to_num(c, args[0]) / JS_SCALE : 0;
            if (i < 0) i += s->len;
            if (i < 0 || i >= s->len) return jv_undef();
            return jv_str(js_char(c, (unsigned char)s->s[i]));
        }
        if (js_lex_eq("codePointAt", name, 11)) {
            long long i = na > 0 ? js_to_num(c, args[0]) / JS_SCALE : 0;
            if (i < 0 || i >= s->len) return jv_undef();
            return jv_num(((unsigned char)s->s[i]) * JS_SCALE);
        }
        if (js_lex_eq("concat", name, 6)) {
            int total = s->len;
            for (int k = 0; k < na; k++) { JStr *t = js_val_to_str(c, args[k]); if (t) total += t->len; }
            JStr *r = (JStr *)js_alloc(c, (size_t)sizeof(JStr) + (size_t)total + 1);
            if (!r) return jv_undef();
            int pos = 0;
            for (int i = 0; i < s->len; i++) r->s[pos++] = s->s[i];
            for (int k = 0; k < na; k++) {
                JStr *t = js_val_to_str(c, args[k]);
                if (t) for (int i = 0; i < t->len; i++) r->s[pos++] = t->s[i];
            }
            r->len = pos; r->s[pos] = 0;
            return jv_str(r);
        }
        if (js_lex_eq("repeat", name, 6)) {
            long long cnt = na > 0 ? js_to_num(c, args[0]) / JS_SCALE : 0;
            if (cnt < 0) cnt = 0;
            if (cnt > 100000) cnt = 100000;
            int total = s->len * (int)cnt;
            JStr *r = (JStr *)js_alloc(c, (size_t)sizeof(JStr) + (size_t)total + 1);
            if (!r) return jv_undef();
            int pos = 0;
            for (long long k = 0; k < cnt; k++)
                for (int i = 0; i < s->len; i++) r->s[pos++] = s->s[i];
            r->len = total; r->s[total] = 0;
            return jv_str(r);
        }
        if ((js_lex_eq("padStart", name, 8) || js_lex_eq("padEnd", name, 6)) && na >= 1) {
            long long target = js_to_num(c, args[0]) / JS_SCALE;
            JStr *pad = (na > 1 && args[1].kind != JV_UNDEF) ? js_val_to_str(c, args[1]) : js_str(c, " ");
            if (!pad || pad->len == 0) return recv;
            if (target <= s->len) return recv;
            int total = (int)target;
            JStr *r = (JStr *)js_alloc(c, (size_t)sizeof(JStr) + (size_t)total + 1);
            if (!r) return jv_undef();
            int fill = total - s->len;
            int pos = 0;
            if (js_lex_eq("padStart", name, 8)) {
                for (int i = 0; i < fill; i++) r->s[pos++] = pad->s[i % pad->len];
                for (int i = 0; i < s->len; i++) r->s[pos++] = s->s[i];
            } else {
                for (int i = 0; i < s->len; i++) r->s[pos++] = s->s[i];
                for (int i = 0; i < fill; i++) r->s[pos++] = pad->s[i % pad->len];
            }
            r->len = pos; r->s[pos] = 0;
            return jv_str(r);
        }
        if (js_lex_eq("localeCompare", name, 13) && na >= 1) {
            JStr *t = js_val_to_str(c, args[0]);
            int cmp = 0;
            int n = s->len < t->len ? s->len : t->len;
            for (int i = 0; i < n && !cmp; i++) {
                if (s->s[i] < t->s[i]) cmp = -1;
                else if (s->s[i] > t->s[i]) cmp = 1;
            }
            if (!cmp) { if (s->len < t->len) cmp = -1; else if (s->len > t->len) cmp = 1; }
            return jv_num((long long)cmp * JS_SCALE);
        }
        if (js_lex_eq("toString", name, 8) || js_lex_eq("valueOf", name, 7)) return recv;
        if (js_lex_eq("replaceAll", name, 10) && na >= 2) {
            JStr *find = js_val_to_str(c, args[0]);
            JStr *rep = js_val_to_str(c, args[1]);
            if (!find || !rep || find->len == 0) return recv;
            int count = 0;
            for (int i = 0; i + find->len <= s->len; ) {
                int m = 0; while (m < find->len && s->s[i+m] == find->s[m]) m++;
                if (m == find->len) { count++; i += find->len; } else i++;
            }
            int nlen = s->len + count * (rep->len - find->len);
            if (nlen < 0) nlen = s->len;
            char *buf = (char *)js_alloc(c, (size_t)nlen + 1);
            if (!buf) return jv_undef();
            int pos = 0;
            for (int i = 0; i < s->len; ) {
                int m = 0; while (m < find->len && i + m < s->len && s->s[i+m] == find->s[m]) m++;
                if (m == find->len) {
                    for (int k = 0; k < rep->len; k++) buf[pos++] = rep->s[k];
                    i += find->len;
                } else buf[pos++] = s->s[i++];
            }
            buf[pos] = 0;
            return jv_str(js_strn(c, buf, pos));
        }
        if (js_lex_eq("substr", name, 6) && na >= 1) {
            long long a0 = js_to_num(c,args[0])/JS_SCALE;
            long long len = na > 1 ? js_to_num(c,args[1])/JS_SCALE : s->len;
            if (a0 < 0) a0 = s->len + a0; if (a0 < 0) a0 = 0;
            if (len < 0) len = 0; if (a0+len > s->len) len = s->len-a0;
            return jv_str(js_strn(c, s->s + a0, (int)len));
        }
        if ((js_lex_eq("slice", name, 5) || js_lex_eq("substring", name, 9)) && na >= 1) {
            long long a0 = js_to_num(c,args[0])/JS_SCALE;
            long long a1 = na > 1 ? js_to_num(c,args[1])/JS_SCALE : s->len;
            if (js_lex_eq("slice", name, 5)) { if (a0 < 0) a0 = s->len + a0; if (a1 < 0) a1 = s->len + a1; }
            if (a0 < 0) a0 = 0; if (a1 < 0) a1 = 0;
            if (a0 > s->len) a0 = s->len; if (a1 > s->len) a1 = s->len;
            if (a1 < a0) { long long t=a0; a0=a1; a1=t; }
            return jv_str(js_strn(c, s->s + a0, (int)(a1 - a0)));
        }
        if (js_lex_eq("split", name, 5) && na >= 1) {
            JValue out = arr_new(c, 4);
            Arr *a = as_arr(out);
            int limit = na > 1 ? (int)(js_to_num(c, args[1]) / JS_SCALE) : 1000000;
            if (args[0].kind == JV_OBJ && args[0].v.o && args[0].v.o->kind == JOBJ_REGEXP) {
                JObj *ro = args[0].v.o;
                Prop *pp = obj_get(ro, "source"), *fp = obj_get(ro, "flags");
                JStr *pat = pp ? js_val_to_str(c, pp->v) : js_str(c, "");
                JStr *fl = fp ? js_val_to_str(c, fp->v) : js_str(c, "");
                int start = 0, scan = 0;
                while (scan <= s->len && a->n < limit) {
                    int ms, me, caps[20], ng;
                    if (!js_regex_find(c, pat, fl, s->s, s->len, scan, &ms, &me, caps, &ng)) break;
                    if (me == ms) {
                        if (ms >= s->len) break;
                        scan = ms + 1;
                        continue;
                    }
                    arr_push(c, a, jv_str(js_strn(c, s->s + start, ms - start)));
                    start = me; scan = me;
                }
                if (a->n < limit) arr_push(c, a, jv_str(js_strn(c, s->s + start, s->len - start)));
                return out;
            }
            JStr *sep = js_val_to_str(c, args[0]);
            int start = 0;
            if (sep->len == 0) {
                for (int i = 0; i < s->len && a->n < limit; i++) arr_push(c, a, jv_str(js_strn(c, s->s+i, 1)));
                return out;
            }
            for (int i = 0; i + sep->len <= s->len && a->n < limit; ) {
                int m = 0;
                while (m < sep->len && s->s[i+m] == sep->s[m]) m++;
                if (m == sep->len) {
                    arr_push(c, a, jv_str(js_strn(c, s->s + start, i - start)));
                    i += sep->len; start = i;
                } else i++;
            }
            if (a->n < limit) arr_push(c, a, jv_str(js_strn(c, s->s + start, s->len - start)));
            return out;
        }
        if (js_lex_eq("trim", name, 4) || js_lex_eq("trimStart", name, 9) || js_lex_eq("trimEnd", name, 7) || js_lex_eq("trimLeft", name, 8) || js_lex_eq("trimRight", name, 9)) {
            int isend = (js_lex_eq("trimEnd", name, 7) || js_lex_eq("trimRight", name, 9));
            int isstart = (js_lex_eq("trimStart", name, 9) || js_lex_eq("trimLeft", name, 8));
            int b = 0, e = s->len;
            if (!isend) while (b < e && (s->s[b]==' '||s->s[b]=='\t'||s->s[b]=='\n'||s->s[b]=='\r')) b++;
            if (!isstart) while (e > b && (s->s[e-1]==' '||s->s[e-1]=='\t'||s->s[e-1]=='\n'||s->s[e-1]=='\r')) e--;
            return jv_str(js_strn(c, s->s + b, e - b));
        }
        if ((js_lex_eq("match", name, 5) || js_lex_eq("search", name, 6)) && na >= 1) {
            int issearch = js_lex_eq("search", name, 6);
            if (args[0].kind == JV_OBJ && args[0].v.o && args[0].v.o->kind == JOBJ_REGEXP) {
                JObj *ro = args[0].v.o;
                Prop *pp = obj_get(ro, "source"), *fp = obj_get(ro, "flags");
                JStr *pat = pp ? js_val_to_str(c, pp->v) : js_str(c, "");
                JStr *fl = fp ? js_val_to_str(c, fp->v) : js_str(c, "");
                int global = 0;
                if (fl) for (int i = 0; i < fl->len; i++) if (fl->s[i] == 'g') global = 1;
                if (issearch) {
                    int ms = 0, me = 0, caps[20], ng;
                    if (js_regex_find(c, pat, fl, s->s, s->len, 0, &ms, &me, caps, &ng)) return jv_num((long long)ms * JS_SCALE);
                    return jv_num(-JS_SCALE);
                }
                if (global) {
                    JValue out = arr_new(c, 4);
                    int scan = 0, any = 0;
                    while (scan <= s->len) {
                        int ms, me, caps[20], ng;
                        if (!js_regex_find(c, pat, fl, s->s, s->len, scan, &ms, &me, caps, &ng)) break;
                        arr_push(c, as_arr(out), jv_str(js_strn(c, s->s + ms, me - ms)));
                        any = 1;
                        if (me == ms) scan = me + 1; else scan = me;
                    }
                    return any ? out : jv_null();
                }
                int ms = 0, me = 0, caps[20], ng = 0;
                if (!js_regex_find(c, pat, fl, s->s, s->len, 0, &ms, &me, caps, &ng)) return jv_null();
                JValue out = arr_new(c, ng);
                for (int g = 0; g < ng; g++) {
                    if (caps[2*g] >= 0 && caps[2*g+1] >= 0)
                        arr_push(c, as_arr(out), jv_str(js_strn(c, s->s + caps[2*g], caps[2*g+1] - caps[2*g])));
                    else arr_push(c, as_arr(out), jv_undef());
                }
                return out;
            }
            JStr *w = js_val_to_str(c, args[0]);
            if (issearch) {
                for (int i = 0; i + w->len <= s->len; i++) {
                    int m = 0; while (m < w->len && s->s[i+m] == w->s[m]) m++;
                    if (m == w->len) return jv_num((long long)i * JS_SCALE);
                }
                return jv_num(-JS_SCALE);
            }
            JValue out = arr_new(c, 1);
            for (int i = 0; i + w->len <= s->len; i++) {
                int m = 0; while (m < w->len && s->s[i+m] == w->s[m]) m++;
                if (m == w->len) { arr_push(c, as_arr(out), jv_str(js_strn(c, s->s + i, w->len))); return out; }
            }
            return jv_null();
        }
        if ((js_lex_eq("replace", name, 7) || js_lex_eq("replaceAll", name, 10)) && na >= 2) {
            int all = js_lex_eq("replaceAll", name, 10);
            if (args[0].kind == JV_OBJ && args[0].v.o && args[0].v.o->kind == JOBJ_REGEXP) {
                JObj *ro = args[0].v.o;
                Prop *pp = obj_get(ro, "source"), *fp = obj_get(ro, "flags");
                JStr *pat = pp ? js_val_to_str(c, pp->v) : js_str(c, "");
                JStr *fl = fp ? js_val_to_str(c, fp->v) : js_str(c, "");
                int global = all;
                if (fl) for (int i = 0; i < fl->len; i++) if (fl->s[i] == 'g') global = 1;
                JStr *repstr = 0;
                if (args[1].kind != JV_FUN) repstr = js_val_to_str(c, args[1]);
                char *buf = 0; int bn = 0, bcap = 0;
                int scan = 0, last = 0, any = 0;
                for (;;) {
                    int ms = 0, me = 0, caps[20], ng = 0;
                    if (!js_regex_find(c, pat, fl, s->s, s->len, scan, &ms, &me, caps, &ng)) break;
                    if (me == ms && ms < scan) { scan++; continue; }
                    js_buf_add(c, &buf, &bn, &bcap, s->s + last, ms - last);
                    JStr *full = js_strn(c, s->s + ms, me - ms);
                    JStr *rv = js_regex_replace_str(c, s, repstr ? repstr : js_str(c, ""), caps, ng, args[1], full);
                    if (g_flow.done == 4) return jv_undef();
                    if (rv) js_buf_add(c, &buf, &bn, &bcap, rv->s, rv->len);
                    any = 1; last = me;
                    if (!global) break;
                    if (me == ms) { if (ms < s->len) js_buf_add(c, &buf, &bn, &bcap, s->s + ms, 1); scan = ms + 1; last = scan; }
                    else scan = me;
                    if (scan > s->len) break;
                }
                if (!any) return recv;
                js_buf_add(c, &buf, &bn, &bcap, s->s + last, s->len - last);
                return jv_str(js_strn(c, buf ? buf : "", bn));
            }
            JStr *find = js_val_to_str(c, args[0]);
            JStr *rep = args[1].kind == JV_FUN ? js_str(c, "") : js_val_to_str(c, args[1]);
            if (!find || !rep) return jv_undef();
            if (find->len == 0) return recv;
            char *buf = 0; int bn = 0, bcap = 0;
            int pos = 0, last = 0, any = 0;
            while (pos + find->len <= s->len) {
                int m = 0; while (m < find->len && s->s[pos+m] == find->s[m]) m++;
                if (m == find->len) {
                    js_buf_add(c, &buf, &bn, &bcap, s->s + last, pos - last);
                    JValue fnv = args[1];
                    JValue rv;
                    if (fnv.kind == JV_FUN && fnv.v.f) {
                        JValue ca[3]; ca[0] = jv_str(js_strn(c, s->s + pos, find->len)); ca[1] = jv_num(pos * JS_SCALE); ca[2] = recv;
                        rv = call_fn(c, fnv.v.f, ca, 3, 1);
                        if (g_flow.done == 4) return jv_undef();
                    } else rv = jv_str(rep);
                    JStr *rs = js_val_to_str(c, rv);
                    if (rs) js_buf_add(c, &buf, &bn, &bcap, rs->s, rs->len);
                    any = 1;
                    pos += find->len; last = pos;
                    if (!all) break;
                } else pos++;
            }
            if (!any) return recv;
            js_buf_add(c, &buf, &bn, &bcap, s->s + last, s->len - last);
            return jv_str(js_strn(c, buf ? buf : "", bn));
        }
    }
    if (recv.kind == JV_ARR) {
        Arr *a = as_arr(recv);
        if (js_lex_eq("push", name, 4) && na >= 1) { for (int i = 0; i < na; i++) arr_push(c, a, args[i]); return jv_num(a->n * JS_SCALE); }
        if (js_lex_eq("pop", name, 3)) {
            if (!a->n) return jv_undef();
            JValue v = a->v[--a->n];
            return v;
        }
        if (js_lex_eq("forEach", name, 7)) {
            if (na > 0 && args[0].kind == JV_FUN) {
                for (int i=0;i<a->n;i++){ JValue cbargs[3]; cbargs[0]=a->v[i]; cbargs[1]=jv_num(i*JS_SCALE); cbargs[2]=recv; call_fn(c,args[0].v.f,cbargs,3,1); }
            }
            return jv_undef();
        }
        if (js_lex_eq("map", name, 3)) {
            JValue out = arr_new(c, a->n);
            if (na > 0 && args[0].kind == JV_FUN) {
                for (int i=0;i<a->n;i++){ JValue cbargs[3]; cbargs[0]=a->v[i]; cbargs[1]=jv_num(i*JS_SCALE); cbargs[2]=recv; arr_push(c, as_arr(out), call_fn(c,args[0].v.f,cbargs,3,1)); }
            }
            return out;
        }
        if (js_lex_eq("filter", name, 6)) {
            JValue out = arr_new(c, a->n);
            if (na > 0 && args[0].kind == JV_FUN) {
                for (int i=0;i<a->n;i++){ JValue cbargs[3]; cbargs[0]=a->v[i]; cbargs[1]=jv_num(i*JS_SCALE); cbargs[2]=recv; JValue rv=call_fn(c,args[0].v.f,cbargs,3,1); if(js_truthy(rv)) arr_push(c,as_arr(out),a->v[i]); }
            }
            return out;
        }
        if (js_lex_eq("find", name, 4)) {
            if (na > 0 && args[0].kind == JV_FUN) {
                for (int i=0;i<a->n;i++){ JValue cbargs[3]; cbargs[0]=a->v[i]; cbargs[1]=jv_num(i*JS_SCALE); cbargs[2]=recv; if(js_truthy(call_fn(c,args[0].v.f,cbargs,3,1))) return a->v[i]; }
            }
            return jv_undef();
        }
        if (js_lex_eq("some", name, 4) || js_lex_eq("every", name, 5)) {
            int isSome = js_lex_eq("some", name, 4);
            if (na > 0 && args[0].kind == JV_FUN) {
                for (int i=0;i<a->n;i++){ JValue cbargs[3]; cbargs[0]=a->v[i]; cbargs[1]=jv_num(i*JS_SCALE); cbargs[2]=recv; int t=js_truthy(call_fn(c,args[0].v.f,cbargs,3,1)); if(isSome && t){ JValue b; b.kind=JV_BOOL; b.v.b=1; return b; } if(!isSome && !t){ JValue b; b.kind=JV_BOOL; b.v.b=0; return b; } }
            }
            JValue b; b.kind=JV_BOOL; b.v.b=isSome?0:1; return b;
        }
        if (js_lex_eq("findIndex", name, 9)) {
            if (na > 0 && args[0].kind == JV_FUN) {
                for (int i = 0; i < a->n; i++) {
                    JValue cbargs[3]; cbargs[0] = a->v[i]; cbargs[1] = jv_num(i * JS_SCALE); cbargs[2] = recv;
                    if (js_truthy(call_fn(c, args[0].v.f, cbargs, 3, 1))) return jv_num(i * JS_SCALE);
                    if (g_flow.done == 4) return jv_undef();
                }
            }
            return jv_num(-JS_SCALE);
        }
        if (js_lex_eq("reduce", name, 6) || js_lex_eq("reduceRight", name, 11)) {
            int right = js_lex_eq("reduceRight", name, 11);
            if (na < 1 || args[0].kind != JV_FUN) return jv_undef();
            int start = right ? a->n - 1 : 0;
            int step = right ? -1 : 1;
            JValue acc = jv_undef();
            int i = start;
            if (na > 1) acc = args[1];
            else {
                if (a->n == 0) return jv_undef();
                acc = a->v[start];
                i += step;
            }
            for (; i >= 0 && i < a->n; i += step) {
                JValue cbargs[4];
                cbargs[0] = acc; cbargs[1] = a->v[i]; cbargs[2] = jv_num(i * JS_SCALE); cbargs[3] = recv;
                acc = call_fn(c, args[0].v.f, cbargs, 4, 1);
                if (g_flow.done == 4) return jv_undef();
            }
            return acc;
        }
        if (js_lex_eq("lastIndexOf", name, 11)) {
            if (na > 0) {
                long long from = na > 1 ? js_to_num(c, args[1]) / JS_SCALE : a->n - 1;
                if (from < 0) from += a->n;
                if (from >= a->n) from = a->n - 1;
                for (long long i = from; i >= 0; i--)
                    if (i >= 0 && i < a->n && js_strict_eq(a->v[i], args[0])) return jv_num(i * JS_SCALE);
            }
            return jv_num(-JS_SCALE);
        }
        if (js_lex_eq("indexOf", name, 7)) {
            if (na > 0) {
                long long from = na > 1 ? js_to_num(c, args[1]) / JS_SCALE : 0;
                if (from < 0) from = 0;
                for (int i = (int)from; i < a->n; i++)
                    if (js_strict_eq(a->v[i], args[0])) return jv_num(i * JS_SCALE);
            }
            return jv_num(-JS_SCALE);
        }
        if (js_lex_eq("includes", name, 8)) {
            if (na > 0) {
                long long from = na > 1 ? js_to_num(c, args[1]) / JS_SCALE : 0;
                if (from < 0) from = 0;
                for (int i = (int)from; i < a->n; i++) {
                    int eq = js_strict_eq(a->v[i], args[0]);
                    if (!eq && a->v[i].kind == JV_NUM && args[0].kind == JV_NUM) {
                        /* NaN equals NaN in includes */
                        if (a->v[i].v.n != a->v[i].v.n && args[0].v.n != args[0].v.n) eq = 1;
                    }
                    if (eq) return jv_bool(1);
                }
            }
            return jv_bool(0);
        }
        if (js_lex_eq("splice", name, 6)) {
            long long start = na > 0 ? js_to_num(c, args[0]) / JS_SCALE : 0;
            if (start < 0) start = a->n + start;
            if (start < 0) start = 0;
            if (start > a->n) start = a->n;
            long long del = na > 1 ? js_to_num(c, args[1]) / JS_SCALE : a->n - start;
            if (del < 0) del = 0;
            if (start + del > a->n) del = a->n - start;
            JValue removed = arr_new(c, (int)del);
            for (long long i = 0; i < del; i++) arr_push(c, as_arr(removed), a->v[start + i]);
            int insert = na > 2 ? na - 2 : 0;
            int newn = a->n - (int)del + insert;
            JValue *nv = (JValue *)js_alloc(c, (size_t)(newn > 4 ? newn : 4) * sizeof(JValue));
            if (!nv) return removed;
            int pos = 0;
            for (int i = 0; i < (int)start; i++) nv[pos++] = a->v[i];
            for (int k = 0; k < insert; k++) nv[pos++] = args[2 + k];
            for (int i = (int)(start + del); i < a->n; i++) nv[pos++] = a->v[i];
            a->v = nv; a->n = pos; a->cap = newn > 4 ? newn : 4;
            return removed;
        }
        if (js_lex_eq("sort", name, 4)) {
            int cmpfn = na > 0 && args[0].kind == JV_FUN;
            for (int i = 1; i < a->n; i++) {
                JValue key = a->v[i];
                int j = i - 1;
                while (j >= 0) {
                    int gt = 0;
                    if (cmpfn) {
                        JValue cba[2]; cba[0] = a->v[j]; cba[1] = key;
                        JValue rv = call_fn(c, args[0].v.f, cba, 2, 1);
                        if (g_flow.done == 4) return recv;
                        gt = js_to_num(c, rv) > 0;
                    } else {
                        JStr *sa = js_val_to_str(c, a->v[j]);
                        JStr *sb = js_val_to_str(c, key);
                        int n = sa->len < sb->len ? sa->len : sb->len;
                        int cmp = 0;
                        for (int k = 0; k < n && !cmp; k++) {
                            if (sa->s[k] < sb->s[k]) cmp = -1;
                            else if (sa->s[k] > sb->s[k]) cmp = 1;
                        }
                        if (!cmp) { if (sa->len < sb->len) cmp = -1; else if (sa->len > sb->len) cmp = 1; }
                        gt = cmp > 0;
                    }
                    if (!gt) break;
                    a->v[j + 1] = a->v[j];
                    j--;
                }
                a->v[j + 1] = key;
            }
            return recv;
        }
        if (js_lex_eq("flat", name, 4) || js_lex_eq("flatMap", name, 7)) {
            JValue out = arr_new(c, a->n);
            int depth = 1;
            if (js_lex_eq("flat", name, 4) && na > 0) depth = (int)(js_to_num(c, args[0]) / JS_SCALE);
            for (int i = 0; i < a->n; i++) {
                JValue item = a->v[i];
                if (js_lex_eq("flatMap", name, 7) && na > 0 && args[0].kind == JV_FUN) {
                    JValue cba[3]; cba[0] = item; cba[1] = jv_num(i * JS_SCALE); cba[2] = recv;
                    item = call_fn(c, args[0].v.f, cba, 3, 1);
                    if (g_flow.done == 4) return jv_undef();
                    depth = 1;
                }
                if (item.kind == JV_ARR && depth > 0) {
                    js_flatten_into(c, as_arr(out), item, depth);
                } else arr_push(c, as_arr(out), item);
            }
            return out;
        }
        if (js_lex_eq("at", name, 2)) {
            long long i = na > 0 ? js_to_num(c, args[0]) / JS_SCALE : 0;
            if (i < 0) i += a->n;
            if (i < 0 || i >= a->n) return jv_undef();
            return a->v[i];
        }
        if (js_lex_eq("keys", name, 4) || js_lex_eq("values", name, 6) || js_lex_eq("entries", name, 7)) {
            JValue out = arr_new(c, a->n);
            for (int i = 0; i < a->n; i++) {
                if (js_lex_eq("keys", name, 4)) arr_push(c, as_arr(out), jv_num(i * JS_SCALE));
                else if (js_lex_eq("values", name, 6)) arr_push(c, as_arr(out), a->v[i]);
                else {
                    JValue pair = arr_new(c, 2);
                    arr_push(c, as_arr(pair), jv_num(i * JS_SCALE));
                    arr_push(c, as_arr(pair), a->v[i]);
                    arr_push(c, as_arr(out), pair);
                }
            }
            return out;
        }
        if (js_lex_eq("slice", name, 5)) {
            int start = (na>0)?(int)(js_to_num(c,args[0])/JS_SCALE):0;
            int end = (na>1)?(int)(js_to_num(c,args[1])/JS_SCALE):a->n;
            if(start<0) start=a->n+start; if(end<0) end=a->n+end;
            if(start<0) start=0; if(end>a->n) end=a->n; if(end<start) end=start;
            JValue out=arr_new(c,end-start);
            for(int i=start;i<end;i++) arr_push(c,as_arr(out),a->v[i]);
            return out;
        }
        if (js_lex_eq("concat", name, 6)) {
            JValue out=arr_new(c,a->n);
            for(int i=0;i<a->n;i++) arr_push(c,as_arr(out),a->v[i]);
            for(int k=0;k<na;k++){ if(args[k].kind==JV_ARR){ Arr*b=as_arr(args[k]); for(int i=0;i<b->n;i++) arr_push(c,as_arr(out),b->v[i]); } else arr_push(c,as_arr(out),args[k]); }
            return out;
        }
        if (js_lex_eq("reverse", name, 7)) {
            for(int i=0;i<a->n/2;i++){ JValue t=a->v[i]; a->v[i]=a->v[a->n-1-i]; a->v[a->n-1-i]=t; }
            return recv;
        }
        if (js_lex_eq("shift", name, 5)) {
            if(!a->n) return jv_undef();
            JValue v=a->v[0]; for(int i=1;i<a->n;i++) a->v[i-1]=a->v[i]; a->n--; return v;
        }
        if (js_lex_eq("unshift", name, 7) && na>0) {
            for (int k = 0; k < na; k++) arr_push(c, a, jv_undef());
            for (int i = a->n - 1; i >= na; i--) a->v[i] = a->v[i - na];
            for (int k = 0; k < na; k++) a->v[k] = args[k];
            return jv_num(a->n * JS_SCALE);
        }
        if (js_lex_eq("fill", name, 4) && na>0) {
            int start=(na>1)?(int)(js_to_num(c,args[1])/JS_SCALE):0;
            int end=(na>2)?(int)(js_to_num(c,args[2])/JS_SCALE):a->n;
            if(start<0) start=a->n+start; if(end<0) end=a->n+end;
            if(start<0) start=0; if(end>a->n) end=a->n;
            for(int i=start;i<end;i++) a->v[i]=args[0];
            return recv;
        }
        if (js_lex_eq("toString", name, 8)) {
            /* fallback to join with comma */
            JStr *sep = js_str(c, ",");
            int total = 0;
            for (int i = 0; i < a->n; i++) { JStr *t = js_val_to_str(c, a->v[i]); if (!t) { return jv_undef(); } total += t->len + (i ? sep->len : 0); }
            JStr *r = (JStr *)js_alloc(c, (size_t)sizeof(JStr) + (size_t)total + 1); if (!r) return jv_undef();
            r->len = total; int p = 0; for (int i=0;i<a->n;i++){ if(i){ for(int k=0;k<sep->len;k++) r->s[p++]=sep->s[k]; } JStr*t=js_val_to_str(c,a->v[i]); for(int k=0;k<t->len;k++) r->s[p++]=t->s[k]; } r->s[p]=0; return jv_str(r);
        }
        if (js_lex_eq("join", name, 4)) {
            JStr *sep = na ? js_val_to_str(c, args[0]) : js_str(c, ",");
            if (!sep) { js_err(c, "out of memory", 0); return jv_undef(); }
            int total = 0;
            for (int i = 0; i < a->n; i++) {
                JStr *t = js_val_to_str(c, a->v[i]);
                if (!t) { js_err(c, c->oom ? "out of memory" : "join: bad value", 0); return jv_undef(); }
                total += t->len + (i ? sep->len : 0);
            }
            JStr *r = (JStr *)js_alloc(c, (size_t)sizeof(JStr) + (size_t)total + 1);
            if (!r) { js_err(c, "out of memory", 0); return jv_undef(); }
            r->len = total;
            int o = 0;
            for (int i = 0; i < a->n; i++) {
                if (i) { for (int k = 0; k < sep->len; k++) r->s[o++] = sep->s[k]; }
                JStr *t = js_val_to_str(c, a->v[i]);
                if (!t) { js_err(c, "out of memory", 0); return jv_undef(); }
                for (int k = 0; k < t->len; k++) r->s[o++] = t->s[k];
            }
            r->s[total] = 0;
            return jv_str(r);
        }
        if (js_lex_eq("indexOf", name, 7) && na >= 1) {
            for (int i = 0; i < a->n; i++) {
                JStr *w = js_val_to_str(c, args[0]);
                if (!w) { js_err(c, "out of memory", 0); return jv_undef(); }
                JStr *t = js_val_to_str(c, a->v[i]);
                if (!t) { js_err(c, "out of memory", 0); return jv_undef(); }
                if (t->len == w->len && js_lex_eq(t->s, w->s, t->len)) return jv_num(i * JS_SCALE);
            }
            return jv_num(-JS_SCALE);
        }
    }
    if (recv.kind == JV_FUN && recv.v.f) {
        JFn *f = recv.v.f;
        if (js_lex_eq("call", name, 4)) {
            JValue thisv = na > 0 ? args[0] : jv_undef();
            JValue *a = (na > 1) ? args + 1 : 0;
            return call_fn_this(c, f, a, na > 1 ? na - 1 : 0, 1, thisv);
        }
        if (js_lex_eq("apply", name, 5)) {
            JValue thisv = na > 0 ? args[0] : jv_undef();
            JValue *a = 0; int n = 0;
            if (na > 1 && args[1].kind == JV_ARR) { Arr *ar = as_arr(args[1]); a = ar->v; n = ar->n; }
            return call_fn_this(c, f, a, n, 1, thisv);
        }
        if (js_lex_eq("bind", name, 4)) {
            JFn *b = (JFn *)js_alloc(c, sizeof(JFn));
            if (!b) return jv_undef();
            memset(b, 0, sizeof(*b));
            b->bound_target = f;
            b->bound_this = na > 0 ? args[0] : jv_undef();
            b->bound_n = na > 1 ? na - 1 : 0;
            if (b->bound_n > 0) {
                b->bound_args = (JValue *)js_alloc(c, (size_t)b->bound_n * sizeof(JValue));
                if (!b->bound_args) return jv_undef();
                for (int i = 0; i < b->bound_n; i++) b->bound_args[i] = args[i + 1];
            }
            JValue r; r.kind = JV_FUN; r.v.f = b;
            return r;
        }
        if (js_lex_eq("toString", name, 8)) {
            const char *nm = (f->decl && f->decl->u.fn.name && f->decl->u.fn.name[0]) ? f->decl->u.fn.name : "";
            char buf[160]; int k = 0;
            const char *pre = "function ";
            for (int i = 0; pre[i] && k < 140; i++) buf[k++] = pre[i];
            for (int i = 0; nm[i] && k < 140; i++) buf[k++] = nm[i];
            const char *post = "() { [code] }";
            for (int i = 0; post[i] && k < 150; i++) buf[k++] = post[i];
            buf[k] = 0;
            return jv_str(js_strn(c, buf, k));
        }
    }
    if (recv.kind == JV_OBJ && recv.v.o) {
        JObj *o = recv.v.o;
        if (o->kind == JOBJ_PROMISE) {
            if (js_lex_eq("then", name, 4)) {
                JValue ok = na > 0 ? args[0] : jv_undef();
                JValue er = na > 1 ? args[1] : jv_undef();
                return promise_then(c, o, ok, er);
            }
            if (js_lex_eq("catch", name, 5)) {
                JValue er = na > 0 ? args[0] : jv_undef();
                return promise_then(c, o, jv_undef(), er);
            }
            if (js_lex_eq("finally", name, 7)) {
                JValue cb = na > 0 ? args[0] : jv_undef();
                JValue ok = mk_native(c, 5, cb);
                JValue er = mk_native(c, 6, cb);
                return promise_then(c, o, ok, er);
            }
        }
        if (o->kind == JOBJ_RESPONSE) {
            if (js_lex_eq("text", name, 4) || js_lex_eq("json", name, 4) || js_lex_eq("arrayBuffer", name, 11) || js_lex_eq("blob", name, 4)) {
                Prop *bp = obj_get(o, "_body");
                JStr *body = (bp && bp->v.kind == JV_STR) ? bp->v.v.s : js_str(c, "");
                if (js_lex_eq("text", name, 4)) return promise_resolved(c, jv_str(body));
                if (js_lex_eq("json", name, 4)) {
                    int ok = 0;
                    JValue v = js_json_parse_value(c, body, &ok);
                    if (!ok) return promise_rejected(c, jv_str(js_str(c, "SyntaxError: bad JSON")));
                    return promise_resolved(c, v);
                }
                if (js_lex_eq("arrayBuffer", name, 11)) {
                    JObj *ab = new_obj(c);
                    if (ab) {
                        obj_set(c, ab, "byteLength", jv_num((long long)body->len * JS_SCALE));
                        obj_set(c, ab, "_body", jv_str(body));
                    }
                    return promise_resolved(c, jv_obj(ab));
                }
                JObj *bl = new_obj(c);
                if (bl) {
                    obj_set(c, bl, "size", jv_num((long long)body->len * JS_SCALE));
                    Prop *tp = obj_get(o, "headers");
                    (void)tp;
                    obj_set(c, bl, "type", jv_str(js_str(c, "text/html")));
                }
                return promise_resolved(c, jv_obj(bl));
            }
            if (js_lex_eq("clone", name, 5)) {
                JObj *no = new_obj_kind(c, JOBJ_RESPONSE);
                if (!no) return jv_undef();
                for (int i = 0; i < o->n; i++) obj_set(c, no, o->p[i].key, o->p[i].v);
                return jv_obj(no);
            }
        }
        if (o->kind == JOBJ_HEADERS) {
            if (js_lex_eq("get", name, 3)) {
                if (na < 1) return jv_null();
                JStr *k = js_val_to_str(c, args[0]);
                if (!k) return jv_null();
                char low[128]; int n = k->len < 126 ? k->len : 126;
                for (int i = 0; i < n; i++) { char ch = k->s[i]; low[i] = (ch >= 'A' && ch <= 'Z') ? (char)(ch + 32) : ch; }
                low[n] = 0;
                Prop *p = obj_get(o, low);
                return p ? p->v : jv_null();
            }
            if (js_lex_eq("has", name, 3)) {
                if (na < 1) return jv_bool(0);
                JStr *k = js_val_to_str(c, args[0]);
                if (!k) return jv_bool(0);
                char low[128]; int n = k->len < 126 ? k->len : 126;
                for (int i = 0; i < n; i++) { char ch = k->s[i]; low[i] = (ch >= 'A' && ch <= 'Z') ? (char)(ch + 32) : ch; }
                low[n] = 0;
                return jv_bool(obj_get(o, low) != 0);
            }
            if (js_lex_eq("forEach", name, 7) && na > 0 && args[0].kind == JV_FUN && args[0].v.f) {
                for (int i = 0; i < o->n; i++) {
                    JValue ca[3]; ca[0] = o->p[i].v; ca[1] = jv_str(js_str(c, o->p[i].key)); ca[2] = recv;
                    call_fn_this(c, args[0].v.f, ca, 3, 1, args[0]);
                }
                return jv_undef();
            }
        }
        if (o->kind == JOBJ_XHR) {
            if (js_lex_eq("open", name, 4)) {
                JStr *m = na > 0 ? js_val_to_str(c, args[0]) : js_str(c, "GET");
                JStr *u = na > 1 ? js_val_to_str(c, args[1]) : js_str(c, "");
                obj_set(c, o, "_method", jv_str(m ? m : js_str(c, "GET")));
                obj_set(c, o, "_url", jv_str(u ? u : js_str(c, "")));
                obj_set(c, o, "readyState", jv_num(1 * JS_SCALE));
                js_xhr_queue_event(c, o, "readystatechange");
                return jv_undef();
            }
            if (js_lex_eq("setRequestHeader", name, 16)) {
                return jv_undef();
            }
            if (js_lex_eq("send", name, 4)) {
                Prop *up = obj_get(o, "_url");
                JStr *url = (up && up->v.kind == JV_STR) ? up->v.v.s : 0;
                obj_set(c, o, "readyState", jv_num(2 * JS_SCALE));
                js_xhr_queue_event(c, o, "readystatechange");
                int ok = 0, len = 0;
                JStr *body = 0;
                if (url && g_host_set && g_host.http_get) {
                    int cap = 256 * 1024;
                    char *buf = (char *)js_alloc(c, (size_t)cap);
                    if (buf) {
                        if (g_host.http_get(g_host_user, url->s, buf, cap, &len) == 0 && len >= 0) {
                            buf[len] = 0;
                            body = js_strn(c, buf, len);
                            ok = 1;
                        }
                    }
                }
                if (ok) {
                    obj_set(c, o, "status", jv_num(200 * JS_SCALE));
                    obj_set(c, o, "statusText", jv_str(js_str(c, "OK")));
                    obj_set(c, o, "responseURL", jv_str(url));
                    obj_set(c, o, "responseText", jv_str(body));
                    Prop *rtp = obj_get(o, "responseType");
                    if (rtp && rtp->v.kind == JV_STR && rtp->v.v.s && js_lex_eq("json", rtp->v.v.s->s, 4) && rtp->v.v.s->len == 4) {
                        int jok = 0;
                        JValue jv = js_json_parse_value(c, body, &jok);
                        obj_set(c, o, "response", jok ? jv : jv_null());
                    } else {
                        obj_set(c, o, "response", jv_str(body));
                    }
                    obj_set(c, o, "readyState", jv_num(3 * JS_SCALE));
                    js_xhr_queue_event(c, o, "readystatechange");
                    obj_set(c, o, "readyState", jv_num(4 * JS_SCALE));
                    js_xhr_queue_event(c, o, "readystatechange");
                    js_xhr_queue_event(c, o, "load");
                    js_xhr_queue_event(c, o, "loadend");
                } else {
                    obj_set(c, o, "status", jv_num(0));
                    obj_set(c, o, "readyState", jv_num(4 * JS_SCALE));
                    js_xhr_queue_event(c, o, "readystatechange");
                    js_xhr_queue_event(c, o, "error");
                    js_xhr_queue_event(c, o, "loadend");
                }
                return jv_undef();
            }
            if (js_lex_eq("abort", name, 5)) {
                obj_set(c, o, "readyState", jv_num(0));
                obj_set(c, o, "status", jv_num(0));
                js_xhr_queue_event(c, o, "abort");
                js_xhr_queue_event(c, o, "loadend");
                return jv_undef();
            }
            if (js_lex_eq("getResponseHeader", name, 17)) {
                if (na < 1) return jv_null();
                JStr *k = js_val_to_str(c, args[0]);
                if (k && k->len == 12) {
                    const char *want = "content-type";
                    int m = 1;
                    for (int i = 0; i < 12; i++) {
                        char ch = k->s[i]; if (ch >= 'A' && ch <= 'Z') ch = (char)(ch + 32);
                        if (ch != want[i]) { m = 0; break; }
                    }
                    if (m) return jv_str(js_str(c, "text/html; charset=utf-8"));
                }
                return jv_null();
            }
            if (js_lex_eq("getAllResponseHeaders", name, 22)) {
                return jv_str(js_str(c, "content-type: text/html; charset=utf-8\r\n"));
            }
            if (js_lex_eq("addEventListener", name, 16)) {
                if (na < 2 || args[0].kind != JV_STR || args[1].kind != JV_FUN) return jv_undef();
                Prop *ep = obj_get(o, "_ev");
                JValue evarr;
                if (ep && ep->v.kind == JV_ARR) evarr = ep->v;
                else { evarr = arr_new(c, 4); obj_set(c, o, "_ev", evarr); }
                JObj *it = new_obj(c);
                if (it) {
                    obj_set(c, it, "type", args[0]);
                    obj_set(c, it, "fn", args[1]);
                    arr_push(c, as_arr(evarr), jv_obj(it));
                }
                return jv_undef();
            }
            if (js_lex_eq("removeEventListener", name, 19)) {
                if (na < 2 || args[0].kind != JV_STR || args[1].kind != JV_FUN) return jv_undef();
                Prop *ep = obj_get(o, "_ev");
                if (ep && ep->v.kind == JV_ARR) {
                    Arr *ea = as_arr(ep->v);
                    int w = 0;
                    for (int i = 0; i < ea->n; i++) {
                        JValue it = ea->v[i];
                        int drop = 0;
                        if (it.kind == JV_OBJ && it.v.o) {
                            Prop *tp = obj_get(it.v.o, "type");
                            Prop *fp = obj_get(it.v.o, "fn");
                            if (tp && tp->v.kind == JV_STR && fp && fp->v.kind == JV_FUN && fp->v.v.f && args[1].v.f &&
                                tp->v.v.s && tp->v.v.s->len == args[0].v.s->len &&
                                js_lex_eq(tp->v.v.s->s, args[0].v.s->s, tp->v.v.s->len) && fp->v.v.f == args[1].v.f)
                                drop = 1;
                        }
                        if (!drop) ea->v[w++] = it;
                    }
                    ea->n = w;
                }
                return jv_undef();
            }
            if (js_lex_eq("overrideMimeType", name, 17)) return jv_undef();
        }
        if (o->kind == JOBJ_DATE) {
            Prop *tp = obj_get(o, "_ts");
            long long ts = tp ? js_to_num(c, tp->v) : 0;   /* scaled ms */
            long long ms = ts / JS_SCALE;
            if (js_lex_eq("getTime", name, 7) || js_lex_eq("valueOf", name, 7)) return jv_num(ts);
            if (js_lex_eq("toISOString", name, 11) || js_lex_eq("toJSON", name, 6)) {
                char buf[40]; js_iso_string(ms, buf, (int)sizeof buf);
                return jv_str(js_str(c, buf));
            }
            if (js_lex_eq("toString", name, 8)) {
                char buf[40]; js_iso_string(ms, buf, (int)sizeof buf);
                return jv_str(js_str(c, buf));
            }
            long long days = ms / 86400000LL;
            long long rem = ms % 86400000LL;
            if (rem < 0) { rem += 86400000LL; days--; }
            int y, mo, d;
            js_civil_from_days(days, &y, &mo, &d);
            if (js_lex_eq("getFullYear", name, 11)) return jv_num((long long)y * JS_SCALE);
            if (js_lex_eq("getMonth", name, 8)) return jv_num((long long)(mo - 1) * JS_SCALE);
            if (js_lex_eq("getDate", name, 7)) return jv_num((long long)d * JS_SCALE);
            if (js_lex_eq("getHours", name, 8)) return jv_num((rem / 3600000LL) * JS_SCALE);
            if (js_lex_eq("getMinutes", name, 10)) return jv_num(((rem / 60000LL) % 60) * JS_SCALE);
            if (js_lex_eq("getSeconds", name, 10)) return jv_num(((rem / 1000LL) % 60) * JS_SCALE);
            if (js_lex_eq("getMilliseconds", name, 15)) return jv_num((rem % 1000LL) * JS_SCALE);
            if (js_lex_eq("getDay", name, 6)) {
                long long z = days + 4;
                int dow = (int)(z % 7); if (dow < 0) dow += 7;
                return jv_num((long long)dow * JS_SCALE);
            }
            if (js_lex_eq("getTimezoneOffset", name, 17)) return jv_num(0);
            if (js_lex_eq("setTime", name, 7) && na > 0) {
                obj_set(c, o, "_ts", jv_num(js_to_num(c, args[0])));
                return jv_num(js_to_num(c, args[0]));
            }
        }
        if (o->kind == JOBJ_REGEXP) {
            Prop *sp = obj_get(o, "source");
            Prop *fp = obj_get(o, "flags");
            JStr *pat = (sp && sp->v.kind == JV_STR) ? sp->v.v.s : js_str(c, "");
            JStr *fl = (fp && fp->v.kind == JV_STR) ? fp->v.v.s : js_str(c, "");
            if (js_lex_eq("test", name, 4) || js_lex_eq("exec", name, 4)) {
                JStr *s = na > 0 ? js_val_to_str(c, args[0]) : js_str(c, "");
                if (!s) s = js_str(c, "");
                int global = 0, sticky = 0;
                if (fl) for (int i = 0; i < fl->len; i++) {
                    if (fl->s[i] == 'g') global = 1;
                    if (fl->s[i] == 'y') sticky = 1;
                }
                Prop *lip = obj_get(o, "lastIndex");
                int start = (global || sticky) && lip ? (int)(js_to_num(c, lip->v) / JS_SCALE) : 0;
                int ms = 0, me = 0, caps[20], ng = 0;
                int found = js_regex_find(c, pat, fl, s->s, s->len, start, &ms, &me, caps, &ng);
                if (js_lex_eq("test", name, 4)) {
                    if (global || sticky) obj_set(c, o, "lastIndex", jv_num((long long)(found ? me : 0) * JS_SCALE));
                    return jv_bool(found);
                }
                if (!found) {
                    if (global || sticky) obj_set(c, o, "lastIndex", jv_num(0));
                    return jv_null();
                }
                if (global || sticky) obj_set(c, o, "lastIndex", jv_num((long long)me * JS_SCALE));
                JValue arr = arr_new(c, ng);
                for (int g = 0; g < ng; g++) {
                    if (caps[2*g] >= 0 && caps[2*g+1] >= 0)
                        arr_push(c, as_arr(arr), jv_str(js_strn(c, s->s + caps[2*g], caps[2*g+1] - caps[2*g])));
                    else arr_push(c, as_arr(arr), jv_undef());
                }
                return arr;
            }
            if (js_lex_eq("toString", name, 8)) {
                char buf[300]; int k = 0;
                if (k < 290) buf[k++] = '/';
                if (pat) for (int i = 0; i < pat->len && k < 280; i++) buf[k++] = pat->s[i];
                if (k < 290) buf[k++] = '/';
                if (fl) for (int i = 0; i < fl->len && k < 295; i++) buf[k++] = fl->s[i];
                buf[k] = 0;
                return jv_str(js_strn(c, buf, k));
            }
        }
        if (o->kind == JOBJ_MAP) {
            if (js_lex_eq("set", name, 3) && na >= 2) {
                for (int i = 0; i + 1 < o->nent; i += 2)
                    if (js_strict_eq(o->ent[i], args[0])) { o->ent[i + 1] = args[1]; return recv; }
                if (o->nent + 2 > o->entcap) {
                    int nc = o->entcap ? o->entcap * 2 : 8;
                    while (nc < o->nent + 2) nc *= 2;
                    JValue *ne = (JValue *)js_alloc(c, (size_t)nc * sizeof(JValue));
                    if (!ne) return recv;
                    for (int i = 0; i < o->nent; i++) ne[i] = o->ent[i];
                    o->ent = ne; o->entcap = nc;
                }
                o->ent[o->nent++] = args[0];
                o->ent[o->nent++] = args[1];
                return recv;
            }
            if (js_lex_eq("get", name, 3)) {
                if (na < 1) return jv_undef();
                for (int i = 0; i + 1 < o->nent; i += 2)
                    if (js_strict_eq(o->ent[i], args[0])) return o->ent[i + 1];
                return jv_undef();
            }
            if (js_lex_eq("has", name, 3)) {
                if (na < 1) return jv_bool(0);
                for (int i = 0; i + 1 < o->nent; i += 2)
                    if (js_strict_eq(o->ent[i], args[0])) return jv_bool(1);
                return jv_bool(0);
            }
            if (js_lex_eq("delete", name, 6)) {
                if (na < 1) return jv_bool(0);
                for (int i = 0; i + 1 < o->nent; i += 2)
                    if (js_strict_eq(o->ent[i], args[0])) {
                        for (int k = i; k + 2 < o->nent; k++) o->ent[k] = o->ent[k + 2];
                        o->nent -= 2;
                        return jv_bool(1);
                    }
                return jv_bool(0);
            }
            if (js_lex_eq("clear", name, 5)) { o->nent = 0; return jv_undef(); }
            if (js_lex_eq("forEach", name, 7) && na > 0 && args[0].kind == JV_FUN && args[0].v.f) {
                for (int i = 0; i + 1 < o->nent; i += 2) {
                    JValue ca[3]; ca[0] = o->ent[i + 1]; ca[1] = o->ent[i]; ca[2] = recv;
                    call_fn_this(c, args[0].v.f, ca, 3, 1, args[0]);
                }
                return jv_undef();
            }
            if (js_lex_eq("keys", name, 4) || js_lex_eq("values", name, 6) || js_lex_eq("entries", name, 7)) {
                int isv = js_lex_eq("values", name, 6);
                JValue out = arr_new(c, o->nent);
                for (int i = 0; i + 1 < o->nent; i += 2) {
                    if (js_lex_eq("keys", name, 4)) arr_push(c, as_arr(out), o->ent[i]);
                    else if (isv) arr_push(c, as_arr(out), o->ent[i + 1]);
                    else {
                        JValue pair = arr_new(c, 2);
                        arr_push(c, as_arr(pair), o->ent[i]);
                        arr_push(c, as_arr(pair), o->ent[i + 1]);
                        arr_push(c, as_arr(out), pair);
                    }
                }
                return out;
            }
        }
        if (o->kind == JOBJ_SET) {
            if (js_lex_eq("add", name, 3) && na >= 1) {
                for (int i = 0; i < o->nent; i++) if (js_strict_eq(o->ent[i], args[0])) return recv;
                if (o->nent + 1 > o->entcap) {
                    int nc = o->entcap ? o->entcap * 2 : 8;
                    if (nc < o->nent + 1) nc *= 2;
                    JValue *ne = (JValue *)js_alloc(c, (size_t)nc * sizeof(JValue));
                    if (!ne) return recv;
                    for (int i = 0; i < o->nent; i++) ne[i] = o->ent[i];
                    o->ent = ne; o->entcap = nc;
                }
                o->ent[o->nent++] = args[0];
                return recv;
            }
            if (js_lex_eq("has", name, 3)) {
                if (na < 1) return jv_bool(0);
                for (int i = 0; i < o->nent; i++) if (js_strict_eq(o->ent[i], args[0])) return jv_bool(1);
                return jv_bool(0);
            }
            if (js_lex_eq("delete", name, 6)) {
                if (na < 1) return jv_bool(0);
                for (int i = 0; i < o->nent; i++)
                    if (js_strict_eq(o->ent[i], args[0])) {
                        for (int k = i; k + 1 < o->nent; k++) o->ent[k] = o->ent[k + 1];
                        o->nent--;
                        return jv_bool(1);
                    }
                return jv_bool(0);
            }
            if (js_lex_eq("clear", name, 5)) { o->nent = 0; return jv_undef(); }
            if (js_lex_eq("forEach", name, 7) && na > 0 && args[0].kind == JV_FUN && args[0].v.f) {
                for (int i = 0; i < o->nent; i++) {
                    JValue ca[3]; ca[0] = o->ent[i]; ca[1] = o->ent[i]; ca[2] = recv;
                    call_fn_this(c, args[0].v.f, ca, 3, 1, args[0]);
                }
                return jv_undef();
            }
            if (js_lex_eq("values", name, 6) || js_lex_eq("keys", name, 4) || js_lex_eq("entries", name, 7)) {
                JValue out = arr_new(c, o->nent);
                for (int i = 0; i < o->nent; i++) {
                    if (js_lex_eq("entries", name, 7)) {
                        JValue pair = arr_new(c, 2);
                        arr_push(c, as_arr(pair), o->ent[i]);
                        arr_push(c, as_arr(pair), o->ent[i]);
                        arr_push(c, as_arr(out), pair);
                    } else arr_push(c, as_arr(out), o->ent[i]);
                }
                return out;
            }
        }
        /* generic object methods when the object has no own property of that name */
        if (!obj_get(o, name)) {
            if (js_lex_eq("toString", name, 8)) {
                Prop *np = obj_get(o, "name");
                Prop *mp = obj_get(o, "message");
                if (np && np->v.kind == JV_STR && mp) {
                    JStr *nm = np->v.v.s;
                    JStr *msg = js_val_to_str(c, mp->v);
                    if (!msg) msg = js_str(c, "");
                    int len = (nm ? nm->len : 0) + 2 + msg->len;
                    char *buf = (char *)js_alloc(c, (size_t)len + 1);
                    if (buf) {
                        int k = 0;
                        if (nm) for (int i = 0; i < nm->len; i++) buf[k++] = nm->s[i];
                        buf[k++] = ':'; buf[k++] = ' ';
                        for (int i = 0; i < msg->len; i++) buf[k++] = msg->s[i];
                        buf[k] = 0;
                        return jv_str(js_strn(c, buf, k));
                    }
                }
                return jv_str(js_str(c, "[object Object]"));
            }
            if (js_lex_eq("valueOf", name, 7)) return recv;
            if (js_lex_eq("hasOwnProperty", name, 14) && na > 0) {
                JStr *k = js_val_to_str(c, args[0]);
                if (!k) return jv_bool(0);
                for (int i = 0; i < o->n; i++)
                    if ((int)strlen(o->p[i].key) == k->len && js_lex_eq(o->p[i].key, k->s, k->len))
                        return jv_bool(1);
                return jv_bool(0);
            }
        }
    }
    if (na) return jv_undef();
    return jv_undef();
}

static const char *js_path_of(MystiJSCtx *c, Node *cal) {
    if (cal->kind == N_MEMBER) {
        Node *o = cal->u.member.obj;
        if (o->kind == N_MEMBER && js_lex_eq("console", o->u.member.name, 7))
            return js_lex_eq("console.log", "console.log", 11) ? "console.log" : 0;
        if (o->kind == N_IDENT) {
            char *a = o->u.str;
            if (js_lex_eq("console", a, 7)) {
                const char *m = cal->u.member.name;
                if (js_lex_eq("log", m, 3)) return "console.log";
                if (js_lex_eq("warn", m, 4) || js_lex_eq("error", m, 5) || js_lex_eq("info", m, 4) ||
                    js_lex_eq("debug", m, 5) || js_lex_eq("table", m, 5) || js_lex_eq("assert", m, 6) ||
                    js_lex_eq("dir", m, 3) || js_lex_eq("time", m, 4) || js_lex_eq("timeEnd", m, 7) ||
                    js_lex_eq("group", m, 5) || js_lex_eq("groupEnd", m, 8)) return "console.error";
            }
            if (js_lex_eq("document", a, 8) && js_lex_eq("getElementById", cal->u.member.name, 14))
                return "document.getElementById";
            if (js_lex_eq("document", a, 8) && js_lex_eq("write", cal->u.member.name, 5))
                return "document.write";
            if (js_lex_eq("document", a, 8) && js_lex_eq("querySelector", cal->u.member.name, 13))
                return "document.querySelector";
            if (js_lex_eq("document", a, 8) && js_lex_eq("querySelectorAll", cal->u.member.name, 16))
                return "document.querySelectorAll";
            if (js_lex_eq("document", a, 8) && js_lex_eq("getElementsByTagName", cal->u.member.name, 20))
                return "document.getElementsByTagName";
            if (js_lex_eq("document", a, 8) && js_lex_eq("getElementsByClassName", cal->u.member.name, 22))
                return "document.getElementsByClassName";
            if (js_lex_eq("document", a, 8) && js_lex_eq("createElement", cal->u.member.name, 13))
                return "document.createElement";
            if (js_lex_eq("document", a, 8) && js_lex_eq("createTextNode", cal->u.member.name, 14))
                return "document.createTextNode";
            if (js_lex_eq("document", a, 8) && js_lex_eq("createComment", cal->u.member.name, 13))
                return "document.createComment";
            if (js_lex_eq("document", a, 8) && js_lex_eq("createDocumentFragment", cal->u.member.name, 23))
                return "document.createDocumentFragment";
            if (js_lex_eq("document", a, 8) && js_lex_eq("addEventListener", cal->u.member.name, 16))
                return "document.addEventListener";
            if (js_lex_eq("document", a, 8) && js_lex_eq("removeEventListener", cal->u.member.name, 19))
                return "document.removeEventListener";
            if (js_lex_eq("window", a, 6) && js_lex_eq("addEventListener", cal->u.member.name, 16))
                return "window.addEventListener";
            if (js_lex_eq("window", a, 6) && js_lex_eq("removeEventListener", cal->u.member.name, 19))
                return "window.removeEventListener";
            if (js_lex_eq("Math", a, 4)) {
                if (js_lex_eq("random", cal->u.member.name, 6)) return "Math.random";
                if (js_lex_eq("floor", cal->u.member.name, 5)) return "Math.floor";
                if (js_lex_eq("abs", cal->u.member.name, 3)) return "Math.abs";
                if (js_lex_eq("max", cal->u.member.name, 3)) return "Math.max";
                if (js_lex_eq("min", cal->u.member.name, 3)) return "Math.min";
                if (js_lex_eq("round", cal->u.member.name, 5)) return "Math.round";
                if (js_lex_eq("ceil", cal->u.member.name, 4)) return "Math.ceil";
                if (js_lex_eq("trunc", cal->u.member.name, 5)) return "Math.trunc";
                if (js_lex_eq("sign", cal->u.member.name, 4)) return "Math.sign";
                if (js_lex_eq("pow", cal->u.member.name, 3)) return "Math.pow";
                if (js_lex_eq("sqrt", cal->u.member.name, 4)) return "Math.sqrt";
            }
            if (js_lex_eq("Date", a, 4) && js_lex_eq("now", cal->u.member.name, 3))
                return "Date.now";
            if (js_lex_eq("JSON", a, 4)) {
                if (js_lex_eq("parse", cal->u.member.name, 5)) return "JSON.parse";
                if (js_lex_eq("stringify", cal->u.member.name, 8)) return "JSON.stringify";
            }
            if (js_lex_eq("Promise", a, 7)) {
                const char *m=cal->u.member.name;
                if (js_lex_eq("resolve",m,7)) return "Promise.resolve";
                if (js_lex_eq("reject",m,6)) return "Promise.reject";
                if (js_lex_eq("allSettled",m,10)) return "Promise.allSettled";
                if (js_lex_eq("all",m,3)) return "Promise.all";
                if (js_lex_eq("race",m,4)) return "Promise.race";
                if (js_lex_eq("any",m,3)) return "Promise.any";
            }
            if (js_lex_eq("URL", a, 3)) {
                if (js_lex_eq("createObjectURL", cal->u.member.name, 15)) return "URL.createObjectURL";
                if (js_lex_eq("revokeObjectURL", cal->u.member.name, 15)) return "URL.revokeObjectURL";
            }
            if (js_lex_eq("Object", a, 6)) {
                const char *m=cal->u.member.name;
                if (js_lex_eq("assign",m,6)) return "Object.assign";
                if (js_lex_eq("keys",m,4)) return "Object.keys";
                if (js_lex_eq("values",m,6)) return "Object.values";
                if (js_lex_eq("entries",m,7)) return "Object.entries";
                if (js_lex_eq("create",m,6)) return "Object.create";
                if (js_lex_eq("defineProperty",m,14)) return "Object.defineProperty";
                if (js_lex_eq("freeze",m,6)) return "Object.freeze";
                if (js_lex_eq("seal",m,4)) return "Object.seal";
                if (js_lex_eq("getPrototypeOf",m,14)) return "Object.getPrototypeOf";
                if (js_lex_eq("setPrototypeOf",m,14)) return "Object.setPrototypeOf";
                if (js_lex_eq("getOwnPropertyNames",m,18)) return "Object.getOwnPropertyNames";
                if (js_lex_eq("isFrozen",m,8)) return "Object.isFrozen";
                if (js_lex_eq("isSealed",m,8)) return "Object.isSealed";
            }
            if (js_lex_eq("Array", a, 5)) {
                const char *m=cal->u.member.name;
                if (js_lex_eq("isArray",m,7)) return "Array.isArray";
                if (js_lex_eq("from",m,4)) return "Array.from";
                if (js_lex_eq("of",m,2)) return "Array.of";
            }
            if (js_lex_eq("String", a, 6)) {
                if (js_lex_eq("fromCharCode", cal->u.member.name, 12)) return "String.fromCharCode";
            }
            if (js_lex_eq("Number", a, 6)) {
                const char *m=cal->u.member.name;
                if (js_lex_eq("isNaN",m,5)) return "Number.isNaN";
                if (js_lex_eq("isFinite",m,8)) return "Number.isFinite";
                if (js_lex_eq("parseInt",m,8)) return "Number.parseInt";
                if (js_lex_eq("parseFloat",m,10)) return "Number.parseFloat";
            }
            if (js_lex_eq("location", a, 8)) {
                if (js_lex_eq("reload", cal->u.member.name, 6)) return "location.reload";
                if (js_lex_eq("assign", cal->u.member.name, 6)) return "location.assign";
                if (js_lex_eq("replace", cal->u.member.name, 7)) return "location.replace";
                if (js_lex_eq("toString", cal->u.member.name, 8)) return "location.toString";
            }
            if (js_lex_eq("localStorage", a, 11) || js_lex_eq("sessionStorage", a, 14)) {
                const char *m = cal->u.member.name;
                int sess = js_lex_eq("sessionStorage", a, 14);
                if (js_lex_eq("getItem", m, 7))     return sess ? "sessionStorage.getItem" : "localStorage.getItem";
                if (js_lex_eq("setItem", m, 7))     return sess ? "sessionStorage.setItem" : "localStorage.setItem";
                if (js_lex_eq("removeItem", m, 10)) return sess ? "sessionStorage.removeItem" : "localStorage.removeItem";
                if (js_lex_eq("clear", m, 5))       return sess ? "sessionStorage.clear" : "localStorage.clear";
                if (js_lex_eq("key", m, 3))         return sess ? "sessionStorage.key" : "localStorage.key";
            }
        }
    }
     
    if (cal->kind == N_IDENT) {
        char *a = cal->u.str;
        if (js_lex_eq("setTimeout", a, 10))    return "setTimeout";
        if (js_lex_eq("clearTimeout", a, 12))  return "clearTimeout";
        if (js_lex_eq("setInterval", a, 11))   return "setInterval";
        if (js_lex_eq("clearInterval", a, 13)) return "clearInterval";
        if (js_lex_eq("__httpGet", a, 9))      return "__httpGet";
        if (js_lex_eq("fetchSync", a, 9))      return "fetchSync";
        if (js_lex_eq("fetch", a, 5))          return "fetch";
        if (js_lex_eq("matchMedia", a, 10))    return "matchMedia";
        if (js_lex_eq("getComputedStyle", a, 16)) return "getComputedStyle";
        if (js_lex_eq("queueMicrotask", a, 14)) return "queueMicrotask";
        if (js_lex_eq("requestAnimationFrame", a, 21)) return "requestAnimationFrame";
        if (js_lex_eq("cancelAnimationFrame", a, 20)) return "cancelAnimationFrame";
        if (js_lex_eq("requestIdleCallback", a, 19)) return "requestIdleCallback";
        if (js_lex_eq("cancelIdleCallback", a, 18)) return "cancelIdleCallback";
        if (js_lex_eq("encodeURIComponent", a, 18)) return "encodeURIComponent";
        if (js_lex_eq("decodeURIComponent", a, 18)) return "decodeURIComponent";
        if (js_lex_eq("encodeURI", a, 9)) return "encodeURI";
        if (js_lex_eq("decodeURI", a, 9)) return "decodeURI";
        if (js_lex_eq("isNaN", a, 5)) return "isNaN";
        if (js_lex_eq("isFinite", a, 8)) return "isFinite";
        if (js_lex_eq("parseInt", a, 8)) return "parseInt";
        if (js_lex_eq("parseFloat", a, 10)) return "parseFloat";
    }
    return 0;
}

 

 
static void js_host_refresh(MystiJSCtx *c) {
    if (!c || !c->g) return;
    if (c->loc && g_host_set && g_host.get_url) {
        const char *u = g_host.get_url(g_host_user);
        if (u) {
            JValue v; v.kind = JV_STR; v.v.s = js_strn(c, u, (int)strlen(u));
            if (v.v.s) obj_set(c, c->loc, "href", v);
        }
    }
    if (c->store && g_host_set && g_host.storage_count) {
        JValue v; v.kind =JV_NUM;
        v.v.n = (long long)g_host.storage_count(g_host_user) * JS_SCALE;
        obj_set(c, c->store, "length", v);
    }
    if (c->doc && g_host_set && g_host.cookie_get) {
        const char *jar = g_host.cookie_get(g_host_user, 0);
        JValue v; v.kind = JV_STR;
        v.v.s = js_strn(c, jar ? jar : "", jar ? (int)strlen(jar) : 0);
        if (v.v.s) obj_set(c, c->doc, "cookie", v);
    }
}

 
static void js_timers_fire(MystiJSCtx *c) {
    for (int i = 0; i < c->n_timers; i++) {
        JsTimer *t = &c->timers[i];
        if (t->dead || !t->fn) continue;
        if (c->now_ms < t->due_ms) continue;
        JFn *fn = t->fn;
        if (t->every_ms > 0) t->due_ms = c->now_ms + t->every_ms;
        else t->dead = 1;
        call_fn(c, fn, 0, 0, 0);
        if (c->err) return;
    }
    int w = 0;
    for (int i = 0; i < c->n_timers; i++)
        if (!c->timers[i].dead) { if (w != i) c->timers[w] = c->timers[i]; w++; }
    c->n_timers = w;
}

int mysti_js_run_n(const char *src, int len, char *out_html, int out_max,
                   int *out_len, const char **err, MystiJSCtx **keep) {
    if (keep) *keep = 0;
    if (len < 0) len = 0;
    if (len > MYST_JS_MAX_SRC) len = MYST_JS_MAX_SRC;

    MystiJSCtx *c = mysti_js_ctx_create(0, 0);
    if (!c) { if (err) *err = "out of memory"; return -1; }
    c->out = out_html; c->out_max = out_max; c->out_len = 0;
    if (out_html && out_max > 0) out_html[0] = 0;

    Lexer L; memset(&L, 0, sizeof L); L.c = c;
    if (!js_lex(&L, src, len)) {
        if (err) *err = c->err ? c->err : "out of memory";
        mysti_js_ctx_destroy(c);
        return -1;
    }

    Parser P; memset(&P, 0, sizeof P);
    P.c = c; P.tok = L.tok; P.n = L.ntok; P.i = 0;

    Node *prog = js_node(c, N_PROGRAM);
    if (!prog) { if (err) *err = "out of memory"; mysti_js_ctx_destroy(c); return -1; }
    NodeList body = {0,0,0};
    while (P.i < P.n && !is_p(&P, "}") && pk(&P,0)->kind != T_EOF) {
        Node *s = parse_stmt(&P);
        if (!s || !js_list_push(c, &body, s)) break;
    }
    prog->u.arr.items = body.v; prog->u.arr.n = body.n;

    JEnv *g = env_new(c, 0);
    if (!g) { if (err) *err = "out of memory"; mysti_js_ctx_destroy(c); return -1; }
    g->is_fn_scope = 1;
    c->g = g;
    c->doc = new_obj(c);
    if (!c->doc) { if (err) *err = "out of memory"; mysti_js_ctx_destroy(c); return -1; }
    {   JValue dv; dv.kind = JV_OBJ; dv.v.o = c->doc;
        env_set(c, g, "document", dv);
    }

     
    c->loc = new_obj(c);
    if(c->loc){ JValue lv; lv.kind=JV_STR; lv.v.s=js_strn(c,"about:blank",11); obj_set(c,c->loc,"href",lv); lv.v.s=js_strn(c,"about:",6); obj_set(c,c->loc,"protocol",lv); lv.v.s=js_strn(c,"",0); obj_set(c,c->loc,"host",lv); obj_set(c,c->loc,"hostname",lv); obj_set(c,c->loc,"pathname",lv); obj_set(c,c->loc,"search",lv); obj_set(c,c->loc,"hash",lv); obj_set(c,c->loc,"origin",lv); }
    c->nav = new_obj(c);
    c->store = new_obj(c);
    if (c->loc)   { JValue v; v.kind = JV_OBJ; v.v.o = c->loc;   env_set(c, g, "location", v); obj_set(c,c->doc,"location",v); }
    if (c->nav)   { JValue v; v.kind = JV_OBJ; v.v.o = c->nav;   env_set(c, g, "navigator", v); }
    if (c->store) { JValue v; v.kind = JV_OBJ; v.v.o = c->store; env_set(c, g, "localStorage", v); }
     
    {
        JObj *wo = new_obj(c);
        if (wo) {
            c->win = wo;
            JValue wv; wv.kind = JV_OBJ; wv.v.o = wo;
            env_set(c, g, "window", wv);
            env_set(c, g, "globalThis", wv);
            env_set(c, g, "self", wv);
             
            JValue dv; dv.kind = JV_OBJ; dv.v.o = c->doc; obj_set(c, wo, "document", dv);
            if (c->loc)   { JValue v; v.kind = JV_OBJ; v.v.o = c->loc;   obj_set(c, wo, "location", v); }
            if (c->nav)   { JValue v; v.kind = JV_OBJ; v.v.o = c->nav;   obj_set(c, wo, "navigator", v); }
            if (c->store) { JValue v; v.kind = JV_OBJ; v.v.o = c->store; obj_set(c, wo, "localStorage", v); obj_set(c, wo, "sessionStorage", v); }
            obj_set(c, wo, "window", wv);
            obj_set(c, wo, "self", wv);
            obj_set(c, wo, "top", wv);
            obj_set(c, wo, "parent", wv);
            obj_set(c, wo, "globalThis", wv);
            { JValue nv; nv.kind=JV_NULL; obj_set(c, wo, "opener", nv); }
            { JValue sv; sv.kind=JV_STR; sv.v.s=js_strn(c,"",0); obj_set(c,wo,"name",sv); sv.kind=JV_BOOL; sv.v.b=0; obj_set(c,wo,"closed",sv); sv.v.b=1; obj_set(c,wo,"isSecureContext",sv); sv.kind=JV_STR; sv.v.s=js_strn(c,"https://strangeos.local",23); obj_set(c,wo,"origin",sv); }
            { JValue sv; sv.kind=JV_NUM; sv.v.n=0; obj_set(c,wo,"scrollX",sv); obj_set(c,wo,"scrollY",sv); obj_set(c,wo,"pageXOffset",sv); obj_set(c,wo,"pageYOffset",sv); obj_set(c,wo,"length",sv); }
            { JObj *hist = new_obj(c); if(hist){ JValue hv; hv.kind=JV_FUN; hv.v.f=0; obj_set(c,hist,"pushState",hv); obj_set(c,hist,"replaceState",hv); obj_set(c,hist,"back",hv); obj_set(c,hist,"forward",hv); obj_set(c,hist,"go",hv); hv.kind=JV_NUM; hv.v.n=1*JS_SCALE; obj_set(c,hist,"length",hv); hv.kind=JV_OBJ; hv.v.o=hist; obj_set(c,wo,"history",hv);} }
        }
    }
    {   /* navigator: match the HTTP UA so sites don't serve a no-JS fallback */
        static const char UA[] = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
                                 "(KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36";
        JValue v; v.kind = JV_STR; v.v.s = js_strn(c, UA, (int)sizeof UA - 1);
        if (v.v.s && c->nav) {
            obj_set(c, c->nav, "userAgent", v);
            v.v.s = js_strn(c, "5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36", 103);
            obj_set(c, c->nav, "appVersion", v);
            v.v.s = js_strn(c, "Netscape", 8); obj_set(c, c->nav, "appName", v);
            v.v.s = js_strn(c, "Win32", 5); obj_set(c, c->nav, "platform", v);
            v.v.s = js_strn(c, "Google Inc.", 11); obj_set(c, c->nav, "vendor", v);
            v.v.s = js_strn(c, "en-US", 5); obj_set(c, c->nav, "language", v);
            { JValue arr = arr_new(c,0); obj_set(c,c->nav,"languages",arr); }
            v.kind = JV_BOOL; v.v.b = 0; obj_set(c, c->nav, "webdriver", v);
            v.kind = JV_BOOL; v.v.b = 1; obj_set(c, c->nav, "cookieEnabled", v);
            v.kind = JV_BOOL; v.v.b = 1; obj_set(c, c->nav, "onLine", v);
            v.kind = JV_NUM; v.v.n = 8 * JS_SCALE; obj_set(c, c->nav, "hardwareConcurrency", v);
            { JObj *uad = new_obj(c); if(uad){ JValue bv; bv.kind=JV_BOOL; bv.v.b=0; obj_set(c,uad,"mobile",bv); bv.kind=JV_STR; bv.v.s=js_strn(c,"Windows",7); obj_set(c,uad,"platform",bv); {JValue fv; fv.kind=JV_OBJ; fv.v.o=new_obj(c); obj_set(c,uad,"brands",fv);} JValue uv; uv.kind=JV_OBJ; uv.v.o=uad; obj_set(c,c->nav,"userAgentData",uv);} }
            { JObj *clip=new_obj(c); if(clip){ JValue fv; fv.kind=JV_FUN; fv.v.f=0; obj_set(c,clip,"writeText",fv); obj_set(c,clip,"readText",fv); fv.kind=JV_OBJ; fv.v.o=clip; obj_set(c,c->nav,"clipboard",fv);} }
            { JObj *sw=new_obj(c); if(sw){ JValue fv; fv.kind=JV_FUN; fv.v.f=0; obj_set(c,sw,"register",fv); obj_set(c,sw,"getRegistration",fv); obj_set(c,sw,"ready",fv); fv.kind=JV_OBJ; fv.v.o=sw; obj_set(c,c->nav,"serviceWorker",fv);} }
            { JObj *geo=new_obj(c); if(geo){ JValue fv; fv.kind=JV_FUN; fv.v.f=0; obj_set(c,geo,"getCurrentPosition",fv); obj_set(c,geo,"watchPosition",fv); obj_set(c,geo,"clearWatch",fv); fv.kind=JV_OBJ; fv.v.o=geo; obj_set(c,c->nav,"geolocation",fv);} }
            { JObj *md=new_obj(c); if(md){ JValue fv; fv.kind=JV_FUN; fv.v.f=0; obj_set(c,md,"getUserMedia",fv); obj_set(c,md,"enumerateDevices",fv); fv.kind=JV_OBJ; fv.v.o=md; obj_set(c,c->nav,"mediaDevices",fv);} }
            { JValue fv; fv.kind=JV_FUN; fv.v.f=0; obj_set(c,c->nav,"sendBeacon",fv); obj_set(c,c->nav,"javaEnabled",fv); }
            { JObj *pl=new_obj(c); if(pl){ JValue pv; pv.kind=JV_NUM; pv.v.n=0; obj_set(c,pl,"length",pv); pv.kind=JV_OBJ; pv.v.o=pl; obj_set(c,c->nav,"plugins",pv); obj_set(c,c->nav,"mimeTypes",pv);} }
        }
    }
    {   /* feature-detection flags: sites probe these before serving full pages */
        JObj *wo = c->win;
        if (wo) {
            JValue yes; yes.kind = JV_BOOL; yes.v.b = 1;
            JObj *css = new_obj(c);
            if (css) {
                obj_set(c, css, "supports", yes);
                obj_set(c, css, "escape", yes);
                JValue cv; cv.kind = JV_OBJ; cv.v.o = css;
                obj_set(c, wo, "CSS", cv);
            }
            JValue f; f.kind = JV_FUN; f.v.f = 0;
            /* Promise stub with resolve/reject/all/race */
            { JObj *P = new_obj(c); if(P){ JValue pv; pv.kind=JV_FUN; pv.v.f=0; obj_set(c,P,"resolve",pv); obj_set(c,P,"reject",pv); obj_set(c,P,"all",pv); obj_set(c,P,"race",pv); obj_set(c,P,"allSettled",pv); obj_set(c,P,"any",pv); pv.kind=JV_OBJ; pv.v.o=P; obj_set(c, wo, "Promise", pv); } else { obj_set(c, wo, "Promise", f); } }
            { JObj *S = new_obj(c); if(S){ JValue sv; sv.kind=JV_FUN; sv.v.f=0; obj_set(c,S,"for",sv); obj_set(c,S,"keyFor",sv); sv.kind=JV_OBJ; sv.v.o=S; obj_set(c,wo,"Symbol",sv);} else obj_set(c,wo,"Symbol",f); }
            obj_set(c, wo, "Map", f);
            obj_set(c, wo, "Set", f);
            obj_set(c, wo, "WeakMap", f);
            obj_set(c, wo, "WeakSet", f);
            obj_set(c, wo, "fetch", f);
            JValue n; n.kind = JV_NUM; n.v.n = 1 * JS_SCALE;
            obj_set(c, wo, "devicePixelRatio", n);
            n.v.n = 1280 * JS_SCALE; obj_set(c, wo, "innerWidth", n);
            n.v.n = 720 * JS_SCALE; obj_set(c, wo, "innerHeight", n);
            obj_set(c, wo, "outerWidth", n);
            obj_set(c, wo, "outerHeight", n);
            { JObj *scr = new_obj(c); if(scr){ JValue sv; sv.kind=JV_NUM; sv.v.n=1280*JS_SCALE; obj_set(c,scr,"width",sv); sv.v.n=720*JS_SCALE; obj_set(c,scr,"height",sv); sv.v.n=1280*JS_SCALE; obj_set(c,scr,"availWidth",sv); sv.v.n=720*JS_SCALE; obj_set(c,scr,"availHeight",sv); sv.v.n=24*JS_SCALE; obj_set(c,scr,"colorDepth",sv); obj_set(c,scr,"pixelDepth",sv); {JObj *ori=new_obj(c); if(ori){ JValue ov; ov.kind=JV_STR; ov.v.s=js_strn(c,"landscape-primary",17); obj_set(c,ori,"type",ov); ov.kind=JV_NUM; ov.v.n=0; obj_set(c,ori,"angle",ov); ov.kind=JV_OBJ; ov.v.o=ori; obj_set(c,scr,"orientation",ov);} } sv.kind=JV_OBJ; sv.v.o=scr; obj_set(c,wo,"screen",sv);} }
            { JValue mv; mv.kind=JV_FUN; mv.v.f=0; obj_set(c,wo,"matchMedia",mv); obj_set(c,wo,"requestAnimationFrame",mv); obj_set(c,wo,"cancelAnimationFrame",mv);
              obj_set(c,wo,"requestIdleCallback",mv); obj_set(c,wo,"cancelIdleCallback",mv);
              obj_set(c,wo,"IntersectionObserver",mv); obj_set(c,wo,"ResizeObserver",mv); obj_set(c,wo,"MutationObserver",mv);
              obj_set(c,wo,"PerformanceObserver",mv); obj_set(c,wo,"URL",mv); obj_set(c,wo,"URLSearchParams",mv);
              obj_set(c,wo,"Headers",mv); obj_set(c,wo,"Request",mv); obj_set(c,wo,"Response",mv); obj_set(c,wo,"AbortController",mv);
              obj_set(c,wo,"queueMicrotask",mv); obj_set(c,wo,"structuredClone",mv); obj_set(c,wo,"atob",mv); obj_set(c,wo,"btoa",mv);
              obj_set(c,wo,"Notification",mv); obj_set(c,wo,"TextEncoder",mv); obj_set(c,wo,"TextDecoder",mv);
              obj_set(c,wo,"DOMParser",mv); obj_set(c,wo,"XMLSerializer",mv); obj_set(c,wo,"CustomEvent",mv); obj_set(c,wo,"Event",mv); obj_set(c,wo,"MouseEvent",mv); obj_set(c,wo,"KeyboardEvent",mv);
              { JObj *node=new_obj(c); if(node){ JValue nv; nv.kind=JV_NUM; nv.v.n=1*JS_SCALE; obj_set(c,node,"ELEMENT_NODE",nv); nv.v.n=3*JS_SCALE; obj_set(c,node,"TEXT_NODE",nv); nv.kind=JV_OBJ; nv.v.o=node; obj_set(c,wo,"Node",nv); } else obj_set(c,wo,"Node",mv); }
              obj_set(c,wo,"Element",mv); obj_set(c,wo,"HTMLElement",mv); obj_set(c,wo,"DocumentFragment",mv);
              obj_set(c,wo,"Proxy",mv); obj_set(c,wo,"Reflect",mv); obj_set(c,wo,"WebSocket",mv); obj_set(c,wo,"Worker",mv);
              { JObj *intl=new_obj(c); if(intl){ JValue iv; iv.kind=JV_FUN; iv.v.f=0; obj_set(c,intl,"DateTimeFormat",iv); obj_set(c,intl,"NumberFormat",iv); obj_set(c,intl,"Collator",iv); iv.kind=JV_OBJ; iv.v.o=intl; obj_set(c,wo,"Intl",iv);} else obj_set(c,wo,"Intl",mv); }
              obj_set(c,wo,"getComputedStyle",mv); obj_set(c,wo,"scrollTo",mv); obj_set(c,wo,"scrollBy",mv); obj_set(c,wo,"postMessage",mv); obj_set(c,wo,"focus",mv); obj_set(c,wo,"blur",mv); obj_set(c,wo,"dispatchEvent",mv); obj_set(c,wo,"removeEventListener",mv);
              obj_set(c,wo,"alert",mv); obj_set(c,wo,"confirm",mv); obj_set(c,wo,"prompt",mv); obj_set(c,wo,"open",mv); obj_set(c,wo,"close",mv); obj_set(c,wo,"print",mv);
              { JValue nv; nv.kind=JV_NULL; obj_set(c,wo,"onload",nv); obj_set(c,wo,"onerror",nv); obj_set(c,wo,"onresize",nv); obj_set(c,wo,"onscroll",nv); }
              { JObj *perf=new_obj(c); if(perf){ JValue pv; pv.kind=JV_FUN; pv.v.f=0; obj_set(c,perf,"now",pv); obj_set(c,perf,"mark",pv); obj_set(c,perf,"measure",pv); obj_set(c,perf,"getEntriesByType",pv); obj_set(c,perf,"getEntriesByName",pv); {JObj *tim=new_obj(c); if(tim){ JValue tv; tv.kind=JV_NUM; tv.v.n=0; obj_set(c,tim,"navigationStart",tv); obj_set(c,tim,"loadEventEnd",tv); tv.kind=JV_OBJ; tv.v.o=tim; obj_set(c,perf,"timing",tv);} } pv.kind=JV_OBJ; pv.v.o=perf; obj_set(c,wo,"performance",pv);} }
              { JObj *cry=new_obj(c); if(cry){ JValue cv; cv.kind=JV_FUN; cv.v.f=0; obj_set(c,cry,"getRandomValues",cv); obj_set(c,cry,"randomUUID",cv); cv.kind=JV_OBJ; cv.v.o=cry; obj_set(c,wo,"crypto",cv);} }
              { JObj *vv=new_obj(c); if(vv){ JValue nv; nv.kind=JV_NUM; nv.v.n=1280*JS_SCALE; obj_set(c,vv,"width",nv); nv.v.n=720*JS_SCALE; obj_set(c,vv,"height",nv); nv.v.n=0; obj_set(c,vv,"offsetLeft",nv); obj_set(c,vv,"offsetTop",nv); obj_set(c,vv,"pageLeft",nv); obj_set(c,vv,"pageTop",nv); nv.v.n=1*JS_SCALE; obj_set(c,vv,"scale",nv); nv.kind=JV_OBJ; nv.v.o=vv; obj_set(c,wo,"visualViewport",nv);} }
              { JObj *ch=new_obj(c); if(ch){ JObj *app=new_obj(c); JObj *rt=new_obj(c); JValue cv; cv.kind=JV_OBJ; cv.v.o=app; obj_set(c,ch,"app",cv); cv.v.o=rt; obj_set(c,ch,"runtime",cv); cv.v.o=ch; obj_set(c,wo,"chrome",cv); } } }
        }
    }
    {   /* Callable global bindings so aliases, window.X and typeof checks work. */
        JObj *wo = c->win;
        static const char *gfn[] = {
            "setTimeout","clearTimeout","setInterval","clearInterval",
            "requestAnimationFrame","cancelAnimationFrame","requestIdleCallback","cancelIdleCallback",
            "queueMicrotask","fetch","__httpGet","fetchSync","parseInt","parseFloat","isNaN","isFinite",
            "encodeURIComponent","decodeURIComponent","encodeURI","decodeURI","atob","btoa","structuredClone",
            "getComputedStyle","scrollTo","scrollBy","alert","confirm","prompt","open","close","print",
            "postMessage","focus","blur","dispatchEvent","addEventListener","removeEventListener",0
        };
        for (int i = 0; gfn[i]; i++) {
            JValue fv = mk_builtin_fn(c, gfn[i]);
            env_set(c, g, gfn[i], fv);
            if (wo) obj_set(c, wo, gfn[i], fv);
        }
        {   /* console object */
            JObj *con = new_obj(c);
            if (con) {
                obj_set(c, con, "log", mk_builtin_fn(c, "console.log"));
                obj_set(c, con, "warn", mk_builtin_fn(c, "console.error"));
                obj_set(c, con, "error", mk_builtin_fn(c, "console.error"));
                obj_set(c, con, "info", mk_builtin_fn(c, "console.error"));
                obj_set(c, con, "debug", mk_builtin_fn(c, "console.error"));
                obj_set(c, con, "table", mk_builtin_fn(c, "console.error"));
                obj_set(c, con, "assert", mk_builtin_fn(c, "console.error"));
                obj_set(c, con, "dir", mk_builtin_fn(c, "console.error"));
                obj_set(c, con, "time", mk_builtin_fn(c, "console.error"));
                obj_set(c, con, "timeEnd", mk_builtin_fn(c, "console.error"));
                obj_set(c, con, "group", mk_builtin_fn(c, "console.error"));
                obj_set(c, con, "groupEnd", mk_builtin_fn(c, "console.error"));
                JValue cv = jv_obj(con);
                env_set(c, g, "console", cv);
                if (wo) obj_set(c, wo, "console", cv);
            }
        }
        {   /* Math */
            JObj *m = new_obj(c);
            if (m) {
                obj_set(c, m, "PI", jv_num(3141593));
                obj_set(c, m, "E", jv_num(2718282));
                obj_set(c, m, "LN2", jv_num(693147));
                obj_set(c, m, "LN10", jv_num(2302585));
                obj_set(c, m, "SQRT2", jv_num(1414214));
                static const char *mf[] = {"abs","floor","ceil","round","trunc","sign","max","min","pow","sqrt","random","sin","cos","tan","log","log2","log10","exp","atan2","hypot","cbrt",0};
                for (int i = 0; mf[i]; i++) {
                    char pbuf[32]; int k = 0; const char *pre = "Math.";
                    while (*pre && k < 24) pbuf[k++] = *pre++;
                    for (int j = 0; mf[i][j] && k < 30; j++) pbuf[k++] = mf[i][j];
                    pbuf[k] = 0;
                    obj_set(c, m, mf[i], mk_builtin_fn(c, pbuf));
                }
                JValue mv = jv_obj(m);
                env_set(c, g, "Math", mv);
                if (wo) obj_set(c, wo, "Math", mv);
            }
        }
        {   /* JSON */
            JObj *j = new_obj(c);
            if (j) {
                obj_set(c, j, "stringify", mk_builtin_fn(c, "JSON.stringify"));
                obj_set(c, j, "parse", mk_builtin_fn(c, "JSON.parse"));
                JValue jv = jv_obj(j);
                env_set(c, g, "JSON", jv);
                if (wo) obj_set(c, wo, "JSON", jv);
            }
        }
        {   /* constructors */
            struct { const char *name, *path; } ct[] = {
                {"Promise","new Promise"}, {"Map","new Map"}, {"WeakMap","new WeakMap"},
                {"Set","new Set"}, {"WeakSet","new WeakSet"}, {"Date","new Date"},
                {"RegExp","new RegExp"}, {"XMLHttpRequest","new XMLHttpRequest"},
                {"Error","new Error"}, {"TypeError","new TypeError"}, {"RangeError","new RangeError"},
                {"SyntaxError","new SyntaxError"}, {"ReferenceError","new ReferenceError"},
                {"Array","new Array"}, {"Object","new Object"}, {"Number","new Number"},
                {"String","new String"}, {"Boolean","new Boolean"}, {"Symbol","Symbol"}, 0
            };
            for (int i = 0; ct[i].name; i++) {
                JValue fv = mk_builtin_fn(c, ct[i].path);
                if (fv.kind == JV_FUN && fv.v.f) {
                    JFn *fn = fv.v.f;
                    fn_proto(c, fn);
                    if (js_lex_eq("Promise", ct[i].name, 7)) {
                        obj_set(c, fn->props, "resolve", mk_builtin_fn(c, "Promise.resolve"));
                        obj_set(c, fn->props, "reject", mk_builtin_fn(c, "Promise.reject"));
                        obj_set(c, fn->props, "all", mk_builtin_fn(c, "Promise.all"));
                        obj_set(c, fn->props, "allSettled", mk_builtin_fn(c, "Promise.allSettled"));
                        obj_set(c, fn->props, "race", mk_builtin_fn(c, "Promise.race"));
                        obj_set(c, fn->props, "any", mk_builtin_fn(c, "Promise.any"));
                    } else if (js_lex_eq("Array", ct[i].name, 5)) {
                        obj_set(c, fn->props, "isArray", mk_builtin_fn(c, "Array.isArray"));
                        obj_set(c, fn->props, "from", mk_builtin_fn(c, "Array.from"));
                        obj_set(c, fn->props, "of", mk_builtin_fn(c, "Array.of"));
                    } else if (js_lex_eq("Object", ct[i].name, 6)) {
                        obj_set(c, fn->props, "keys", mk_builtin_fn(c, "Object.keys"));
                        obj_set(c, fn->props, "values", mk_builtin_fn(c, "Object.values"));
                        obj_set(c, fn->props, "entries", mk_builtin_fn(c, "Object.entries"));
                        obj_set(c, fn->props, "assign", mk_builtin_fn(c, "Object.assign"));
                        obj_set(c, fn->props, "create", mk_builtin_fn(c, "Object.create"));
                        obj_set(c, fn->props, "defineProperty", mk_builtin_fn(c, "Object.defineProperty"));
                        obj_set(c, fn->props, "freeze", mk_builtin_fn(c, "Object.freeze"));
                        obj_set(c, fn->props, "seal", mk_builtin_fn(c, "Object.seal"));
                        obj_set(c, fn->props, "getPrototypeOf", mk_builtin_fn(c, "Object.getPrototypeOf"));
                        obj_set(c, fn->props, "setPrototypeOf", mk_builtin_fn(c, "Object.setPrototypeOf"));
                        obj_set(c, fn->props, "getOwnPropertyNames", mk_builtin_fn(c, "Object.getOwnPropertyNames"));
                        obj_set(c, fn->props, "isFrozen", mk_builtin_fn(c, "Object.isFrozen"));
                        obj_set(c, fn->props, "isSealed", mk_builtin_fn(c, "Object.isSealed"));
                    } else if (js_lex_eq("Date", ct[i].name, 4)) {
                        obj_set(c, fn->props, "now", mk_builtin_fn(c, "Date.now"));
                    } else if (js_lex_eq("String", ct[i].name, 6)) {
                        obj_set(c, fn->props, "fromCharCode", mk_builtin_fn(c, "String.fromCharCode"));
                    } else if (js_lex_eq("Number", ct[i].name, 6)) {
                        obj_set(c, fn->props, "isNaN", mk_builtin_fn(c, "Number.isNaN"));
                        obj_set(c, fn->props, "isFinite", mk_builtin_fn(c, "Number.isFinite"));
                        obj_set(c, fn->props, "parseInt", mk_builtin_fn(c, "parseInt"));
                        obj_set(c, fn->props, "parseFloat", mk_builtin_fn(c, "parseFloat"));
                    }
                }
                if (fv.kind == JV_FUN && fv.v.f) {
                    JObj *pr = fn_proto(c, fv.v.f);
                    if (pr) {
                        const char *ms[32]; int nm = 0;
                        if (js_lex_eq("Object", ct[i].name, 6)) {
                            ms[nm++]="hasOwnProperty"; ms[nm++]="toString"; ms[nm++]="valueOf"; ms[nm++]="propertyIsEnumerable"; ms[nm++]="isPrototypeOf"; ms[nm++]=0;
                        } else if (js_lex_eq("Array", ct[i].name, 5)) {
                            ms[nm++]="push"; ms[nm++]="pop"; ms[nm++]="shift"; ms[nm++]="unshift"; ms[nm++]="slice"; ms[nm++]="splice"; ms[nm++]="map"; ms[nm++]="filter"; ms[nm++]="reduce"; ms[nm++]="reduceRight"; ms[nm++]="forEach"; ms[nm++]="find"; ms[nm++]="findIndex"; ms[nm++]="some"; ms[nm++]="every"; ms[nm++]="includes"; ms[nm++]="indexOf"; ms[nm++]="lastIndexOf"; ms[nm++]="join"; ms[nm++]="concat"; ms[nm++]="reverse"; ms[nm++]="sort"; ms[nm++]="fill"; ms[nm++]="flat"; ms[nm++]="flatMap"; ms[nm++]="at"; ms[nm++]="keys"; ms[nm++]="values"; ms[nm++]="entries"; ms[nm++]="toString"; ms[nm++]=0;
                        } else if (js_lex_eq("String", ct[i].name, 6)) {
                            ms[nm++]="charAt"; ms[nm++]="charCodeAt"; ms[nm++]="indexOf"; ms[nm++]="lastIndexOf"; ms[nm++]="includes"; ms[nm++]="startsWith"; ms[nm++]="endsWith"; ms[nm++]="slice"; ms[nm++]="substring"; ms[nm++]="substr"; ms[nm++]="split"; ms[nm++]="trim"; ms[nm++]="trimStart"; ms[nm++]="trimEnd"; ms[nm++]="toUpperCase"; ms[nm++]="toLowerCase"; ms[nm++]="replace"; ms[nm++]="replaceAll"; ms[nm++]="repeat"; ms[nm++]="padStart"; ms[nm++]="padEnd"; ms[nm++]="at"; ms[nm++]="concat"; ms[nm++]="match"; ms[nm++]="search"; ms[nm++]="localeCompare"; ms[nm++]="toString"; ms[nm++]="valueOf"; ms[nm++]=0;
                        } else if (js_lex_eq("Number", ct[i].name, 6)) {
                            ms[nm++]="toFixed"; ms[nm++]="toPrecision"; ms[nm++]="toExponential"; ms[nm++]="toString"; ms[nm++]="valueOf"; ms[nm++]=0;
                        } else if (js_lex_eq("Boolean", ct[i].name, 7)) {
                            ms[nm++]="toString"; ms[nm++]="valueOf"; ms[nm++]=0;
                        } else if (js_lex_eq("Promise", ct[i].name, 7)) {
                            ms[nm++]="then"; ms[nm++]="catch"; ms[nm++]="finally"; ms[nm++]=0;
                        } else if (js_lex_eq("Map", ct[i].name, 3)) {
                            ms[nm++]="set"; ms[nm++]="get"; ms[nm++]="has"; ms[nm++]="delete"; ms[nm++]="clear"; ms[nm++]="forEach"; ms[nm++]="keys"; ms[nm++]="values"; ms[nm++]="entries"; ms[nm++]=0;
                        } else if (js_lex_eq("Set", ct[i].name, 3)) {
                            ms[nm++]="add"; ms[nm++]="has"; ms[nm++]="delete"; ms[nm++]="clear"; ms[nm++]="forEach"; ms[nm++]="keys"; ms[nm++]="values"; ms[nm++]="entries"; ms[nm++]=0;
                        } else if (js_lex_eq("RegExp", ct[i].name, 6)) {
                            ms[nm++]="test"; ms[nm++]="exec"; ms[nm++]="toString"; ms[nm++]=0;
                        }
                        for (int k = 0; ms[k]; k++) obj_set(c, pr, ms[k], mk_method_fn(c, ms[k]));
                    }
                }
                env_set(c, g, ct[i].name, fv);
                if (wo) obj_set(c, wo, ct[i].name, fv);
            }
        }
    }
    js_host_refresh(c);
     
    {   JValue tv; tv.kind = JV_STR; tv.v.s = js_str(c, "");
        obj_set(c, c->doc, "title", tv);
        tv.v.s = js_strn(c, "complete", 8); obj_set(c, c->doc, "readyState", tv);
        tv.v.s = js_strn(c, "visible", 7); obj_set(c, c->doc, "visibilityState", tv);
        tv.kind = JV_BOOL; tv.v.b = 0; obj_set(c, c->doc, "hidden", tv);
        tv.kind = JV_STR; tv.v.s = js_strn(c, "https://strangeos.local", 23); obj_set(c, c->doc, "domain", tv);
        tv.v.s = js_strn(c, "UTF-8", 5); obj_set(c, c->doc, "characterSet", tv); obj_set(c, c->doc, "charset", tv);
        tv.v.s = js_strn(c, "", 0); obj_set(c, c->doc, "referrer", tv);
        tv.v.s = js_strn(c, "text/html", 9); obj_set(c, c->doc, "contentType", tv);
        tv.v.s = js_strn(c, "CSS1Compat", 10); obj_set(c, c->doc, "compatMode", tv);
        tv.v.s = js_strn(c, "", 0); obj_set(c, c->doc, "cookie", tv);
        { JValue a=arr_new(c,0); obj_set(c,c->doc,"images",a); obj_set(c,c->doc,"links",a); obj_set(c,c->doc,"forms",a); obj_set(c,c->doc,"scripts",a); }
        { JObj *de=new_obj(c); JObj *bd=new_obj(c); JObj *hd=new_obj(c);
          if(de){ JValue ev; ev.kind=JV_OBJ; ev.v.o=de; obj_set(c,c->doc,"documentElement",ev);
            {JValue sv; sv.kind=JV_STR; sv.v.s=js_strn(c,"en",2); obj_set(c,de,"lang",sv); sv.v.s=js_strn(c,"",0); obj_set(c,de,"className",sv);
             {JObj *st=new_obj(c); if(st){ JValue stv; stv.kind=JV_OBJ; stv.v.o=st; obj_set(c,de,"style",stv);} }
             {JObj *cl=new_obj(c); if(cl){ JValue fv; fv.kind=JV_FUN; fv.v.f=0; obj_set(c,cl,"add",fv); obj_set(c,cl,"remove",fv); obj_set(c,cl,"contains",fv); obj_set(c,cl,"toggle",fv); fv.kind=JV_OBJ; fv.v.o=cl; obj_set(c,de,"classList",fv);} }
            } }
          if(bd){ JValue bv; bv.kind=JV_OBJ; bv.v.o=bd; obj_set(c,c->doc,"body",bv);
            {JValue sv; sv.kind=JV_STR; sv.v.s=js_strn(c,"",0); obj_set(c,bd,"className",sv);
             {JObj *st=new_obj(c); if(st){ JValue stv; stv.kind=JV_OBJ; stv.v.o=st; obj_set(c,bd,"style",stv);} }
             {JObj *cl=new_obj(c); if(cl){ JValue fv; fv.kind=JV_FUN; fv.v.f=0; obj_set(c,cl,"add",fv); obj_set(c,cl,"remove",fv); obj_set(c,cl,"contains",fv); obj_set(c,cl,"toggle",fv); fv.kind=JV_OBJ; fv.v.o=cl; obj_set(c,bd,"classList",fv);} }
            } }
          if(hd){ JValue hv; hv.kind=JV_OBJ; hv.v.o=hd; obj_set(c,c->doc,"head",hv); {JObj *st=new_obj(c); if(st){ JValue stv; stv.kind=JV_OBJ; stv.v.o=st; obj_set(c,hd,"style",stv);} } } }
    }
    g_flow.done = 0; g_flow.steps = 0; g_flow.label = 0;
    js_hoist_vars(c, prog, g);
    js_hoist_block(c, prog, g);
    for (int i = 0; i < body.n && !g_flow.done; i++) eval(c, body.v[i], g, 0);
    if (!c->err) js_drain_microtasks(c);
    if (!c->err) js_timers_fire(c);
    if (!c->err) js_drain_microtasks(c);

    if (c->oom) js_err(c, "out of memory", 0);
    if (out_len) *out_len = c->out_len;
    if (err) *err = c->err;

     
    if (keep && !c->err) { *keep = c; return 0; }
    mysti_js_ctx_destroy(c);
    return c->err ? -1 : 0;
}

 
int mysti_js_tick(MystiJSCtx *c, int key, char *out_html, int out_max,
                  int *out_len, const char **err) {
    if (err) *err = 0;
    if (out_len) *out_len = 0;
    if (!c || !c->g || !c->doc) { if (err) *err = "no page"; return -1; }

    c->err = 0;
    g_flow.done = 0;

     
    c->now_ms = g_js_now_ms;

     
    c->out = out_html; c->out_max = out_max; c->out_len = 0;
    if (out_html && out_max > 0) out_html[0] = 0;

     
    js_host_refresh(c);

    if (key >= 0) {
        JValue h = doc_handler(c, "onkey");
        if (h.kind == JV_FUN) {
            JValue a; a.kind = JV_NUM; a.v.n = (long long)key * JS_SCALE;
            call_value(c, h, &a, 1);
        }
    }
    if (c->err) { if (err) *err = c->err; return -1; }
    js_drain_microtasks(c);
    if (c->err) { if (err) *err = c->err; return -1; }

     
    js_timers_fire(c);
    if (c->err) { if (err) *err = c->err; return -1; }
    js_drain_microtasks(c);
    if (c->err) { if (err) *err = c->err; return -1; }

    JValue r = doc_handler(c, "onrender");
    if (r.kind == JV_FUN) call_value(c, r, 0, 0);

    if (c->out_len < 0) c->out_len = 0;
    if (out_len) *out_len = c->out_len;
    if (err) *err = c->err;
    return c->err ? -1 : 0;
}

 
int mysti_js_run(const char *src, char *out_html, int out_max,
                 int *out_len, const char **err, MystiJSCtx **keep) {
    return mysti_js_run_n(src, (int)strlen(src), out_html, out_max, out_len, err, keep);
}
