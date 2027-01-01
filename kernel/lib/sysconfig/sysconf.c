#include "sysconf.h"
#include "../console/fbcon.h"
#include "../../fs/fat32.h"
#include "../fsbrowse/fsbrowse.h"
#include "../../hw/ata.h"

 

typedef struct {
    const char *key;
    const char *dflt;
    char        val[64];
    int         loaded;       
} Entry;

static Entry g_cfg[SYSCONF_MAX] = {
     
    { SYSCONF_ALLOW_KERNEL_APPS, "no", {0}, 0 },
    { "theme",                    "",   {0}, 0 },
    { "hostname",                 "strangeos", {0}, 0 },
    { "wallpaper",                "",   {0}, 0 },
    { "login_user",               "user", {0}, 0 },
    { "login_password",           "",   {0}, 0 },
     
    { "mysti_home",               "1",  {0}, 0 },
    { "mysti_search",             "0",  {0}, 0 },
    { "mysti_devtools",           "0",  {0}, 0 },
     
    { "mysti_url",                "",   {0}, 0 },
     
    { SYSCONF_SHOW_VERSION,       "1",  {0}, 0 },
    { "show_8_3_aliases",         "0",  {0}, 0 },
    { "show_seconds",             "0",  {0}, 0 },
    { SYSCONF_LEMU_SANDBOX,       "full",{0}, 0 },
    { SYSCONF_LEMU_PASS,          "",   {0}, 0 },
};

static const int g_cfg_n = (int)(sizeof(g_cfg) / sizeof(g_cfg[0]));

 

 
static int same(const char *a, const char *b) {
    while (*a && *b) { if (*a != *b) return 0; a++; b++; }
    return *a == 0 && *b == 0;
}

static Entry *find(const char *key) {
    for (int i = 0; i < g_cfg_n; i++)
        if (g_cfg[i].key && same(g_cfg[i].key, key)) return &g_cfg[i];
    return 0;
}

int sysconf_get(const char *key, char *out, int max) {
    Entry *e = find(key);
    if (!e || max <= 0) return -1;
    int i = 0;
    while (e->val[i] && i < max - 1) { out[i] = e->val[i]; i++; }
    out[i] = 0;
    return i;
}

int sysconf_get_int(const char *key, int dflt) {
    char v[64];
     
    if (sysconf_get(key, v, sizeof(v)) < 0 || v[0] == 0) return dflt;
    if (v[0] == 'y' || v[0] == 'Y' || v[0] == '1') return 1;
    if (v[0] == 'n' || v[0] == 'N' || v[0] == '0') return 0;
    int r = 0;
    for (int i = 0; v[i] >= '0' && v[i] <= '9'; i++) r = r * 10 + (v[i] - '0');
    return r;
}

int sysconf_set(const char *key, const char *val) {
    Entry *e = find(key);
    if (!e) return -1;                  
    int i = 0;
    while (val[i] && i < (int)sizeof(e->val) - 1) { e->val[i] = val[i]; i++; }
    e->val[i] = 0;
    e->loaded = 1;
    sysconf_flush();
    return 0;
}

int sysconf_set_int(const char *key, int val) {
    char b[8];
    int n = 0;
    if (val) b[n++] = 'y'; else b[n++] = 'n';
    b[n] = 0;
    return sysconf_set(key, b);
}

int sysconf_allow_kernel_apps(void) {
    return sysconf_get_int(SYSCONF_ALLOW_KERNEL_APPS, 0);
}

 

extern Fat32 *g_root_fs;

static void put_str(char **p, const char *s) {
    while (*s) *(*p)++ = *s++;
}

int sysconf_init(void) {
     
    for (int i = 0; i < g_cfg_n; i++) {
        int k = 0;
        while (g_cfg[i].dflt[k] && k < (int)sizeof(g_cfg[i].val) - 1) {
            g_cfg[i].val[k] = g_cfg[i].dflt[k];
            k++;
        }
        g_cfg[i].val[k] = 0;
        g_cfg[i].loaded = 0;
    }
    if (!g_root_fs) return 0;           /* no volume yet: defaults stand */

    static Fat32Entry e;
    if (fsb_find(g_root_fs, g_root_fs->root_cluster, SYSCONF_FILE, &e) != 0)
        return 0;
    if (e.size == 0 || e.size > 2048) return 0;

    static char buf[2048];
    UINTN got = 0;
    if (fat32_read_file(g_root_fs, e.first_cluster, e.size, buf,
                        sizeof(buf) - 1, &got) != 0) return 0;
    buf[got] = 0;

     
    char *line = buf;
    while (line && *line) {
        char *nl = line;
        while (*nl && *nl != '\n' && *nl != '\r') nl++;
        char save = *nl;
        *nl = 0;

        char *eq = line;
        while (*eq && *eq != '=') eq++;
        if (*eq == '=') {
            *eq = 0;
            Entry *t = find(line);
             
            if (t) {
                int i = 0;
                char *v = eq + 1;
                while (v[i] && i < (int)sizeof(t->val) - 1) { t->val[i] = v[i]; i++; }
                t->val[i] = 0;
                t->loaded = 1;
            }
        }
        *nl = save;
        line = (save == 0) ? 0 : nl + 1;
    }
    return 0;
}

