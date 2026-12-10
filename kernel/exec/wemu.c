#include "wemu.h"
#include "../apps/app.h"
#include "../gui/wm.h"
#include "../lib/gfx/gfx.h"
#include "../gui/icons.h"
#include "../kernel.h"
#include "../lib/console/fbcon.h"
#include "../lib/libc/string.h"
#include "../fs/fat32.h"
#include "../lib/fsbrowse/fsbrowse.h"
#include "../mem/heap.h"
#include "../sched/thread.h"
#include "../hw/kbd.h"
#include "self.h"
#include "../cpu/pit.h"

extern void self_call_ring0(void *entry, void *stack_top);

extern Fat32 *g_root_fs;

static volatile int g_wemu_running = 0;
int wemu_is_running(void) { return g_wemu_running; }

static void dbg(const char *s) { fbcon_dbg(s); }
static void dbgn(UINT64 v) {
    char b[24]; int n = 0;
    if (!v) b[n++] = '0';
    while (v) { b[n++] = (char)('0' + v % 10); v /= 10; }
    char o[24]; int k = 0;
    while (n) o[k++] = b[--n];
    o[k] = 0;
    fbcon_dbg(o);
}
static void dbgh(UINT64 v) {
    static const char H[] = "0123456789abcdef";
    char b[20]; int n = 0;
    if (!v) b[n++] = '0';
    while (v) { b[n++] = H[v & 0xF]; v >>= 4; }
    char o[20]; int k = 0;
    while (n) o[k++] = b[--n];
    o[k] = 0;
    fbcon_dbg(o);
}

/* ---- Win32 types (64-bit) ---- */
typedef UINT32 DWORD;
typedef UINT64 QWORD;
typedef UINT64 ULONG_PTR;
typedef UINTN  SIZE_T;
typedef void  *HANDLE;
/* ---- Win32 file APIs over FAT32 ---- */
#define WEMU_FILE_MAX 8
typedef struct {
    int used; int is_write;
    char *data; UINT32 size; UINT32 cap; UINT32 pos;
    UINT32 dir; char leaf[FAT32_NAME_MAX];
    int dirty;
} WemuFile;
static WemuFile g_files[WEMU_FILE_MAX];
#define WEMU_FHANDLE(idx) ((HANDLE)(UINTN)(0x100 + (idx)))
#define WEMU_FINDEX(h)   ((int)((UINTN)(h) - 0x100))

static int wemu_is_file(HANDLE h) { int i = WEMU_FINDEX(h); return i >= 0 && i < WEMU_FILE_MAX && g_files[i].used; }
static int wemu_file_flush(WemuFile *f) {
    if (!f || !f->used || !f->is_write || !f->dirty) return 0;
    if (g_root_fs) {
        fat32_delete(g_root_fs, f->dir, f->leaf);
        fat32_write_file(g_root_fs, f->dir, f->leaf, f->data ? f->data : (const void*)"", f->size);
    }
    f->dirty = 0;
    return 0;
}


static void wemu_winpath(const char *in, char *out, int max) {
    if (!in) { out[0]=0; return; }
    int i = 0, k = 0;
    if (in[0] && in[1] == ':') i = 2;         /* strip drive letter */
    while (in[i] && k < max - 1) {
        char c = in[i++];
        if (c == '\\') c = '/';
        out[k++] = c;
    }
    out[k] = 0;
}
typedef void  *LPVOID;
typedef const char *LPCSTR;
typedef char  *LPSTR;
typedef int    BOOL;
typedef UINT32 UINT;
typedef UINT64 ULONGLONG;

#define WIN_TRUE  1
#define WIN_FALSE 0
#define INVALID_HANDLE_VALUE ((HANDLE)(UINTN)-1)

/* Std handles as returned by GetStdHandle(). */
#define WSTD_IN   1
#define WSTD_OUT  2
#define WSTD_ERR  3

/* ---- process ---- */
static void win_ExitProcess(UINT code) {
    UINT64 ret = (UINT64)(UINTN)__builtin_return_address(0);
    dbg("wemu: ExitProcess code="); dbgn(code);
    dbg(" from="); dbgh(ret);
    /* mingw's exit path calls ExitProcess with an undocumented pointer in
     * ECX on some builds; only trust the low 16 bits as a status. */
    UINT c = code & 0xFFFF;
    if (c) { dbg(" (low16="); dbgn(c); dbg(")"); }
    dbg("\n");
    g_wemu_running = 0;
    thread_exit();
}
static void win_ExitThread(UINT code) {
    (void)code;
    g_wemu_running = 0;
    thread_exit();
}
static DWORD g_last_error = 0;
static DWORD win_GetLastError(void) { return g_last_error; }
static void  win_SetLastError(DWORD e) { g_last_error = e; }

/* ---- console ---- */
static HANDLE win_GetStdHandle(DWORD n) {
    if (n == (DWORD)-10) return (HANDLE)(UINTN)WSTD_IN;
    if (n == (DWORD)-11) return (HANDLE)(UINTN)WSTD_OUT;
    if (n == (DWORD)-12) return (HANDLE)(UINTN)WSTD_ERR;
    return INVALID_HANDLE_VALUE;
}

static BOOL win_WriteFile(HANDLE h, const void *buf, DWORD len, DWORD *written, void *ov) {
    (void)ov;
    if (written) *written = 0;
    if (!buf || len == 0) return WIN_TRUE;
    UINTN hn = (UINTN)h;
    if (wemu_is_file(h)) {
        WemuFile *f = &g_files[WEMU_FINDEX(h)];
        if (!f->is_write) { g_last_error = 5; return WIN_FALSE; }
        if (len == 0) return WIN_TRUE;
        if (!buf) return WIN_FALSE;
        UINT32 need = f->pos + len;
        if (need > f->cap) {
            UINT32 ncap = f->cap ? f->cap : 512;
            while (ncap < need) ncap *= 2;
            char *nd = (char *)kmalloc(ncap);
            if (!nd) return WIN_FALSE;
            for (UINT32 i = 0; i < f->size; i++) nd[i] = f->data[i];
            if (f->data) kfree(f->data);
            f->data = nd; f->cap = ncap;
        }
        for (DWORD i = 0; i < len; i++) f->data[f->pos + i] = ((const char*)buf)[i];
        f->pos += len;
        if (f->pos > f->size) f->size = f->pos;
        f->dirty = 1;
        if (written) *written = len;
        return WIN_TRUE;
    }
    if (hn == WSTD_OUT || hn == WSTD_ERR) {
        if (len > 32768) len = 32768;          /* clamp a bad length */
        const char *p = (const char *)buf;
        for (DWORD i = 0; i < len; i++) fbcon_putc(p[i]);
        fbcon_flush();
        if (written) *written = len;
        return WIN_TRUE;
    }
    g_last_error = 6;                          /* ERROR_INVALID_HANDLE */
    return WIN_FALSE;
}

static BOOL win_ReadFile(HANDLE h, void *buf, DWORD len, DWORD *read, void *ov) {
    (void)ov;
    if (read) *read = 0;
    if (wemu_is_file(h)) {
        WemuFile *f = &g_files[WEMU_FINDEX(h)];
        if (f->is_write) { g_last_error = 5; return WIN_FALSE; }
        if (!buf) return WIN_FALSE;
        UINT32 avail = f->size > f->pos ? f->size - f->pos : 0;
        DWORD take = len < avail ? len : avail;
        for (DWORD i = 0; i < take; i++) ((char*)buf)[i] = f->data[f->pos + i];
        f->pos += take;
        if (read) *read = take;
        return WIN_TRUE;
    }
    if ((UINTN)h != WSTD_IN) { g_last_error = 6; return WIN_FALSE; }
    char *dst = (char *)buf;
    DWORD n = 0;
    while (n < len) {
        EFI_INPUT_KEY k;
        if (!kbd_read_key(&k)) { thread_yield(); continue; }
        char c = (char)k.UnicodeChar;
        if (c == '\r') { dst[n++] = '\n'; fbcon_putc('\n'); break; }
        if (c == 8) { if (n) { n--; fbcon_putc(8); } continue; }
        if (c >= 32 && c < 127) { dst[n++] = c; fbcon_putc(c); }
    }
    fbcon_flush();
    if (read) *read = n;
    return WIN_TRUE;
}

