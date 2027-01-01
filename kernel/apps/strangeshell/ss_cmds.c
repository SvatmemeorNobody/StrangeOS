#include "ss_cmds.h"
#include "strangeshell.h"
#include "../../kernel.h"
#include "../../lib/rtc/rtc.h"
#include "../../lib/theme/theme.h"
#include "../../fs/fat32.h"
#include "../../mem/heap.h"
#include "../../gui/wm.h"
#include "../../net/net.h"
#include "../../lib/version.h"
#include "../../lib/sysconfig/sysconf.h"
#include "../../hw/port.h"

/* ---------- output ---------- */
static SsOutFn g_out = 0;

static char *g_cap_buf = 0;
static int   g_cap_max = 0;
static int   g_cap_len = 0;

static char g_pipe_buf[16 * 1024];
static int  g_pipe_len = 0;
static int  g_pipe_active = 0;

static void emit(const char *line) {
    if (g_cap_buf) {
        int n = 0;
        while (line[n]) n++;
        if (g_cap_len + n + 1 < g_cap_max) {
            for (int i = 0; i < n; i++) g_cap_buf[g_cap_len++] = line[i];
            g_cap_buf[g_cap_len++] = '\n';
            g_cap_buf[g_cap_len] = 0;
        }
        return;
    }
    if (g_out) g_out(line);
}

static void emit_int(long v) {
    char b[24]; int i = 0;
    if (v < 0) { b[i++] = '-'; v = -v; }
    if (v == 0) b[i++] = '0';
    char t[20]; int n = 0;
    while (v) { t[n++] = '0' + (v % 10); v /= 10; }
    while (n) b[i++] = t[--n];
    b[i] = 0;
    emit(b);
}

static void emit_kv(const char *k, const char *v) {
    char b[256]; int i = 0;
    while (k[i] && i < 200) { b[i] = k[i]; i++; }
    int j = 0;
    while (v[j] && i < 254) { b[i++] = v[j++]; }
    b[i] = 0;
    emit(b);
}

 
extern Fat32 *g_root_fs;
extern void   kernel_stall(UINTN us);
extern EFI_SYSTEM_TABLE *gST;
extern UINT32 net_rx_count(void);
extern UINT32 net_tx_count(void);
 
typedef struct { char name[32]; char value[192]; } Var;
static Var g_vars[32];
static int g_n_vars = 0;

static Var *var_find(const char *name) {
    for (int i = 0; i < g_n_vars; i++) {
        const char *a = g_vars[i].name;
        const char *b = name;
        int ok = 1;
        while (*a && *b) { if (*a != *b) { ok = 0; break; } a++; b++; }
        if (ok && *a == 0 && *b == 0) return &g_vars[i];
    }
    return 0;
}

static const char *var_get(const char *name) {
    Var *v = var_find(name);
    return v ? v->value : "";
}

static void var_set(const char *name, const char *value) {
    Var *v = var_find(name);
    if (!v) {
        if (g_n_vars >= 32) return;
        v = &g_vars[g_n_vars++];
        int i = 0;
        while (name[i] && i < 31) { v->name[i] = name[i]; i++; }
        v->name[i] = 0;
    }
    int i = 0;
    while (value[i] && i < 191) { v->value[i] = value[i]; i++; }
    v->value[i] = 0;
}

/* ---------- cwd ---------- */
static UINT32 g_cwd_cluster = 2;
static char   g_cwd_str[256] = "/";

 
#define MAX_TOK 32
#define TOK_LEN 128

static int tokenize(const char *line, char toks[MAX_TOK][TOK_LEN]) {
    int n = 0;
    const char *p = line;
    while (*p && n < MAX_TOK) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        int i = 0;
        int in_quote = 0;
        if (*p == '"') { in_quote = 1; p++; }
        while (*p && i < TOK_LEN - 1) {
            if (in_quote) {
                if (*p == '"') { p++; break; }
                toks[n][i++] = *p++;
            } else {
                if (*p == ' ' || *p == '\t') break;
                toks[n][i++] = *p++;
            }
        }
        toks[n][i] = 0;
        n++;
    }
    return n;
}

 
static UINT32 walk_path(const char *path, int *is_dir) {
    if (!g_root_fs) { if (is_dir) *is_dir = 0; return 0; }
    UINT32 start = (path[0] == '/') ? g_root_fs->root_cluster : g_cwd_cluster;
    const char *p = path;
    if (*p == '/') p++;
    if (*p == 0) { if (is_dir) *is_dir = 1; return start; }

    UINT32 cur = start;
    char comp[64];
    while (*p) {
        int i = 0;
        while (*p && *p != '/' && i < 63) comp[i++] = *p++;
        comp[i] = 0;
        if (*p == '/') p++;

        UINT32 next = fat32_lookup(g_root_fs, cur, comp);
        if (!next) { if (is_dir) *is_dir = 0; return 0; }

        if (*p == 0) {
            static Fat32Entry entries[FAT32_MAX_FILES];
            int n = fat32_list(g_root_fs, cur, entries, FAT32_MAX_FILES);
            int found_dir = 0;
            for (int k = 0; k < n; k++)
                if (entries[k].first_cluster == next) {
                    found_dir = (entries[k].attr & 0x10) ? 1 : 0; break;
                }
            if (is_dir) *is_dir = found_dir;
            return next;
        }
        cur = next;
    }
    if (is_dir) *is_dir = 1;
    return cur;
}

static int path_exists(const char *path) {
    if (path[0] == '/' && path[1] == 0) return 1;
    int d;
    return walk_path(path, &d) != 0;
}

/* ---------- math ---------- */
static const char *c_p;
static int c_err;
static long c_expr(void);

static long c_prim(void) {
    if (c_err) return 0;
    while (*c_p == ' ') c_p++;
    if (*c_p == '(') { c_p++; long v = c_expr(); while (*c_p==' ') c_p++; if (*c_p==')') c_p++; return v; }
    if (*c_p == '-') { c_p++; return -c_prim(); }
    if (*c_p == '+') { c_p++; return c_prim(); }
    if (*c_p < '0' || *c_p > '9') { c_err = 1; return 0; }
    long v = 0;
    while (*c_p >= '0' && *c_p <= '9') { v = v*10 + (*c_p-'0'); c_p++; }
    return v;
}
static long c_term(void) {
    long v = c_prim();
    while (!c_err) {
        while (*c_p == ' ') c_p++;
        if      (*c_p == '*') { c_p++; v *= c_prim(); }
        else if (*c_p == '/') { c_p++; long d = c_prim(); if (d) v /= d; else c_err = 1; }
        else if (*c_p == '%') { c_p++; long d = c_prim(); if (d) v %= d; else c_err = 1; }
        else break;
    }
    return v;
}
static long c_expr(void) {
    long v = c_term();
    while (!c_err) {
        while (*c_p == ' ') c_p++;
        if      (*c_p == '+') { c_p++; v += c_term(); }
        else if (*c_p == '-') { c_p++; v -= c_term(); }
        else break;
    }
    return v;
}

 
static int str_eq(const char *a, const char *b) {
    while (*a && *b) { if (*a != *b) return 0; a++; b++; }
    return *a == 0 && *b == 0;
}
static int str_len(const char *s) { int n=0; while (s[n]) n++; return n; }
static void str_copy(char *d, const char *s, int max) {
    int i = 0;
    while (s[i] && i < max - 1) { d[i] = s[i]; i++; }
    d[i] = 0;
}
static int str_atoi(const char *s, long *out) {
    long sign = 1;
    while (*s == ' ') s++;
    if (*s == '-') { sign = -1; s++; }
    if (*s < '0' || *s > '9') return 0;
    long v = 0;
    while (*s >= '0' && *s <= '9') { v = v*10 + (*s - '0'); s++; }
    *out = v * sign;
    return 1;
}
static int str_starts(const char *s, const char *pfx) {
    while (*pfx) { if (*s != *pfx) return 0; s++; pfx++; }
    return 1;
}
static int glob_match(const char *pat, const char *s) {
    while (*pat) {
        if (*pat == '*') {
            pat++;
            if (!*pat) return 1;
            while (*s) { if (glob_match(pat, s)) return 1; s++; }
            return glob_match(pat, s);
        }
        if (*pat == '?') { if (!*s) return 0; }
        else if (*pat != *s) return 0;
        pat++; s++;
    }
    return *s == 0;
}

/* ---------- RNG ---------- */
static UINT64 g_rng = 0x123456789abcdef0ULL;
static UINT32 ss_rand(void) {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 7;
    g_rng ^= g_rng << 17;
    return (UINT32)(g_rng >> 16);
}

/* ---------- helpers ---------- */
static int read_named_file(const char *name, UINT8 *buf, UINTN max, UINTN *out) {
    if (!g_root_fs) return -1;
    static Fat32Entry entries[FAT32_MAX_FILES];
    int n = fat32_list(g_root_fs, g_cwd_cluster, entries, FAT32_MAX_FILES);
    for (int i = 0; i < n; i++) {
        if (str_eq(entries[i].name, name)) {
            if (entries[i].attr & 0x10) return -2;
            fat32_read_file(g_root_fs, entries[i].first_cluster,
                            entries[i].size, buf, max, out);
            return 0;
        }
    }
    return -1;
}

static int cmd_help(int argc, char **argv);

 
static int cmd_echoecho(int argc, char **argv) {
    char buf[256]; int i = 0;
    for (int a = 1; a < argc && i < 254; a++) {
        if (a > 1 && i < 254) buf[i++] = ' ';
        for (int k = 0; argv[a][k] && i < 254; k++) buf[i++] = argv[a][k];
    }
    buf[i] = 0;
    emit(buf);
    return 0;
}
static int cmd_clear(int argc, char **argv) { (void)argc; (void)argv; emit("\x01CLEAR"); return 0; }
static int cmd_uname(int argc, char **argv) {
    (void)argc; (void)argv;
    if (sysconf_show_version()) emit("StrangeOS " STRANGEOS_VERSION_STRING " x86_64 UEFI-standalone");
    else emit("StrangeOS x86_64 UEFI-standalone");
    return 0;
}
static int cmd_whoami(int argc, char **argv) { (void)argc; (void)argv; emit("stranger"); return 0; }
static int cmd_vanish(int argc, char **argv) { (void)argc; (void)argv; emit("bye"); return 0; }

static int cmd_reboot(int argc, char **argv) {
    (void)argc; (void)argv;
    emit("rebooting...");
    kernel_stall(200000);
    hw_reboot();
    return 0;
}

static int cmd_poweroff(int argc, char **argv) {
    (void)argc; (void)argv;
    emit("powering off...");
    kernel_stall(200000);
    hw_poweroff();
    return 0;
}

static int cmd_shutdown(int argc, char **argv) {
    /* shutdown [-r|--reboot] */
    if (argc > 1) {
        const char *a = argv[1];
        if ((a[0]=='-'&&a[1]=='r'&&a[2]==0) ||
            (a[0]=='-'&&a[1]=='-'&&a[2]=='r'&&a[3]=='e'&&a[4]=='b'&&a[5]=='o'&&a[6]=='o'&&a[7]=='t'&&a[8]==0))
            return cmd_reboot(argc, argv);
    }
    return cmd_poweroff(argc, argv);
}