int sysconf_flush(void) {
    if (!g_root_fs) return -1;
    static char out[SYSCONF_MAX * 80];
    char *p = out;
    put_str(&p, "# StrangeOS settings. key=value, one per line.\n");
    put_str(&p, "# Unknown keys are ignored; missing keys fall back to the\n");
    put_str(&p, "# built-in defaults, which is why deleting this file is safe.\n");
    for (int i = 0; i < g_cfg_n; i++) {
        put_str(&p, g_cfg[i].key);
        *p++ = '=';
        put_str(&p, g_cfg[i].val);
        *p++ = '\n';
    }
    return fat32_write_file(g_root_fs, g_root_fs->root_cluster, SYSCONF_FILE,
                            out, (UINT32)(p - out)) == 0 ? 0 : -1;
}

int sysconf_show_version(void) {
    return sysconf_get_int(SYSCONF_SHOW_VERSION, 1);
}

int sysconf_lang_ru(void) {
    char v[8];
    if (sysconf_get(SYSCONF_LANG, v, sizeof(v)) != 0) return 0;
    return (v[0]=='r' || v[0]=='R') ? 1 : 0;
}
int sysconf_set_lang(const char *lang) {
    return sysconf_set(SYSCONF_LANG, lang ? lang : "en");
}

 
int sysconf_login_required(void) {
    char pw[64];
    if (sysconf_get("login_password", pw, sizeof(pw)) <= 0) return 0;
    return pw[0] != 0;
}

int sysconf_login_check(const char *user, const char *pass) {
    char u[64], p[64];
    sysconf_get("login_user", u, sizeof(u));
    sysconf_get("login_password", p, sizeof(p));
     
    if (p[0] == 0) return 1;
    if (!user) user = "";
    if (!pass) pass = "";
     
    if (!same(user, u)) return 0;
    if (!same(pass, p)) return 0;
    return 1;
}

static void hash_hex(const char *s, char out[17]) {
    /* FNV-1a 64-bit, stored as 16 hex chars; not plaintext. */
    UINT64 h = 1469598103934665603ULL;
    while (*s) { h ^= (UINT8)*s++; h *= 1099511628211ULL; }
    static const char *hex = "0123456789abcdef";
    for (int i = 15; i >= 0; i--) { out[i] = hex[h & 0xF]; h >>= 4; }
    out[16] = 0;
}

static int lemu_mode_from_str(const char *v) {
    if (!v || !v[0]) return LEMU_MODE_FULL;
    if (v[0]=='f' || v[0]=='F') return LEMU_MODE_FULL;
    if (v[0]=='o' || v[0]=='O') {
        /* "on" -> sandbox for compat, "off" -> off */
        if (v[1]=='n' || v[1]=='N') return LEMU_MODE_SANDBOX;
        if (v[1]=='f' || v[1]=='F') return LEMU_MODE_OFF;
    }
    if (v[0]=='s' || v[0]=='S') return LEMU_MODE_SANDBOX; /* sandbox */
    if (v[0]=='y' || v[0]=='Y' || v[0]=='1') return LEMU_MODE_SANDBOX;
    if (v[0]=='n' || v[0]=='N' || v[0]=='0') return LEMU_MODE_OFF;
    return LEMU_MODE_FULL;
}

int sysconf_lemu_mode(void) {
    char v[32];
    if (sysconf_get(SYSCONF_LEMU_SANDBOX, v, sizeof(v)) < 0) return LEMU_MODE_FULL;
    return lemu_mode_from_str(v);
}

int sysconf_lemu_sandbox(void) {
    return sysconf_lemu_mode() != LEMU_MODE_OFF;
}

const char *sysconf_lemu_mode_name(void) {
    int m = sysconf_lemu_mode();
    if (m == LEMU_MODE_FULL) return "full";
    if (m == LEMU_MODE_SANDBOX) return "sandbox";
    return "off";
}

int sysconf_lemu_has_password(void) {
    char v[64]; sysconf_get(SYSCONF_LEMU_PASS, v, sizeof(v));
    return v[0] != 0;
}

int sysconf_lemu_check_password(const char *password) {
    char v[64], h[17];
    sysconf_get(SYSCONF_LEMU_PASS, v, sizeof(v));
    if (v[0] == 0) return 0;
    if (!password) password = "";
    hash_hex(password, h);
    return same(v, h);
}

int sysconf_lemu_set_password(const char *password) {
    char h[17];
    if (!password || !password[0]) return -1;
    hash_hex(password, h);
    return sysconf_set(SYSCONF_LEMU_PASS, h);
}

int sysconf_lemu_set_mode(int mode, const char *password) {
    if (mode == LEMU_MODE_FULL) return sysconf_set(SYSCONF_LEMU_SANDBOX, "full");
    if (mode == LEMU_MODE_SANDBOX) return sysconf_set(SYSCONF_LEMU_SANDBOX, "sandbox");
    /* disabling requires password */
    if (!sysconf_lemu_has_password()) {
        if (!password || !password[0]) return -1;
        if (sysconf_lemu_set_password(password) != 0) return -1;
    } else {
        if (!sysconf_lemu_check_password(password)) return -1;
    }
    return sysconf_set(SYSCONF_LEMU_SANDBOX, "off");
}

int sysconf_lemu_set_sandbox(int on, const char *password) {
    return sysconf_lemu_set_mode(on ? LEMU_MODE_FULL : LEMU_MODE_OFF, password);
}

const char *sysconf_lemu_root(void) {
    return sysconf_lemu_sandbox() ? "/LAYERS/LEMU" : "/";
}