static BOOL win_WriteConsoleA(HANDLE h, const void *buf, DWORD len, DWORD *written, void *reserved) {
    (void)reserved;
    return win_WriteFile(h, buf, len, written, 0);
}
static BOOL win_ReadConsoleA(HANDLE h, void *buf, DWORD len, DWORD *read, void *reserved) {
    (void)reserved;
    return win_ReadFile(h, buf, len, read, 0);
}

/* ---- time ---- */
static DWORD win_GetTickCount(void) { return (DWORD)(pit_ticks() * 10); }
static ULONGLONG win_GetTickCount64(void) { return pit_ticks() * 10; }
static void win_Sleep(DWORD ms) { thread_sleep_ms(ms > 60000 ? 60000 : ms); }

/* ---- memory ---- */
static HANDLE win_GetProcessHeap(void) { return (HANDLE)(UINTN)1; }
static HANDLE win_HeapCreate(DWORD fl, SIZE_T init, SIZE_T max) { (void)fl; (void)init; (void)max; return (HANDLE)(UINTN)1; }
static LPVOID win_HeapAlloc(HANDLE h, DWORD fl, SIZE_T sz) { (void)h; (void)fl; return kmalloc(sz ? sz : 1); }
static BOOL   win_HeapFree(HANDLE h, DWORD fl, LPVOID p) { (void)h; (void)fl; if (p) kfree(p); return WIN_TRUE; }
static LPVOID win_VirtualAlloc(LPVOID addr, SIZE_T sz, DWORD type, DWORD prot) {
    (void)addr; (void)type; (void)prot;
    return kmalloc(sz ? sz : 1);
}
static BOOL win_VirtualFree(LPVOID addr, SIZE_T sz, DWORD type) {
    (void)sz; (void)type;
    if (addr) kfree(addr);
    return WIN_TRUE;
}

/* ---- module / symbol ---- */
extern UINT64 g_wemu_image_base;
static HANDLE win_GetModuleHandleA(LPCSTR name) {
    if (!name) return (HANDLE)(UINTN)g_wemu_image_base;
    const char *n = name;
    if ((n[0]=='k'||n[0]=='K') && (n[1]=='e'||n[1]=='E')) return (HANDLE)(UINTN)g_wemu_image_base;
    if ((n[0]=='m'||n[0]=='M') && (n[1]=='s'||n[1]=='S')) return (HANDLE)(UINTN)g_wemu_image_base;
    if ((n[0]=='u'||n[0]=='U') && (n[1]=='s'||n[1]=='S')) return (HANDLE)(UINTN)g_wemu_image_base;
    return (HANDLE)(UINTN)g_wemu_image_base;
}
static HANDLE win_LoadLibraryA(LPCSTR name) { return win_GetModuleHandleA(name); }
static void *wemu_api_find(const char *name);

static void *win_GetProcAddress(HANDLE mod, LPCSTR name) {
    (void)mod;
    if (!name) return 0;
    /* ordinal imports are not supported */
    if ((UINTN)name < 0x10000) return 0;
    return wemu_api_find(name);
}

/* ---- strings / misc ---- */
static int win_lstrlenA(LPCSTR s) { int n = 0; if (!s) return 0; while (s[n]) n++; return n; }
static void win_OutputDebugStringA(LPCSTR s) { if (s) { fbcon_dbg(s); fbcon_dbg("\n"); } }
static int win_MessageBoxA(void *h, LPCSTR text, LPCSTR cap, UINT type) {
    (void)h; (void)type;
    fbcon_puts("[wemu message] "); if (cap) { fbcon_puts(cap); fbcon_puts(": "); } fbcon_puts(text ? text : ""); fbcon_puts("\n");
    fbcon_flush();
    return 1;                                  /* IDOK */
}
static int win_MessageBoxW(void *h, const void *text, const void *cap, UINT type) {
    (void)h; (void)text; (void)cap; (void)type; return 1;
}
static LPCSTR win_GetCommandLineA(void);
static char g_cmdline[512] = "program.exe";
static LPCSTR win_GetCommandLineA(void) { return g_cmdline; }

static DWORD win_GetEnvironmentVariableA(LPCSTR name, LPSTR buf, DWORD sz) {
    const char *val = 0;
    if (name && (name[0]=='P'||name[0]=='p') && (name[1]=='A'||name[1]=='a')) val = "C:\\WINDOWS\\system32;C:\\WINDOWS";
    else if (name && (name[0]=='T'||name[0]=='t') && (name[1]=='E'||name[1]=='e')) val = "C:\\WINDOWS\\TEMP";
    if (!val) return 0;
    int n = 0; while (val[n]) n++;
    if ((DWORD)n + 1 > sz) return (DWORD)n + 1;
    for (int i = 0; i <= n; i++) buf[i] = val[i];
    return (DWORD)n;
}

static DWORD win_GetFileAttributesA(LPCSTR name) {
    if (!g_root_fs || !name) return 0xFFFFFFFFu;
    char sp[128]; wemu_winpath(name, sp, sizeof(sp));
    Fat32Entry e;
    if (fsb_resolve(g_root_fs, sp, &(UINT32){0}, (char[FAT32_NAME_MAX]){0}, FAT32_NAME_MAX,
                    (char[128]){0}, 128) != 0) return 0xFFFFFFFFu;
    (void)e;
    return 0x80;   /* FILE_ATTRIBUTE_NORMAL */
}

static HANDLE win_CreateFileA(LPCSTR name, DWORD acc, DWORD share, void *sa, DWORD disp, DWORD fl, HANDLE tmpl) {
    (void)share; (void)sa; (void)fl; (void)tmpl;
    if (!g_root_fs || !name) { g_last_error = 2; return INVALID_HANDLE_VALUE; }
    int slot = -1;
    for (int i = 0; i < WEMU_FILE_MAX; i++) if (!g_files[i].used) { slot = i; break; }
    if (slot < 0) { g_last_error = 4; return INVALID_HANDLE_VALUE; }

    char sp[160]; wemu_winpath(name, sp, sizeof(sp));
    char leaf[FAT32_NAME_MAX]; char dircase[128];
    UINT32 dir = g_root_fs->root_cluster;
    if (fsb_resolve(g_root_fs, sp, &dir, leaf, sizeof(leaf), dircase, sizeof(dircase)) != 0 || !leaf[0]) {
        g_last_error = 2; return INVALID_HANDLE_VALUE;
    }

    int want_write = (acc & 0x40000000u) ? 1 : 0;   /* GENERIC_WRITE (READ|WRITE includes it) */
    int want_read  = (acc & 0x80000000u) || !want_write;           /* GENERIC_READ */
    (void)want_read;

    /* creation dispositions */
    Fat32Entry e; int exists = (fsb_find(g_root_fs, dir, leaf, &e) == 0);
    if (disp == 1 && exists)            { g_last_error = 80; return INVALID_HANDLE_VALUE; } /* CREATE_NEW */
    if (disp == 3 && !exists)           { g_last_error = 2;  return INVALID_HANDLE_VALUE; } /* OPEN_EXISTING */
    if (disp == 5)                       { /* TRUNCATE_EXISTING */ if (exists) fat32_delete(g_root_fs, dir, leaf); exists = 0; }

    WemuFile *f = &g_files[slot];
    f->used = 1; f->is_write = want_write; f->pos = 0; f->size = 0; f->cap = 0; f->dirty = 0;
    f->data = 0; f->dir = dir; f->leaf[0] = 0;
    { int i=0; while (leaf[i] && i < FAT32_NAME_MAX-1) { f->leaf[i]=leaf[i]; i++; } f->leaf[i]=0; }

    if (exists && disp != 2 && disp != 1) {      /* read existing content unless CREATE_ALWAYS / CREATE_NEW */
        UINT32 sz = e.size; if (sz > 4*1024*1024) sz = 4*1024*1024;
        if (sz > 0) {
            char *d = (char *)kmalloc(sz); if (d) {
                UINTN rd = 0;
                if (fat32_read_file(g_root_fs, e.first_cluster, sz, d, sz, &rd) == 0) { f->data=d; f->size=(UINT32)rd; f->cap=sz; }
                else kfree(d);
            }
        }
    } else if (disp == 2) { /* CREATE_ALWAYS */ if (exists) fat32_delete(g_root_fs, dir, leaf); }
    return WEMU_FHANDLE(slot);
}