static int cmd_now(int argc, char **argv) {
    (void)argc; (void)argv;
    RtcTime t;
    rtc_read(&t);
    if (!t.valid) { emit("clock unavailable"); return 0; }
    char ts[16], ds[16];
    rtc_format_time(&t, ts);
    rtc_format_date(&t, ds);
    emit_kv(ds, ts);
    extern UINT64 rtc_to_unix(const RtcTime *t);
    UINT64 u = rtc_to_unix(&t);
    emit_kv("unix: ", "");
    emit_int((long)u);
    emit_kv("days: ", "");
    emit_int((long)(u / 86400ULL));
    emit_kv("secs: ", "");
    emit_int((long)(u % 86400ULL));
    return 0;
}

static int cmd_slumber(int argc, char **argv) {
    long n;
    if (argc < 2 || !str_atoi(argv[1], &n) || n < 0) return 1;
    for (long k = 0; k < n; k++) kernel_stall(1000000);
    return 0;
}

 
static int cmd_upper(int argc, char **argv) {
    if (argc < 2) return 1;
    char buf[256]; int i = 0;
    for (int a = 1; a < argc && i < 254; a++) {
        if (a > 1 && i < 254) buf[i++] = ' ';
        for (int k = 0; argv[a][k] && i < 254; k++) {
            char c = argv[a][k];
            if (c >= 'a' && c <= 'z') c -= 32;
            buf[i++] = c;
        }
    }
    buf[i] = 0; emit(buf); return 0;
}
static int cmd_lower(int argc, char **argv) {
    if (argc < 2) return 1;
    char buf[256]; int i = 0;
    for (int a = 1; a < argc && i < 254; a++) {
        if (a > 1 && i < 254) buf[i++] = ' ';
        for (int k = 0; argv[a][k] && i < 254; k++) {
            char c = argv[a][k];
            if (c >= 'A' && c <= 'Z') c += 32;
            buf[i++] = c;
        }
    }
    buf[i] = 0; emit(buf); return 0;
}
static int cmd_trim(int argc, char **argv) {
    if (argc < 2) return 1;
    char buf[256]; int i = 0;
    for (int a = 1; a < argc && i < 254; a++) {
        if (a > 1 && i < 254) buf[i++] = ' ';
        for (int k = 0; argv[a][k] && i < 254; k++) buf[i++] = argv[a][k];
    }
    buf[i] = 0;
    int s = 0, e = i;
    while (s < e && (buf[s] == ' ' || buf[s] == '\t')) s++;
    while (e > s && (buf[e-1] == ' ' || buf[e-1] == '\t')) e--;
    buf[e] = 0;
    emit(buf + s); return 0;
}
static int cmd_count(int argc, char **argv) {
    int words = 0;
    if (g_pipe_active) {
        int in_word = 0;
        for (int i = 0; i < g_pipe_len; i++) {
            char c = g_pipe_buf[i];
            if (c==' '||c=='\t'||c=='\n'||c=='\r') in_word = 0;
            else if (!in_word) { in_word = 1; words++; }
        }
        emit_int(words); return 0;
    }
    for (int a = 1; a < argc; a++) {
        int has = 0;
        for (int k = 0; argv[a][k]; k++) if (argv[a][k] != ' ') { has = 1; break; }
        if (has) words++;
    }
    emit_int(words); return 0;
}
static int cmd_measure(int argc, char **argv) {
    if (argc < 2) { emit("0"); return 0; }
    int total = 0;
    for (int a = 1; a < argc; a++) {
        if (a > 1) total++;
        total += str_len(argv[a]);
    }
    emit_int(total); return 0;
}
static int cmd_join(int argc, char **argv) {
    if (argc < 2) return 1;
    char buf[256]; int i = 0;
    for (int a = 1; a < argc && i < 254; a++)
        for (int k = 0; argv[a][k] && i < 254; k++) buf[i++] = argv[a][k];
    buf[i] = 0; emit(buf); return 0;
}
static int cmd_weave(int argc, char **argv) {
    if (argc < 4) { emit("usage: weave <str> <str> <varname>"); return 0; }
    char buf[192]; int i = 0;
    for (int a = 1; a <= 2; a++)
        for (int k = 0; argv[a][k] && i < 190; k++) buf[i++] = argv[a][k];
    buf[i] = 0;
    var_set(argv[3], buf);
    return 0;
}
static int cmd_fragment(int argc, char **argv) {
    if (argc < 5) { emit("usage: fragment <str> <start> <len> <varname>"); return 0; }
    long s, n;
    if (!str_atoi(argv[2], &s) || !str_atoi(argv[3], &n)) return 1;
    int len = str_len(argv[1]);
    if (s < 0) s = 0;
    if (s > len) s = len;
    if (n < 0) n = 0;
    if (s + n > len) n = len - s;
    char buf[192]; int i = 0;
    for (long k = 0; k < n && i < 190; k++) buf[i++] = argv[1][s + k];
    buf[i] = 0;
    var_set(argv[4], buf);
    return 0;
}
static int cmd_shuffle(int argc, char **argv) {
    if (argc < 2) return 1;
    char buf[256]; int i = 0;
    for (int a = 1; a < argc && i < 254; a++) {
        if (a > 1 && i < 254) buf[i++] = ' ';
        for (int k = 0; argv[a][k] && i < 254; k++) buf[i++] = argv[a][k];
    }
    for (int k = i - 1; k > 0; k--) {
        int j = ss_rand() % (k + 1);
        char t = buf[k]; buf[k] = buf[j]; buf[j] = t;
    }
    buf[i] = 0; emit(buf); return 0;
}
static int cmd_replace(int argc, char **argv) {
    if (argc < 4) { emit("usage: replace <old> <new> <text...>"); return 0; }
    const char *old = argv[1];
    const char *nw  = argv[2];
    int old_len = str_len(old);
    char out[512]; int oi = 0;
    for (int a = 3; a < argc; a++) {
        if (a > 3 && oi < 510) out[oi++] = ' ';
        const char *s = argv[a];
        while (*s && oi < 510) {
            if (old_len > 0 && str_starts(s, old)) {
                for (int k = 0; nw[k] && oi < 510; k++) out[oi++] = nw[k];
                s += old_len;
            } else out[oi++] = *s++;
        }
    }
    out[oi] = 0; emit(out); return 0;
}
static int cmd_split(int argc, char **argv) {
    if (argc < 2) return 1;
    char buf[256]; int i = 0;
    for (int a = 1; a < argc && i < 254; a++) {
        if (a > 1 && i < 254) buf[i++] = ' ';
        for (int k = 0; argv[a][k] && i < 254; k++) buf[i++] = argv[a][k];
    }
    buf[i] = 0;
    char word[128]; int wi = 0;
    for (int k = 0; k <= i; k++) {
        char c = (k < i) ? buf[k] : ' ';
        if (c == ' ' || c == '\t') {
            if (wi > 0) { word[wi] = 0; emit(word); wi = 0; }
        } else if (wi < 127) word[wi++] = c;
    }
    return 0;
}
static int cmd_sort(int argc, char **argv) {
    static char lines[64][128];
    int n = 0;
    if (g_pipe_active) {
        int li = 0;
        for (int i = 0; i <= g_pipe_len && n < 64; i++) {
            char c = (i < g_pipe_len) ? g_pipe_buf[i] : '\n';
            if (c == '\n') { lines[n][li] = 0; if (li > 0) n++; li = 0; }
            else if (li < 127 && c != '\r') lines[n][li++] = c;
        }
    } else {
        for (int a = 1; a < argc && n < 64; a++) { str_copy(lines[n], argv[a], 128); n++; }
    }
    for (int i = 0; i < n - 1; i++)
        for (int j = 0; j < n - 1 - i; j++) {
            const char *a = lines[j], *b = lines[j+1];
            int swap = 0;
            while (*a && *b) {
                if (*a > *b) { swap = 1; break; }
                if (*a < *b) break;
                a++; b++;
            }
            if (swap) {
                char t[128]; str_copy(t, lines[j], 128);
                str_copy(lines[j], lines[j+1], 128);
                str_copy(lines[j+1], t, 128);
            }
        }
    for (int i = 0; i < n; i++) emit(lines[i]);
    return 0;
}
static int cmd_unique(int argc, char **argv) {
    static char lines[64][128];
    int n = 0;
    if (g_pipe_active) {
        int li = 0;
        for (int i = 0; i <= g_pipe_len && n < 64; i++) {
            char c = (i < g_pipe_len) ? g_pipe_buf[i] : '\n';
            if (c == '\n') { lines[n][li] = 0; if (li > 0) n++; li = 0; }
            else if (li < 127 && c != '\r') lines[n][li++] = c;
        }
    } else {
        for (int a = 1; a < argc && n < 64; a++) { str_copy(lines[n], argv[a], 128); n++; }
    }
    for (int i = 0; i < n; i++) {
        int dup = 0;
        for (int j = 0; j < i; j++) if (str_eq(lines[i], lines[j])) { dup = 1; break; }
        if (!dup) emit(lines[i]);
    }
    return 0;
}
static int cmd_grep(int argc, char **argv) {
    if (argc < 2) { emit("usage: grep <pattern> [file]"); return 0; }
    const char *pat = argv[1];
    if (g_pipe_active) {
        char line[160]; int li = 0;
        for (int i = 0; i <= g_pipe_len; i++) {
            char c = (i < g_pipe_len) ? g_pipe_buf[i] : '\n';
            if (c == '\n') {
                line[li] = 0;
                int found = 0;
                for (int k = 0; line[k]; k++)
                    if (str_starts(line + k, pat)) { found = 1; break; }
                if (found) emit(line);
                li = 0;
            } else if (li < 159 && c != '\r') line[li++] = c;
        }
        return 0;
    }
    if (!g_root_fs || argc < 3) { emit("no file"); return 0; }
    static Fat32Entry entries[FAT32_MAX_FILES];
    int n = fat32_list(g_root_fs, g_cwd_cluster, entries, FAT32_MAX_FILES);
    for (int i = 0; i < n; i++) {
        if (str_eq(entries[i].name, argv[2])) {
            static UINT8 buf[16 * 1024];
            UINTN got = 0;
            fat32_read_file(g_root_fs, entries[i].first_cluster,
                            entries[i].size, buf, sizeof(buf) - 1, &got);
            buf[got] = 0;
            char line[200]; int li = 0;
            for (UINTN k = 0; k <= got; k++) {
                char c = (k < got) ? (char)buf[k] : '\n';
                if (c == '\n') {
                    line[li] = 0;
                    int found = 0;
                    for (int m = 0; line[m]; m++)
                        if (str_starts(line + m, pat)) { found = 1; break; }
                    if (found) emit(line);
                    li = 0;
                } else if (li < 199 && c != '\r') line[li++] = c;
            }
            return 0;
        }
    }
    emit("not found"); return 0;
}
static int cmd_sever(int argc, char **argv) {
    if (argc < 6) { emit("usage: sever -d , -f 2 text"); return 0; }
    char delim = ','; long field = 1;
    int i = 1;
    while (i < argc - 1) {
        if (str_eq(argv[i], "-d") && i + 1 < argc) { delim = argv[i+1][0]; i += 2; }
        else if (str_eq(argv[i], "-f") && i + 1 < argc) { str_atoi(argv[i+1], &field); i += 2; }
        else break;
    }
    char buf[256]; int bi = 0;
    for (int a = i; a < argc && bi < 254; a++) {
        if (a > i && bi < 254) buf[bi++] = ' ';
        for (int k = 0; argv[a][k] && bi < 254; k++) buf[bi++] = argv[a][k];
    }
    buf[bi] = 0;
    long cur = 1; int start = 0;
    for (int k = 0; k <= bi; k++) {
        if (k == bi || buf[k] == delim) {
            if (cur == field) {
                char out[128]; int oi = 0;
                for (int m = start; m < k && oi < 127; m++) out[oi++] = buf[m];
                out[oi] = 0; emit(out); return 0;
            }
            cur++; start = k + 1;
        }
    }
    return 0;
}

 
static int cmd_eq(int argc, char **argv)  { if (argc < 3) return 1; emit(str_eq(argv[1], argv[2]) ? "1" : "0"); return 0; }
static int cmd_neq(int argc, char **argv) { if (argc < 3) return 1; emit(str_eq(argv[1], argv[2]) ? "0" : "1"); return 0; }
static int cmd_gt(int argc, char **argv)  { long a,b; if (argc<3||!str_atoi(argv[1],&a)||!str_atoi(argv[2],&b)) return 1; emit(a>b?"1":"0"); return 0; }
static int cmd_lt(int argc, char **argv)  { long a,b; if (argc<3||!str_atoi(argv[1],&a)||!str_atoi(argv[2],&b)) return 1; emit(a<b?"1":"0"); return 0; }

