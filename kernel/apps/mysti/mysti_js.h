/* mysti_js.h -- a JavaScript interpreter for the browser.
 *
 * SCOPE, STATED UP FRONT BECAUSE EVERYTHING ELSE FOLLOWS FROM IT
 *
 * This is a real tree-walking interpreter over a real subset, not an
 * expression evaluator. It has: var/let/const, numbers, strings, booleans,
 * null and undefined, arrays, objects, functions with closures, if/else,
 * for, for-of, while, break/continue, return, the usual operators, a DOM
 * shim and console.log. It does not have: classes, generators, async, regex
 * literals, modules, destructuring, spread, template literals, or the standard
 * library beyond what the DOM shim provides.
 *
 * NUMBERS ARE int64 SCALED BY 1e6, and this is the one deviation from real
 * JavaScript that a page can feel.
 *
 * The kernel has no C float -- one `float` parameter drags in the MSVC helper
 * sentinel and the link fails with `undefined symbol: _fltused`. A real double
 * is possible in software (mantissa/exponent, with a hand-rolled 64x64
 * multiply because this target has no __int128) and costs roughly 300 more
 * lines. Scaled integers get fractions that behave correctly for everything a
 * page actually does -- 0.5, 1/3, x/2, percentages, easing curves -- for about
 * 100 lines and no risk.
 *
 *   exact integers            |v| < 9.2e12
 *   fractional resolution     1e-6
 *   0.1 + 0.2                 0.3, where JavaScript gives 0.30000000000000004
 *
 * That last one is worth saying plainly: this is LESS correct than a real
 * double, and in exchange the arithmetic never overflows into nonsense for the
 * magnitudes pages use. If a page needs true doubles the fix is a JsNum struct
 * in mysti_js_num(), and nothing above it changes.
 *
 * MEMORY IS AN ARENA, because this runs in a kernel with no GC.
 *
 * Every allocation -- AST nodes, strings, objects, closures -- comes from one
 * arena that is released in a single call when the script finishes. The
 * alternative is refcounting or a cycle collector, and a page that allocates a
 * closure per render frame would run the process out of heap within seconds.
 * The cost is that a long-running script that keeps allocating never returns
 * anything until it finishes, which is the right trade for scripts that run to
 * completion and is bounded by the arena's own limit (see MYST_JS_ARENA_MAX).
 */
#ifndef MYSTI_JS_H
#define MYSTI_JS_H

#include "../../lib/efi.h"

 
#define JS_SCALE      1000000LL
#define JS_NUM_MAX    9223372036854LL    /* 9.2e12, the scaled int64 limit */

 
#define MYST_JS_ARENA_MAX   (4u * 1024 * 1024)
#define MYST_JS_MAX_SRC     (256 * 1024)
#define MYST_JS_DEPTH_MAX   96           
#define MYST_JS_STEPS_MAX   20000000    

 

typedef enum {
    JV_UNDEF, JV_NULL, JV_BOOL, JV_NUM, JV_STR, JV_OBJ, JV_ARR, JV_FUN
} JvKind;

typedef struct JStr  JStr;
typedef struct JObj  JObj;
typedef struct JFn   JFn;
typedef struct JEnv  JEnv;

typedef struct JValue {
    JvKind kind;
    union {
        int       b;
        long long n;      /* scaled by JS_SCALE */
        JStr     *s;
        JObj     *o;
        void     *a;      /* array: JValue* */
        JFn      *f;
    } v;
} JValue;

 

typedef struct MystiJSCtx MystiJSCtx;

 
 
void mysti_js_set_clock(long long ms, unsigned long long seed);

int  mysti_js_run(const char *src, char *out_html, int out_max,
                  int *out_len, const char **err, MystiJSCtx **keep);

 
int  mysti_js_run_n(const char *src, int len, char *out_html, int out_max,
                    int *out_len, const char **err, MystiJSCtx **keep);

 
int  mysti_js_tick(MystiJSCtx *c, int key, char *out_html, int out_max,
                   int *out_len, const char **err);

 
typedef struct {
    const char *id;
    void       *el;            /* MhEl*, opaque here */
    int        (*set_text)(void *el, const char *s);
} MystiJSEl;

MystiJSCtx *mysti_js_ctx_create(const MystiJSEl *els, int n_els);
void        mysti_js_ctx_destroy(MystiJSCtx *c);

 
typedef void (*MystiJSLog)(void *user, const char *line);

 
typedef struct {
     
    const char *(*get_url)(void *user);
     
    void  (*navigate)(void *user, const char *url);
    /* Reload the current page. */
    void  (*reload)(void *user);

     
    const char *(*storage_get)(void *user, const char *key);
    void  (*storage_set)(void *user, const char *key, const char *val);
    void  (*storage_del)(void *user, const char *key);
    void  (*storage_clear)(void *user);
    int   (*storage_count)(void *user);
    const char *(*storage_key)(void *user, int i);

    /* Cookies, per origin. */
    const char *(*cookie_get)(void *user, const char *name);
    void  (*cookie_set)(void *user, const char *name, const char *val);

    /* Synchronous HTTP(S) GET (returns 0 on success). */
    int (*http_get)(void *user, const char *url, char *out, int out_max, int *out_len);
} MystiJSHost;

 
void mysti_js_set_host(const MystiJSHost *host, void *user);

 
void mysti_js_set_log(MystiJSLog log, void *user);

 
void mysti_js_set_now(long long ms);

 
int  mysti_js_has_timers(MystiJSCtx *c);

#endif /* MYSTI_JS_H */