static BOOL win_CloseHandle(HANDLE h) {
    if (wemu_is_file(h)) {
        WemuFile *f = &g_files[WEMU_FINDEX(h)];
        wemu_file_flush(f);
        if (f->data) kfree(f->data);
        memset(f, 0, sizeof(*f));
        return WIN_TRUE;
    }
    return WIN_TRUE;
}

/* sizes + positioning */
static DWORD win_GetFileSize(HANDLE h, DWORD *hi) { if (hi) *hi = 0; if (!wemu_is_file(h)) return 0xFFFFFFFFu; return g_files[WEMU_FINDEX(h)].size; }
static DWORD win_SetFilePointer(HANDLE h, INT32 lo, INT32 *hi, DWORD method) {
    if (!wemu_is_file(h)) return 0xFFFFFFFFu;
    WemuFile *f = &g_files[WEMU_FINDEX(h)];
    long long base = 0;
    if (method == 1) base = f->pos; else if (method == 2) base = f->size;
    long long np = base + lo;
    if (np < 0) np = 0;
    f->pos = (UINT32)np;
    if (hi) *hi = 0;
    return f->pos;
}
static BOOL win_DeleteFileA(LPCSTR name) {
    if (!g_root_fs || !name) return WIN_FALSE;
    char sp[160]; wemu_winpath(name, sp, sizeof(sp));
    char leaf[FAT32_NAME_MAX]; char dircase[128]; UINT32 dir = g_root_fs->root_cluster;
    if (fsb_resolve(g_root_fs, sp, &dir, leaf, sizeof(leaf), dircase, sizeof(dircase)) != 0) return WIN_FALSE;
    if (fat32_delete(g_root_fs, dir, leaf) != 0) { g_last_error = 2; return WIN_FALSE; }
    return WIN_TRUE;
}
static DWORD win_GetCurrentDirectoryA(DWORD sz, LPSTR buf) {
    const char *d = "/";
    DWORD n = 0; while (d[n]) n++;
    if (n + 1 > sz) return n + 1;
    for (DWORD i = 0; i <= n; i++) buf[i] = d[i];
    return n;
}
static BOOL win_SetCurrentDirectoryA(LPCSTR name) { (void)name; return WIN_TRUE; }
static BOOL win_CreateDirectoryA(LPCSTR name, void *sa) {
    (void)sa; if (!g_root_fs || !name) return WIN_FALSE;
    char sp[160]; wemu_winpath(name, sp, sizeof(sp));
    char leaf[FAT32_NAME_MAX]; char dircase[128]; UINT32 dir = g_root_fs->root_cluster;
    if (fsb_resolve(g_root_fs, sp, &dir, leaf, sizeof(leaf), dircase, sizeof(dircase)) != 0) return WIN_FALSE;
    return fat32_mkdir(g_root_fs, dir, leaf) == 0 ? WIN_TRUE : WIN_FALSE;
}
/* directory listing */
typedef struct { char name[64]; DWORD size; int is_dir; } WemuFindData;
#define WEMU_FIND_MAX 4
static struct { int used; int n; int i; Fat32Entry e[64]; } g_finds[WEMU_FIND_MAX];
static BOOL win_FindNextFileA(HANDLE h, void *data);
static HANDLE win_FindFirstFileA(LPCSTR name, void *data) {
    if (!g_root_fs || !name || !data) return INVALID_HANDLE_VALUE;
    char sp[160]; wemu_winpath(name, sp, sizeof(sp));
    /* strip wildcards */
    int sl = 0; while (sp[sl]) sl++;
    while (sl > 0 && sp[sl-1] != '/') sl--;
    if (sl > 0) sp[sl-1] = 0; else sp[sl] = 0;
    char leaf[FAT32_NAME_MAX]; char dircase[128]; UINT32 dir = g_root_fs->root_cluster;
    if (fsb_resolve(g_root_fs, sp[0]?sp:".", &dir, leaf, sizeof(leaf), dircase, sizeof(dircase)) != 0) dir = g_root_fs->root_cluster;
    int slot=-1; for (int i=0;i<WEMU_FIND_MAX;i++) if(!g_finds[i].used){slot=i;break;}
    if (slot<0) return INVALID_HANDLE_VALUE;
    g_finds[slot].n = fat32_list(g_root_fs, dir, g_finds[slot].e, 64);
    g_finds[slot].i = 0; g_finds[slot].used = 1;
    return win_FindNextFileA(WEMU_FHANDLE(slot), data) ? WEMU_FHANDLE(slot) : INVALID_HANDLE_VALUE;
}
static BOOL win_FindNextFileA(HANDLE h, void *data) {
    int slot = WEMU_FINDEX(h);
    if (!data || slot < 0 || slot >= WEMU_FIND_MAX || !g_finds[slot].used) return WIN_FALSE;
    while (g_finds[slot].i < g_finds[slot].n) {
        Fat32Entry *e = &g_finds[slot].e[g_finds[slot].i++];
        const char *nm = e->name;
        if (nm[0]=='.' && (nm[1]==0 || (nm[1]=='.' && nm[2]==0))) continue;
        UINT8 *d = (UINT8*)data;
        for (int z = 0; z < 44; z++) d[z] = 0;
        int isdir = (e->attr & 0x10) ? 1 : 0;
        *(DWORD*)(d + 0)  = isdir ? 0x10u : 0x80u;      /* dwFileAttributes */
        *(DWORD*)(d + 28) = 0;                            /* nFileSizeHigh   */
        *(DWORD*)(d + 32) = e->size;                      /* nFileSizeLow    */
        int k = 0; while (nm[k] && k < 259) { d[44 + k] = (UINT8)nm[k]; k++; }
        d[44 + k] = 0;
        return WIN_TRUE;
    }
    return WIN_FALSE;
}
static BOOL win_FindClose(HANDLE h) { int i=WEMU_FINDEX(h); if(i>=0&&i<WEMU_FIND_MAX) g_finds[i].used=0; return WIN_TRUE; }

/* ---- CRT helpers (argv/environ/stdio/string) ---- */
static int   g_argc = 1;
static char *g_argv_storage[32];
static char **g_argv = g_argv_storage;
static char *g_environ[2] = {0, 0};
static int   g_commode = 0, g_fmode = 0;
static int   g_iob[3 * 8];   /* opaque FILE-like objects: index by stream */

static int  *wemu_p_argc(void)   { dbg("wemu: p_argc\n"); return &g_argc; }
static char ***wemu_p_argv(void)  { dbg("wemu: p_argv\n"); return &g_argv; }
static char ***wemu_p_environ(void) { char **p = &g_environ[0]; return (char ***)p; }
static int  *wemu_p_int(void)    { return &g_commode; }
static void *wemu_iob(int idx)  { dbg("wemu: iob\n");
    if (idx < 0 || idx > 2) idx = 0;
    return &g_iob[idx * 8];
}

/* split command line into argv (quotes handled) */
static void wemu_parse_cmdline(void) {
    g_argv[0] = g_cmdline;
    g_argc = 1;
    char *p = g_cmdline;
    int in_q = 0;
    /* skip program name */
    while (*p && (*p != ' ' || in_q)) {
        if (*p == '"') in_q = !in_q;
        p++;
    }
    while (*p && g_argc < 32) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        g_argv[g_argc++] = p;
        in_q = 0;
        char *out = p;
        while (*p && (*p != ' ' || in_q)) {
            if (*p == '"') { in_q = !in_q; p++; continue; }
            *out++ = *p++;
        }
        *out = 0;
        if (!*p) break;
        p++;
    }
    g_environ[0] = 0;
}

static int wemu_init_ok(void) { return 0; }   /* CRT: 0 = success */

/* run the C initializer arrays in the PE */
static void wemu_initterm(void **begin, void **end) {
    for (; begin && begin < end; begin++) {
        void (*fn)(void) = (void (*)(void))*begin;
        if (fn) fn();
    }
}
static int wemu_initterm_e(void **begin, void **end) {
    for (; begin && begin < end; begin++) {
        int (*fn)(void) = (int (*)(void))*begin;
        if (fn) { int r = fn(); if (r) return r; }
    }
    return 0;
}

static int wemu_seh(void *rec, void *frame, void *ctx, void *disp) {
    (void)rec; (void)frame; (void)ctx; (void)disp;
    dbg("wemu: SEH handler called\n");
    return 0;   /* ExceptionContinueSearch */
}

static void *wemu_malloc(SIZE_T sz) { return kmalloc(sz ? sz : 1); }
static void wemu_free(void *p) { if (p) kfree(p); }