static int cmd_calc(int argc, char **argv) {
    char buf[256]; int i = 0;
    for (int a = 1; a < argc && i < 254; a++) {
        if (a > 1) buf[i++] = ' ';
        for (int k = 0; argv[a][k] && i < 254; k++) buf[i++] = argv[a][k];
    }
    buf[i] = 0;
    c_p = buf; c_err = 0;
    long v = c_expr();
    if (c_err) emit("error: bad expression");
    else emit_int(v);
    return 0;
}
static int cmd_abs(int argc, char **argv) { long v; if (argc<2||!str_atoi(argv[1],&v)) return 1; if (v<0) v=-v; emit_int(v); return 0; }
static int cmd_factorial(int argc, char **argv) {
    long v; if (argc<2||!str_atoi(argv[1],&v)) return 1;
    if (v < 0 || v > 20) { emit("out of range"); return 0; }
    long r = 1; for (long k = 2; k <= v; k++) r *= k;
    emit_int(r); return 0;
}
static int cmd_sqrt(int argc, char **argv) {
    long v; if (argc<2||!str_atoi(argv[1],&v)||v<0) return 1;
    if (v == 0) { emit("0"); return 0; }
    long x = v, y = (x + 1) / 2;
    while (y < x) { x = y; y = (x + v / x) / 2; }
    emit_int(x); return 0;
}
static int cmd_prime(int argc, char **argv) {
    long v; if (argc<2||!str_atoi(argv[1],&v)) return 1;
    if (v < 2) { emit("0"); return 0; }
    for (long k = 2; k*k <= v; k++) if (v % k == 0) { emit("0"); return 0; }
    emit("1"); return 0;
}
static int cmd_fib(int argc, char **argv) {
    long v; if (argc<2||!str_atoi(argv[1],&v)||v<0||v>90) return 1;
    long a = 0, b = 1;
    for (long k = 0; k < v; k++) { long t = a + b; a = b; b = t; }
    emit_int(a); return 0;
}
static int cmd_dice(int argc, char **argv) { long n; if (argc<2||!str_atoi(argv[1],&n)||n<1) return 1; emit_int((long)(ss_rand()%(UINT32)n)+1); return 0; }
static int cmd_chaos(int argc, char **argv) {
    long lo, hi; if (argc<3||!str_atoi(argv[1],&lo)||!str_atoi(argv[2],&hi)) return 1;
    if (hi < lo) { long t=lo; lo=hi; hi=t; }
    long r = hi - lo + 1; if (r <= 0) { emit_int(lo); return 0; }
    emit_int(lo + (long)(ss_rand() % (UINT32)r)); return 0;
}
static int cmd_log(int argc, char **argv) {
    long v; if (argc<2||!str_atoi(argv[1],&v)||v<1) { emit("0"); return 0; }
    long e_pow = 1, n = 0;
    while (e_pow * 2 < v * 2) { e_pow = (e_pow * 271828) / 100000 + 1; n++; if (n > 30) break; }
    emit_int(n); return 0;
}
static int cmd_exp(int argc, char **argv) {
    long v; if (argc<2||!str_atoi(argv[1],&v)||v<0||v>20) { emit("1"); return 0; }
    long r = 1;
    for (long k = 0; k < v; k++) r = (r * 271828) / 100000 + 1;
    emit_int(r); return 0;
}

 
static int cmd_encrypt(int argc, char **argv) {
    if (argc < 3) { emit("usage: encrypt <shift> <text...>"); return 0; }
    long shift; if (!str_atoi(argv[1], &shift)) return 1;
    shift = ((shift % 26) + 26) % 26;
    char buf[256]; int i = 0;
    for (int a = 2; a < argc && i < 254; a++) {
        if (a > 2) buf[i++] = ' ';
        for (int k = 0; argv[a][k] && i < 254; k++) {
            char c = argv[a][k];
            if (c>='a'&&c<='z') c = 'a' + (c-'a'+shift) % 26;
            else if (c>='A'&&c<='Z') c = 'A' + (c-'A'+shift) % 26;
            buf[i++] = c;
        }
    }
    buf[i] = 0; emit(buf); return 0;
}
static int cmd_decrypt(int argc, char **argv) {
    if (argc < 3) { emit("usage: decrypt <shift> <text...>"); return 0; }
    long shift; if (!str_atoi(argv[1], &shift)) return 1;
    shift = ((shift % 26) + 26) % 26;
    long inv = (26 - shift) % 26;
    char buf[256]; int i = 0;
    for (int a = 2; a < argc && i < 254; a++) {
        if (a > 2) buf[i++] = ' ';
        for (int k = 0; argv[a][k] && i < 254; k++) {
            char c = argv[a][k];
            if (c>='a'&&c<='z') c = 'a' + (c-'a'+inv) % 26;
            else if (c>='A'&&c<='Z') c = 'A' + (c-'A'+inv) % 26;
            buf[i++] = c;
        }
    }
    buf[i] = 0; emit(buf); return 0;
}
static int cmd_randomstr(int argc, char **argv) {
    long n; if (argc<2||!str_atoi(argv[1],&n)||n<1||n>200) return 1;
    char buf[201];
    const char *alpha = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    for (long k = 0; k < n; k++) buf[k] = alpha[ss_rand() % 62];
    buf[n] = 0; emit(buf); return 0;
}

 
static int cmd_fate(int argc, char **argv) {
    if (argc < 4) { emit("usage: fate eq a b cmd [else cmd]"); return 0; }
    int taken = 0; long x, y;
    if      (str_eq(argv[1], "eq"))  taken = str_eq(argv[2], argv[3]);
    else if (str_eq(argv[1], "neq")) taken = !str_eq(argv[2], argv[3]);
    else if (str_eq(argv[1], "gt") && str_atoi(argv[2], &x) && str_atoi(argv[3], &y)) taken = x > y;
    else if (str_eq(argv[1], "lt") && str_atoi(argv[2], &x) && str_atoi(argv[3], &y)) taken = x < y;
    else return 1;

    int then_start = 4, else_start = -1;
    for (int i = then_start; i < argc; i++)
        if (str_eq(argv[i], "else")) { else_start = i; break; }

    int start = taken ? then_start : (else_start >= 0 ? else_start + 1 : -1);
    int end   = taken ? (else_start >= 0 ? else_start : argc) : argc;
    if (start < 0 || start >= end) return 0;

    char line[256]; int li = 0;
    for (int i = start; i < end && li < 254; i++) {
        if (i > start && li < 254) line[li++] = ' ';
        for (int k = 0; argv[i][k] && li < 254; k++) line[li++] = argv[i][k];
    }
    line[li] = 0;
    ss_run_command(line);
    return 0;
}
static int cmd_echoes(int argc, char **argv) {
    long n; if (argc<3||!str_atoi(argv[1],&n)||n<0) return 1;
    char line[256]; int li = 0;
    for (int i = 2; i < argc && li < 254; i++) {
        if (i > 2 && li < 254) line[li++] = ' ';
        for (int k = 0; argv[i][k] && li < 254; k++) line[li++] = argv[i][k];
    }
    line[li] = 0;
    for (long k = 0; k < n && k < 10000; k++) ss_run_command(line);
    return 0;
}

 
const char *ss_cwd(void) { return g_cwd_str; }

static int cmd_here(int argc, char **argv) { (void)argc; (void)argv; emit(g_cwd_str); return 0; }

