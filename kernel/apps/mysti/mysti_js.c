 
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
    T_EOF, T_NUM, T_STR, T_IDENT, T_PUNCT, T_KEYWORD
} TKind;

typedef struct {
    TKind      kind;
    long long  num;        /* T_NUM, scaled */
    char      *text;        
    int        len;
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
    "===","!==","**=","...","<<=",">>=","&=","|=","^=",
    "==","!=","<=",">=","&&","||","++","--","+=","-=","*=","/=","%=","**",
    "=>","<<",">>","??",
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

static int js_lex(Lexer *L, const char *src, int len) {
    L->p = src; L->end = src + len;
    for (;;) {
        js_lex_skip(L);
        Token t; memset(&t, 0, sizeof t);
        if (L->p >= L->end) { t.kind = T_EOF; if (!js_lex_push(L, t)) return 0; return 1; }

        int ch = (unsigned char)*L->p;

        if (js_is_digit(ch) || (ch == '.' && L->p + 1 < L->end && js_is_digit((unsigned char)L->p[1]))) {
            long long ip = 0, fp = 0; int d = 0;
            while (L->p < L->end && js_is_digit((unsigned char)*L->p)) { ip = ip * 10 + (*L->p - '0'); L->p++; }
            if (L->p < L->end && *L->p == '.') {
                L->p++;
                while (L->p < L->end && js_is_digit((unsigned char)*L->p)) {
                    if (d < 6) { fp = fp * 10 + (*L->p - '0'); d++; }
                    L->p++;
                }
            }
            long long div = 1; for (int k = 0; k < d; k++) div *= 10;
            t.kind = T_NUM;
            t.num  = ip * JS_SCALE + fp * (div ? (JS_SCALE / div) : 1);
            if (!js_lex_push(L, t)) return 0;
            continue;
        }

        if (ch == '"' || ch == '\'' || ch == '`') {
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
                    while (pp < L->end && js_is_ident((unsigned char)*pp)) pp++;
                    t.kind = T_STR;
                    t.text = js_lex_intern(L, ps, (int)(pe - ps));
                    t.len = (int)(pe - ps);
                    L->p = pp;
                    if (!t.text || !js_lex_push(L, t)) return 0;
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
 

typedef enum {
    /* expressions */
    N_NUM, N_STR, N_TRUE, N_FALSE, N_NULL, N_UNDEF, N_IDENT, N_THIS,
    N_BIN, N_LOGAND, N_LOGOR, N_UNARY, N_POSTFIX, N_ASSIGN, N_COND,
    N_CALL, N_MEMBER, N_INDEX, N_ARRAY, N_OBJECT, N_FUNC, N_NEW, N_PREOP,
    /* statements */
    N_PROGRAM, N_BLOCK, N_VAR, N_EXPRSTMT, N_IF, N_FOR, N_FOROF, N_WHILE,
    N_DOWHILE, N_BREAK, N_CONT, N_RET, N_EMPTY, N_SWITCH
} NdKind;

typedef struct Node Node;

typedef struct {
    char   *key;          /* set when the key is a literal */
    int     computed;      
    Node   *val;
    Node   *keyexpr;
} PropDef;

typedef struct {
    Node **v; int n, cap;
} NodeList;

typedef struct Node {
    NdKind kind;
    int    line;
     
    JStr  *lit;
    union {
        long long num;                     /* N_NUM, scaled */
        char    *str;                      /* N_STR, N_IDENT */
        struct { int op; Node *a, *b, *c; } bin;
        struct { char *name; Node *init; int is_const; } var;
        struct { Node *cond, *then, *els; } ifn;
        struct { Node *init, *test, *update, *body; } forn;
        struct { Node *left; char *kind; /* "in" or "of" */
                 Node *right, *body; } forof;
        struct { Node *test, *body; } whilen;
        struct { Node *body, *test; } dowhile;
        struct { Node *callee; Node **args; int nargs; char *meth; } call;
        struct { Node *obj; char *name; } member;
        struct { Node *obj; Node *idx; } index;
        struct { Node **items; int n; } arr;
        struct { PropDef *props; int n; } obj;
        struct { char *name; NodeList params; Node *body; JEnv *env; } fn;
        struct { Node *arg; } ret;
        struct { Node *expr; Node **cases; Node **bodies; int n; int defidx; } sw;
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
static int  eat_p(Parser *P, const char *s) { if (is_p(P, s)) { P->i++; return 1; } return 0; }
static int  eat_kw(Parser *P, const char *s) { if (is_kw(P, s)) { P->i++; return 1; } return 0; }
static Node *parse_stmt(Parser *P);
static Node *parse_expr(Parser *P);
static Node *parse_assign(Parser *P);
static Node *parse_block(Parser *P);
static Node *parse_params(Parser *P, NodeList *out);

static Node *parse_primary(Parser *P) {
    Token *t = pk(P, 0);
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
            Node *e = parse_assign(P);
            if (!e || !js_list_push(P->c, &items, e)) return 0;
            if (!eat_p(P, ",")) break;
            if (is_p(P, "]")) break;   /* trailing comma */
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
    if (is_p(P, "{")) {
        P->i++;
        Node *n = js_node(P->c, N_OBJECT);
        if (!n) return 0;
        PropDef *props = 0; int np = 0, cap = 0;
        while (!is_p(P, "}") && pk(P,0)->kind != T_EOF) {
            char *key = 0; int computed = 0; Node *keyexpr = 0;
            Token *kt = pk(P, 0);
            if (kt->kind == T_STR || kt->kind == T_IDENT || kt->kind == T_KEYWORD) { key = kt->text; P->i++; }
            else if (is_p(P, "[")) {
                P->i++;
                Node *k = parse_assign(P);
                if (!eat_p(P, "]")) { js_err(P->c, "expected ]", 0); return 0; }
                 
                computed = 1;
                key = 0;
                keyexpr = k;
            } else { js_err(P->c, "bad object key", 0); return 0; }
            Node *v;
            if (eat_p(P, ":")) v = parse_assign(P);
            else { v = js_node(P->c, N_IDENT); if (v) v->u.str = key; }   /* shorthand */
            if (!v) return 0;
            if (np >= cap) {
                int nc = cap ? cap * 2 : 8;
                PropDef *np_ = (PropDef *)js_alloc(P->c, (size_t)nc * sizeof(PropDef));
                if (!np_) return 0;
                for (int i2 = 0; i2 < np; i2++) np_[i2] = props[i2];
                props = np_; cap = nc;
            }
            props[np].key = key; props[np].computed = computed;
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

static Node *parse_postfix(Parser *P) {
    Node *e = parse_primary(P);
    for (;;) {
        if (is_p(P, ".")) {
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
            P->i++;
            Node *n = js_node(P->c, N_CALL);
            if (!n) return 0;
            n->u.call.callee = e; n->u.call.meth = 0;
            NodeList args = {0,0,0};
            while (!is_p(P, ")") && pk(P,0)->kind != T_EOF) {
                Node *a = parse_assign(P);
                if (!a || !js_list_push(P->c, &args, a)) return 0;
                if (!eat_p(P, ",")) break;
                if (is_p(P, ")")) break;   /* trailing comma */
            }
            n->u.call.args = args.v; n->u.call.nargs = args.n;
            if (!eat_p(P, ")")) { js_err(P->c, "expected )", 0); return 0; }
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

static Node *parse_unary(Parser *P) {
     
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
    /* `new Foo(...)` / `delete x`: our object model has no constructors, so
     * treat these as a plain call/expression rather than refusing the script. */
    if (is_kw(P, "new") || is_kw(P, "delete")) {
        P->i++;
        return parse_postfix(P);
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
        if (prec == 0 || prec < min) break;
        int is_and = (olen==2 && js_lex_eq("&&",op,2));
        int is_or  = (olen==2 && js_lex_eq("||",op,2));
        P->i++;
         
        Node *rhs = parse_binary(P, prec + 1);
        if (!rhs) return 0;
        Node *n = js_node(P->c, is_and ? N_LOGAND : is_or ? N_LOGOR : N_BIN);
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
        NodeList ap = {0};
        int ok = 0;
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
    }
    /* left = ... */
    Node *lhs = parse_cond(P);
    if (!lhs) return 0;
    static const char *A[] = {"=","+=","-=","*=","/=","%=","**=",
                              "&=","|=","^=","<<=",">>=",0};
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

static Node *parse_params(Parser *P, NodeList *out) {
    if (!eat_p(P, "(")) return 0;
    while (!is_p(P, ")") && pk(P,0)->kind != T_EOF) {
        Token *t = pk(P, 0);
        if (t->kind != T_IDENT) return 0;
        P->i++;
        Node *p = js_node(P->c, N_IDENT);
        if (!p) return 0;
        p->u.str = t->text;
        if (!js_list_push(P->c, out, p)) return 0;
        if (!eat_p(P, ",")) break;
    }
    return eat_p(P, ")") ? (Node *)(out ? (void*)out : 0) : 0;
}

static Node *parse_stmt(Parser *P) {
    Token *t = pk(P, 0);

    if (is_p(P, ";")) { P->i++; return js_node(P->c, N_EMPTY); }
    if (is_p(P, "{")) return parse_block(P);

    /* labeled statement: `name: stmt` (used by minified Google code) */
    if (t->kind == T_IDENT && pk(P,1) && pk(P,1)->kind == T_PUNCT
        && js_lex_eq(":", pk(P,1)->text, pk(P,1)->len) && pk(P,1)->len == 1) {
        P->i += 2;
        return parse_stmt(P);   /* execute the labeled statement directly */
    }

    if (is_kw(P, "var") || is_kw(P, "let") || is_kw(P, "const")) {
        int isconst = is_kw(P, "const");
        P->i++;
        Node *blk = js_node(P->c, N_BLOCK);
        if (!blk) return 0;
        while (pk(P,0)->kind != T_EOF) {
            Token *nm = pk(P, 0);
            if (nm->kind != T_IDENT) { js_err(P->c, "expected a name", 0); return 0; }
            P->i++;
            Node *init = 0;
            if (eat_p(P, "=")) { init = parse_assign(P); if (!init) return 0; }
            Node *d = js_node(P->c, N_VAR);
            if (!d) return 0;
            d->u.var.name = nm->text; d->u.var.init = init; d->u.var.is_const = isconst;
            if (!js_list_push(P->c, (NodeList *)&blk->u.arr.items, d)) return 0;
            if (!eat_p(P, ",")) break;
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
        if (pk(P,0)->kind == T_IDENT || is_kw(P, "var") || is_kw(P, "let") || is_kw(P,"const")) {
            if (is_kw(P,"var")||is_kw(P,"let")||is_kw(P,"const")) P->i++;
            if (pk(P,0)->kind == T_IDENT) {
                first = js_node(P->c, N_IDENT);
                if (first) first->u.str = pk(P,0)->text;
                P->i++;
            }
        }
        if (first && (is_kw(P, "of") || is_kw(P, "in"))) {
             
            int is_of = is_kw(P, "of");
            P->i++;
            Node *n = js_node(P->c, N_FOROF);
            if (!n) return 0;
            n->u.forof.left = first;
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
            P->i++;
            while (pk(P,0)->kind != T_EOF) {
                Token *nm = pk(P, 0);
                if (nm->kind != T_IDENT) { js_err(P->c, "expected a name", 0); return 0; }
                P->i++;
                Node *init = 0;
                if (eat_p(P, "=")) { init = parse_expr(P); if (!init) return 0; }
                Node *d = js_node(P->c, N_VAR);
                if (!d) return 0;
                d->u.var.name = nm->text; d->u.var.init = init;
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

    if (is_kw(P, "break"))   { P->i++; eat_p(P, ";"); return js_node(P->c, N_BREAK); }
    if (is_kw(P, "continue")){ P->i++; eat_p(P, ";"); return js_node(P->c, N_CONT); }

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
} Prop;

 
#define JOBJ_PLAIN 0
#define JOBJ_DOM   1
struct JObj { Prop *p; int n, cap; int kind; };

 
typedef struct {
    int         kind;          /* JOBJ_DOM */
    MystiJSCtx *c;
    void       *el;
    char        id[64];
} DomEl;
struct JFn  { Node *decl; JEnv *env; };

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

static JValue eval(MystiJSCtx *c, Node *n, JEnv *env, int depth);
static JValue call_fn(MystiJSCtx *c, JFn *f, JValue *args, int nargs, int depth);

 
typedef struct { int depth, steps, done; JValue ret; } Flow;
static Flow g_flow;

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
    if (o->n >= o->cap) {
        int cap = o->cap ? o->cap * 2 : 8;
        Prop *np = (Prop *)js_alloc(c, (size_t)cap * sizeof(Prop));
        if (!np) return 0;
        for (int i = 0; i < o->n; i++) np[i] = o->p[i];
        o->p = np; o->cap = cap;
    }
    o->p[o->n].key = k; o->p[o->n].v = v; o->p[o->n].is_fn = 0;
    return &o->p[o->n++];
}
static Prop *obj_get(JObj *o, const char *k) {
    if (!o) return 0;
    int klen = (int)strlen(k);
    for (int i = 0; i < o->n; i++)
        if ((int)strlen(o->p[i].key) == klen && js_lex_eq(o->p[i].key, k, klen))
            return &o->p[i];
    return 0;
}

 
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

    if (op == 300 || op == 301) return jv_bool(0);   /* in / instanceof: no real objects */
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

/* ---- the evaluator ---- */
static JValue eval(MystiJSCtx *c, Node *n, JEnv *env, int depth) {
     
    if (!n) { js_err(c, "incomplete expression", 0); return jv_undef(); }
    if (++depth > MYST_JS_DEPTH_MAX) { js_err(c, "too deeply nested", 0); return jv_undef(); }
    if (++g_flow.steps > MYST_JS_STEPS_MAX) { g_flow.done = 1; js_err(c, "script ran too long", 0); return jv_undef(); }

    switch (n->kind) {
    case N_NUM:  return jv_num(n->u.num);
    case N_STR:   
        if (!n->lit) { js_err(c, "out of memory", 0); return jv_undef(); }
        return jv_str(n->lit);
    case N_TRUE: return jv_bool(1);
    case N_FALSE:return jv_bool(0);
    case N_NULL: return jv_null();
    case N_UNDEF:return jv_undef();
    case N_THIS: return jv_undef();

    case N_IDENT: {
        Prop *p = env_find(env, n->u.str, (int)strlen(n->u.str));
        return p ? p->v : jv_undef();
    }

    case N_BIN: {
        JValue a = eval(c, n->u.bin.a, env, depth);
        JValue b = eval(c, n->u.bin.b, env, depth);   /* left to right */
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
    case N_SWITCH: {
        JValue sv = eval(c, n->u.sw.expr, env, depth);
        int pick = -1;
        for (int i = 0; i < n->u.sw.n; i++) {
            if (!n->u.sw.cases[i]) continue;
            JValue cv = eval(c, n->u.sw.cases[i], env, depth);
            if (js_truthy(binop(c, 200 + (int)(unsigned char)'=', cv, sv))) { pick = i; break; }
        }
        if (pick < 0) pick = n->u.sw.defidx;
        if (pick >= 0) return eval(c, n->u.sw.bodies[pick], env, depth);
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
        default: {
            JValue r = jv_undef();
            if (a.kind == JV_STR) r = jv_str(js_str(c, "string"));
            else if (a.kind == JV_NUM) r = jv_str(js_str(c, "number"));
            else if (a.kind == JV_BOOL) r = jv_str(js_str(c, "boolean"));
            else if (a.kind == JV_OBJ || a.kind == JV_ARR || a.kind == JV_FUN) r = jv_str(js_str(c, "object"));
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
            Node *lhs = n->u.bin.a;
            if (lhs->kind == N_INDEX) {
                JValue o = eval(c, lhs->u.index.obj, env, depth);
                JValue i = eval(c, lhs->u.index.idx, env, depth);
                set_index(c, o, i, v);
            } else {
                JValue *slot = resolve_lvalue(c, lhs, env, depth);
                if (slot) *slot = v;
                else if (lhs->kind == N_IDENT) env_set(c, env, lhs->u.str, v);
            }
            return v;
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
            JValue x = eval(c, n->u.arr.items[i], env, depth);
            if (c->err) return jv_undef();
            if (!arr_push(c, as_arr(a), x)) return jv_undef();
        }
        return a;
    }
    case N_OBJECT: {
        JObj *o = new_obj(c);
        JValue v; v.kind = JV_OBJ; v.v.o = o;
        for (int i = 0; i < n->u.obj.n; i++) {
            char *k = n->u.obj.props[i].computed
                    ? js_val_to_str(c, eval(c, n->u.obj.props[i].keyexpr, env, depth))->s
                    : n->u.obj.props[i].key;
            obj_set(c, o, k, eval(c, n->u.obj.props[i].val, env, depth));
        }
        return v;
    }
    case N_FUNC: {
        JFn *f = (JFn *)js_alloc(c, sizeof(JFn));
        if (!f) return jv_undef();
        env_capture(env);           
        f->decl = n; f->env = env;
        JValue v; v.kind = JV_FUN; v.v.f = f;
        return v;
    }

    case N_CALL: {
        Node *cal = n->u.call.callee;

         
        JValue args[16];
        int na = n->u.call.nargs < 16 ? n->u.call.nargs : 16;
        for (int i = 0; i < na; i++) args[i] = eval(c, n->u.call.args[i], env, depth);

         
        const char *path = js_path_of(c, cal);
        if (path) return js_builtin(c, path, args, na);

         
        if (cal->kind == N_MEMBER) {
            JValue recv = eval(c, cal->u.member.obj, env, depth);
            JValue r = js_method(c, recv, cal->u.member.name, args, na);
            if (r.kind != JV_UNDEF || na) return r;
        }

        JValue fv;
        if (cal->kind == N_MEMBER) {
            JValue thisv = eval(c, cal->u.member.obj, env, depth);
            fv = get_member(c, thisv, cal->u.member.name);
        } else fv = eval(c, cal, env, depth);

        if (fv.kind != JV_FUN) { js_err(c, "not a function", 0); return jv_undef(); }
        return call_fn(c, fv.v.f, args, na, depth);
    }

    case N_MEMBER: {
        JValue o = eval(c, n->u.member.obj, env, depth);
        return get_member(c, o, n->u.member.name);
    }
    case N_INDEX: {
        JValue o = eval(c, n->u.index.obj, env, depth);
        JValue i = eval(c, n->u.index.idx, env, depth);
        return index_of(c, o, i);
    }

    /* ---- statements ---- */
    case N_EMPTY: return jv_undef();

    case N_BLOCK: case N_PROGRAM: {
        for (int i = 0; i < n->u.arr.n; i++) {
            eval(c, n->u.arr.items[i], env, depth);
            if (g_flow.done) return jv_undef();
        }
        return jv_undef();
    }
    case N_VAR: {
        JValue v = n->u.var.init ? eval(c, n->u.var.init, env, depth) : jv_undef();
        if (n->u.var.is_const) env_declare(c, env, n->u.var.name, v);
        else                 env_set(c, env, n->u.var.name, v);
        return jv_undef();
    }
    case N_EXPRSTMT: return eval(c, n->u.bin.a, env, depth);
    case N_IF: {
        if (js_truthy(eval(c, n->u.ifn.cond, env, depth))) eval(c, n->u.ifn.then, env, depth);
        else if (n->u.ifn.els) eval(c, n->u.ifn.els, env, depth);
        return jv_undef();
    }
    case N_WHILE:
        while (js_truthy(eval(c, n->u.whilen.test, env, depth))) {
            eval(c, n->u.whilen.body, env, depth);
            if (g_flow.done == 3) break;                        /* return leaves a loop */
            if (g_flow.done == 1) { g_flow.done = 0; break; }   /* break */
            if (g_flow.done == 2) { g_flow.done = 0; }        /* continue */
        }
        return jv_undef();
    case N_DOWHILE:
        do {
            eval(c, n->u.dowhile.body, env, depth);
            if (g_flow.done == 3) break;
            if (g_flow.done == 1) { g_flow.done = 0; break; }
            if (g_flow.done == 2) { g_flow.done = 0; }
        } while (js_truthy(eval(c, n->u.dowhile.test, env, depth)));
        return jv_undef();
    case N_FOR: {
        if (n->u.forn.init) eval(c, n->u.forn.init, env, depth);
        for (;;) {
            if (n->u.forn.test && !js_truthy(eval(c, n->u.forn.test, env, depth))) break;
            eval(c, n->u.forn.body, env, depth);
            if (g_flow.done == 3) break;
            if (g_flow.done == 1) { g_flow.done = 0; break; }
            if (g_flow.done == 2) g_flow.done = 0;
            if (n->u.forn.update) eval(c, n->u.forn.update, env, depth);
        }
        return jv_undef();
    }
    case N_FOROF: {
        JValue coll = eval(c, n->u.forof.right, env, depth);
        int isof = js_lex_eq("of", n->u.forof.kind, 2);
        int count = isof ? (coll.kind == JV_ARR ? as_arr(coll)->n
                          : coll.kind == JV_STR ? coll.v.s->len : 0)
                         : (coll.kind == JV_OBJ ? coll.v.o->n : 0);
        for (int i = 0; i < count; i++) {
            JValue item = isof ? index_of(c, coll, jv_num(i * JS_SCALE))
                               : jv_str(js_str(c, coll.v.o->p[i].key));
            env_set(c, env, n->u.forof.left->u.str, item);
            eval(c, n->u.forof.body, env, depth);
            if (g_flow.done == 1) { g_flow.done = 0; break; }
            if (g_flow.done == 2) g_flow.done = 0;
        }
        return jv_undef();
    }
    case N_BREAK:    g_flow.done = 1; return jv_undef();
    case N_CONT:     g_flow.done = 2; return jv_undef();
    case N_RET: {
        JValue v = n->u.ret.arg ? eval(c, n->u.ret.arg, env, depth) : jv_undef();
        g_flow.ret = v;
        g_flow.done = 3;
        return v;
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

static JValue call_fn(MystiJSCtx *c, JFn *f, JValue *args, int nargs, int depth) {
    if (++depth > MYST_JS_DEPTH_MAX) { js_err(c, "call stack too deep", 0); return jv_undef(); }
     
    JEnv *env = env_new(c, f->env);
    if (!env) return jv_undef();
    NodeList *ps = &f->decl->u.fn.params;
    for (int i = 0; i < ps->n; i++)
        env_set(c, env, ps->v[i]->u.str, i < nargs ? args[i] : jv_undef());
    for (int i = nargs; i < ps->n; i++)
        env_set(c, env, ps->v[i]->u.str, jv_undef());

    int save = g_flow.done;
    JValue saved_ret = g_flow.ret;
    g_flow.done = 0;
    eval(c, f->decl->u.fn.body, env, depth);
    JValue r = (g_flow.done == 3) ? g_flow.ret : jv_undef();
    g_flow.done = save;
    g_flow.ret  = saved_ret;           
    env_release(c, env);              /* no-op if a closure took it */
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
        Prop *p = obj_get(base.v.o, name);
        if (p) return p->v;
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
    if (js_lex_eq("location.assign", path, 15)) {
        if (nargs < 1) return jv_undef();
        JStr *u = js_val_to_str(c, args[0]);
        if (!u) return jv_undef();
        if (g_host_set && g_host.navigate) g_host.navigate(g_host_user, u->s);
        return jv_undef();
    }

    /* ---- localStorage ---- */
    if (js_lex_eq("localStorage.getItem", path, 19)) {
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
    if (js_lex_eq("localStorage.setItem", path, 19)) {
        if (!g_host_set || !g_host.storage_set || nargs < 2) return jv_undef();
        JStr *k = js_val_to_str(c, args[0]);
        JStr *v = js_val_to_str(c, args[1]);
        if (!k || !v) return jv_undef();
        g_host.storage_set(g_host_user, k->s, v->s);
        return jv_undef();
    }
    if (js_lex_eq("localStorage.removeItem", path, 22)) {
        if (!g_host_set || !g_host.storage_del || nargs < 1) return jv_undef();
        JStr *k = js_val_to_str(c, args[0]);
        if (!k) return jv_undef();
        g_host.storage_del(g_host_user, k->s);
        return jv_undef();
    }
    if (js_lex_eq("localStorage.clear", path, 17)) {
        if (g_host_set && g_host.storage_clear) g_host.storage_clear(g_host_user);
        return jv_undef();
    }
    if (js_lex_eq("localStorage.key", path, 15)) {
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

    if (js_lex_eq("console.log", path, 11)) {
        char line[256]; int o = 0;
        line[0] = 0;
        for (int i = 0; i < nargs && o < 240; i++) {
            JStr *s = js_val_to_str(c, args[i]);
            for (int k = 0; k < s->len && o < 250; k++) line[o++] = s->s[k];
        }
        line[o] = 0;
        js_log(c, line);
        return jv_undef();
    }
    if (js_lex_eq("console.warn", path, 12) || js_lex_eq("console.error", path, 13)) {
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
     
    if (js_lex_eq("document.querySelector", path, 22)) return jv_null();
    if (js_lex_eq("document.querySelectorAll", path, 24)) {
        JValue a = arr_new(c, 0);
        return a;
    }
    if (js_lex_eq("document.createElement", path, 21)) {
         
        JObj *o = new_obj(c);
        JValue v; v.kind = JV_OBJ; v.v.o = o;
        return v;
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
    return jv_undef();
}

 
static JValue js_method(MystiJSCtx *c, JValue recv, const char *name,
                        JValue *args, int na) {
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
        if (js_lex_eq("indexOf", name, 7) && na >= 1) {
            JStr *w = js_val_to_str(c, args[0]);
            if (w->len > s->len) return jv_num(-JS_SCALE);
            for (int i = 0; i + w->len <= s->len; i++) {
                int m = 0;
                while (m < w->len && s->s[i+m] == w->s[m]) m++;
                if (m == w->len) return jv_num(i * JS_SCALE);
            }
            return jv_num(-JS_SCALE);
        }
        if (js_lex_eq("slice", name, 5) && na >= 1) {
            long long a0 = na > 0 && js_truthy(args[0]) ? js_to_num(c,args[0])/JS_SCALE : 0;
            long long a1 = na > 1 ? js_to_num(c,args[1])/JS_SCALE : s->len;
            if (a0 < 0) a0 = 0; if (a1 > s->len) a1 = s->len; if (a1 < a0) a1 = a0;
            return jv_str(js_strn(c, s->s + a0, (int)(a1 - a0)));
        }
        if (js_lex_eq("split", name, 5) && na >= 1) {
            JStr *sep = js_val_to_str(c, args[0]);
            JValue out = arr_new(c, 4);
            Arr *a = as_arr(out);
            int start = 0;
            if (sep->len == 0) {
                for (int i = 0; i < s->len; i++) arr_push(c, a, jv_str(js_strn(c, s->s+i, 1)));
                return out;
            }
            for (int i = 0; i + sep->len <= s->len; ) {
                int m = 0;
                while (m < sep->len && s->s[i+m] == sep->s[m]) m++;
                if (m == sep->len) {
                    arr_push(c, a, jv_str(js_strn(c, s->s + start, i - start)));
                    i += sep->len; start = i;
                } else i++;
            }
            arr_push(c, a, jv_str(js_strn(c, s->s + start, s->len - start)));
            return out;
        }
        if (js_lex_eq("trim", name, 4)) {
            int b = 0, e = s->len;
            while (b < e && (s->s[b]==' '||s->s[b]=='\t'||s->s[b]=='\n'||s->s[b]=='\r')) b++;
            while (e > b && (s->s[e-1]==' '||s->s[e-1]=='\t'||s->s[e-1]=='\n'||s->s[e-1]=='\r')) e--;
            return jv_str(js_strn(c, s->s + b, e - b));
        }
    }
    if (recv.kind == JV_ARR) {
        Arr *a = as_arr(recv);
        if (js_lex_eq("push", name, 4) && na >= 1) { arr_push(c, a, args[0]); return jv_num(a->n * JS_SCALE); }
        if (js_lex_eq("pop", name, 3)) {
            if (!a->n) return jv_undef();
            JValue v = a->v[--a->n];
            return v;
        }
        if (js_lex_eq("join", name, 4)) {
            JStr *sep = na ? js_val_to_str(c, args[0]) : js_str(c, ",");
            if (!sep) { js_err(c, "out of memory", 0); return jv_undef(); }
            /* Measure first, then allocate exactly.
             *
             * This used to fill a static 4096-byte buffer and stop. That buffer
             * existed because a 4 KB local made clang emit a stack probe and
             * the MSVC helper behind it is not linked into this kernel
             * (__chkstk, at link time, for a function that joins an array) --
             * but it silently TRUNCATED at 4000 bytes, and nothing said so. A
             * page that generated its markup by pushing 400 cells into an
             * array and joining them got 4000 bytes and no error, which reads
             * exactly like a renderer that stopped drawing.
             *
             * Two passes cost a second js_val_to_str per element -- which
             * allocates for anything that is not already a string -- and in
             * exchange there is no cap to hit, no scratch buffer, and no stack
             * frame to probe. */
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
            if (js_lex_eq("document", a, 8) && js_lex_eq("getElementById", cal->u.member.name, 14))
                return "document.getElementById";
            if (js_lex_eq("document", a, 8) && js_lex_eq("write", cal->u.member.name, 5))
                return "document.write";
            if (js_lex_eq("document", a, 8) && js_lex_eq("querySelector", cal->u.member.name, 13))
                return "document.querySelector";
            if (js_lex_eq("document", a, 8) && js_lex_eq("querySelectorAll", cal->u.member.name, 16))
                return "document.querySelectorAll";
            if (js_lex_eq("document", a, 8) && js_lex_eq("createElement", cal->u.member.name, 13))
                return "document.createElement";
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
            }
            if (js_lex_eq("Date", a, 4) && js_lex_eq("now", cal->u.member.name, 3))
                return "Date.now";
            if (js_lex_eq("JSON", a, 4)) {
                if (js_lex_eq("parse", cal->u.member.name, 5)) return "JSON.parse";
                if (js_lex_eq("stringify", cal->u.member.name, 8)) return "JSON.stringify";
            }
            if (js_lex_eq("location", a, 8)) {
                if (js_lex_eq("reload", cal->u.member.name, 6)) return "location.reload";
                if (js_lex_eq("assign", cal->u.member.name, 6)) return "location.assign";
            }
            if (js_lex_eq("localStorage", a, 11)) {
                const char *m = cal->u.member.name;
                if (js_lex_eq("getItem", m, 7))     return "localStorage.getItem";
                if (js_lex_eq("setItem", m, 7))     return "localStorage.setItem";
                if (js_lex_eq("removeItem", m, 10)) return "localStorage.removeItem";
                if (js_lex_eq("clear", m, 5))       return "localStorage.clear";
                if (js_lex_eq("key", m, 3))         return "localStorage.key";
            }
        }
    }
     
    if (cal->kind == N_IDENT) {
        char *a = cal->u.str;
        if (js_lex_eq("setTimeout", a, 10))    return "setTimeout";
        if (js_lex_eq("clearTimeout", a, 12))  return "clearTimeout";
        if (js_lex_eq("setInterval", a, 11))   return "setInterval";
        if (js_lex_eq("clearInterval", a, 13)) return "clearInterval";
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
    c->g = g;
    c->doc = new_obj(c);
    if (!c->doc) { if (err) *err = "out of memory"; mysti_js_ctx_destroy(c); return -1; }
    {   JValue dv; dv.kind = JV_OBJ; dv.v.o = c->doc;
        env_set(c, g, "document", dv);
    }

     
    c->loc = new_obj(c);
    c->nav = new_obj(c);
    c->store = new_obj(c);
    if (c->loc)   { JValue v; v.kind = JV_OBJ; v.v.o = c->loc;   env_set(c, g, "location", v); }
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
            if (c->store) { JValue v; v.kind = JV_OBJ; v.v.o = c->store; obj_set(c, wo, "localStorage", v); }
            obj_set(c, wo, "window", wv);
        }
    }
    {   /* navigator: match the HTTP UA so sites don't serve a no-JS fallback */
        static const char UA[] = "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 "
                                 "(KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36";
        JValue v; v.kind = JV_STR; v.v.s = js_strn(c, UA, (int)sizeof UA - 1);
        if (v.v.s && c->nav) {
            obj_set(c, c->nav, "userAgent", v);
            v.v.s = js_strn(c, "5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36", 93);
            obj_set(c, c->nav, "appVersion", v);
            v.v.s = js_strn(c, "Netscape", 8); obj_set(c, c->nav, "appName", v);
            v.v.s = js_strn(c, "Linux x86_64", 12); obj_set(c, c->nav, "platform", v);
            v.v.s = js_strn(c, "en-US", 5); obj_set(c, c->nav, "language", v);
            v.kind = JV_NUM; v.v.n = 1 * JS_SCALE; obj_set(c, c->nav, "hardwareConcurrency", v);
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
            obj_set(c, wo, "Promise", f);
            obj_set(c, wo, "Symbol", f);
            obj_set(c, wo, "Map", f);
            obj_set(c, wo, "Set", f);
            obj_set(c, wo, "fetch", f);
            JValue n; n.kind = JV_NUM; n.v.n = 1 * JS_SCALE;
            obj_set(c, wo, "devicePixelRatio", n);
        }
    }
    js_host_refresh(c);
     
    {   JValue tv; tv.kind = JV_STR; tv.v.s = js_str(c, "");
        obj_set(c, c->doc, "title", tv);
    }
    g_flow.done = 0; g_flow.steps = 0;
    for (int i = 0; i < body.n && !g_flow.done; i++) eval(c, body.v[i], g, 0);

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

     
    js_timers_fire(c);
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