static void *wemu_calloc(SIZE_T n, SIZE_T sz) {
    SIZE_T total = n * sz;
    void *p = kmalloc(total ? total : 1);
    if (p) { for (SIZE_T i = 0; i < total; i++) ((char*)p)[i] = 0; }
    return p;
}
static int wemu_strncmp(const char *a, const char *b, SIZE_T n) {
    for (SIZE_T i = 0; i < n; i++) {
        unsigned char ca = (unsigned char)a[i], cb = (unsigned char)b[i];
        if (ca != cb) return (int)ca - (int)cb;
        if (!ca) return 0;
    }
    return 0;
}
static void *wemu_memcpy(void *dst, const void *src, SIZE_T n) {
    char *d = (char*)dst; const char *s = (const char*)src;
    for (SIZE_T i = 0; i < n; i++) d[i] = s[i];
    return dst;
}
static void *wemu_memset(void *dst, int c, SIZE_T n) {
    char *d = (char*)dst;
    for (SIZE_T i = 0; i < n; i++) d[i] = (char)c;
    return dst;
}

static void wemu_puts(const char *s) {
    if (!s) return;
    char buf[8]; int n = 0;
    while (*s) buf[n++] = *s++;
    buf[n++] = '\n';
    DWORD w = 0;
    win_WriteFile((HANDLE)(UINTN)WSTD_OUT, buf, n, &w, 0);
}

/* minimal printf: %s %c %d %u %x %X %p %%; width/precision ignored */
/* UCRT signature: __stdio_common_vfprintf(options, stream, fmt, locale, args) */
static void wemu_vfprintf(UINT64 options, void *file, const char *fmt, void *loc, void *args) {
    (void)options; (void)file; (void)loc;
    if (!fmt) return;
    /* mingw's va_list for __stdio_common_vfprintf is a flat array of the
     * register-saved varargs (R8, R9, ...), not MSVC's gp_offset struct. */
    UINT64 *ap = (UINT64 *)args;
    #define WEMU_ARG() (*ap++)
    char out[2048]; int on = 0;
    while (*fmt && on < (int)sizeof(out) - 32) {
        if (*fmt != '%') { out[on++] = *fmt++; continue; }
        fmt++;
        if (*fmt == '%') { out[on++] = '%'; fmt++; continue; }
        int neg = 0;
        if (*fmt == '-') { neg = 1; fmt++; }
        /* skip width/precision digits and dots */
        while (*fmt >= '0' && *fmt <= '9') fmt++;
        if (*fmt == '.') { fmt++; while (*fmt >= '0' && *fmt <= '9') fmt++; }
        char spec = *fmt ? *fmt : 0;
        if (spec == 'l' || spec == 'h') { fmt++; spec = *fmt ? *fmt : 0; }
        UINT64 v = 0;
        if (spec) { v = WEMU_ARG(); }
        switch (spec) {
        case 's': {
            const char *s = (const char *)(UINTN)v;
            if (!s) s = "(null)";
            while (*s && on < (int)sizeof(out) - 2) out[on++] = *s++;
            break;
        }
        case 'c': out[on++] = (char)v; break;
        case 'd': case 'i': {
            INT64 sv = (INT64)v;
            if (sv < 0) { out[on++] = '-'; sv = -sv; }
            char b[24]; int bn = 0;
            if (!sv) b[bn++] = '0';
            while (sv) { b[bn++] = (char)('0' + sv % 10); sv /= 10; }
            while (bn) out[on++] = b[--bn];
            break;
        }
        case 'u': {
            char b[24]; int bn = 0;
            UINT64 uv = v;
            if (!uv) b[bn++] = '0';
            while (uv) { b[bn++] = (char)('0' + uv % 10); uv /= 10; }
            while (bn) out[on++] = b[--bn];
            break;
        }
        case 'x': case 'X': {
            const char *H = spec == 'x' ? "0123456789abcdef" : "0123456789ABCDEF";
            char b[24]; int bn = 0;
            UINT64 uv = v;
            if (!uv) b[bn++] = '0';
            while (uv) { b[bn++] = H[uv & 0xF]; uv >>= 4; }
            while (bn) out[on++] = b[--bn];
            break;
        }
        case 'p': {
            const char *H = "0123456789abcdef";
            out[on++] = '0'; out[on++] = 'x';
            char b[24]; int bn = 0;
            UINT64 uv = v;
            if (!uv) b[bn++] = '0';
            while (uv) { b[bn++] = H[uv & 0xF]; uv >>= 4; }
            while (bn) out[on++] = b[--bn];
            break;
        }
        default: out[on++] = '%'; if (spec) out[on++] = spec; break;
        }
        if (spec) fmt++;
        (void)neg;
    }
    if (on > 0) {
        DWORD w = 0;
        win_WriteFile((HANDLE)(UINTN)WSTD_OUT, out, (DWORD)on, &w, 0);
    }
}
static void wemu_printf(const char *fmt, ...) {
    /* varargs in the Microsoft x64 ABI arrive in registers; the CRT calls
     * __stdio_common_vfprintf directly, so this is only a direct-call path. */
    wemu_vfprintf(0, 0, fmt, 0, (void *)((char *)&fmt + 8));
}

static BOOL wemu_virtualprotect(LPVOID addr, SIZE_T sz, DWORD fl, DWORD *old) {
    (void)addr; (void)sz; (void)fl;
    if (old) *old = 0x40;   /* PAGE_EXECUTE_READWRITE */
    return WIN_TRUE;
}
static SIZE_T wemu_virtualquery(const void *addr, void *info, SIZE_T sz) {
    (void)addr;
    if (info && sz >= 48) { for (SIZE_T i = 0; i < sz; i++) ((char*)info)[i] = 0; }
    return sz;
}

/* forward declarations for WEmu GUI */
static BOOL win_RegisterClassA(const void*);
static HANDLE win_CreateWindowA(LPCSTR,LPCSTR,DWORD,int,int,int,int,HANDLE,HANDLE,HANDLE,void*);
static HANDLE win_CreateWindowExA(DWORD,LPCSTR,LPCSTR,DWORD,int,int,int,int,HANDLE,HANDLE,HANDLE,void*);
static int win_ShowWindow(HANDLE,int);
static BOOL win_UpdateWindow(HANDLE);
static BOOL win_DestroyWindow(HANDLE);
static BOOL win_SetWindowTextA(HANDLE,LPCSTR);
static BOOL win_GetClientRect(HANDLE,void*);
static BOOL win_MoveWindow(HANDLE,int,int,int,int,BOOL);
static BOOL win_InvalidateRect(HANDLE,const void*,BOOL);
static UINTN win_DefWindowProcA(HANDLE,UINT,UINTN,UINTN);
static BOOL win_GetMessageA(void*,HANDLE,UINT,UINT);
static BOOL win_PeekMessageA(void*,HANDLE,UINT,UINT,UINT);
static BOOL win_TranslateMessage(const void*);
static UINTN win_DispatchMessageA(const void*);
static void win_PostQuitMessage(int);
static HANDLE win_GetDC(HANDLE);
static int win_ReleaseDC(HANDLE,HANDLE);
static BOOL win_FillRect(HANDLE,const int*,HANDLE);
static BOOL win_TextOutA(HANDLE,int,int,LPCSTR,int);
static BOOL win_DrawTextA(HANDLE,LPCSTR,int,void*,UINT);

/* ---- the import table ---- */
typedef struct { const char *dll; const char *name; void (*fn)(void); } WemuApi;

#define A(dll, nm, f) { dll, nm, (void (*)(void))(f) }