static int cmd_peek(int argc, char **argv) {
    if (!g_root_fs) { emit("no filesystem mounted"); return 0; }
    const char *path = (argc >= 2) ? argv[1] : g_cwd_str;
    int is_dir = 0;
    UINT32 cl = walk_path(path, &is_dir);
    if (!cl) { emit("not found"); return 0; }
    if (!is_dir) { emit("not a directory"); return 0; }
    static Fat32Entry entries[FAT32_MAX_FILES];
    int n = fat32_list(g_root_fs, cl, entries, FAT32_MAX_FILES);
    for (int i = 0; i < n; i++) {
        char buf[160]; int k = 0;
        buf[k++] = (entries[i].attr & 0x10) ? 'd' : '-';
        buf[k++] = ' ';
        for (int j = 0; j < 16 && entries[i].name[j]; j++) buf[k++] = entries[i].name[j];
        while (k < 20) buf[k++] = ' ';
        char nbuf[16]; int ni = 0;
        UINT32 v = entries[i].size;
        if (v == 0) nbuf[ni++] = '0';
        while (v) { nbuf[ni++] = '0' + (v % 10); v /= 10; }
        while (ni) buf[k++] = nbuf[--ni];
        buf[k] = 0;
        emit(buf);
    }
    return 0;
}
static int cmd_enter(int argc, char **argv) {
    if (argc < 2) { emit("usage: enter <path>"); return 0; }
    int is_dir = 0;
    UINT32 cl = walk_path(argv[1], &is_dir);
    if (!cl) { emit("not found"); return 0; }
    if (!is_dir) { emit("not a directory"); return 0; }
    g_cwd_cluster = cl;
    str_copy(g_cwd_str, argv[1], 256);
    return 0;
}
static int cmd_size(int argc, char **argv) {
    if (!g_root_fs || argc < 2) return 1;
    static Fat32Entry entries[FAT32_MAX_FILES];
    int n = fat32_list(g_root_fs, g_cwd_cluster, entries, FAT32_MAX_FILES);
    for (int i = 0; i < n; i++)
        if (str_eq(entries[i].name, argv[1])) { emit_int(entries[i].size); return 0; }
    emit("not found"); return 0;
}
static int cmd_type(int argc, char **argv) {
    if (!g_root_fs || argc < 2) return 1;
    int is_dir = 0;
    UINT32 cl = walk_path(argv[1], &is_dir);
    if (!cl) { emit("not found"); return 0; }
    emit(is_dir ? "directory" : "file");
    return 0;
}
static int cmd_exists(int argc, char **argv) { if (argc<2) return 1; emit(path_exists(argv[1])?"1":"0"); return 0; }
static int cmd_probe(int argc, char **argv) {
    if (!g_root_fs || argc < 2) return 1;
    static Fat32Entry entries[FAT32_MAX_FILES];
    int n = fat32_list(g_root_fs, g_cwd_cluster, entries, FAT32_MAX_FILES);
    for (int i = 0; i < n; i++)
        if (str_eq(entries[i].name, argv[1])) {
            emit((entries[i].attr & 0x10) ? "directory" : "file");
            emit_int(entries[i].size); return 0;
        }
    emit("not found"); return 0;
}
static int cmd_scry(int argc, char **argv) {
    if (!g_root_fs || argc < 2) return 1;
    static Fat32Entry entries[FAT32_MAX_FILES];
    int n = fat32_list(g_root_fs, g_cwd_cluster, entries, FAT32_MAX_FILES);
    for (int i = 0; i < n; i++)
        if (str_eq(entries[i].name, argv[1])) {
            emit_kv("name: ", entries[i].name);
            emit_kv("type: ", (entries[i].attr & 0x10) ? "directory" : "file");
            emit_kv("cluster: ", ""); emit_int((long)entries[i].first_cluster);
            emit_kv("size: ", "");    emit_int((long)entries[i].size);
            return 0;
        }
    emit("not found"); return 0;
}
static int cmd_absorb(int argc, char **argv) {
    if (!g_root_fs || argc < 2) return 1;
    static Fat32Entry entries[FAT32_MAX_FILES];
    int n = fat32_list(g_root_fs, g_cwd_cluster, entries, FAT32_MAX_FILES);
    for (int i = 0; i < n; i++)
        if (str_eq(entries[i].name, argv[1])) {
            if (entries[i].attr & 0x10) { emit("is a directory"); return 0; }
            static UINT8 buf[16 * 1024];
            UINTN got = 0;
            if (fat32_read_file(g_root_fs, entries[i].first_cluster,
                                entries[i].size, buf, sizeof(buf) - 1, &got) != 0) {
                emit("read error"); return 0;
            }
            buf[got] = 0;
            char line[160]; int li = 0;
            for (UINTN k = 0; k < got; k++) {
                if (buf[k] == '\n' || li >= 159) { line[li] = 0; emit(line); li = 0; }
                else if (buf[k] != '\r') line[li++] = (char)buf[k];
            }
            if (li > 0) { line[li] = 0; emit(line); }
            return 0;
        }
    emit("not found"); return 0;
}
static int cmd_glimpse(int argc, char **argv) {
    if (!g_root_fs || argc < 2) return 1;
    static Fat32Entry entries[FAT32_MAX_FILES];
    int n = fat32_list(g_root_fs, g_cwd_cluster, entries, FAT32_MAX_FILES);
    for (int i = 0; i < n; i++)
        if (str_eq(entries[i].name, argv[1])) {
            static UINT8 buf[512];
            UINTN got = 0;
            fat32_read_file(g_root_fs, entries[i].first_cluster,
                            entries[i].size, buf, sizeof(buf) - 1, &got);
            buf[got] = 0;
            char line[160]; int li = 0;
            for (UINTN k = 0; k < got && buf[k] != '\n' && li < 159; k++)
                if (buf[k] != '\r') line[li++] = (char)buf[k];
            line[li] = 0; emit(line); return 0;
        }
    emit("not found"); return 0;
}
static int cmd_tallylines(int argc, char **argv) {
    static UINT8 buf[16 * 1024];
    UINTN got = 0;
    if (g_pipe_active) {
        for (int i = 0; i < g_pipe_len && i < (int)sizeof(buf) - 1; i++)
            buf[i] = (UINT8)g_pipe_buf[i];
        got = (UINTN)g_pipe_len;
    } else {
        if (!g_root_fs || argc < 2) return 1;
        static Fat32Entry entries[FAT32_MAX_FILES];
        int n = fat32_list(g_root_fs, g_cwd_cluster, entries, FAT32_MAX_FILES);
        int found = 0;
        for (int i = 0; i < n; i++)
            if (str_eq(entries[i].name, argv[1])) {
                fat32_read_file(g_root_fs, entries[i].first_cluster,
                                entries[i].size, buf, sizeof(buf) - 1, &got);
                found = 1; break;
            }
        if (!found) { emit("not found"); return 0; }
    }
    int lines = 0, words = 0, in_word = 0;
    for (UINTN k = 0; k < got; k++) {
        char c = (char)buf[k];
        if (c == '\n') lines++;
        if (c==' '||c=='\t'||c=='\n'||c=='\r') in_word = 0;
        else if (!in_word) { in_word = 1; words++; }
    }
    emit_int(lines); emit_int(words); emit_int((long)got);
    return 0;
}
static int cmd_hunt(int argc, char **argv) {
    if (!g_root_fs || argc < 2) { emit("usage: hunt <pattern>"); return 0; }
    static Fat32Entry entries[FAT32_MAX_FILES];
    int n = fat32_list(g_root_fs, g_cwd_cluster, entries, FAT32_MAX_FILES);
    for (int i = 0; i < n; i++)
        if (glob_match(argv[1], entries[i].name)) {
            char buf[160]; int k = 0;
            buf[k++] = (entries[i].attr & 0x10) ? 'd' : '-';
            buf[k++] = ' ';
            for (int j = 0; entries[i].name[j] && k < 158; j++) buf[k++] = entries[i].name[j];
            buf[k] = 0; emit(buf);
        }
    return 0;
}

 
 
static int cmd_summon(int argc, char **argv) {
    if (!g_root_fs) { emit("no filesystem"); return 0; }

    int a = 1;
    int want_dir = 0;
    if (argc > 1 && (str_eq(argv[1], "file") || str_eq(argv[1], "dir"))) {
        want_dir = str_eq(argv[1], "dir");
        a = 2;
    }
    if (argc <= a) {
        emit("usage: summon [file|dir] <name> [content...]");
        return 0;
    }

    if (want_dir) {
        if (fat32_lookup(g_root_fs, g_cwd_cluster, argv[a]) != 0) {
            emit("already exists");
            return 0;
        }
        int rc = fat32_mkdir(g_root_fs, g_cwd_cluster, argv[a]);
        if (rc == 0) emit("created directory "); else { emit("error "); emit_int(rc); }
        emit(argv[a]);
        return 0;
    }

    if (fat32_lookup(g_root_fs, g_cwd_cluster, argv[a]) != 0) {
        emit("already exists");
        return 0;
    }

     
    char content[1024];
    int ci = 0;
    for (int i = a + 1; i < argc && ci < 1000; i++) {
        int k = 0;
        if (i > a + 1 && ci < 1000) content[ci++] = ' ';
        for (; argv[i][k] && ci < 1000; k++) content[ci++] = argv[i][k];
    }
    content[ci] = 0;

    int rc = fat32_write_file(g_root_fs, g_cwd_cluster, argv[a], content, (UINT32)ci);
    if (rc != 0) { emit("error "); emit_int(rc); return 0; }
    emit("created file ");
    emit(argv[a]);
    return 0;
}
static int cmd_banish(int argc, char **argv) {
    if (!g_root_fs || argc < 2) { emit("usage: banish <name>"); return 0; }
    int rc = fat32_delete(g_root_fs, g_cwd_cluster, argv[1]);
    if (rc == 0) emit("deleted"); else emit("not found or error");
    return 0;
}
static int cmd_append(int argc, char **argv) {
    if (!g_root_fs || argc < 3) { emit("usage: append <file> <text...>"); return 0; }
    char text[512]; int ti = 0;
    for (int a = 2; a < argc && ti < 500; a++) {
        if (a > 2 && ti < 500) text[ti++] = ' ';
        for (int k = 0; argv[a][k] && ti < 500; k++) text[ti++] = argv[a][k];
    }
    text[ti++] = '\n'; text[ti] = 0;

    static UINT8 existing[16 * 1024];
    UINTN existing_size = 0;
    read_named_file(argv[1], existing, sizeof(existing) - ti - 1, &existing_size);
    for (int k = 0; k < ti; k++) existing[existing_size++] = (UINT8)text[k];

    int rc = fat32_write_file(g_root_fs, g_cwd_cluster, argv[1],
                              existing, (UINT32)existing_size);
    if (rc == 0) emit("appended"); else { emit("error "); emit_int(rc); }
    return 0;
}
static int cmd_snatch(int argc, char **argv) {
    if (!g_root_fs || argc < 3) { emit("usage: snatch <src> <dst>"); return 0; }
    static UINT8 buf[64 * 1024];
    UINTN got = 0;
    if (read_named_file(argv[1], buf, sizeof(buf), &got) != 0) {
        emit("source not found"); return 0;
    }
    int rc = fat32_write_file(g_root_fs, g_cwd_cluster, argv[2], buf, (UINT32)got);
    if (rc == 0) emit("copied"); else { emit("error "); emit_int(rc); }
    return 0;
}
static int cmd_morph(int argc, char **argv) {
    if (!g_root_fs || argc < 3) { emit("usage: morph <src> <dst>"); return 0; }
    static UINT8 buf[64 * 1024];
    UINTN got = 0;
    if (read_named_file(argv[1], buf, sizeof(buf), &got) != 0) {
        emit("source not found"); return 0;
    }
    int rc = fat32_write_file(g_root_fs, g_cwd_cluster, argv[2], buf, (UINT32)got);
    if (rc != 0) { emit("write error"); return 0; }
    fat32_delete(g_root_fs, g_cwd_cluster, argv[1]);
    emit("moved"); return 0;
}
static int cmd_rename(int argc, char **argv) { return cmd_morph(argc, argv); }

 
static int cmd_memory(int argc, char **argv) {
    (void)argc; (void)argv;
    extern UINTN gfx_width(void);
    extern UINTN gfx_height(void);
    emit("heap:");
    emit_kv("  used: ", ""); emit_int((long)heap_used());
    emit_kv("  cap:  ", ""); emit_int((long)heap_capacity());
    emit("framebuffer:");
    emit_kv("  w:    ", ""); emit_int((long)gfx_width());
    emit_kv("  h:    ", ""); emit_int((long)gfx_height());
    return 0;
}
static int cmd_env(int argc, char **argv) {
    (void)argc; (void)argv;
    for (int i = 0; i < g_n_vars; i++) {
        char buf[256]; int j = 0;
        buf[j++] = '!';
        for (int k = 0; g_vars[i].name[k] && j < 30; k++) buf[j++] = g_vars[i].name[k];
        buf[j++] = ' '; buf[j++] = '='; buf[j++] = ' ';
        for (int k = 0; g_vars[i].value[k] && j < 254; k++) buf[j++] = g_vars[i].value[k];
        buf[j] = 0; emit(buf);
    }
    return 0;
}
static int cmd_which(int argc, char **argv) { (void)argc; (void)argv; return 0; }
static int cmd_procession(int argc, char **argv) {
    (void)argc; (void)argv;
    int n = wm_count();
    emit("windows:");
    for (int i = 0; i < n; i++) {
        Window *w = wm_at(i);
        if (!w) continue;
        char buf[160]; int k = 0;
        buf[k++] = w->focused ? '*' : ' ';
        buf[k++] = ' ';
        const char *nm = w->app->name;
        for (int j = 0; nm[j] && k < 100; j++) buf[k++] = nm[j];
        buf[k] = 0;
        emit_kv(buf, w->minimized ? "minimized" : "visible");
    }
    return 0;
}

 
static int cmd_updatecfg(int argc, char **argv) {
    if(argc < 2){ emit("usage: updatecfg status|setkey <key>|clearkey|require-sig on|off|require-checksum on|off|allow-rollback on|off|channel <name>"); return 0; }
    char v[128]; v[0]=0;
    if(str_eq(argv[1],"status")){
        sysconf_get("update_key",v,sizeof(v)); emit(v[0]?"update_key: set":"update_key: (not set)");
        v[0]=0; sysconf_get("update_require_sig",v,sizeof(v)); emit((v[0]=='1')?"require_sig: on":"require_sig: off");
        v[0]=0; sysconf_get("update_require_checksum",v,sizeof(v)); emit((v[0]=='1')?"require_checksum: on":"require_checksum: off");
        v[0]=0; sysconf_get("allow_rollback",v,sizeof(v)); emit((v[0]=='1')?"allow_rollback: on":"allow_rollback: off");
        v[0]=0; sysconf_get("update_channel",v,sizeof(v)); emit(v[0]?v:"channel: stable");
        return 0;
    }
    if(str_eq(argv[1],"setkey") && argc>=3){ sysconf_set("update_key", argv[2]); emit("update key set"); return 0; }
    if(str_eq(argv[1],"clearkey")){ sysconf_set("update_key",""); emit("update key cleared"); return 0; }
    if(str_eq(argv[1],"require-sig") && argc>=3){ sysconf_set("update_require_sig",(argv[2][0]=='o'&&argv[2][1]=='n')?"1":"0"); emit("ok"); return 0; }
    if(str_eq(argv[1],"require-checksum") && argc>=3){ sysconf_set("update_require_checksum",(argv[2][0]=='o'&&argv[2][1]=='n')?"1":"0"); emit("ok"); return 0; }
    if(str_eq(argv[1],"allow-rollback") && argc>=3){ sysconf_set("allow_rollback",(argv[2][0]=='o'&&argv[2][1]=='n')?"1":"0"); emit("ok"); return 0; }
    if(str_eq(argv[1],"channel") && argc>=3){ sysconf_set("update_channel",argv[2]); emit("channel set"); return 0; }
    emit("usage: updatecfg status|setkey <key>|clearkey|require-sig on|off|require-checksum on|off|allow-rollback on|off|channel <name>");
    return 0;
}