static const WemuApi g_api[] = {
    A("kernel32.dll", "ExitProcess",        win_ExitProcess),
    A("kernel32.dll", "ExitThread",         win_ExitThread),
    A("kernel32.dll", "GetLastError",       win_GetLastError),
    A("kernel32.dll", "SetLastError",       win_SetLastError),
    A("kernel32.dll", "GetStdHandle",       win_GetStdHandle),
    A("kernel32.dll", "WriteFile",          win_WriteFile),
    A("kernel32.dll", "ReadFile",           win_ReadFile),
    A("kernel32.dll", "WriteConsoleA",      win_WriteConsoleA),
    A("kernel32.dll", "ReadConsoleA",       win_ReadConsoleA),
    A("kernel32.dll", "GetTickCount",       win_GetTickCount),
    A("kernel32.dll", "GetTickCount64",     win_GetTickCount64),
    A("kernel32.dll", "Sleep",              win_Sleep),
    A("kernel32.dll", "GetProcessHeap",     win_GetProcessHeap),
    A("kernel32.dll", "HeapCreate",         win_HeapCreate),
    A("kernel32.dll", "HeapAlloc",          win_HeapAlloc),
    A("kernel32.dll", "HeapFree",           win_HeapFree),
    A("kernel32.dll", "VirtualAlloc",       win_VirtualAlloc),
    A("kernel32.dll", "VirtualFree",        win_VirtualFree),
    A("kernel32.dll", "GetModuleHandleA",   win_GetModuleHandleA),
    A("kernel32.dll", "LoadLibraryA",       win_LoadLibraryA),
    A("kernel32.dll", "GetProcAddress",     win_GetProcAddress),
    A("kernel32.dll", "GetCommandLineA",    win_GetCommandLineA),
    A("kernel32.dll", "GetEnvironmentVariableA", win_GetEnvironmentVariableA),
    A("kernel32.dll", "OutputDebugStringA", win_OutputDebugStringA),
    A("kernel32.dll", "lstrlenA",           win_lstrlenA),
    A("kernel32.dll", "CloseHandle",        win_CloseHandle),
    A("kernel32.dll", "GetFileSize",           win_GetFileSize),
    A("kernel32.dll", "SetFilePointer",        win_SetFilePointer),
    A("kernel32.dll", "DeleteFileA",           win_DeleteFileA),
    A("kernel32.dll", "GetCurrentDirectoryA",  win_GetCurrentDirectoryA),
    A("kernel32.dll", "SetCurrentDirectoryA",  win_SetCurrentDirectoryA),
    A("kernel32.dll", "CreateDirectoryA",      win_CreateDirectoryA),
    A("kernel32.dll", "FindFirstFileA",        win_FindFirstFileA),
    A("kernel32.dll", "FindNextFileA",         win_FindNextFileA),
    A("kernel32.dll", "FindClose",             win_FindClose),
    /* basic GUI */
    A("user32.dll",   "RegisterClassA",        win_RegisterClassA),
    A("user32.dll",   "CreateWindowA",         win_CreateWindowA),
    A("user32.dll",   "CreateWindowExA",       win_CreateWindowExA),
    A("user32.dll",   "ShowWindow",            win_ShowWindow),
    A("user32.dll",   "UpdateWindow",          win_UpdateWindow),
    A("user32.dll",   "DestroyWindow",         win_DestroyWindow),
    A("user32.dll",   "SetWindowTextA",        win_SetWindowTextA),
    A("user32.dll",   "GetClientRect",         win_GetClientRect),
    A("user32.dll",   "MoveWindow",            win_MoveWindow),
    A("user32.dll",   "InvalidateRect",        win_InvalidateRect),
    A("user32.dll",   "DefWindowProcA",        win_DefWindowProcA),
    A("user32.dll",   "GetMessageA",           win_GetMessageA),
    A("user32.dll",   "PeekMessageA",          win_PeekMessageA),
    A("user32.dll",   "TranslateMessage",      win_TranslateMessage),
    A("user32.dll",   "DispatchMessageA",      win_DispatchMessageA),
    A("user32.dll",   "PostQuitMessage",       win_PostQuitMessage),
    A("user32.dll",   "GetDC",                 win_GetDC),
    A("user32.dll",   "ReleaseDC",             win_ReleaseDC),
    A("user32.dll",   "FillRect",              win_FillRect),
    A("user32.dll",   "TextOutA",              win_TextOutA),
    A("user32.dll",   "DrawTextA",             win_DrawTextA),
    A("kernel32.dll", "CreateFileA",        win_CreateFileA),
    A("kernel32.dll", "GetFileAttributesA", win_GetFileAttributesA),
    A("kernel32.dll", "GetCurrentProcess",  win_GetProcessHeap),
    A("kernel32.dll", "GetCurrentProcessId", win_GetTickCount),
    A("kernel32.dll", "GetCurrentThreadId", win_GetTickCount),
    A("kernel32.dll", "InitializeCriticalSection", win_CloseHandle),
    A("kernel32.dll", "EnterCriticalSection",      win_CloseHandle),
    A("kernel32.dll", "LeaveCriticalSection",      win_CloseHandle),
    A("kernel32.dll", "DeleteCriticalSection",     win_CloseHandle),
    A("user32.dll",   "MessageBoxA",        win_MessageBoxA),
    A("user32.dll",   "MessageBoxW",        win_MessageBoxW),
    /* CRT (the api-ms-win-* forwarders are resolved by name, not by DLL) */
    A("msvcrt.dll", "_set_app_type",            (void*)wemu_init_ok),
    A("msvcrt.dll", "_configure_narrow_argv",   (void*)wemu_init_ok),
    A("msvcrt.dll", "_initialize_narrow_environment", (void*)wemu_init_ok),
    A("msvcrt.dll", "__p___argc",               (void*)wemu_p_argc),
    A("msvcrt.dll", "__p___argv",               (void*)wemu_p_argv),
    A("msvcrt.dll", "__p__environ",             (void*)wemu_p_environ),
    A("msvcrt.dll", "_initterm",                (void*)wemu_initterm),
    A("msvcrt.dll", "_initterm_e",              (void*)wemu_initterm_e),
    A("msvcrt.dll", "_crt_atexit",              (void*)wemu_init_ok),
    A("msvcrt.dll", "atexit",                   (void*)win_CloseHandle),
    A("msvcrt.dll", "_set_invalid_parameter_handler", (void*)win_SetLastError),
    A("msvcrt.dll", "_set_new_mode",            (void*)win_SetLastError),
    A("msvcrt.dll", "_configthreadlocale",      (void*)wemu_init_ok),
    A("msvcrt.dll", "__setusermatherr",         (void*)wemu_init_ok),
    A("msvcrt.dll", "signal",                   (void*)win_CloseHandle),
    A("msvcrt.dll", "abort",                    (void*)win_ExitProcess),
    A("msvcrt.dll", "exit",                     (void*)win_ExitProcess),
    A("msvcrt.dll", "_exit",                    (void*)win_ExitProcess),
    A("msvcrt.dll", "_cexit",                   (void*)win_CloseHandle),
    A("msvcrt.dll", "malloc",                   (void*)wemu_malloc),
    A("msvcrt.dll", "calloc",                   (void*)wemu_calloc),
    A("msvcrt.dll", "free",                     (void*)wemu_free),
    A("msvcrt.dll", "strlen",                   (void*)win_lstrlenA),
    A("msvcrt.dll", "strncmp",                  (void*)wemu_strncmp),
    A("msvcrt.dll", "memcpy",                   (void*)wemu_memcpy),
    A("msvcrt.dll", "memset",                   (void*)wemu_memset),
    A("msvcrt.dll", "puts",                     (void*)wemu_puts),
    A("msvcrt.dll", "printf",                   (void*)wemu_printf),
    A("msvcrt.dll", "__stdio_common_vfprintf",  (void*)wemu_vfprintf),
    A("msvcrt.dll", "__acrt_iob_func",          (void*)wemu_iob),
    A("msvcrt.dll", "__p__commode",             (void*)wemu_p_int),
    A("msvcrt.dll", "__p__fmode",               (void*)wemu_p_int),
    A("msvcrt.dll", "fflush",                   (void*)win_CloseHandle),
    A("msvcrt.dll", "setvbuf",                  (void*)win_CloseHandle),
    A("msvcrt.dll", "__C_specific_handler",     (void*)wemu_seh),
    /* more kernel32 */
    A("kernel32.dll", "FreeLibrary",            (void*)win_CloseHandle),
    A("kernel32.dll", "SetUnhandledExceptionFilter", (void*)wemu_init_ok),
    A("kernel32.dll", "TlsGetValue",            (void*)win_CloseHandle),
    A("kernel32.dll", "VirtualProtect",         (void*)wemu_virtualprotect),
    A("kernel32.dll", "VirtualQuery",           (void*)wemu_virtualquery),
};
#define WEMU_API_N (sizeof(g_api)/sizeof(g_api[0]))

static int ci_eq(const char *a, const char *b) {
    while (*a && *b) {
        char ca = *a++, cb = *b++;
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
        if (ca != cb) return 0;
    }
    return *a == 0 && *b == 0;
}

static void *wemu_api_find(const char *name) {
    for (unsigned i = 0; i < WEMU_API_N; i++) {
        if (g_api[i].fn && ci_eq(g_api[i].name, name)) return (void *)g_api[i].fn;
    }
    return 0;
}

/* ---- PE structures ---- */
typedef struct __attribute__((packed)) {
    UINT16 e_magic; UINT16 e_cblp; UINT16 e_cp; UINT16 e_crlc;
    UINT16 e_cparhdr; UINT16 e_minalloc; UINT16 e_maxalloc; UINT16 e_ss;
    UINT16 e_sp; UINT16 e_csum; UINT16 e_ip; UINT16 e_cs;
    UINT16 e_lfarlc; UINT16 e_ovno; UINT16 e_res[4];
    UINT16 e_oemid; UINT16 e_oeminfo; UINT16 e_res2[10];
    UINT32 e_lfanew;
} DosHeader;

typedef struct __attribute__((packed)) {
    UINT16 Machine; UINT16 NumberOfSections;
    UINT32 TimeDateStamp; UINT32 PointerToSymbolTable; UINT32 NumberOfSymbols;
    UINT16 SizeOfOptionalHeader; UINT16 Characteristics;
} FileHeader;

typedef struct __attribute__((packed)) {
    UINT16 Magic; UINT8 MajorLinkerVersion, MinorLinkerVersion;
    UINT32 SizeOfCode, SizeOfInitializedData, SizeOfUninitializedData;
    UINT32 AddressOfEntryPoint, BaseOfCode;
    UINT64 ImageBase;
    UINT32 SectionAlignment, FileAlignment;
    UINT16 MajorOperatingSystemVersion, MinorOperatingSystemVersion;
    UINT16 MajorImageVersion, MinorImageVersion;
    UINT16 MajorSubsystemVersion, MinorSubsystemVersion;
    UINT32 Win32VersionValue;
    UINT32 SizeOfImage, SizeOfHeaders, CheckSum;
    UINT16 Subsystem, DllCharacteristics;
    UINT64 SizeOfStackReserve, SizeOfStackCommit, SizeOfHeapReserve, SizeOfHeapCommit;
    UINT32 LoaderFlags, NumberOfRvaAndSizes;
    struct { UINT32 VirtualAddress, Size; } DataDirectory[16];
} OptHeader64;

typedef struct __attribute__((packed)) {
    char Name[8];
    UINT32 VirtualSize, VirtualAddress, SizeOfRawData, PointerToRawData;
    UINT32 PointerToRelocations, PointerToLinenumbers;
    UINT16 NumberOfRelocations, NumberOfLinenumbers;
    UINT32 Characteristics;
} SectionHeader;

typedef struct __attribute__((packed)) {
    UINT32 OriginalFirstThunk, TimeDateStamp, ForwarderChain, Name, FirstThunk;
} ImportDesc;

#define PE32_MAGIC 0x20b
#define DIR_IMPORT  1
#define DIR_BASEREL 5
#define REL_BASEDIR64 10

typedef struct {
    UINT64 entry;
    UINT64 stack;
} WemuCtx;
static WemuCtx g_wemu_ctx;

UINT64 g_wemu_image_base = 0;
#define WEMU_IMAGE_BASE  0x10000000ULL
#define WEMU_STACK_BASE  0x12000000ULL
#define WEMU_STACK_SIZE  0x00100000ULL
#define WEMU_MAX_IMAGE   (16 * 1024 * 1024)

/* ---- file loading (same shape as LEmu's) ---- */
static UINT8 *wemu_read_file(const char *path, UINT32 *out_sz, char *leaf_out, int leafsz) {
    if (out_sz) *out_sz = 0;
    if (leaf_out && leafsz > 0) leaf_out[0] = 0;
    if (!g_root_fs) { dbg("wemu: no fs\n"); return 0; }
    const char *name = path;
    if (*name == '/') name++;
    char part[64]; int pi = 0;
    const char *p = name;
    UINT32 cur = g_root_fs->root_cluster;
    char last[64]; last[0] = 0;
    while (*p) {
        pi = 0;
        while (*p && *p != '/' && pi < 63) part[pi++] = *p++;
        part[pi] = 0;
        if (*p == '/') {
            UINT32 c = fat32_lookup(g_root_fs, cur, part);
            if (!c) return 0;
            cur = c; p++;
        } else { int i=0; while(part[i] && i<63){last[i]=part[i];i++;} last[i]=0; break; }
    }
    if (!last[0]) return 0;
    if (leaf_out && leafsz > 0) {
        int i = 0; while (last[i] && i < leafsz-1) { leaf_out[i] = last[i]; i++; }
        leaf_out[i] = 0;
    }
    Fat32Entry *ents = (Fat32Entry *)kmalloc(sizeof(Fat32Entry) * 64);
    if (!ents) return 0;
    int n = fat32_list(g_root_fs, cur, ents, 64);
    UINT32 sz = 0, fc = 0; int found = 0;
    for (int i = 0; i < n; i++) {
        const char *a = ents[i].name, *b = last; int ok = 1;
        while (*a && *b) {
            char ca = *a, cb = *b;
            if (ca >= 'a' && ca <= 'z') ca -= 32;
            if (cb >= 'a' && cb <= 'z') cb -= 32;
            if (ca != cb) { ok = 0; break; }
            a++; b++;
        }
        if (ok && *a == 0 && *b == 0) { sz = ents[i].size; fc = ents[i].first_cluster; found = 1; break; }
    }
    kfree(ents);
    if (!found || sz == 0 || sz > WEMU_MAX_IMAGE) return 0;
    UINT8 *buf = (UINT8 *)kmalloc(sz);
    if (!buf) return 0;
    UINTN rd = 0;
    if (fat32_read_file(g_root_fs, fc, sz, buf, sz, &rd) != 0 || rd < sizeof(DosHeader)) { kfree(buf); return 0; }
    if (out_sz) *out_sz = (UINT32)rd;
    return buf;
}

/* ---- minimal TEB/PEB (GS:[0] on x64 Windows) ----
 * The mingw CRT reads its module handle, command line and exception list
 * through the PEB/TEB. A TEB of zeros with a PEB pointer at +0x60, and a PEB
 * with ImageBaseAddress at +0x10, is enough for console programs. */
typedef struct __attribute__((packed)) {
    UINT8 pad[0x60];
    void *peb;
    UINT8 rest[0x100];
} WemuTeb;

typedef struct __attribute__((packed)) {
    UINT8 pad0[0x10];
    void *image_base;
    void *process_params;
    UINT8 rest[0x100];
} WemuPeb;

static WemuTeb g_teb;
static WemuPeb g_peb;
static UINT8  g_params[0x200];

static void wemu_setup_teb(UINT64 image_base) {
    for (UINTN i = 0; i < sizeof(g_teb); i++) ((UINT8*)&g_teb)[i] = 0;
    for (UINTN i = 0; i < sizeof(g_peb); i++) ((UINT8*)&g_peb)[i] = 0;
    for (UINTN i = 0; i < sizeof(g_params); i++) g_params[i] = 0;
    g_peb.image_base = (void *)(UINTN)image_base;
    g_peb.process_params = g_params;
    g_teb.peb = &g_peb;
    UINT64 gs = (UINT64)(UINTN)&g_teb;
    __asm__ __volatile__("wrmsr" :: "c"(0xC0000102u), "a"((UINT32)gs), "d"((UINT32)(gs >> 32)));
}

static void wemu_thread(void *arg) {
    WemuCtx *ctx = (WemuCtx *)arg;
    dbg("wemu: thread start\n");
    self_call_ring0((void *)(UINTN)ctx->entry, (void *)(UINTN)ctx->stack);
    dbg("wemu: process returned\n");
    g_wemu_running = 0;
}