static int cmd_lang(int argc, char **argv){
    extern void kbd_set_lang_ru(int on);
    extern int sysconf_lang_ru(void);
    if(argc<2){ emit(sysconf_lang_ru()?"lang: ru":"lang: en"); emit("usage: lang ru|en"); return 0; }
    if(argv[1][0]=='r' || argv[1][0]=='R'){ sysconf_set("lang","ru"); kbd_set_lang_ru(1); emit("lang: ru (RU/EN layout enabled)"); return 0; }
    sysconf_set("lang","en"); kbd_set_lang_ru(0); emit("lang: en"); return 0;
}

static int cmd_theme(int argc, char **argv) {
    const Theme *cur = theme_current();
    if (argc < 2) {
        char buf[128]; int i = 0;
        const char *pfx = "current: ";
        for (int k = 0; pfx[k]; k++) buf[i++] = pfx[k];
        const char *n = cur->name;
        for (int k = 0; n[k] && i < 126; k++) buf[i++] = n[k];
        buf[i] = 0; emit(buf);
        emit("");
        emit("available themes:");
        for (int k = 0; k < theme_count(); k++) {
            const Theme *t = theme_at(k);
            char line[128]; int j = 0;
            line[j++] = (t == cur) ? '*' : ' ';
            line[j++] = ' ';
            const char *nm = t->name;
            for (int m = 0; nm[m] && j < 126; m++) line[j++] = nm[m];
            line[j] = 0; emit(line);
        }
        emit("");
        emit("usage: theme <name> | -n (next) | -p (prev)");
        return 0;
    }
    const char *a = argv[1];
    if (str_eq(a, "-n") || str_eq(a, "-p")) {
        int idx = 0;
        for (int k = 0; k < theme_count(); k++) if (theme_at(k) == cur) idx = k;
        int dir = str_eq(a, "-n") ? 1 : -1;
        idx = (idx + dir + theme_count()) % theme_count();
        const Theme *t = theme_at(idx);
        theme_set(t);
        ThemeApplyFn fn = strangeshell_get_theme_apply();
        if (fn) fn(t->name);
        emit("theme changed"); return 0;
    }
    const char *name = a;
    if (str_eq(a, "set") && argc >= 3) name = argv[2];
    for (int k = 0; k < theme_count(); k++) {
        const Theme *t = theme_at(k);
        if (str_eq(t->name, name)) {
            theme_set(t);
            ThemeApplyFn fn = strangeshell_get_theme_apply();
            if (fn) fn(t->name);
            emit("theme set"); return 0;
        }
    }
    emit("unknown theme"); return 0;
}

 
static int cmd_ifconfig(int argc, char **argv) {
    (void)argc; (void)argv;
    if (!net_ready()) { emit("no NIC"); return 0; }
    UINT8 mac[6];
    net_get_mac(mac);
    UINT32 ip = net_get_ip();
    char buf[128]; int n = 0;
    const char *m = "mac: ";
    for (int k = 0; m[k]; k++) buf[n++] = m[k];
    const char *hex = "0123456789ABCDEF";
    for (int i = 0; i < 6; i++) {
        buf[n++] = hex[(mac[i] >> 4) & 0xF];
        buf[n++] = hex[mac[i] & 0xF];
        if (i < 5) buf[n++] = ':';
    }
    buf[n] = 0; emit(buf);

    n = 0;
    const char *p = "ip:  ";
    for (int k = 0; p[k]; k++) buf[n++] = p[k];
    for (int s = 0; s <= 24; s += 8) {          /* LSB first */
        int v = (ip >> s) & 0xFF;
        if (v >= 100) buf[n++] = '0' + v / 100;
        if (v >= 10)  buf[n++] = '0' + (v / 10) % 10;
        buf[n++] = '0' + v % 10;
        if (s < 24) buf[n++] = '.';
    }
    buf[n] = 0; emit(buf);
    emit_kv("tx:  ", ""); emit_int((long)net_tx_count());
    emit_kv("rx:  ", ""); emit_int((long)net_rx_count());
    emit_kv("rxd: 0x", "");
    /* Hex-print the RX desc address */
    {
        UINT64 v = net_rx_desc_addr();
        char buf[24]; int i = 0;
        const char *hex = "0123456789ABCDEF";
        for (int sh = 60; sh >= 0; sh -= 4) buf[i++] = hex[(v >> sh) & 0xF];
        buf[i] = 0;
        emit(buf);
    }
    extern UINT64 net_tsc_hz(void);
    emit_kv("tsc: ", ""); emit_int((long)(net_tsc_hz() / 1000000ULL));
    emit(" MHz");
    buf[n] = 0; emit(buf);
    return 0;
}
static int cmd_vote(int argc, char **argv) {
    if (argc < 3) { emit("usage: vote <poll_id> <option_id>"); return 0; }
    if (!net_ready()) { emit("no NIC"); return 0; }

    extern int tls_connect(UINT32 ip, UINT16 port, const char *hostname);
    extern int tls_write(int h, const void *data, int len);
    extern int tls_read(int h, void *buf, int max);
    extern void tls_close(int h);
    extern int net_dns(const char *host, UINT32 *out_ip);
    extern int tls_last_error(void);

    const char *HOST = "strangeos-polls.pcs514142.workers.dev";

    UINT32 ip = 0;
    int rc = net_dns(HOST, &ip);
    if (rc != 0) { emit("dns fail "); emit_int(rc); return 0; }

    int h = tls_connect(ip, 443, HOST);
    if (h < 0) { emit("connect fail "); emit_int(h); return 0; }

    char body[256];
    int n = 0;
    const char *a = "{\"poll_id\":";
    while (*a) body[n++] = *a++;
    for (const char *p = argv[1]; *p; p++) body[n++] = *p;
    const char *b = ",\"option_id\":";
    while (*b) body[n++] = *b++;
    for (const char *p = argv[2]; *p; p++) body[n++] = *p;
    const char *c = ",\"voter_hash\":\"shelltest";
    while (*c) body[n++] = *c++;
    body[n++] = '"'; body[n++] = '}'; body[n] = 0;

    char req[512];
    int rn = 0;
    const char *r1 = "POST /v1/vote HTTP/1.1\r\nHost: ";
    while (*r1) req[rn++] = *r1++;
    while (*HOST) req[rn++] = *HOST++;
    const char *r2 = "\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: ";
    while (*r2) req[rn++] = *r2++;
    int blen = n;
    char nb[8]; int ni = 0;
    if (blen == 0) nb[ni++] = '0';
    while (blen) { nb[ni++] = '0' + (blen % 10); blen /= 10; }
    while (ni) req[rn++] = nb[--ni];
    const char *r3 = "\r\n\r\n";
    while (*r3) req[rn++] = *r3++;
    for (int i = 0; i < n; i++) req[rn++] = body[i];

    if (tls_write(h, req, rn) < 0) {
        emit("write fail ");
        emit_int(tls_last_error());
        tls_close(h);
        return 0;
    }

    static char resp[1024];
    int total = 0;
    for (;;) {
        int r = tls_read(h, resp + total, sizeof(resp) - total - 1);
        if (r <= 0) break;
        total += r;
        if (total >= (int)sizeof(resp) - 1) break;
    }
    resp[total] = 0;
    tls_close(h);

    emit("response:");
    for (int i = 0; i < total && i < 200; i++) {
        char c2[2] = { resp[i], 0 };
        if (resp[i] == '\r' || resp[i] == '\n') continue;
        emit(c2);
    }
    return 0;
}
static int cmd_ping(int argc, char **argv) {
    if (argc < 2) { emit("usage: ping <ip>"); return 0; }
    if (!net_ready()) { emit("no NIC"); return 0; }

    int parts[4], n = 0, v = 0, d = 0;
    for (const char *p = argv[1]; ; p++) {
        if (*p >= '0' && *p <= '9') { v = v*10 + (*p - '0'); d++; }
        else if (*p == '.' || *p == 0) {
            if (!d) break;
            if (n < 4) parts[n++] = v;
            v = 0; d = 0;
            if (*p == 0) break;
        } else break;
    }
    if (n != 4) { emit("bad ip"); return 0; }

     
    UINT32 ip = ((UINT32)parts[3] << 24) | ((UINT32)parts[2] << 16)
              | ((UINT32)parts[1] << 8)  | (UINT32)parts[0];

    int rtt = 0;
    int rc = net_ping(ip, 2000, &rtt);
    if (rc == 0) { emit("reply"); emit_int(rtt); }
    else { emit("no reply rc="); emit_int(rc); }
    return 0;
}
static int cmd_dns(int argc, char **argv) {
    if (argc < 2) { emit("usage: dns <host>"); return 0; }
    if (!net_ready()) { emit("no NIC"); return 0; }
    UINT32 ip = 0;
    int rc = net_dns(argv[1], &ip);
    if (rc != 0) { emit("dns failed rc="); emit_int(rc); return 0; }
    char buf[32]; int n = 0;
    for (int s = 24; s >= 0; s -= 8) {
        int v = (ip >> s) & 0xFF;
        if (v >= 100) buf[n++] = '0' + v / 100;
        if (v >= 10)  buf[n++] = '0' + (v / 10) % 10;
        buf[n++] = '0' + v % 10;
        if (s) buf[n++] = '.';
    }
    buf[n] = 0; emit(buf);
    return 0;
}
static int cmd_tcp(int argc, char **argv) {
    if (argc < 3) { emit("usage: tcp <ip> <port>"); return 0; }
    if (!net_ready()) { emit("no NIC"); return 0; }

    int parts[4], n = 0, v = 0, d = 0;
    for (const char *p = argv[1]; ; p++) {
        if (*p >= '0' && *p <= '9') { v = v*10 + (*p - '0'); d++; }
        else if (*p == '.' || *p == 0) {
            if (!d) break;
            if (n < 4) parts[n++] = v;
            v = 0; d = 0;
            if (*p == 0) break;
        } else break;
    }
    if (n != 4) { emit("bad ip"); return 0; }

    UINT32 ip = ((UINT32)parts[0])
              | ((UINT32)parts[1] <<  8)
              | ((UINT32)parts[2] << 16)
              | ((UINT32)parts[3] << 24);

    UINT16 port = 0;
    for (const char *p = argv[2]; *p >= '0' && *p <= '9'; p++)
        port = port * 10 + (*p - '0');

    emit("connecting...");
    int s = net_tcp_connect(ip, port);
    if (s == 0) {
        emit("connected");
        net_tcp_close(s);
    } else {
        emit("failed rc="); emit_int(s);
    }
    return 0;
}
static int cmd_fetch(int argc, char **argv) {
    if (argc < 2) { emit("usage: fetch <url>"); return 0; }
    if (!net_ready()) { emit("no NIC"); return 0; }

    static char buf[32 * 1024];
    int len = 0;

    int rc;
    if (argv[1][0]=='h' && argv[1][1]=='t' && argv[1][2]=='t' &&
        argv[1][3]=='p' && argv[1][4]=='s') {
        rc = https_get(argv[1], buf, sizeof(buf), &len);
    } else {
        rc = http_get(argv[1], buf, sizeof(buf), &len);
    }

    if (rc != 0) { emit("http error "); emit_int(rc); return 0; }

    /* Skip headers */
    int body = 0;
    for (int i = 0; i + 3 < len; i++) {
        if (buf[i]=='\r'&&buf[i+1]=='\n'&&buf[i+2]=='\r'&&buf[i+3]=='\n') {
            body = i + 4;
            break;
        }
    }

    /* Print ~50 lines */
    int lines = 0;
    char line[200]; int li = 0;
    for (int i = body; i < len && lines < 50; i++) {
        if (buf[i] == '\n' || li >= 199) {
            line[li] = 0;
            emit(line);
            li = 0;
            lines++;
        } else if (buf[i] != '\r') {
            line[li++] = buf[i];
        }
    }
    if (li > 0) { line[li] = 0; emit(line); }
    emit("");
    emit("--- done ---");
    return 0;
}

 
 