int wemu_run_args(const char *path, int argc, const char **argv) {
    if (!path || !*path) return -1;
    if (g_wemu_running) { dbg("wemu: already running\n"); return -1; }

    char leaf[64]; UINT32 sz = 0;
    UINT8 *buf = wemu_read_file(path, &sz, leaf, sizeof(leaf));
    if (!buf) { dbg("wemu: file not found/read fail\n"); return -1; }

    DosHeader *dos = (DosHeader *)buf;
    if (dos->e_magic != 0x5A4D || sz < dos->e_lfanew + 4 + sizeof(FileHeader) + sizeof(OptHeader64)) {
        kfree(buf); dbg("wemu: not a PE\n"); return -1;
    }
    UINT8 *nt = buf + dos->e_lfanew;
    if (nt[0] != 'P' || nt[1] != 'E' || nt[2] != 0 || nt[3] != 0) { kfree(buf); dbg("wemu: bad PE signature\n"); return -1; }
    FileHeader *fh = (FileHeader *)(nt + 4);
    OptHeader64 *oh = (OptHeader64 *)(nt + 4 + sizeof(FileHeader));
    if (oh->Magic != PE32_MAGIC) { kfree(buf); dbg("wemu: not PE32+ (x86-64)\n"); return -1; }
    if (fh->Machine != 0x8664) { kfree(buf); dbg("wemu: wrong machine\n"); return -1; }

    SectionHeader *secs = (SectionHeader *)(nt + 4 + sizeof(FileHeader) + fh->SizeOfOptionalHeader);
    if ((UINT8 *)secs + (UINTN)fh->NumberOfSections * sizeof(SectionHeader) > buf + sz) {
        kfree(buf); dbg("wemu: section table past EOF\n"); return -1;
    }
    if (oh->SizeOfImage == 0 || oh->SizeOfImage > WEMU_MAX_IMAGE) { kfree(buf); dbg("wemu: bad image size\n"); return -1; }

    /* Place at a low base. Relocate only when the linked base differs, which
     * mingw's default 0x140000000 always does; a PE linked at WEMU_IMAGE_BASE
     * needs no relocation directory. */
    UINT64 image_base = oh->ImageBase;
    int relocated = 0;
    if (image_base + oh->SizeOfImage > 0x50000000ULL || image_base != WEMU_IMAGE_BASE) {
        image_base = WEMU_IMAGE_BASE;
        relocated = 1;
    }
    /* If no base relocations exist and we didn't move it, that's fine. */
    if (relocated && image_base == oh->ImageBase) relocated = 0;
    /* do not stomp the stack region */
    if (image_base + oh->SizeOfImage > WEMU_STACK_BASE) {
        kfree(buf); dbg("wemu: image would overlap the stack\n"); return -1;
    }

    dbg("wemu: image base="); dbgh(image_base);
    dbg(" size="); dbgn(oh->SizeOfImage);
    dbg(" entry="); dbgh(oh->AddressOfEntryPoint);
    dbg(relocated ? " (relocated)\n" : "\n");

    /* zero the image area, then copy headers + sections */
    {
        UINT8 *img = (UINT8 *)(UINTN)image_base;
        for (UINT32 i = 0; i < oh->SizeOfImage; i++) img[i] = 0;
        UINT32 hdr = oh->SizeOfHeaders;
        if (hdr > sz) hdr = sz;
        if (hdr > oh->SizeOfImage) hdr = oh->SizeOfImage;
        for (UINT32 i = 0; i < hdr; i++) img[i] = buf[i];
    }
    for (UINT16 si = 0; si < fh->NumberOfSections; si++) {
        SectionHeader *sec = &secs[si];
        if (sec->VirtualAddress >= oh->SizeOfImage) continue;
        UINT32 raw = sec->SizeOfRawData;
        if (sec->PointerToRawData + raw > sz) raw = sz > sec->PointerToRawData ? sz - sec->PointerToRawData : 0;
        UINT32 vsz = sec->VirtualSize;
        if (vsz == 0) vsz = raw;
        UINT32 n = raw < vsz ? raw : vsz;
        if (sec->VirtualAddress + n > oh->SizeOfImage) n = oh->SizeOfImage - sec->VirtualAddress;
        UINT8 *dst = (UINT8 *)(UINTN)(image_base + sec->VirtualAddress);
        for (UINT32 i = 0; i < n; i++) dst[i] = buf[sec->PointerToRawData + i];
    }

    /* base relocations, if we had to move the image */
    if (relocated && oh->DataDirectory[DIR_BASEREL].VirtualAddress && oh->DataDirectory[DIR_BASEREL].Size) {
        INT64 delta = (INT64)image_base - (INT64)oh->ImageBase;
        UINT8 *rel = (UINT8 *)(UINTN)(image_base + oh->DataDirectory[DIR_BASEREL].VirtualAddress);
        UINT32 relsz = oh->DataDirectory[DIR_BASEREL].Size;
        UINT32 off = 0;
        int fixed = 0, skipped = 0;
        while (off + 8 <= relsz) {
            UINT32 page = *(UINT32 *)(rel + off);
            UINT32 bsz  = *(UINT32 *)(rel + off + 4);
            if (bsz < 8 || off + bsz > relsz) break;
            for (UINT32 e = 8; e + 2 <= bsz; e += 2) {
                UINT16 ent = *(UINT16 *)(rel + off + e);
                int type = ent >> 12, ofs = ent & 0xFFF;
                if (type == REL_BASEDIR64) {
                    UINT64 *tgt = (UINT64 *)(UINTN)(image_base + page + ofs);
                    *tgt = (UINT64)((INT64)*tgt + delta);
                    fixed++;
                } else if (type != 0) {
                    skipped++;
                }
            }
            off += bsz;
        }
        dbg("wemu: relocs fixed="); dbgn(fixed); dbg(" skipped="); dbgn(skipped); dbg("\n");
    } else if (relocated) {
        /* Only an error if we had to move it without relocation info. */
        kfree(buf); dbg("wemu: moved image but no base relocations\n"); return -1;
    }

    /* imports */
    UINT32 imp_rva = oh->DataDirectory[DIR_IMPORT].VirtualAddress;
    int resolved = 0, unresolved = 0;
    if (imp_rva) {
        ImportDesc *id = (ImportDesc *)(UINTN)(image_base + imp_rva);
        for (int di = 0; id[di].Name; di++) {
            const char *dll = (const char *)(UINTN)(image_base + id[di].Name);
            UINT64 *ilt = id[di].OriginalFirstThunk ? (UINT64 *)(UINTN)(image_base + id[di].OriginalFirstThunk)
                                                   : (UINT64 *)(UINTN)(image_base + id[di].FirstThunk);
            UINT64 *iat = (UINT64 *)(UINTN)(image_base + id[di].FirstThunk);
            if (!ilt || !iat) continue;
            for (int fi = 0; ilt[fi]; fi++) {
                if (ilt[fi] & 0x8000000000000000ULL) { unresolved++; continue; }   /* ordinal */
                const char *fname = (const char *)(UINTN)(image_base + (UINT32)ilt[fi] + 2);
                void *fn = wemu_api_find(fname);
                if (fn) { iat[fi] = (UINT64)(UINTN)fn; resolved++; }
                else {
                    unresolved++;
                    dbg("wemu: missing import "); dbg(dll); dbg("!"); dbg(fname); dbg("\n");
                    iat[fi] = (UINT64)(UINTN)win_CloseHandle;   /* harmless no-op stand-in */
                }
            }
        }
    }
    dbg("wemu: imports resolved="); dbgn(resolved); dbg(" missing="); dbgn(unresolved); dbg("\n");

    g_wemu_image_base = image_base;
    wemu_parse_cmdline();

    /* command line */
    {
        int k = 0;
        for (int i = 0; i < argc && argv && argv[i] && k < 500; i++) {
            if (i) g_cmdline[k++] = ' ';
            for (int j = 0; argv[i][j] && k < 500; j++) g_cmdline[k++] = argv[i][j];
        }
        g_cmdline[k] = 0;
    }

    kfree(buf);

    UINT64 stack_top = (WEMU_STACK_BASE + WEMU_STACK_SIZE) & ~0xFULL;
    /* The entry is called, so at entry RSP must be 8 (mod 16): pre-subtract the
     * pushed return address. */
    stack_top -= 8;
    g_wemu_ctx.entry = image_base + oh->AddressOfEntryPoint;
    g_wemu_ctx.stack = stack_top;
    wemu_setup_teb(image_base);
    g_wemu_running = 1;
    if (!thread_create("wemu", wemu_thread, &g_wemu_ctx)) {
        g_wemu_running = 0;
        dbg("wemu: thread create failed\n");
        return -1;
    }
    return 0;
}

int wemu_run(const char *path) {
    const char *argv[1];
    argv[0] = path;
    return wemu_run_args(path, 1, argv);
}


/* basic Win32 GUI on the StrangeOS WM */
#define WEMU_WIN_MAX 8
typedef struct {
    int used; int w, h;
    UINT32 *px;
    char title[64];
    char lines[16][80];
    int n_lines;
    UINT32 bg, fg;
    Window *sw;
} WemuWin;
static WemuWin g_wins[WEMU_WIN_MAX];
#define WEMU_WHANDLE(i) ((HANDLE)(UINTN)(0x800 + (i)))
#define WEMU_WINDEX(h)  ((int)((UINTN)(h) - 0x800))

extern void gfx_fill_rect(int,int,int,int,UINT32);
extern void gfx_put_pixel(int,int,UINT32);
extern void gfx_draw_string(const char*,int,int,UINT32);

static void wemu_win_draw(Window *w, int cx, int cy, int cw, int ch) {
    WemuWin *win = (WemuWin*)w->state;
    UINT32 bg = win ? win->bg : RGB(240,240,240);
    gfx_fill_rect(cx, cy, cw, ch, bg);
    if (win && win->px) {
        int dw = win->w < cw ? win->w : cw;
        int dh = win->h < ch ? win->h : ch;
        for (int y=0;y<dh;y++) for (int x=0;x<dw;x++)
            gfx_put_pixel(cx+x, cy+y, win->px[y*win->w + x]);
    }
    if (win) {
        int ty = cy + 4;
        for (int i = 0; i < win->n_lines; i++) {
            gfx_draw_string(win->lines[i], cx + 6, ty, win->fg ? win->fg : RGB(20,20,24));
            ty += 12;
            if (ty > cy + ch - 12) break;
        }
    }
}

const App app_wemuwin = {
    .name="WEmu", .icon_kind=ICON_STORE, .accent_kind=1,
    .default_w=480, .default_h=320,
    .open=0, .draw=wemu_win_draw, .key=0, .close=0, .mouse=0,
};

static HANDLE win_CreateWindowExA(DWORD ex, LPCSTR cls, LPCSTR name, DWORD style,
                                  int x, int y, int w, int h, HANDLE parent, HANDLE menu, HANDLE inst, void *param) {
    (void)ex;(void)cls;(void)style;(void)x;(void)y;(void)parent;(void)menu;(void)inst;(void)param;
    int slot=-1; for (int i=0;i<WEMU_WIN_MAX;i++) if(!g_wins[i].used){slot=i;break;}
    if (slot<0) return 0;
    WemuWin *win=&g_wins[slot]; memset(win,0,sizeof(*win));
    win->used=1; win->w = w>32?w:320; win->h = h>32?h:240; win->bg=RGB(240,240,240); win->fg=RGB(20,20,24);
    if (win->w>2048) win->w=2048; if (win->h>2048) win->h=2048;
    if (name) { int k=0; while(name[k]&&k<63){win->title[k]=name[k];k++;} win->title[k]=0; }
    win->px = (UINT32*)kmalloc((UINTN)win->w * win->h * 4);
    if (win->px) { for (int k=0;k<win->w*win->h;k++) win->px[k]=win->bg; }
    Window *sw = wm_create(&app_wemuwin);
    if (!sw) { if(win->px) kfree(win->px); memset(win,0,sizeof(*win)); return 0; }
    if (win->title[0]) { int k=0; while(win->title[k]&&k<63){sw->title[k]=win->title[k];k++;} sw->title[k]=0; }
    sw->state = win; sw->w = win->w + 16; sw->h = win->h + 48;
    win->sw = sw;
    return WEMU_WHANDLE(slot);
}
static HANDLE win_CreateWindowA(LPCSTR cls, LPCSTR name, DWORD style, int x,int y,int w,int h, HANDLE parent, HANDLE menu, HANDLE inst, void *param) {
    return win_CreateWindowExA(0, cls, name, style, x, y, w, h, parent, menu, inst, param);
}
static BOOL win_RegisterClassA(const void *wc) { (void)wc; return 1; }
static int  win_ShowWindow(HANDLE h, int cmd) { (void)cmd; (void)h; return 1; }
static BOOL win_UpdateWindow(HANDLE h) { (void)h; return WIN_TRUE; }
static BOOL win_DestroyWindow(HANDLE h) {
    int i = WEMU_WINDEX(h);
    if (i<0||i>=WEMU_WIN_MAX||!g_wins[i].used) return WIN_FALSE;
    WemuWin *win=&g_wins[i];
    if (win->sw) { extern void wm_close(Window*); wm_close(win->sw); }
    if (win->px) kfree(win->px);
    memset(win,0,sizeof(*win));
    return WIN_TRUE;
}
static BOOL win_SetWindowTextA(HANDLE h, LPCSTR text) {
    int i = WEMU_WINDEX(h); if (i<0||i>=WEMU_WIN_MAX||!g_wins[i].used) return WIN_FALSE;
    WemuWin *win=&g_wins[i]; win->title[0]=0; int k=0; if(text) while(text[k]&&k<63){win->title[k]=text[k];k++;} win->title[k]=0;
    if (win->sw) { int j=0; while(win->title[j]&&j<63){win->sw->title[j]=win->title[j];j++;} win->sw->title[j]=0; }
    return WIN_TRUE;
}
static BOOL win_GetClientRect(HANDLE h, void *rect) {
    int i = WEMU_WINDEX(h); if (i<0||i>=WEMU_WIN_MAX||!g_wins[i].used) return WIN_FALSE;
    int *r=(int*)rect; r[0]=0; r[1]=0; r[2]=g_wins[i].w; r[3]=g_wins[i].h; return WIN_TRUE;
}
static BOOL win_MoveWindow(HANDLE h,int x,int y,int w,int hh,BOOL repaint){(void)h;(void)x;(void)y;(void)w;(void)hh;(void)repaint;return WIN_TRUE;}
static BOOL win_InvalidateRect(HANDLE h, const void *rect, BOOL erase){(void)h;(void)rect;(void)erase;return WIN_TRUE;}
static UINTN win_DefWindowProcA(HANDLE h,UINT msg,UINTN wp,UINTN lp){(void)h;(void)msg;(void)wp;(void)lp;return 0;}
static BOOL win_PeekMessageA(void *msg,HANDLE h,UINT a,UINT b,UINT rm){(void)msg;(void)h;(void)a;(void)b;(void)rm;return WIN_FALSE;}
static BOOL win_GetMessageA(void *msg,HANDLE h,UINT a,UINT b){(void)msg;(void)h;(void)a;(void)b;return WIN_FALSE;}
static BOOL win_TranslateMessage(const void *msg){(void)msg;return WIN_FALSE;}
static UINTN win_DispatchMessageA(const void *msg){(void)msg;return 0;}
static void  win_PostQuitMessage(int code){(void)code;}
static HANDLE win_GetDC(HANDLE h){ return h; }
static int   win_ReleaseDC(HANDLE h, HANDLE dc){(void)h;(void)dc;return 1;}

static BOOL win_FillRect(HANDLE hdc, const int *rect, HANDLE brush) {
    int i = WEMU_WINDEX(hdc); if (i<0||i>=WEMU_WIN_MAX||!g_wins[i].used||!rect) return WIN_FALSE;
    WemuWin *win=&g_wins[i];
    UINT32 col = (UINT32)(UINTN)brush ? (UINT32)(UINTN)brush : win->bg;
    if (!win->px) return WIN_TRUE;
    int x0=rect[0],y0=rect[1],x1=rect[2],y1=rect[3];
    if (x0<0)x0=0; if(y0<0)y0=0; if(x1>win->w)x1=win->w; if(y1>win->h)y1=win->h;
    for (int y=y0;y<y1;y++) for (int x=x0;x<x1;x++) win->px[y*win->w+x]=col;
    return WIN_TRUE;
}
static BOOL win_TextOutA(HANDLE hdc, int x, int y, LPCSTR s, int len) {
    int i = WEMU_WINDEX(hdc); if (i<0||i>=WEMU_WIN_MAX||!g_wins[i].used||!s) return WIN_FALSE;
    WemuWin *win=&g_wins[i]; (void)x;(void)y;
    if (win->n_lines < 16) {
        int k=0; if(len<0){while(s[k])k++;len=k;} k=0; int n=len<79?len:79;
        while(k<n && s[k]){win->lines[win->n_lines][k]=s[k];k++;} win->lines[win->n_lines][k]=0;
        win->n_lines++;
    }
    return WIN_TRUE;
}
static BOOL win_DrawTextA(HANDLE hdc, LPCSTR s, int len, void *rect, UINT fmt){(void)rect;(void)fmt; return win_TextOutA(hdc,4,4,s?s:"",len);}