static int cmd_exec(int argc, char **argv) {
    int full = 0, ai = 1;

    if (argc > 1 && argv[1][0] == '-' && argv[1][1] == '-') {
         
        const char *f = argv[1];
        if (f[0]=='-' && f[1]=='-' && f[2]=='f' && f[3]=='u' && f[4]=='l'
            && f[5]=='l' && f[6]==0) full = 1;
        else { emit("usage: exec [--full] <file.self>"); return 0; }
        ai = 2;
    }
    if (argc <= ai) {
        emit("usage: exec [--full] <file.self>");
        emit("  --full  ring 0, no pointer checks (asks 3x)");
        return 0;
    }

     
    if (full) {
        extern int sysconf_allow_kernel_apps(void);
        if (!sysconf_allow_kernel_apps()) {
            emit("refused: kernel apps are disabled.");
            emit("");
            emit("Settings > System > Allow kernel apps turns this on.");
            emit("A ring 0 program is not sandboxed: a bad pointer in one");
            emit("corrupts the kernel rather than being rejected.");
            return 0;
        }
    }

     
    {
        char *args[8];
        int n = 0;
        for (int i = ai; i < argc && n < 7; i++) args[n++] = argv[i];
        args[n] = 0;
        extern void kernel_set_argv(char **a);
        kernel_set_argv(args);
    }

    extern int self_run(const char *path);
    extern int self_run_privileged(const char *path);
    int rc = full ? self_run_privileged(argv[ai]) : self_run(argv[ai]);

    { char *empty[8] = {0}; kernel_set_argv(empty); }

    if (rc != 0) { emit("exec rc="); emit_int(rc); }
    else         emit("exec ok");
    return 0;
}
 
#define STUB(name, msg) \
    static int cmd_##name(int argc, char **argv) { \
        (void)argc; (void)argv; \
        emit("not supported in current environment (" msg ")"); \
        return 0; \
    }

STUB(edit,        "no editor")
STUB(sigil,       "no permissions")
STUB(warden,      "no ownership")
STUB(link,        "no links")
STUB(hash,        "no crypto lib")
STUB(spiral,      "no loop interpreter")
STUB(listen,      "no stdin")
STUB(arise,       "no user system")
STUB(banish_user, "no user system")
STUB(passwd,      "no user system")
STUB(grant,       "no user system")
STUB(seal,        "no user system")
STUB(unseal,      "no user system")
STUB(login,       "no user system")
STUB(logout,      "no user system")
STUB(kinship,     "no user system")
STUB(puzzle,      "no script engine")
STUB(barrier,     "no disk statistics")
STUB(kill,        "no process table")

 
static int cmd_asm(int argc, char **argv) {
    if (argc < 2) {
        emit("usage: asm <input.s> [output.bin]");
        emit("  nasm-ish syntax: mov rax, 1 / add rbx, rax / je label");
        return 0;
    }
    const char *in  = argv[1];
     
    char out[96];
    int i = 0;
    while (in[i] && i < 90) { out[i] = in[i]; i++; }
    out[i] = 0;
     
    int n = i;
    if (n > 4 && out[n-2] == '.' && (out[n-1]=='s' || out[n-1]=='S')) {
        out[n-2] = 'b'; out[n-1] = 'i'; out[n] = 'n'; out[n+1] = 0;
    } else if (n > 5 && out[n-4]=='.' && out[n-3]=='a' && out[n-2]=='s' && out[n-1]=='m') {
        out[n-4] = '.'; out[n-3] = 'b'; out[n-2] = 'i'; out[n-1] = 'n'; out[n] = 0;
    } else { out[n] = 0; }
    const char *outp = (argc > 2) ? argv[2] : out;

    char *args[8];
    args[0] = (char *)"ASM.SELF";
    args[1] = (char *)in;
    args[2] = (char *)outp;
    for (int k = 3; k < 8; k++) args[k] = 0;
    extern void kernel_set_argv(char **a);
    kernel_set_argv(args);

    extern int self_run(const char *path);
    int rc = self_run("ASM.SELF");
    { char *empty[8] = {0}; kernel_set_argv(empty); }

    emit("asm ");
    emit(in);
    emit(" -> ");
    emit(outp);
    emit(": ");
    if (rc != 0) { emit("FAILED"); emit_int(rc); return 0; }

     
    {
        const char *leaf = outp;
        for (const char *q = outp; *q; q++) if (*q == '/') leaf = q + 1;
        static UINT8 probe[8];
        UINTN got = 0;
        if (read_named_file(leaf, probe, sizeof probe, &got) == 0) {
            emit("ok, ");
            emit_int((long)got);
            emit(got == 1 ? " byte" : " bytes");
        } else {
            emit("ran, but no file by that name came back");
        }
    }
    return 0;
}

 
static int cmd_lemu(int argc, char **argv) {
    if (argc < 2) {
        emit("usage: lemu <file.elf> [args...]");
        emit("  FULL (default): Linux FS emulated inside /LAYERS/LEMU");
        emit("  example: lemu busybox echo hello");
        return 0;
    }
    extern int lemu_run_args(const char *path, int argc, const char **argv);
    const char *path = argv[1];
    char buf[128];
    if (sysconf_lemu_sandbox() && path[0] != '/') {
        int i=0; const char *pre="/LAYERS/LEMU/"; while(pre[i] && i<127){buf[i]=pre[i];i++;}
        int j=0; while(path[j] && i<127){buf[i++]=path[j++];} buf[i]=0;
        path = buf;
    }
    /* pass argv[1..] as the program argv */
    const char *pargv[16]; int pargc = 0;
    for (int i=1;i<argc && pargc<16;i++) pargv[pargc++] = argv[i];
    int rc = lemu_run_args(path, pargc, pargv);
    if (rc != 0) {
        emit("lemu: failed");
        int m = sysconf_lemu_mode();
        if (m == LEMU_MODE_FULL) emit("LEmu FULL: place ELF in /LAYERS/LEMU or pass absolute Linux path.");
        else if (m == LEMU_MODE_SANDBOX) emit("Sandbox ON: use /LAYERS/LEMU/TEST.ELF");
        else emit("LEmu OFF: check path/ELF format; protected folders blocked.");
    }
    return 0;
}

static int cmd_wemu(int argc, char **argv) {
    if (argc < 2) {
        emit("usage: wemu <file.exe> [args...]");
        emit("  basic Windows PE (x86-64) support: console, heap, process APIs");
        return 0;
    }
    extern int wemu_run_args(const char *path, int argc, const char **argv);
    const char *pargv[16]; int pargc = 0;
    for (int i = 1; i < argc && pargc < 16; i++) pargv[pargc++] = argv[i];
    int rc = wemu_run_args(argv[1], pargc, pargv);
    if (rc != 0) emit("wemu: failed (PE32+ x86-64 EXE expected)");
    return 0;
}

static int cmd_layers(int argc, char **argv) {
    if (argc > 1 && argv[1][0]=='o' && argv[1][1]=='p') { /* open */
        extern const App app_layermgr;
        wm_create(&app_layermgr);
        emit("Layer Manager opened.");
        return 0;
    }
    if (argc > 1 && argv[1][0]=='c' && argv[1][1]=='r') { /* create */
        if (!g_root_fs) { emit("no fs"); return 0; }
        UINT32 layers = fat32_lookup(g_root_fs, g_root_fs->root_cluster, "LAYERS");
        if (!layers) fat32_mkdir(g_root_fs, g_root_fs->root_cluster, "LAYERS");
        if (argc > 2) {
            UINT32 l2 = fat32_lookup(g_root_fs, g_root_fs->root_cluster, "LAYERS");
            if (l2 && !fat32_lookup(g_root_fs, l2, argv[2]))
                fat32_mkdir(g_root_fs, l2, argv[2]);
            emit("layer created/ensured:"); emit(argv[2]);
        } else emit("/LAYERS ensured.");
        return 0;
    }
    emit("Layers (LEmu general, sandboxed by default):");
    emit(sysconf_lemu_sandbox() ? "  sandbox: ON  root=/LAYERS/LEMU" : "  sandbox: OFF root=/ (protected folders blocked)");
    emit("  StrangeOS Native  /              ready");
    /* scan known */
    const char *names[] = {"LEMU","UBUNTU","DEBIAN","ALPINE",0};
    for (int i=0; names[i]; i++) {
        UINT32 layers = g_root_fs ? fat32_lookup(g_root_fs, g_root_fs->root_cluster, "LAYERS") : 0;
        UINT32 c = (layers && g_root_fs) ? fat32_lookup(g_root_fs, layers, names[i]) : 0;
        char line[96]; int n=0;
        const char *pfx="  "; while(*pfx) line[n++]=*pfx++;
        const char *nm=names[i]; while(*nm) line[n++]=*nm++;
        while(n<20) line[n++]=' ';
        const char *path=(i==0)?"/LAYERS/LEMU":(i==1)?"/LAYERS/UBUNTU":(i==2)?"/LAYERS/DEBIAN":"/LAYERS/ALPINE";
        while(*path) line[n++]=*path++;
        while(n<40) line[n++]=' ';
        const char *st=c?"ready":"missing"; while(*st) line[n++]=*st++;
        line[n]=0; emit(line);
    }
    emit("usage: layers | layers open | layers create [name]");
    return 0;
}

#define SS_ALIAS_MAX 32
#define SS_ALIAS_NAME 32
#define SS_ALIAS_VAL  160
static char g_alias_name[SS_ALIAS_MAX][SS_ALIAS_NAME];
static char g_alias_val[SS_ALIAS_MAX][SS_ALIAS_VAL];
static int g_alias_n = 0;

static int alias_find(const char *name){
    for(int i=0;i<g_alias_n;i++) if(str_eq(g_alias_name[i], name)) return i;
    return -1;
}
static void alias_set(const char *name, const char *val){
    if(!name||!*name||!val) return;
    int idx = alias_find(name);
    if(idx < 0){
        if(g_alias_n >= SS_ALIAS_MAX) return;
        idx = g_alias_n++;
    }
    int i=0; while(name[i] && i<SS_ALIAS_NAME-1){g_alias_name[idx][i]=name[i];i++;} g_alias_name[idx][i]=0;
    i=0; while(val[i] && i<SS_ALIAS_VAL-1){g_alias_val[idx][i]=val[i];i++;} g_alias_val[idx][i]=0;
}
static void alias_unset(const char *name){
    int idx = alias_find(name); if(idx<0) return;
    for(int i=idx+1;i<g_alias_n;i++){
        for(int j=0;j<SS_ALIAS_NAME;j++) g_alias_name[i-1][j]=g_alias_name[i][j];
        for(int j=0;j<SS_ALIAS_VAL;j++) g_alias_val[i-1][j]=g_alias_val[i][j];
    }
    g_alias_n--;
}
static const char *alias_get(const char *name){ int i=alias_find(name); return i>=0?g_alias_val[i]:0; }

static int cmd_alias(int argc, char **argv){
    if(argc < 2){
        if(g_alias_n==0){ emit("(no aliases)"); return 0; }
        for(int i=0;i<g_alias_n;i++){ char line[220]; int n=0; const char *a=g_alias_name[i]; const char *v=g_alias_val[i];
            while(*a && n<200) line[n++]=*a++; line[n++]='='; line[n++]='\''; while(*v && n<215) line[n++]=*v++; line[n++]='\''; line[n]=0; emit(line); }
        return 0;
    }
    /* alias name=value */
    for(int i=1;i<argc;i++){
        const char *eq=0; for(const char *p=argv[i];*p;p++) if(*p=='='){eq=p;break;}
        if(!eq){ const char *v=alias_get(argv[i]); if(v){ char line[220]; int n=0; while(argv[i][n]&&n<60){line[n]=argv[i][n];n++;} line[n++]='='; line[n++]='\''; while(*v&&n<215) line[n++]=*v++; line[n++]='\''; line[n]=0; emit(line);} else { emit("alias: not found"); } continue; }
        char name[32]; int n=0; for(const char *p=argv[i]; p<eq && n<31; p++) name[n++]=*p; name[n]=0;
        alias_set(name, eq+1);
    }
    return 0;
}
static int cmd_unalias(int argc, char **argv){
    if(argc < 2){ emit("usage: unalias <name>"); return 1; }
    for(int i=1;i<argc;i++) alias_unset(argv[i]);
    return 0;
}

typedef struct { const char *name; int (*fn)(int, char **); const char *help; } SsCmd;

static const SsCmd g_cmd_table[] = {
    {"help", cmd_help, "  help [cmd] - show command help. Example: help peek"},
    {"alias", cmd_alias, "  alias [name=value] - list or set aliases"},
    {"unalias", cmd_unalias, "  unalias <name> - remove alias"},
    {"layers", cmd_layers, "  layers | layers open | layers create [name] - manage LEmu/layers"},
    {"lemu", cmd_lemu, "  lemu <file.elf> - run ELF in LEmu FULL (Linux FS emulated in /LAYERS/LEMU)"},
    {"wemu", cmd_wemu, "  wemu <file.exe> - run a Windows PE executable (basic Win32 API)"},
    {"asm", cmd_asm, "  asm <input.s> [output.bin] - assemble with asm.self"},
    {"clear", cmd_clear, "  clear - clear screen"},
    {"echoecho", cmd_echoecho, 0},
    {"uname", cmd_uname, "  uname - system info"},
    {"now", cmd_now, 0},
    {"whoami", cmd_whoami, 0},
    {"vanish", cmd_vanish, 0},
    {"reboot", cmd_reboot, "  reboot - reboot system"},
    {"shutdown", cmd_shutdown, "  shutdown - power off"},
    {"poweroff", cmd_poweroff, 0},
    {"slumber", cmd_slumber, 0},
    {"lang", cmd_lang, "  lang [ru|en] - set keyboard/UI language"},
    {"updatecfg", cmd_updatecfg, 0},
    {"theme", cmd_theme, "  theme [name] - show/set theme"},

    {"upper", cmd_upper, 0},
    {"lower", cmd_lower, 0},
    {"trim", cmd_trim, 0},
    {"count", cmd_count, 0},
    {"measure", cmd_measure, 0},
    {"join", cmd_join, 0},
    {"weave", cmd_weave, 0},
    {"fragment", cmd_fragment, 0},
    {"shuffle", cmd_shuffle, 0},
    {"replace", cmd_replace, 0},
    {"split", cmd_split, 0},
    {"sort", cmd_sort, 0},
    {"unique", cmd_unique, 0},
    {"grep", cmd_grep, 0},
    {"sever", cmd_sever, 0},

    {"eq", cmd_eq, 0},
    {"neq", cmd_neq, 0},
    {"gt", cmd_gt, 0},
    {"lt", cmd_lt, 0},
    {"calc", cmd_calc, 0},
    {"abs", cmd_abs, 0},
    {"factorial", cmd_factorial, 0},
    {"sqrt", cmd_sqrt, 0},
    {"prime", cmd_prime, 0},
    {"fib", cmd_fib, 0},
    {"dice", cmd_dice, 0},
    {"chaos", cmd_chaos, 0},
    {"log", cmd_log, 0},
    {"exp", cmd_exp, 0},

    {"encrypt", cmd_encrypt, 0},
    {"decrypt", cmd_decrypt, 0},
    {"randomstr", cmd_randomstr, 0},
    {"hash", cmd_hash, 0},

    {"fate", cmd_fate, 0},
    {"echoes", cmd_echoes, 0},
    {"spiral", cmd_spiral, 0},

    {"peek", cmd_peek, "  peek [path] - list files in a directory"},
    {"enter", cmd_enter, "  enter <dir> - change directory"},
    {"here", cmd_here, "  here - print current directory"},
    {"size", cmd_size, "  size <file> - show file size"},
    {"type", cmd_type, "  type <file> - print file contents"},
    {"probe", cmd_probe, 0},
    {"scry", cmd_scry, 0},
    {"exists", cmd_exists, 0},
    {"absorb", cmd_absorb, 0},
    {"glimpse", cmd_glimpse, 0},
    {"tallylines", cmd_tallylines, 0},
    {"hunt", cmd_hunt, 0},

    {"summon", cmd_summon, "  summon <file> [text...] - create/write file; summon dir <name>"},
    {"banish", cmd_banish, "  banish <file> - delete file"},
    {"snatch", cmd_snatch, 0},
    {"morph", cmd_morph, 0},
    {"rename", cmd_rename, 0},
    {"append", cmd_append, 0},
    {"edit", cmd_edit, 0},
    {"sigil", cmd_sigil, 0},
    {"warden", cmd_warden, 0},
    {"link", cmd_link, 0},

    {"procession", cmd_procession, 0},
    {"barrier", cmd_barrier, 0},
    {"memory", cmd_memory, 0},
    {"env", cmd_env, 0},
    {"which", cmd_which, 0},
    {"kill", cmd_kill, 0},

    {"listen", cmd_listen, 0},
    {"arise", cmd_arise, 0},
    {"banish-user", cmd_banish_user, 0},
    {"passwd", cmd_passwd, 0},
    {"grant", cmd_grant, 0},
    {"seal", cmd_seal, 0},
    {"unseal", cmd_unseal, 0},
    {"login", cmd_login, 0},
    {"logout", cmd_logout, 0},
    {"kinship", cmd_kinship, 0},
    {"puzzle", cmd_puzzle, 0},

    {"ifconfig", cmd_ifconfig, 0},
    {"ping", cmd_ping, 0},
    {"dns", cmd_dns, 0},
    {"fetch", cmd_fetch, 0},
    {"tcp", cmd_tcp, 0},
    {"vote", cmd_vote, 0},

    {"exec", cmd_exec, 0},
};

#define CMD_COUNT (sizeof(g_cmd_table) / sizeof(g_cmd_table[0]))

static int find_cmd(const char *name) {
    for (unsigned i = 0; i < CMD_COUNT; i++)
        if (str_eq(g_cmd_table[i].name, name)) return (int)i;
    return -1;
}

int ss_complete(const char *prefix, char *out, int outmax){
    if(!out||outmax<=0) return 0; out[0]=0; if(!prefix) prefix="";
    int plen = str_len(prefix);
    /* commands */
    for(unsigned i=0;i<CMD_COUNT;i++){
        int ok=1; for(int j=0;j<plen;j++){ if(g_cmd_table[i].name[j]!=prefix[j]){ok=0;break;} }
        if(ok && g_cmd_table[i].name[plen]){ int k=0; while(g_cmd_table[i].name[k] && k<outmax-1){out[k]=g_cmd_table[i].name[k];k++;} out[k]=0; return 1; }
    }
    /* aliases */
    for(int i=0;i<g_alias_n;i++){
        int ok=1; for(int j=0;j<plen;j++){ if(g_alias_name[i][j]!=prefix[j]){ok=0;break;} }
        if(ok && g_alias_name[i][plen]){ int k=0; while(g_alias_name[i][k] && k<outmax-1){out[k]=g_alias_name[i][k];k++;} out[k]=0; return 1; }
    }
    return 0;
}
int ss_match_count(const char *prefix){
    int plen=str_len(prefix), n=0;
    for(unsigned i=0;i<CMD_COUNT;i++){ int ok=1; for(int j=0;j<plen;j++){ if(g_cmd_table[i].name[j]!=prefix[j]){ok=0;break;} } if(ok) n++; }
    for(int i=0;i<g_alias_n;i++){ int ok=1; for(int j=0;j<plen;j++){ if(g_alias_name[i][j]!=prefix[j]){ok=0;break;} } if(ok) n++; }
    return n;
}
const char *ss_cmd_name(int idx){ if(idx<0 || idx >= (int)CMD_COUNT) return 0; return g_cmd_table[idx].name; }
int ss_cmd_count(void){ return (int)CMD_COUNT; }


 
void ss_init(SsOutFn out) {
    g_out = out;
    g_n_vars = 0;
    g_cwd_cluster = 2;
    g_cwd_str[0] = '/'; g_cwd_str[1] = 0;
    g_cap_buf = 0;
    g_pipe_active = 0;
    g_pipe_len = 0;
    g_pipe_buf[0] = 0;
}

static int find_cmd(const char *name);

 
static int find_top_redirect(const char *s, int *out_append) {
    int last = -1, app = 0, in_q = 0;
    for (int i = 0; s[i]; i++) {
        if (s[i] == '"') in_q = !in_q;
        if (in_q) continue;
        if (s[i] == '>') { last = i; app = (s[i+1] == '>') ? 1 : 0; }
    }
    if (last >= 0) *out_append = app;
    return last;
}
static int find_top_pipe(const char *s) {
    int in_q = 0;
    for (int i = 0; s[i]; i++) {
        if (s[i] == '"') in_q = !in_q;
        if (!in_q && s[i] == '|') return i;
    }
    return -1;
}

void ss_run_command(const char *raw) {
    const char *line = raw;
    while (*line == ' ' || *line == '\t') line++;
    if (*line == 0) return;
    if (line[0] == '?' && line[1] == '?') return;

    /* alias expansion (single level) */
    char alias_buf[512];
    {
        char first[64]; int fi=0; const char *p=line;
        while(*p && *p!=' ' && *p!='	' && fi<63) first[fi++]=*p++;
        first[fi]=0;
        const char *av = alias_get(first);
        if (av && av[0]) {
            int ai=0;
            while(av[ai] && ai<500){ alias_buf[ai]=av[ai]; ai++; }
            while(*p && ai<510) alias_buf[ai++]=*p++;
            alias_buf[ai]=0;
            line = alias_buf;
        }
    }

    /* Redirect */
    int is_append = 0;
    int redir = find_top_redirect(line, &is_append);
    if (redir >= 0) {
        char left[512]; int li = 0;
        for (int i = 0; i < redir && li < 510; i++) left[li++] = line[i];
        left[li] = 0;
        int ll = str_len(left);
        while (ll > 0 && (left[ll-1] == ' ' || left[ll-1] == '\t')) left[--ll] = 0;

        int off = redir + 1 + is_append;
        while (line[off] == ' ') off++;
        char rfile[128]; int fi = 0;
        while (line[off] && fi < 126) rfile[fi++] = line[off++];
        while (fi > 0 && (rfile[fi-1] == ' ' || rfile[fi-1] == '\t')) fi--;
        rfile[fi] = 0;

        static char cap[32 * 1024];
        cap[0] = 0;
        char *prev = g_cap_buf;
        int pmax = g_cap_max, plen = g_cap_len;
        g_cap_buf = cap; g_cap_max = sizeof(cap); g_cap_len = 0;
        ss_run_command(left);
        g_cap_buf = prev; g_cap_max = pmax; g_cap_len = plen;

        if (!g_root_fs) { emit("no filesystem"); return; }

        if (is_append) {
            static UINT8 existing[32 * 1024];
            UINTN esz = 0;
            read_named_file(rfile, existing, sizeof(existing) - g_cap_len - 1, &esz);
            for (int i = 0; i < g_cap_len; i++) existing[esz++] = (UINT8)cap[i];
            fat32_write_file(g_root_fs, g_cwd_cluster, rfile, existing, (UINT32)esz);
        } else {
            fat32_write_file(g_root_fs, g_cwd_cluster, rfile, cap, (UINT32)g_cap_len);
        }
        return;
    }

    /* Pipe */
    int pipe = find_top_pipe(line);
    if (pipe >= 0) {
        char left[512], right[512];
        int li = 0;
        for (int i = 0; i < pipe && li < 510; i++) left[li++] = line[i];
        left[li] = 0;
        int ll = str_len(left);
        while (ll > 0 && (left[ll-1] == ' ' || left[ll-1] == '\t')) left[--ll] = 0;
        int off = pipe + 1;
        while (line[off] == ' ') off++;
        int ri = 0;
        while (line[off] && ri < 510) right[ri++] = line[off++];
        right[ri] = 0;

        static char cap[32 * 1024];
        cap[0] = 0;
        char *prev = g_cap_buf;
        int pmax = g_cap_max, plen = g_cap_len;
        g_cap_buf = cap; g_cap_max = sizeof(cap); g_cap_len = 0;
        ss_run_command(left);
        g_cap_buf = prev; g_cap_max = pmax; g_cap_len = plen;

        int n = g_cap_len;
        if (n > (int)sizeof(g_pipe_buf) - 1) n = (int)sizeof(g_pipe_buf) - 1;
        for (int i = 0; i < n; i++) g_pipe_buf[i] = cap[i];
        g_pipe_buf[n] = 0;
        g_pipe_len = n;

        int prev_active = g_pipe_active;
        g_pipe_active = 1;
        ss_run_command(right);
        g_pipe_active = prev_active;
        if (!prev_active) { g_pipe_len = 0; g_pipe_buf[0] = 0; }
        return;
    }

    /* Tokenize */
    static char toks[MAX_TOK][TOK_LEN];
    int n = tokenize(line, toks);
    if (n == 0) return;

    /* Variable assign */
    if (toks[0][0] == '!' && n >= 3 && str_eq(toks[1], "=")) {
        char buf[192]; int i = 0;
        for (int a = 2; a < n && i < 190; a++) {
            if (a > 2 && i < 190) buf[i++] = ' ';
            for (int k = 0; toks[a][k] && i < 190; k++) buf[i++] = toks[a][k];
        }
        buf[i] = 0;
        var_set(toks[0] + 1, buf);
        return;
    }
    /* Capture */
    if (toks[0][0] == '!' && n >= 3 && str_eq(toks[1], "<<")) {
        char cmd[256]; int i = 0;
        for (int a = 2; a < n && i < 254; a++) {
            if (a > 2 && i < 254) cmd[i++] = ' ';
            for (int k = 0; toks[a][k] && i < 254; k++) cmd[i++] = toks[a][k];
        }
        cmd[i] = 0;
        static char cap[4096];
        cap[0] = 0;
        char *prev = g_cap_buf;
        int pmax = g_cap_max, plen = g_cap_len;
        g_cap_buf = cap; g_cap_max = 4096; g_cap_len = 0;
        ss_run_command(cmd);
        g_cap_buf = prev; g_cap_max = pmax; g_cap_len = plen;
        if (g_cap_len > 0 && cap[g_cap_len - 1] == '\n') cap[--g_cap_len] = 0;
        var_set(toks[0] + 1, cap);
        return;
    }
    /* Substitute */
    for (int a = 0; a < n; a++)
        if (toks[a][0] == '!' && toks[a][1] != 0) {
            const char *v = var_get(toks[a] + 1);
            str_copy(toks[a], v, TOK_LEN);
        }

    int idx = find_cmd(toks[0]);
    if (idx < 0) {
        char buf[160]; int i = 0;
        const char *pfx = "unknown command: ";
        for (int k = 0; pfx[k]; k++) buf[i++] = pfx[k];
        for (int k = 0; toks[0][k] && i < 158; k++) buf[i++] = toks[0][k];
        buf[i] = 0; emit(buf);
        return;
    }

    if (str_eq(toks[0], "which")) {
        if (n < 2) { emit("usage: which <cmd>"); return; }
        if (find_cmd(toks[1]) >= 0) emit("found");
        else emit("not found");
        return;
    }

    char *argv[MAX_TOK];
    for (int i = 0; i < n; i++) argv[i] = toks[i];
    g_cmd_table[idx].fn(n, argv);
}

static int cmd_help(int argc, char **argv) {
    if (argc > 1 && argv[1]) {
        int idx = find_cmd(argv[1]);
        if (idx < 0) { emit("unknown command. try: help"); return 0; }
        const char *h = g_cmd_table[idx].help;
        emit(g_cmd_table[idx].name);
        if (h && h[0]) emit(h);
        else emit("  (no detailed help yet)");
        return 0;
    }
    emit("StrangeShell - help <cmd> for details");
    emit("  files:  peek enter here size type probe scry exists hunt absorb glimpse");
    emit("          tallylines summon banish snatch morph rename append cat ls cd pwd mkdir rm cp mv touch");
    emit("  text:   echoecho upper lower trim count measure join weave fragment shuffle replace split sort unique grep sever");
    emit("  math:   calc abs factorial sqrt prime fib dice chaos log exp");
    emit("  sys:    uname now whoami theme slumber clear vanish reboot shutdown poweroff memory env procession layers asm");
    emit("  net:    ifconfig ping dns fetch");
    emit("  flow:   fate echoes  |  pipes > >>  |  !var = value  |  ?? comment");
    return 0;
}
