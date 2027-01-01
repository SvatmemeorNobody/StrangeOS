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
#include "../net/net.h"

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
static void wemu_w2a(const UINT16 *w, char *out, int max);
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

static UINT32 g_main_imgsz = 0;
static void *wemu_find_export(UINT64 base, const char *name); /* fwd */

static void *win_GetProcAddress(HANDLE mod, LPCSTR name) {
    if (!name) return 0;
    /* ordinal imports are not supported */
    if ((UINTN)name < 0x10000) return 0;
    /* try main module exports when asking for exe/self */
    if(mod == (HANDLE)(UINTN)0x400000 || mod == (HANDLE)(UINTN)-1 || mod == 0){
        void *p = wemu_api_find(name); if(p) return p;
        return wemu_find_export(g_wemu_image_base, name);
    }
    /* builtin modules */
    void *p = wemu_api_find(name); if(p) return p;
    return wemu_find_export(g_wemu_image_base, name);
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
/* real impl in win10 section; forward */

static LPCSTR win_GetCommandLineA(void);
static char g_cmdline[512] = "program.exe";
static char *g_acmdln_ptr;
static LPCSTR win_GetCommandLineA(void) { return g_cmdline; }
static char **wemu_p_acmdln(void) { g_acmdln_ptr = g_cmdline; return &g_acmdln_ptr; }

static HANDLE win_GetCurrentProcess(void){ return (HANDLE)(UINTN)-1; }
static HANDLE win_GetCurrentThread(void){ return (HANDLE)(UINTN)-2; }
static DWORD  win_GetCurrentProcessId_stub(void){ return 1; }
static DWORD  win_GetCurrentThreadId_stub(void){ return 1; }
static void   win_InitializeCriticalSection(void *cs){ if(cs) memset(cs,0,40); }
static void   win_InitializeCriticalSectionAndSpinCount(void *cs,DWORD sc){ (void)sc; if(cs) memset(cs,0,40); }
static void   win_EnterCriticalSection(void *cs){ (void)cs; }
static void   win_LeaveCriticalSection(void *cs){ (void)cs; }
static void   win_DeleteCriticalSection(void *cs){ (void)cs; }
static BOOL   win_TryEnterCriticalSection(void *cs){ (void)cs; return WIN_TRUE; }
static void  *win_SetUnhandledExceptionFilter(void *f){ (void)f; return 0; }
static BOOL   win_FreeLibrary(HANDLE h){ (void)h; return WIN_TRUE; }
static HANDLE win_LoadLibraryW(const UINT16 *name){ char a[260]; wemu_w2a(name,a,(int)sizeof(a)); return win_GetModuleHandleA(a); }
static HANDLE win_GetModuleHandleW(const UINT16 *name){ char a[260]; if(!name) return (HANDLE)(UINTN)0x400000; wemu_w2a(name,a,(int)sizeof(a)); return win_GetModuleHandleA(a); }
static BOOL   win_SetHandleCount(UINT n){ (void)n; return WIN_TRUE; }
static UINT   win_GetConsoleCP(void){ return 437; }
static UINT   win_GetConsoleOutputCP(void){ return 437; }
static BOOL   win_SetConsoleCP(UINT cp){ (void)cp; return WIN_TRUE; }
static BOOL   win_SetConsoleOutputCP(UINT cp){ (void)cp; return WIN_TRUE; }
static BOOL   win_IsProcessorFeaturePresent(DWORD f){ (void)f; return (f==0||f==10)?WIN_TRUE:WIN_FALSE; } /* PF_FLOATING_POINT_PRECISION_ERRATA / PF_XMMI64_INSTRUCTIONS etc */

static int wemu_env_eq(const char *a,const char *b){ if(!a||!b) return 0; while(*a&&*b){ char ca=*a++, cb=*b++; if(ca>='a'&&ca<='z') ca-=32; if(cb>='a'&&cb<='z') cb-=32; if(ca!=cb) return 0; } return *a==0&&*b==0; }
static const char *wemu_getenv_a(const char *name){
    if(!name) return 0;
    if(wemu_env_eq(name,"PATH")) return "C:\\WINDOWS\\system32;C:\\WINDOWS";
    if(wemu_env_eq(name,"TEMP")||wemu_env_eq(name,"TMP")) return "C:\\WINDOWS\\TEMP";
    if(wemu_env_eq(name,"USERNAME")||wemu_env_eq(name,"USER")) return "root";
    if(wemu_env_eq(name,"COMPUTERNAME")) return "STRANGEOS";
    if(wemu_env_eq(name,"OS")) return "Windows_NT";
    if(wemu_env_eq(name,"SystemRoot")||wemu_env_eq(name,"WINDIR")) return "C:\\WINDOWS";
    if(wemu_env_eq(name,"ComSpec")) return "C:\\WINDOWS\\system32\\cmd.exe";
    if(wemu_env_eq(name,"NUMBER_OF_PROCESSORS")) return "1";
    if(wemu_env_eq(name,"PROCESSOR_ARCHITECTURE")) return "AMD64";
    return 0;
}
static DWORD win_GetEnvironmentVariableA(LPCSTR name, LPSTR buf, DWORD sz) {
    const char *val = wemu_getenv_a(name);
    if (!val) { g_last_error=203; return 0; }
    int n = 0; while (val[n]) n++;
    if ((DWORD)n + 1 > sz) return (DWORD)n + 1;
    for (int i = 0; i <= n; i++) buf[i] = val[i];
    return (DWORD)n;
}
static DWORD win_GetEnvironmentVariableW(const UINT16 *name, UINT16 *buf, DWORD sz) {
    char a[128]; wemu_w2a(name,a,(int)sizeof(a));
    const char *val = wemu_getenv_a(a);
    if(!val){ g_last_error=203; return 0; }
    int n=0; while(val[n]) n++;
    if((DWORD)n+1 > sz) return (DWORD)n+1;
    for(int i=0;i<=n;i++) buf[i]=(UINT8)val[i];
    return (DWORD)n;
}
static BOOL win_SetEnvironmentVariableA(LPCSTR name, LPCSTR val){ (void)name; (void)val; return WIN_TRUE; }
static BOOL win_SetEnvironmentVariableW(const UINT16 *name,const UINT16 *val){ (void)name; (void)val; return WIN_TRUE; }
static int win_lstrlenW(const UINT16 *s){ int n=0; if(!s) return 0; while(s[n]) n++; return n; }
static UINT16 *win_lstrcpyW(UINT16 *d,const UINT16 *s){ UINT16*r=d; if(!d||!s) return r; while((*d++=*s++)); return r; }
static UINT16 *win_lstrcatW(UINT16 *d,const UINT16 *s){ UINT16*p=d; if(!d||!s) return p; while(*d)d++; while((*d++=*s++)); return p; }
static BOOL win_WriteConsoleW(HANDLE h,const UINT16 *buf,DWORD n,DWORD *wr,void *rsv){ (void)rsv; if(wr)*wr=n; if(!buf) return WIN_TRUE; char tmp[256]; int k=0; for(DWORD i=0;i<n && k<255;i++){ tmp[k++]=(char)(buf[i]&0xFF); if(k>=255) break; } tmp[k]=0; return win_WriteConsoleA(h,tmp,(DWORD)k,wr,0); }
static BOOL win_ReadConsoleW(HANDLE h,UINT16 *buf,DWORD n,DWORD *rd,void *rsv){ (void)h;(void)rsv; if(rd)*rd=0; if(buf&&n>0) buf[0]=0; return WIN_TRUE; }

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

static void win_GetStartupInfoA(void *info) { if (info) { UINT8 *p=(UINT8*)info; for (int i=0;i<64;i++) p[i]=0; *(DWORD*)p = 44; } }
static BOOL win_IsDBCSLeadByte(UINT ch) { (void)ch; return WIN_FALSE; }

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
/* directory listing: FindFirstFile/FindNextFile with wildcards */
#define WEMU_FIND_MAX 4
static struct { int used; int n; int i; Fat32Entry e[64]; char pattern[64]; } g_finds[WEMU_FIND_MAX];
#define WEMU_FINDHANDLE(i) ((HANDLE)(UINTN)(0x3000 + (i)))
#define WEMU_FINDINDEX(h)  ((int)((UINTN)(h) - 0x3000))

/* Windows-style wildcard match: `*` any run, `?` one char, case-insensitive. */
static int wemu_wild_match(const char *pat, const char *name){
    if(!pat||!*pat) return 1;
    if (*pat=='*'){ while(*pat=='*')pat++; if(!*pat)return 1; for(;*name;name++) if(wemu_wild_match(pat,name))return 1; return wemu_wild_match(pat,name); }
    if (!*name) return 0;
    if (*pat=='?') return wemu_wild_match(pat+1,name+1);
    char a=*pat, b=*name; if(a>='A'&&a<='Z')a+=32; if(b>='A'&&b<='Z')b+=32;
    if (a!=b) return 0; return wemu_wild_match(pat+1,name+1);
}

static int wemu_find_fill(Fat32Entry *e, void *data){
    const char *nm=e->name; UINT8 *d=(UINT8*)data; for(int z=0;z<44;z++) d[z]=0;
    int isdir=(e->attr & 0x10); *(DWORD*)(d+0)=isdir?0x10u:0x80u;
    *(DWORD*)(d+28)=0; *(DWORD*)(d+32)=e->size;
    int k=0; while(nm[k] && k<259){ d[44+k]=(UINT8)nm[k]; k++; } d[44+k]=0;
    return 1;
}

static BOOL win_FindNextFileA(HANDLE h, void *data){
    int slot=WEMU_FINDINDEX(h); if(!data||slot<0||slot>=WEMU_FIND_MAX||!g_finds[slot].used) return WIN_FALSE;
    while (g_finds[slot].i < g_finds[slot].n){
        Fat32Entry *e=&g_finds[slot].e[g_finds[slot].i++];
        const char *nm=e->name; if(nm[0]=='.'&&(nm[1]==0||(nm[1]=='.'&&nm[2]==0))) continue;
        if (g_finds[slot].pattern[0] && !wemu_wild_match(g_finds[slot].pattern,nm)) continue;
        return wemu_find_fill(e,data);
    }
    return WIN_FALSE;
}

static HANDLE win_FindFirstFileA(LPCSTR name, void *data){
    if(!g_root_fs||!name||!data) return INVALID_HANDLE_VALUE;
    char sp[160]; wemu_winpath(name,sp,sizeof sp);
    /* split directory + pattern */
    char pat[64]; pat[0]=0; char *p=pat;
    int sl=0; while(sp[sl])sl++;
    while(sl>0 && sp[sl-1]!='/') sl--;
    if(sl>0){ int k=0; while(sp[sl]&&k<63){p[k++]=sp[sl++];} p[k]=0; sp[sl-1]=0; }
    else { int k=0; while(sp[k]&&k<63){p[k]=sp[k];k++;} p[k]=0; sp[k]=0; }
    /* if pattern has no wildcards, still match exactly (case-insensitive) */
    char leaf[FAT32_NAME_MAX]; char dircase[128]; UINT32 dir=g_root_fs->root_cluster;
    const char *dirpath = sp[0]?sp:".";
    /* If pattern empty, list whole dir */
    if(!p[0]) p[0]='*', p[1]=0;
    if (fsb_resolve(g_root_fs,dirpath,&dir,leaf,sizeof leaf,dircase,sizeof dircase)!=0) dir=g_root_fs->root_cluster;
    /* if no directory part, resolve "." */
    int slot=-1; for(int i=0;i<WEMU_FIND_MAX;i++) if(!g_finds[i].used){slot=i;break;}
    if(slot<0) return INVALID_HANDLE_VALUE;
    memset(&g_finds[slot],0,sizeof(g_finds[slot])); g_finds[slot].used=1;
    g_finds[slot].n = fat32_list(g_root_fs,dir,g_finds[slot].e,64); g_finds[slot].i=0;
    { int k=0; while(p[k]&&k<63){g_finds[slot].pattern[k]=p[k];k++;} g_finds[slot].pattern[k]=0; }
    if (win_FindNextFileA(WEMU_FINDHANDLE(slot),data)) return WEMU_FINDHANDLE(slot);
    g_finds[slot].used=0; return INVALID_HANDLE_VALUE;
}
static HANDLE win_FindFirstFileW(const UINT16 *name, void *data){ char a[256]; wemu_w2a(name,a,sizeof a); return win_FindFirstFileA(a,data); }
static BOOL win_FindNextFileW(HANDLE h, void *data){
    /* WIN32_FIND_DATAW: same fields, cFileName is UTF-16[260]; shift it. */
    UINT8 tmp[600]; memset(tmp,0,sizeof tmp);
    if (!win_FindNextFileA(h,tmp)) return WIN_FALSE;
    UINT8 *d=(UINT8*)data; for(int i=0;i<44;i++) d[i]=tmp[i];
    const char *nm=(const char*)(tmp+44); UINT16 *wname=(UINT16*)(d+44); int k=0;
    while(nm[k] && k < 259){ wname[k]=(UINT8)nm[k]; k++; } wname[k]=0; return WIN_TRUE;
}
static BOOL win_FindClose(HANDLE h){ int i=WEMU_FINDINDEX(h); if(i>=0&&i<WEMU_FIND_MAX) g_finds[i].used=0; return WIN_TRUE; }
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
    /* find length first; never overrun a tiny local buffer */
    int len = 0; while (s[len] && len < 4000) len++;
    if (len > 0) { DWORD w = 0; win_WriteFile((HANDLE)(UINTN)WSTD_OUT, s, (DWORD)len, &w, 0); }
    DWORD w2 = 0; win_WriteFile((HANDLE)(UINTN)WSTD_OUT, "\n", 1, &w2, 0);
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
        if (spec == 'l' || spec == 'h') {
            fmt++; spec = *fmt ? *fmt : 0;
            if (spec == 'l' || spec == 'h') { fmt++; spec = *fmt ? *fmt : 0; }   /* ll / hh */
        } else if (spec == 'z' || spec == 'j' || spec == 't') { fmt++; spec = *fmt ? *fmt : 0; }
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
        if (file && wemu_is_file((HANDLE)file)) win_WriteFile((HANDLE)file, out, (DWORD)on, &w, 0);
        else win_WriteFile((HANDLE)(UINTN)WSTD_OUT, out, (DWORD)on, &w, 0);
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

/* extended GUI forward declarations */
static UINTN win_RegisterClassExA(const void*);
static BOOL win_PostMessageA(HANDLE,UINT,UINTN,INTN);
static UINTN win_SendMessageA(HANDLE,UINT,UINTN,INTN);
static BOOL win_GetWindowRect(HANDLE,void*);
static BOOL win_SetWindowPos(HANDLE,HANDLE,int,int,int,int,UINT);
static BOOL win_IsWindow(HANDLE);
static HANDLE win_BeginPaint(HANDLE,void*);
static BOOL win_EndPaint(HANDLE,const void*);
static HANDLE win_LoadIconA(HANDLE,LPCSTR);
static HANDLE win_LoadCursorA(HANDLE,LPCSTR);
static HANDLE win_LoadImageA(HANDLE,LPCSTR,UINT,int,int,UINT);
static UINT32 win_GetSysColor(int);
static HANDLE win_GetSysColorBrush(int);
static int win_GetSystemMetrics(int);
static int win_ShowCursor(BOOL);
static HANDLE win_SetCursor(HANDLE);
static HANDLE win_SetFocus(HANDLE);
static HANDLE win_GetFocus(void);
static BOOL win_SetForegroundWindow(HANDLE);
static BOOL win_ScreenToClient(HANDLE,void*);
static BOOL win_ClientToScreen(HANDLE,void*);
static HANDLE win_CreateSolidBrush(UINT32);
static HANDLE win_GetStockObject(int);
static BOOL win_DeleteObject(HANDLE);
static HANDLE win_SelectObject(HANDLE,HANDLE);
static UINT32 win_SetBkColor(HANDLE,UINT32);
static UINT32 win_SetTextColor(HANDLE,UINT32);
static HANDLE win_LocalAlloc(UINT,SIZE_T);
static HANDLE win_LocalFree(HANDLE);
static HANDLE win_GlobalAlloc(UINT,SIZE_T);
static HANDLE win_GlobalFree(HANDLE);
static char *win_lstrcpyA(char*,LPCSTR);

/* Win10 batch2 forward declarations */
static void wemu_win_tick(Window *w);
static UINTN win_SetTimer(HANDLE,UINTN,UINT,void*);
static BOOL win_KillTimer(HANDLE,UINTN);
static int win_GetKeyState(int);
static int win_GetAsyncKeyState(int);
static int win_MapVirtualKey(UINT,UINT);
static int win_VkKeyScan(int);
static BOOL win_GetCursorPos(void*);
static BOOL win_SetCursorPos(int,int);
static DWORD win_GetMessagePos(void);
static BOOL win_SetRect(int*,int,int,int,int);
static BOOL win_SetRectEmpty(int*);
static BOOL win_CopyRect(int*,const int*);
static BOOL win_InflateRect(int*,int,int);
static BOOL win_OffsetRect(int*,int,int);
static BOOL win_IsRectEmpty(const int*);
static BOOL win_PtInRect(const int*,int,int);
static BOOL win_IntersectRect(int*,const int*,const int*);
static BOOL win_UnionRect(int*,const int*,const int*);
static BOOL win_AdjustWindowRect(int*,DWORD,BOOL);
static BOOL win_AdjustWindowRectEx(int*,DWORD,BOOL,DWORD);
static int win_MapWindowPoints(HANDLE,HANDLE,void*,UINT);
static HANDLE win_WindowFromPoint(int,int);
static HANDLE win_FindWindowA(LPCSTR,LPCSTR);
static HANDLE win_FindWindowW(const UINT16*,const UINT16*);
static int win_GetWindowTextA(HANDLE,LPSTR,int);
static int win_GetWindowTextLengthA(HANDLE);
static BOOL win_GetClassNameA(HANDLE,LPSTR,int);
static BOOL win_IsWindowVisible(HANDLE);
static BOOL win_EnableWindow(HANDLE,BOOL);
static BOOL win_BringWindowToTop(HANDLE);
static HANDLE win_GetForegroundWindow(void);
static HANDLE win_GetActiveWindow(void);
static HANDLE win_SetActiveWindow(HANDLE);
static HANDLE win_GetParent(HANDLE);
static HANDLE win_SetParent(HANDLE,HANDLE);
static HANDLE win_GetWindowDC(HANDLE);
static BOOL win_SystemParametersInfoA(UINT,UINT,void*,UINT);
static DWORD win_GetWindowThreadProcessId(HANDLE,DWORD*);
static UINTN win_RegisterWindowMessageA(LPCSTR);
static BOOL win_WaitMessage(void);
static DWORD win_MsgWaitForMultipleObjects(DWORD,const HANDLE*,BOOL,DWORD,DWORD);
static BOOL win_PostThreadMessageA(DWORD,UINT,UINTN,INTN);
static BOOL win_InSendMessage(void);
static HANDLE win_CreateCompatibleDC(HANDLE);
static BOOL win_DeleteDC(HANDLE);
static HANDLE win_CreateCompatibleBitmap(HANDLE,int,int);
static HANDLE win_CreateBitmap(int,int,UINT,UINT,const void*);
static BOOL win_Rectangle(HANDLE,int,int,int,int);
static BOOL win_Ellipse(HANDLE,int,int,int,int);
static BOOL win_LineTo(HANDLE,int,int);
static BOOL win_MoveToEx(HANDLE,int,int,void*);
static BOOL win_PatBlt(HANDLE,int,int,int,int,DWORD);
static BOOL win_FrameRect(HANDLE,const int*,HANDLE);
static BOOL win_BitBlt(HANDLE,int,int,int,int,HANDLE,int,int,DWORD);
static BOOL win_StretchBlt(HANDLE,int,int,int,int,HANDLE,int,int,int,int,DWORD);
static int win_GetObject(HANDLE,int,void*);
static HANDLE win_CreateFontA(int,int,int,int,int,DWORD,DWORD,DWORD,DWORD,DWORD,DWORD,DWORD,DWORD,LPCSTR);
static HANDLE win_CreateFontIndirectA(const void*);
static HANDLE win_CreatePen(int,int,UINT32);
static BOOL win_GetTextMetricsA(HANDLE,void*);
static BOOL win_GetTextExtentPoint32A(HANDLE,LPCSTR,int,void*);
static int win_SetBkMode(HANDLE,int);
static BOOL win_ExtTextOutA(HANDLE,int,int,UINT,const int*,LPCSTR,UINT,const int*);
/* FILE* forward */
static HANDLE win_fopen(const char*,const char*);
static int win_fclose(HANDLE);
static int win_fgetc(HANDLE);
static int win_getc(HANDLE);
static int win_fputc(int,HANDLE);
static int win_fputs(const char*,HANDLE);
static char *win_fgets(char*,int,HANDLE);
static SIZE_T win_fread(void*,SIZE_T,SIZE_T,HANDLE);
static SIZE_T win_fwrite(const void*,SIZE_T,SIZE_T,HANDLE);
static int win_fseek(HANDLE,long,int);
static long win_ftell(HANDLE);
static void win_rewind(HANDLE);
static int win_feof(HANDLE);
static int win_ferror(HANDLE);
static int win_fflush(HANDLE);
static int win_remove_file(const char*);
static int win_rename_file(const char*,const char*);
/* console/file/time/CRT forward */
static int  win_CharLowerA(char*);
static UINT16 *win_CharLowerW(UINT16*);
static int  win_CharUpperA(char*);
static UINT16 *win_CharUpperW(UINT16*);
static char *win_CharNextA(const char*);
static char *win_CharPrevA(const char*,const char*);
static char *win_CharPrevExA(UINT16,const char*,const char*,DWORD);
static int  win_CompareFileTime(const UINT64*,const UINT64*);
static BOOL win_DosDateTimeToFileTime(UINT16,UINT16,UINT64*);
static BOOL win_FileTimeToDosDateTime(const UINT64*,UINT16*,UINT16*);
static BOOL win_FileTimeToLocalFileTime(const UINT64*,UINT64*);
static BOOL win_FileTimeToSystemTime(const UINT64*,void*);
static BOOL win_LocalFileTimeToFileTime(const UINT64*,UINT64*);
static BOOL win_SystemTimeToFileTime(const void*,UINT64*);
static BOOL win_GetFileTime(HANDLE,UINT64*,UINT64*,UINT64*);
static BOOL win_SetFileTime(HANDLE,const UINT64*,const UINT64*,const UINT64*);
static BOOL win_FlushFileBuffers(HANDLE);
static BOOL win_SetEndOfFile(HANDLE);
static DWORD win_GetFileType(HANDLE);
static BOOL win_GetFileInformationByHandle(HANDLE,void*);
static BOOL win_LockFile(HANDLE,DWORD,DWORD,DWORD,DWORD);
static BOOL win_UnlockFile(HANDLE,DWORD,DWORD,DWORD,DWORD);
static BOOL win_GetFileAttributesExA(LPCSTR,int,void*);
static BOOL win_SetFileAttributesA(LPCSTR,DWORD);
static BOOL win_RemoveDirectoryA(LPCSTR);
static BOOL win_GetTempFileNameA(LPCSTR,LPCSTR,UINT,LPSTR);
static BOOL win_GetConsoleMode(HANDLE,DWORD*);
static BOOL win_SetConsoleMode(HANDLE,DWORD);
static BOOL win_SetConsoleTitleA(LPCSTR);
static DWORD win_GetConsoleTitleA(LPSTR,DWORD);
static BOOL win_AllocConsole(void);
static BOOL win_FreeConsole(void);
static HANDLE win_GetConsoleWindow(void);
static DWORD win_GetACP(void);
static DWORD win_GetOEMCP(void);
static BOOL win_GetCPInfo(DWORD,void*);
static BOOL win_AreFileApisANSI(void);
static int  win_GetVersion(void);
static BOOL win_GetStringTypeA(DWORD,LPCSTR,int,UINT16*);
static BOOL win_GetStringTypeW(DWORD,const UINT16*,int,UINT16*);
static int  win_LCMapStringA(DWORD,DWORD,LPCSTR,int,LPSTR,int);
static int  win_LCMapStringW(DWORD,DWORD,const UINT16*,int,UINT16*,int);
static int  win_CompareStringA(DWORD,DWORD,LPCSTR,int,LPCSTR,int);
static int  win_CompareStringW(DWORD,DWORD,const UINT16*,int,const UINT16*,int);
static char *win_GetEnvironmentStrings(void);
static UINT16 *win_GetEnvironmentStringsW(void);
static BOOL win_FreeEnvironmentStringsA(char*);
static BOOL win_FreeEnvironmentStringsW(UINT16*);
static UINT16 *win_GetCommandLineW(void);
static DWORD win_GetCurrentDirectoryW(DWORD,UINT16*);
static DWORD win_GetFullPathNameW(const UINT16*,DWORD,UINT16*,UINT16**);
static DWORD win_GetTempPathW(DWORD,UINT16*);
static DWORD win_GetWindowsDirectoryW(UINT16*,DWORD);
static BOOL win_GetProcessTimes(HANDLE,UINT64*,UINT64*,UINT64*,UINT64*);
static BOOL win_IsBadReadPtr(const void*,SIZE_T);
static BOOL win_IsBadWritePtr(void*,SIZE_T);
static BOOL win_IsBadCodePtr(void*);
static LPVOID win_HeapReAlloc(HANDLE,DWORD,LPVOID,SIZE_T);
static SIZE_T win_HeapSize(HANDLE,DWORD,const void*);
static BOOL win_HeapDestroy(HANDLE);
static HANDLE win_CreateSemaphoreA(void*,INT32,INT32,LPCSTR);
static BOOL win_ReleaseSemaphore(HANDLE,INT32,INT32*);
static HANDLE win_CreateFileMappingA(HANDLE,void*,DWORD,DWORD,DWORD,LPCSTR);
static void *win_MapViewOfFile(HANDLE,DWORD,DWORD,DWORD,SIZE_T);
static BOOL win_UnmapViewOfFile(const void*);
/* LONG type check */
/* WinSock forward */
typedef UINT64 WIN_SOCKET;
static int  win_WSAStartup(UINT16,void*);
static int  win_WSACleanup(void);
static int  win_WSAGetLastError(void);
static int  win_WSASetLastError(int);
static WIN_SOCKET win_socket(int,int,int);
static int  win_closesocket(WIN_SOCKET);
static int  win_shutdown(WIN_SOCKET,int);
static int  win_connect(WIN_SOCKET,const void*,int);
static int  win_bind(WIN_SOCKET,const void*,int);
static int  win_listen(WIN_SOCKET,int);
static WIN_SOCKET win_accept(WIN_SOCKET,void*,int*);
static int  win_send(WIN_SOCKET,const void*,int,int);
static int  win_recv(WIN_SOCKET,void*,int,int);
static int  win_sendto(WIN_SOCKET,const void*,int,int,const void*,int);
static int  win_recvfrom(WIN_SOCKET,void*,int,int,void*,int*);
static int  win_setsockopt(WIN_SOCKET,int,int,const void*,int);
static int  win_getsockopt(WIN_SOCKET,int,int,void*,int*);
static int  win_ioctlsocket(WIN_SOCKET,UINT32,DWORD*);
static int  win_select(int,void*,void*,void*,const void*);
static UINT16 win_htons(UINT16);
static UINT16 win_ntohs(UINT16);
static UINT32 win_htonl(UINT32);
static UINT32 win_ntohl(UINT32);
static UINT32 win_inet_addr(const char*);
static char  *win_inet_ntoa(UINT32);
static void *win_gethostbyname(const char*);
static int   win_getaddrinfo(const char*,const char*,const void*,void**);
static void  win_freeaddrinfo(void*);
/* CRT batch forward */
static char *win_strcpy(char*,const char*);
static char *win_strncpy(char*,const char*,SIZE_T);
static char *win_strcat(char*,const char*);
static char *win_strncat(char*,const char*,SIZE_T);
static int   win_stricmp(const char*,const char*);
static int   win_memcmp(const void*,const void*,SIZE_T);
static void *win_memmove(void*,const void*,SIZE_T);
static char *win_strchr(const char*,int);
static char *win_strrchr(const char*,int);
static char *win_strstr(const char*,const char*);
static char *win_strdup(const char*);
static int   win_atoi(const char*);
static long  win_atol(const char*);
static long  win_strtol(const char*,char**,int);
static unsigned long win_strtoul(const char*,char**,int);
static int   wc_tolower(int);
static int   wc_toupper(int);
static int   win_rand(void);
static void  win_srand(unsigned);
static UINT64 win_time(void*);
static const char *win_getenv(const char*);
static void  win_qsort(void*,SIZE_T,SIZE_T,int(*)(const void*,const void*));
static void *win_bsearch(const void*,const void*,SIZE_T,SIZE_T,int(*)(const void*,const void*));
static int   win_sprintf(char*,const char*,...);
static int   win_snprintf(char*,SIZE_T,const char*,...);
static int   win__snprintf(char*,SIZE_T,const char*,...);
static int   wemu_vsprintf(UINT64,char*,SIZE_T,const char*,void*,void*);
static int   wemu_vsnprintf(UINT64,char*,SIZE_T,const char*,void*,void*);
static int   wemu_vsscanf_ucrt(UINT64,const char*,SIZE_T,const char*,void*,void*);
static int   win_sscanf(const char*,const char*,...);
static char *win_lstrcpyA(char*,LPCSTR);   /* check */

/* Win10 extras forward declarations */
static int win_MessageBoxW(void*,const void*,const void*,UINT);
static BOOL win_GetVersionExA(void*);
static BOOL win_GetVersionExW(void*);
static UINTN win_RtlGetVersion(void*);
static void win_GetSystemInfo(void*);
static BOOL win_GlobalMemoryStatusEx(void*);
static BOOL win_GetComputerNameA(LPSTR,DWORD*);
static BOOL win_GetComputerNameW(UINT16*,DWORD*);
static BOOL win_GetUserNameA(LPSTR,DWORD*);
static DWORD win_GetTempPathA(DWORD,LPSTR);
static DWORD win_GetWindowsDirectoryA(LPSTR,DWORD);
static DWORD win_GetSystemDirectoryA(LPSTR,DWORD);
static DWORD win_GetModuleFileNameA(HANDLE,LPSTR,DWORD);
static DWORD win_GetModuleFileNameW(HANDLE,UINT16*,DWORD);
static DWORD win_GetFullPathNameA(LPCSTR,DWORD,LPSTR,char**);
static DWORD win_ExpandEnvironmentStringsA(LPCSTR,LPSTR,DWORD);
static BOOL win_SetProcessDPIAware(void);
static int  win_SetProcessDpiAwareness(int);
static int  win_GetDpiForWindow(HANDLE);
static int  win_GetDpiForSystem(void);
static HANDLE win_CreateThread(void*,SIZE_T,void*,void*,DWORD,DWORD*);
static DWORD win_WaitForSingleObject(HANDLE,DWORD);
static DWORD win_WaitForMultipleObjects(DWORD,const HANDLE*,BOOL,DWORD);
static HANDLE win_CreateEventA(void*,BOOL,BOOL,LPCSTR);
static HANDLE win_CreateEventW(void*,BOOL,BOOL,const UINT16*);
static BOOL win_SetEvent(HANDLE);
static BOOL win_ResetEvent(HANDLE);
static HANDLE win_CreateMutexA(void*,BOOL,LPCSTR);
static BOOL win_ReleaseMutex(HANDLE);
static DWORD win_TlsAlloc(void);
static BOOL win_TlsSetValue(DWORD,void*);
static void *win_TlsGetValue(DWORD);
static BOOL win_TlsFree(DWORD);
static DWORD win_FlsAlloc(void*);
static void *win_FlsGetValue(DWORD);
static BOOL win_FlsSetValue(DWORD,void*);
static BOOL win_FlsFree(DWORD);
static void win_InitializeSListHead(void*);
static void win_RtlCaptureContext(void*);
static void *win_RtlLookupFunctionEntry(UINT64,UINT64*,void*);
static void *win_RtlVirtualUnwind(DWORD,UINT64,UINT64,void*,void*,void**,UINT64*,void*);
static void win_RtlUnwindEx(void*,void*,void*,void*,void*,void*);
static UINTN win_InterlockedIncrement(UINTN*);
static UINTN win_InterlockedDecrement(UINTN*);
static UINTN win_InterlockedExchange(UINTN*,UINTN);
static BOOL win_QueryPerformanceCounter(INT64*);
static BOOL win_QueryPerformanceFrequency(INT64*);
static void win_GetSystemTime(void*);
static void win_GetLocalTime(void*);
static void win_GetSystemTimeAsFileTime(void*);
static int  win_RegOpenKeyExA(HANDLE,LPCSTR,DWORD,DWORD,HANDLE*);
static int  win_RegOpenKeyExW(HANDLE,const UINT16*,DWORD,DWORD,HANDLE*);
static int  win_RegOpenKeyA(HANDLE,LPCSTR,HANDLE*);
static int  win_RegCloseKey(HANDLE);
static int  win_RegQueryValueExA(HANDLE,LPCSTR,DWORD*,DWORD*,UINT8*,DWORD*);
static int  win_RegQueryValueExW(HANDLE,const UINT16*,DWORD*,DWORD*,UINT8*,DWORD*);
static int  win_RegCreateKeyExA(HANDLE,LPCSTR,DWORD,LPSTR,DWORD,DWORD,void*,HANDLE*,DWORD*);
static int  win_RegSetValueExA(HANDLE,LPCSTR,DWORD,DWORD,const UINT8*,DWORD);
static int  win_RegSetValueA(HANDLE,LPCSTR,DWORD,LPCSTR,DWORD);
static int  win_RegDeleteValueA(HANDLE,LPCSTR);
static int  win_CoInitialize(void*);
static int  win_CoInitializeEx(void*,DWORD);
static void win_CoUninitialize(void);
static int  win_CoCreateInstance(const void*,void*,DWORD,const void*,void*);
static DWORD win_FormatMessageA(DWORD,const void*,DWORD,DWORD,LPSTR,DWORD,void*);
static BOOL win_CreateProcessA(LPCSTR,LPSTR,void*,void*,BOOL,DWORD,void*,LPCSTR,void*,void*);
static BOOL win_CreateProcessW(const UINT16*,UINT16*,void*,void*,BOOL,DWORD,void*,const UINT16*,void*,void*);
static UINTN win_ShellExecuteA(void*,LPCSTR,LPCSTR,LPCSTR,LPCSTR,int);
static BOOL win_SHGetFolderPathA(void*,int,void*,DWORD,LPSTR);
static HANDLE win_RegisterClassExW(const void*);
static HANDLE win_RegisterClassW(const void*);
static HANDLE win_CreateWindowExW(DWORD,const UINT16*,const UINT16*,DWORD,int,int,int,int,HANDLE,HANDLE,HANDLE,void*);
static HANDLE win_CreateWindowW(const UINT16*,const UINT16*,DWORD,int,int,int,int,HANDLE,HANDLE,HANDLE,void*);
static UINTN win_DefWindowProcW(HANDLE,UINT,UINTN,INTN);
static BOOL win_SetWindowTextW(HANDLE,const UINT16*);
static BOOL win_GetMessageW(void*,HANDLE,UINT,UINT);
static UINTN win_DispatchMessageW(const void*);
static BOOL win_PostMessageW(HANDLE,UINT,UINTN,INTN);
static UINTN win_SendMessageW(HANDLE,UINT,UINTN,INTN);
static BOOL win_PeekMessageW(void*,HANDLE,UINT,UINT,UINT);
static HANDLE win_LoadIconW(HANDLE,const UINT16*);
static HANDLE win_LoadCursorW(HANDLE,const UINT16*);
static int win_SetWindowLongA(HANDLE,int,int);
static int win_GetWindowLongA(HANDLE,int);
static UINTN win_SetWindowLongPtrA(HANDLE,int,UINTN);
static UINTN win_GetWindowLongPtrA(HANDLE,int);
static int win_SetWindowLongW(HANDLE,int,int);
static int win_GetWindowLongW(HANDLE,int);
static HANDLE win_CreateFileW(const UINT16*,DWORD,DWORD,void*,DWORD,DWORD,HANDLE);
static BOOL win_DeleteFileW(const UINT16*);
static BOOL win_CreateDirectoryW(const UINT16*,void*);
static DWORD win_GetFileAttributesW(const UINT16*);
static BOOL win_MoveFileA(LPCSTR,LPCSTR);
static BOOL win_MoveFileW(const UINT16*,const UINT16*);
static BOOL win_CopyFileA(LPCSTR,LPCSTR,BOOL);
static BOOL win_CopyFileW(const UINT16*,const UINT16*,BOOL);
static BOOL win_GetFileSizeEx(HANDLE,INT64*);
static BOOL win_SetFilePointerEx(HANDLE,INT64,INT64*,DWORD);
/* NOTE: MessageBoxW already forward + implemented */

/* forward declarations for WEmu GUI */
static UINTN win_RegisterClassA(const void*);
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
    /* Win10-era */
    A("kernel32.dll", "GetVersionExA",          win_GetVersionExA),
    A("kernel32.dll", "GetVersionExW",          win_GetVersionExW),
    A("ntdll.dll",    "RtlGetVersion",          win_RtlGetVersion),
    A("kernel32.dll", "GetSystemInfo",          win_GetSystemInfo),
    A("kernel32.dll", "GlobalMemoryStatusEx",   win_GlobalMemoryStatusEx),
    A("kernel32.dll", "GetComputerNameA",       win_GetComputerNameA),
    A("kernel32.dll", "GetComputerNameW",       win_GetComputerNameW),
    A("advapi32.dll", "GetUserNameA",           win_GetUserNameA),
    A("kernel32.dll", "GetTempPathA",           win_GetTempPathA),
    A("kernel32.dll", "GetWindowsDirectoryA",   win_GetWindowsDirectoryA),
    A("kernel32.dll", "GetSystemDirectoryA",    win_GetSystemDirectoryA),
    A("kernel32.dll", "GetModuleFileNameA",     win_GetModuleFileNameA),
    A("kernel32.dll", "GetModuleFileNameW",     win_GetModuleFileNameW),
    A("kernel32.dll", "GetFullPathNameA",       win_GetFullPathNameA),
    A("kernel32.dll", "ExpandEnvironmentStringsA", win_ExpandEnvironmentStringsA),
    A("kernel32.dll", "GetStartupInfoA",       win_GetStartupInfoA),
    A("user32.dll",   "SetProcessDPIAware",     win_SetProcessDPIAware),
    A("user32.dll",   "SetProcessDpiAwareness", win_SetProcessDpiAwareness),
    A("user32.dll",   "GetDpiForWindow",        win_GetDpiForWindow),
    A("user32.dll",   "GetDpiForSystem",        win_GetDpiForSystem),
    /* threads */
    A("kernel32.dll", "CreateThread",           win_CreateThread),
    A("kernel32.dll", "WaitForSingleObject",    win_WaitForSingleObject),
    A("kernel32.dll", "WaitForMultipleObjects", win_WaitForMultipleObjects),
    A("kernel32.dll", "CreateEventA",           win_CreateEventA),
    A("kernel32.dll", "CreateEventW",           win_CreateEventW),
    A("kernel32.dll", "SetEvent",               win_SetEvent),
    A("kernel32.dll", "ResetEvent",             win_ResetEvent),
    A("kernel32.dll", "CreateMutexA",           win_CreateMutexA),
    A("kernel32.dll", "ReleaseMutex",           win_ReleaseMutex),
    A("kernel32.dll", "TlsAlloc",               win_TlsAlloc),
    A("kernel32.dll", "TlsSetValue",            win_TlsSetValue),
    A("kernel32.dll", "InterlockedIncrement",   win_InterlockedIncrement),
    A("kernel32.dll", "InterlockedDecrement",   win_InterlockedDecrement),
    A("kernel32.dll", "InterlockedExchange",    win_InterlockedExchange),
    /* time */
    A("kernel32.dll", "QueryPerformanceCounter", win_QueryPerformanceCounter),
    A("kernel32.dll", "QueryPerformanceFrequency", win_QueryPerformanceFrequency),
    A("kernel32.dll", "GetSystemTime",          win_GetSystemTime),
    A("kernel32.dll", "GetLocalTime",           win_GetLocalTime),
    A("kernel32.dll", "GetSystemTimeAsFileTime",win_GetSystemTimeAsFileTime),
    /* registry stubs */
    A("advapi32.dll", "RegOpenKeyExA",          win_RegOpenKeyExA),
    A("advapi32.dll", "RegOpenKeyExW",          win_RegOpenKeyExW),
    A("advapi32.dll", "RegOpenKeyA",            win_RegOpenKeyA),
    A("advapi32.dll", "RegCloseKey",            win_RegCloseKey),
    A("advapi32.dll", "RegQueryValueExA",       win_RegQueryValueExA),
    A("advapi32.dll", "RegQueryValueExW",       win_RegQueryValueExW),
    A("advapi32.dll", "RegCreateKeyExA",        win_RegCreateKeyExA),
    A("advapi32.dll", "RegSetValueExA",         win_RegSetValueExA),
    A("advapi32.dll", "RegSetValueA",           win_RegSetValueA),
    A("advapi32.dll", "RegDeleteValueA",        win_RegDeleteValueA),
    /* COM safe no-ops */
    A("ole32.dll",    "CoInitialize",           win_CoInitialize),
    A("ole32.dll",    "CoInitializeEx",         win_CoInitializeEx),
    A("ole32.dll",    "CoUninitialize",         win_CoUninitialize),
    A("ole32.dll",    "CoCreateInstance",       win_CoCreateInstance),
    /* process / shell */
    A("kernel32.dll", "FormatMessageA",         win_FormatMessageA),
    A("kernel32.dll", "CreateProcessA",         win_CreateProcessA),
    A("kernel32.dll", "CreateProcessW",         win_CreateProcessW),
    A("shell32.dll",  "ShellExecuteA",          win_ShellExecuteA),
    A("shell32.dll",  "SHGetFolderPathA",       win_SHGetFolderPathA),
    /* wide windowing */
    A("user32.dll",   "RegisterClassExW",       win_RegisterClassExW),
    A("user32.dll",   "RegisterClassW",         win_RegisterClassW),
    A("user32.dll",   "CreateWindowExW",        win_CreateWindowExW),
    A("user32.dll",   "CreateWindowW",          win_CreateWindowW),
    A("user32.dll",   "DefWindowProcW",         win_DefWindowProcW),
    A("user32.dll",   "SetWindowTextW",         win_SetWindowTextW),
    A("user32.dll",   "GetMessageW",            win_GetMessageW),
    A("user32.dll",   "DispatchMessageW",       win_DispatchMessageW),
    A("user32.dll",   "PostMessageW",           win_PostMessageW),
    A("user32.dll",   "SendMessageW",           win_SendMessageW),
    A("user32.dll",   "PeekMessageW",           win_PeekMessageW),
    A("user32.dll",   "LoadIconW",              win_LoadIconW),
    A("user32.dll",   "LoadCursorW",            win_LoadCursorW),
    A("user32.dll",   "SetWindowLongA",         win_SetWindowLongA),
    A("user32.dll",   "GetWindowLongA",         win_GetWindowLongA),
    A("user32.dll",   "SetWindowLongPtrA",      win_SetWindowLongPtrA),
    A("user32.dll",   "GetWindowLongPtrA",      win_GetWindowLongPtrA),
    A("user32.dll",   "SetWindowLongW",         win_SetWindowLongW),
    A("user32.dll",   "GetWindowLongW",         win_GetWindowLongW),
    /* wide + extended file */
    A("kernel32.dll", "CreateFileW",            win_CreateFileW),
    A("kernel32.dll", "DeleteFileW",            win_DeleteFileW),
    A("kernel32.dll", "CreateDirectoryW",       win_CreateDirectoryW),
    A("kernel32.dll", "GetFileAttributesW",     win_GetFileAttributesW),
    A("kernel32.dll", "MoveFileA",              win_MoveFileA),
    A("kernel32.dll", "MoveFileW",              win_MoveFileW),
    A("kernel32.dll", "CopyFileA",              win_CopyFileA),
    A("kernel32.dll", "CopyFileW",              win_CopyFileW),
    A("kernel32.dll", "GetFileSizeEx",          win_GetFileSizeEx),
    A("kernel32.dll", "SetFilePointerEx",       win_SetFilePointerEx),
    A("kernel32.dll", "SetFilePointer",         win_SetFilePointer),
    /* Win10 compatibility batch 2 */
    A("user32.dll",   "SetTimer",               (void*)win_SetTimer),
    A("user32.dll",   "KillTimer",              win_KillTimer),
    A("user32.dll",   "GetKeyState",            win_GetKeyState),
    A("user32.dll",   "GetAsyncKeyState",       win_GetAsyncKeyState),
    A("user32.dll",   "MapVirtualKeyA",         win_MapVirtualKey),
    A("user32.dll",   "VkKeyScanA",             win_VkKeyScan),
    A("user32.dll",   "GetCursorPos",           win_GetCursorPos),
    A("user32.dll",   "SetCursorPos",           win_SetCursorPos),
    A("user32.dll",   "GetMessagePos",          win_GetMessagePos),
    /* rect */
    A("user32.dll",   "SetRect",                win_SetRect),
    A("user32.dll",   "SetRectEmpty",           win_SetRectEmpty),
    A("user32.dll",   "CopyRect",               win_CopyRect),
    A("user32.dll",   "InflateRect",            win_InflateRect),
    A("user32.dll",   "OffsetRect",             win_OffsetRect),
    A("user32.dll",   "IsRectEmpty",            win_IsRectEmpty),
    A("user32.dll",   "PtInRect",               win_PtInRect),
    A("user32.dll",   "IntersectRect",          win_IntersectRect),
    A("user32.dll",   "UnionRect",              win_UnionRect),
    A("user32.dll",   "AdjustWindowRect",       win_AdjustWindowRect),
    A("user32.dll",   "AdjustWindowRectEx",     win_AdjustWindowRectEx),
    A("user32.dll",   "MapWindowPoints",        win_MapWindowPoints),
    A("user32.dll",   "WindowFromPoint",        win_WindowFromPoint),
    /* window queries */
    A("user32.dll",   "FindWindowA",            win_FindWindowA),
    A("user32.dll",   "FindWindowW",            win_FindWindowW),
    A("user32.dll",   "GetWindowTextA",         win_GetWindowTextA),
    A("user32.dll",   "GetWindowTextLengthA",   win_GetWindowTextLengthA),
    A("user32.dll",   "GetClassNameA",          win_GetClassNameA),
    A("user32.dll",   "IsWindowVisible",        win_IsWindowVisible),
    A("user32.dll",   "EnableWindow",           win_EnableWindow),
    A("user32.dll",   "BringWindowToTop",       win_BringWindowToTop),
    A("user32.dll",   "GetForegroundWindow",    win_GetForegroundWindow),
    A("user32.dll",   "GetActiveWindow",        win_GetActiveWindow),
    A("user32.dll",   "SetActiveWindow",        win_SetActiveWindow),
    A("user32.dll",   "GetParent",              win_GetParent),
    A("user32.dll",   "SetParent",              win_SetParent),
    A("user32.dll",   "GetWindowDC",            win_GetWindowDC),
    A("user32.dll",   "SystemParametersInfoA",  win_SystemParametersInfoA),
    A("user32.dll",   "GetWindowThreadProcessId", win_GetWindowThreadProcessId),
    A("user32.dll",   "RegisterWindowMessageA", win_RegisterWindowMessageA),
    A("user32.dll",   "WaitMessage",            win_WaitMessage),
    A("user32.dll",   "MsgWaitForMultipleObjects", win_MsgWaitForMultipleObjects),
    A("user32.dll",   "PostThreadMessageA",     win_PostThreadMessageA),
    A("user32.dll",   "InSendMessage",          win_InSendMessage),
    /* GDI */
    A("gdi32.dll",    "CreateCompatibleDC",     win_CreateCompatibleDC),
    A("gdi32.dll",    "DeleteDC",               win_DeleteDC),
    A("gdi32.dll",    "CreateCompatibleBitmap", win_CreateCompatibleBitmap),
    A("gdi32.dll",    "CreateBitmap",           win_CreateBitmap),
    A("gdi32.dll",    "Rectangle",              win_Rectangle),
    A("gdi32.dll",    "Ellipse",                win_Ellipse),
    A("gdi32.dll",    "LineTo",                 win_LineTo),
    A("gdi32.dll",    "MoveToEx",               win_MoveToEx),
    A("gdi32.dll",    "PatBlt",                 win_PatBlt),
    A("gdi32.dll",    "FrameRect",              win_FrameRect),
    A("user32.dll",   "FrameRect",              win_FrameRect),
    A("user32.dll",   "FillRect",               win_FillRect),
    A("gdi32.dll",    "BitBlt",                 win_BitBlt),
    A("gdi32.dll",    "StretchBlt",             win_StretchBlt),
    A("gdi32.dll",    "GetObjectA",             win_GetObject),
    A("gdi32.dll",    "CreateFontA",            win_CreateFontA),
    A("gdi32.dll",    "CreateFontIndirectA",    win_CreateFontIndirectA),
    A("gdi32.dll",    "CreatePen",              win_CreatePen),
    A("gdi32.dll",    "GetTextMetricsA",        win_GetTextMetricsA),
    A("gdi32.dll",    "GetTextExtentPoint32A",  win_GetTextExtentPoint32A),
    A("gdi32.dll",    "SetBkMode",              win_SetBkMode),
    A("gdi32.dll",    "ExtTextOutA",            win_ExtTextOutA),
    A("kernel32.dll", "IsDBCSLeadByte",        win_IsDBCSLeadByte),
    A("kernel32.dll", "LoadLibraryA",       win_LoadLibraryA),
    A("kernel32.dll", "GetProcAddress",     win_GetProcAddress),
    A("kernel32.dll", "GetCommandLineA",    win_GetCommandLineA),
    A("kernel32.dll", "GetEnvironmentVariableA", win_GetEnvironmentVariableA),
    A("kernel32.dll", "GetEnvironmentVariableW", win_GetEnvironmentVariableW),
    A("kernel32.dll", "SetEnvironmentVariableA", win_SetEnvironmentVariableA),
    A("kernel32.dll", "SetEnvironmentVariableW", win_SetEnvironmentVariableW),
    A("kernel32.dll", "lstrlenW",              win_lstrlenW),
    A("kernel32.dll", "lstrcpyW",              win_lstrcpyW),
    A("kernel32.dll", "lstrcatW",              win_lstrcatW),
    A("kernel32.dll", "WriteConsoleW",         win_WriteConsoleW),
    A("kernel32.dll", "ReadConsoleW",          win_ReadConsoleW),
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
    A("kernel32.dll", "FindFirstFileW",        win_FindFirstFileW),
    A("kernel32.dll", "FindNextFileA",         win_FindNextFileA),
    A("kernel32.dll", "FindNextFileW",         win_FindNextFileW),
    A("kernel32.dll", "FindClose",             win_FindClose),
    /* console/file/time/CRT additions */
    A("user32.dll",   "CharLowerA",             win_CharLowerA),
    A("user32.dll",   "CharLowerW",             win_CharLowerW),
    A("user32.dll",   "CharUpperA",             win_CharUpperA),
    A("user32.dll",   "CharUpperW",             win_CharUpperW),
    A("user32.dll",   "CharNextA",              win_CharNextA),
    A("user32.dll",   "CharPrevA",              win_CharPrevA),
    A("user32.dll",   "CharPrevExA",            win_CharPrevExA),
    A("kernel32.dll", "CompareFileTime",        win_CompareFileTime),
    A("kernel32.dll", "DosDateTimeToFileTime",  win_DosDateTimeToFileTime),
    A("kernel32.dll", "FileTimeToDosDateTime",  win_FileTimeToDosDateTime),
    A("kernel32.dll", "FileTimeToLocalFileTime",win_FileTimeToLocalFileTime),
    A("kernel32.dll", "FileTimeToSystemTime",   win_FileTimeToSystemTime),
    A("kernel32.dll", "LocalFileTimeToFileTime",win_LocalFileTimeToFileTime),
    A("kernel32.dll", "SystemTimeToFileTime",   win_SystemTimeToFileTime),
    A("kernel32.dll", "GetFileTime",            win_GetFileTime),
    A("kernel32.dll", "SetFileTime",            win_SetFileTime),
    A("kernel32.dll", "FlushFileBuffers",       win_FlushFileBuffers),
    A("kernel32.dll", "SetEndOfFile",           win_SetEndOfFile),
    A("kernel32.dll", "GetFileType",            win_GetFileType),
    A("kernel32.dll", "GetFileInformationByHandle", win_GetFileInformationByHandle),
    A("kernel32.dll", "LockFile",               win_LockFile),
    A("kernel32.dll", "UnlockFile",             win_UnlockFile),
    A("kernel32.dll", "GetFileAttributesExA",   win_GetFileAttributesExA),
    A("kernel32.dll", "SetFileAttributesA",     win_SetFileAttributesA),
    A("kernel32.dll", "RemoveDirectoryA",       win_RemoveDirectoryA),
    A("kernel32.dll", "GetTempFileNameA",       win_GetTempFileNameA),
    A("kernel32.dll", "GetTempFileNameW",       win_GetTempFileNameA),   /* W best-effort alias */
    /* console */
    A("kernel32.dll", "GetConsoleMode",         win_GetConsoleMode),
    A("kernel32.dll", "SetConsoleMode",         win_SetConsoleMode),
    A("kernel32.dll", "SetConsoleTitleA",       win_SetConsoleTitleA),
    A("kernel32.dll", "GetConsoleTitleA",       win_GetConsoleTitleA),
    A("kernel32.dll", "AllocConsole",           win_AllocConsole),
    A("kernel32.dll", "FreeConsole",            win_FreeConsole),
    A("kernel32.dll", "GetConsoleWindow",       win_GetConsoleWindow),
    /* codepages + locale */
    A("kernel32.dll", "GetACP",                 win_GetACP),
    A("kernel32.dll", "GetOEMCP",               win_GetOEMCP),
    A("kernel32.dll", "GetCPInfo",              win_GetCPInfo),
    A("kernel32.dll", "AreFileApisANSI",        win_AreFileApisANSI),
    A("kernel32.dll", "GetVersion",             win_GetVersion),
    A("kernel32.dll", "GetStringTypeA",         win_GetStringTypeA),
    A("kernel32.dll", "GetStringTypeW",         win_GetStringTypeW),
    A("kernel32.dll", "LCMapStringA",           win_LCMapStringA),
    A("kernel32.dll", "LCMapStringW",           win_LCMapStringW),
    A("kernel32.dll", "CompareStringA",         win_CompareStringA),
    A("kernel32.dll", "CompareStringW",         win_CompareStringW),
    /* environment strings + paths */
    A("kernel32.dll", "GetEnvironmentStrings",  win_GetEnvironmentStrings),
    A("kernel32.dll", "GetEnvironmentStringsA", win_GetEnvironmentStrings),
    A("kernel32.dll", "GetEnvironmentStringsW", win_GetEnvironmentStringsW),
    A("kernel32.dll", "FreeEnvironmentStringsA", win_FreeEnvironmentStringsA),
    A("kernel32.dll", "FreeEnvironmentStringsW", win_FreeEnvironmentStringsW),
    A("kernel32.dll", "FreeEnvironmentStringsA",win_FreeEnvironmentStringsA),
    A("kernel32.dll", "FreeEnvironmentStringsW",win_FreeEnvironmentStringsW),
    A("kernel32.dll", "GetCommandLineW",        win_GetCommandLineW),
    A("kernel32.dll", "GetCurrentDirectoryW",   win_GetCurrentDirectoryW),
    A("kernel32.dll", "GetFullPathNameW",       win_GetFullPathNameW),
    A("kernel32.dll", "GetTempPathW",           win_GetTempPathW),
    A("kernel32.dll", "GetWindowsDirectoryW",   win_GetWindowsDirectoryW),
    A("kernel32.dll", "GetProcessTimes",        win_GetProcessTimes),
    /* safe checks + heap */
    A("kernel32.dll", "IsBadReadPtr",           win_IsBadReadPtr),
    A("kernel32.dll", "IsBadWritePtr",          win_IsBadWritePtr),
    A("kernel32.dll", "IsBadCodePtr",           win_IsBadCodePtr),
    A("kernel32.dll", "HeapReAlloc",            win_HeapReAlloc),
    A("kernel32.dll", "HeapSize",               win_HeapSize),
    A("kernel32.dll", "HeapDestroy",            win_HeapDestroy),
    /* semaphore + file mapping */
    A("kernel32.dll", "CreateSemaphoreA",       win_CreateSemaphoreA),
    A("kernel32.dll", "ReleaseSemaphore",       win_ReleaseSemaphore),
    A("kernel32.dll", "CreateFileMappingA",     win_CreateFileMappingA),
    A("kernel32.dll", "MapViewOfFile",          win_MapViewOfFile),
    A("kernel32.dll", "UnmapViewOfFile",        win_UnmapViewOfFile),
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
    /* extended GUI */
    A("user32.dll",   "RegisterClassExA",      win_RegisterClassExA),
    A("user32.dll",   "PostMessageA",          win_PostMessageA),
    A("user32.dll",   "SendMessageA",          win_SendMessageA),
    A("user32.dll",   "GetWindowRect",         win_GetWindowRect),
    A("user32.dll",   "SetWindowPos",          win_SetWindowPos),
    A("user32.dll",   "IsWindow",              win_IsWindow),
    A("user32.dll",   "BeginPaint",            win_BeginPaint),
    A("user32.dll",   "EndPaint",              win_EndPaint),
    A("user32.dll",   "LoadIconA",             win_LoadIconA),
    A("user32.dll",   "LoadCursorA",           win_LoadCursorA),
    A("user32.dll",   "LoadImageA",            win_LoadImageA),
    A("user32.dll",   "GetSysColor",           win_GetSysColor),
    A("user32.dll",   "GetSysColorBrush",      win_GetSysColorBrush),
    A("user32.dll",   "GetSystemMetrics",      win_GetSystemMetrics),
    A("user32.dll",   "ShowCursor",            win_ShowCursor),
    A("user32.dll",   "SetCursor",             win_SetCursor),
    A("user32.dll",   "SetFocus",              win_SetFocus),
    A("user32.dll",   "GetFocus",              win_GetFocus),
    A("user32.dll",   "SetForegroundWindow",   win_SetForegroundWindow),
    A("user32.dll",   "ScreenToClient",        win_ScreenToClient),
    A("user32.dll",   "ClientToScreen",        win_ClientToScreen),
    A("gdi32.dll",    "CreateSolidBrush",      win_CreateSolidBrush),
    A("gdi32.dll",    "GetStockObject",        win_GetStockObject),
    A("gdi32.dll",    "DeleteObject",          win_DeleteObject),
    A("gdi32.dll",    "SelectObject",          win_SelectObject),
    A("gdi32.dll",    "SetBkColor",            win_SetBkColor),
    A("gdi32.dll",    "SetTextColor",          win_SetTextColor),
    /* memory + strings */
    A("kernel32.dll", "LocalAlloc",            win_LocalAlloc),
    A("kernel32.dll", "LocalFree",             win_LocalFree),
    A("kernel32.dll", "GlobalAlloc",           win_GlobalAlloc),
    A("kernel32.dll", "GlobalFree",            win_GlobalFree),
    A("kernel32.dll", "lstrcpyA",              win_lstrcpyA),
    A("kernel32.dll", "CreateFileA",        win_CreateFileA),
    A("kernel32.dll", "GetFileAttributesA", win_GetFileAttributesA),
    A("kernel32.dll", "GetCurrentProcess",  win_GetCurrentProcess),
    A("kernel32.dll", "GetCurrentThread",   win_GetCurrentThread),
    A("kernel32.dll", "GetCurrentProcessId", win_GetCurrentProcessId_stub),
    A("kernel32.dll", "GetCurrentThreadId", win_GetCurrentThreadId_stub),
    A("kernel32.dll", "InitializeCriticalSection", win_InitializeCriticalSection),
    A("kernel32.dll", "InitializeCriticalSectionAndSpinCount", win_InitializeCriticalSectionAndSpinCount),
    A("kernel32.dll", "EnterCriticalSection",      win_EnterCriticalSection),
    A("kernel32.dll", "LeaveCriticalSection",      win_LeaveCriticalSection),
    A("kernel32.dll", "DeleteCriticalSection",     win_DeleteCriticalSection),
    A("kernel32.dll", "TryEnterCriticalSection",   win_TryEnterCriticalSection),
    A("kernel32.dll", "SetUnhandledExceptionFilter", win_SetUnhandledExceptionFilter),
    A("kernel32.dll", "FreeLibrary",        win_FreeLibrary),
    A("kernel32.dll", "LoadLibraryW",       win_LoadLibraryW),
    A("kernel32.dll", "GetModuleHandleW",   win_GetModuleHandleW),
    A("kernel32.dll", "SetHandleCount",     win_SetHandleCount),
    A("kernel32.dll", "GetConsoleCP",       win_GetConsoleCP),
    A("kernel32.dll", "GetConsoleOutputCP", win_GetConsoleOutputCP),
    A("kernel32.dll", "SetConsoleCP",       win_SetConsoleCP),
    A("kernel32.dll", "SetConsoleOutputCP", win_SetConsoleOutputCP),
    A("kernel32.dll", "IsProcessorFeaturePresent", win_IsProcessorFeaturePresent),
    A("user32.dll",   "MessageBoxA",        win_MessageBoxA),
    A("user32.dll",   "MessageBoxW",        win_MessageBoxW),
    /* CRT (the api-ms-win-* forwarders are resolved by name, not by DLL) */

    /* basic WinSock (ws2_32 / wsock32) */
    A("ws2_32.dll",   "WSAStartup",          win_WSAStartup),
    A("ws2_32.dll",   "WSACleanup",          win_WSACleanup),
    A("ws2_32.dll",   "WSAGetLastError",     win_WSAGetLastError),
    A("ws2_32.dll",   "WSASetLastError",     win_WSASetLastError),
    A("ws2_32.dll",   "socket",              win_socket),
    A("ws2_32.dll",   "closesocket",         win_closesocket),
    A("ws2_32.dll",   "shutdown",            win_shutdown),
    A("ws2_32.dll",   "connect",             win_connect),
    A("ws2_32.dll",   "bind",                win_bind),
    A("ws2_32.dll",   "listen",              win_listen),
    A("ws2_32.dll",   "accept",              win_accept),
    A("ws2_32.dll",   "send",                win_send),
    A("ws2_32.dll",   "recv",                win_recv),
    A("ws2_32.dll",   "sendto",              win_sendto),
    A("ws2_32.dll",   "recvfrom",            win_recvfrom),
    A("ws2_32.dll",   "setsockopt",          win_setsockopt),
    A("ws2_32.dll",   "getsockopt",          win_getsockopt),
    A("ws2_32.dll",   "ioctlsocket",         win_ioctlsocket),
    A("ws2_32.dll",   "select",              win_select),
    A("ws2_32.dll",   "htons",               win_htons),
    A("ws2_32.dll",   "htonl",               win_htonl),
    A("ws2_32.dll",   "ntohs",               win_ntohs),
    A("ws2_32.dll",   "ntohl",               win_ntohl),
    A("ws2_32.dll",   "inet_addr",           win_inet_addr),
    A("ws2_32.dll",   "inet_ntoa",           win_inet_ntoa),
    A("ws2_32.dll",   "gethostbyname",       win_gethostbyname),
    A("ws2_32.dll",   "getaddrinfo",         win_getaddrinfo),
    A("ws2_32.dll",   "freeaddrinfo",        win_freeaddrinfo),
    A("wsock32.dll",  "WSAStartup",          win_WSAStartup),
    A("wsock32.dll",  "socket",              win_socket),
    A("wsock32.dll",  "connect",             win_connect),
    A("wsock32.dll",  "send",                win_send),
    A("wsock32.dll",  "recv",                win_recv),
    A("wsock32.dll",  "closesocket",         win_closesocket),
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
    /* CRT batch */
    A("msvcrt.dll", "strcpy",                   (void*)win_strcpy),
    A("msvcrt.dll", "strncpy",                  (void*)win_strncpy),
    A("msvcrt.dll", "strcat",                   (void*)win_strcat),
    A("msvcrt.dll", "strncat",                  (void*)win_strncat),
    A("msvcrt.dll", "stricmp",                  (void*)win_stricmp),
    A("msvcrt.dll", "_stricmp",                 (void*)win_stricmp),
    A("msvcrt.dll", "strcmpi",                  (void*)win_stricmp),
    A("msvcrt.dll", "memcmp",                   (void*)win_memcmp),
    A("msvcrt.dll", "memmove",                  (void*)win_memmove),
    A("msvcrt.dll", "memcpy",                   (void*)wemu_memcpy),   /* have */
    A("msvcrt.dll", "strchr",                   (void*)win_strchr),
    A("msvcrt.dll", "strrchr",                  (void*)win_strrchr),
    A("msvcrt.dll", "strstr",                   (void*)win_strstr),
    A("msvcrt.dll", "strdup",                   (void*)win_strdup),
    A("msvcrt.dll", "_strdup",                  (void*)win_strdup),
    A("msvcrt.dll", "atoi",                     (void*)win_atoi),
    A("msvcrt.dll", "atol",                     (void*)win_atol),
    A("msvcrt.dll", "strtol",                   (void*)win_strtol),
    A("msvcrt.dll", "strtoul",                  (void*)win_strtoul),
    A("msvcrt.dll", "tolower",                  (void*)wc_tolower),
    A("msvcrt.dll", "toupper",                  (void*)wc_toupper),
    A("msvcrt.dll", "_tolower",                 (void*)wc_tolower),
    A("msvcrt.dll", "_toupper",                 (void*)wc_toupper),
    A("msvcrt.dll", "rand",                     (void*)win_rand),
    A("msvcrt.dll", "srand",                    (void*)win_srand),
    A("msvcrt.dll", "time",                     (void*)win_time),
    A("msvcrt.dll", "getenv",                   (void*)win_getenv),
    A("msvcrt.dll", "qsort",                    (void*)win_qsort),
    A("msvcrt.dll", "bsearch",                  (void*)win_bsearch),
    A("msvcrt.dll", "sprintf",                  (void*)win_sprintf),
    A("msvcrt.dll", "_snprintf",                (void*)win__snprintf),
    A("msvcrt.dll", "snprintf",                 (void*)win_snprintf),
    A("msvcrt.dll", "_vsnprintf",               (void*)wemu_vsnprintf),
    A("msvcrt.dll", "__stdio_common_vsprintf",  (void*)wemu_vsprintf),
    A("msvcrt.dll", "__stdio_common_vsprintf_s",(void*)wemu_vsprintf),
    A("msvcrt.dll", "__stdio_common_vsnprintf", (void*)wemu_vsnprintf),
    A("msvcrt.dll", "__stdio_common_vsscanf",   (void*)wemu_vsscanf_ucrt),
    A("msvcrt.dll", "sscanf",                   (void*)win_sscanf),
    A("msvcrt.dll", "lstrcpyA",                 (void*)win_lstrcpyA),
    A("msvcrt.dll", "lstrcpy",                  (void*)win_lstrcpyA),
    A("msvcrt.dll", "strncmp",                  (void*)wemu_strncmp),
    A("msvcrt.dll", "strcmp",                   (void*)strcmp),
    A("msvcrt.dll", "memcpy",                   (void*)wemu_memcpy),
    A("msvcrt.dll", "memset",                   (void*)wemu_memset),
    A("msvcrt.dll", "puts",                     (void*)wemu_puts),
    /* FILE streams */
    A("msvcrt.dll", "fopen",                    (void*)win_fopen),
    A("msvcrt.dll", "_fopen",                   (void*)win_fopen),
    A("msvcrt.dll", "fclose",                   (void*)win_fclose),
    A("msvcrt.dll", "fgets",                    (void*)win_fgets),
    A("msvcrt.dll", "fgetc",                    (void*)win_fgetc),
    A("msvcrt.dll", "getc",                     (void*)win_getc),
    A("msvcrt.dll", "fputc",                    (void*)win_fputc),
    A("msvcrt.dll", "putc",                     (void*)win_fputc),
    A("msvcrt.dll", "fputs",                    (void*)win_fputs),
    A("msvcrt.dll", "fread",                    (void*)win_fread),
    A("msvcrt.dll", "fwrite",                   (void*)win_fwrite),
    A("msvcrt.dll", "fseek",                    (void*)win_fseek),
    A("msvcrt.dll", "ftell",                    (void*)win_ftell),
    A("msvcrt.dll", "rewind",                   (void*)win_rewind),
    A("msvcrt.dll", "feof",                     (void*)win_feof),
    A("msvcrt.dll", "ferror",                   (void*)win_ferror),
    A("msvcrt.dll", "remove",                   (void*)win_remove_file),
    A("msvcrt.dll", "rename",                   (void*)win_rename_file),
    /* fflush re-register harmless duplicate name; override */
    A("msvcrt.dll", "printf",                   (void*)wemu_printf),
    A("msvcrt.dll", "__stdio_common_vfprintf",  (void*)wemu_vfprintf),
    A("msvcrt.dll", "__acrt_iob_func",          (void*)wemu_iob),
    A("msvcrt.dll", "__p__commode",             (void*)wemu_p_int),
    A("msvcrt.dll", "__p__fmode",               (void*)wemu_p_int),
    A("msvcrt.dll", "fflush",                   (void*)win_fflush),
    A("msvcrt.dll", "setvbuf",                  (void*)win_CloseHandle),
    A("msvcrt.dll", "__C_specific_handler",     (void*)wemu_seh),
    /* more kernel32 */
    A("kernel32.dll", "FreeLibrary",            (void*)win_CloseHandle),
    A("msvcrt.dll",   "__p__acmdln",             (void*)wemu_p_acmdln),
    A("kernel32.dll", "TlsGetValue",            win_TlsGetValue),
    A("kernel32.dll", "TlsFree",                win_TlsFree),
    A("kernel32.dll", "FlsAlloc",               win_FlsAlloc),
    A("kernel32.dll", "FlsGetValue",            win_FlsGetValue),
    A("kernel32.dll", "FlsSetValue",            win_FlsSetValue),
    A("kernel32.dll", "FlsFree",                win_FlsFree),
    A("kernel32.dll", "InitializeSListHead",    win_InitializeSListHead),
    A("ntdll.dll",    "RtlCaptureContext",      win_RtlCaptureContext),
    A("ntdll.dll",    "RtlLookupFunctionEntry", win_RtlLookupFunctionEntry),
    A("ntdll.dll",    "RtlVirtualUnwind",       win_RtlVirtualUnwind),
    A("ntdll.dll",    "RtlUnwindEx",            win_RtlUnwindEx),
    A("kernel32.dll", "RtlCaptureContext",      win_RtlCaptureContext),
    A("kernel32.dll", "RtlLookupFunctionEntry", win_RtlLookupFunctionEntry),
    A("kernel32.dll", "RtlVirtualUnwind",       win_RtlVirtualUnwind),
    A("kernel32.dll", "RtlUnwindEx",            win_RtlUnwindEx),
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

typedef struct __attribute__((packed)) {
    UINT32 Characteristics, TimeDateStamp;
    UINT16 MajorVersion, MinorVersion;
    UINT32 Name, Base, NumberOfFunctions, NumberOfNames;
    UINT32 AddressOfFunctions, AddressOfNames, AddressOfNameOrdinals;
} ExportDir;
#ifndef DIR_EXPORT
#define DIR_EXPORT 0
#endif

static void *wemu_find_export(UINT64 base, const char *name){
    if(!base || !name || (UINTN)name < 0x10000) return 0;
    UINT8 *img=(UINT8*)(UINTN)base;
    DosHeader *dos=(DosHeader*)img; if(dos->e_magic!=0x5A4D) return 0;
    UINT8 *nt=img+dos->e_lfanew; if(nt[0]!='P'||nt[1]!='E') return 0;
    FileHeader *fh=(FileHeader*)(nt+4); OptHeader64 *oh=(OptHeader64*)(nt+4+sizeof(FileHeader));
    if(oh->Magic!=PE32_MAGIC) return 0;
    UINT32 exRVA = oh->DataDirectory[DIR_EXPORT].VirtualAddress;
    UINT32 exSz  = oh->DataDirectory[DIR_EXPORT].Size;
    if(!exRVA || !exSz) return 0;
    ExportDir *ex=(ExportDir*)(img+exRVA);
    UINT32 *names=(UINT32*)(img+ex->AddressOfNames);
    UINT16 *ords=(UINT16*)(img+ex->AddressOfNameOrdinals);
    UINT32 *funcs=(UINT32*)(img+ex->AddressOfFunctions);
    for(UINT32 i=0;i<ex->NumberOfNames;i++){
        const char *en=(const char*)(img+names[i]);
        if(ci_eq(en,name)){
            UINT16 ord=ords[i]; if(ord>=ex->NumberOfFunctions) return 0;
            UINT32 frva=funcs[ord]; if(!frva) return 0;
            if(frva>=exRVA && frva<exRVA+exSz) return 0; /* forwarder */
            return (void*)(img+frva);
        }
    }
    return 0;
}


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



/* basic Win32 GUI on the StrangeOS WM, with a real message queue + WndProc */

#define WEMU_WIN_MAX 8
#define WEMU_QUEUE_MAX 32
#define WEMU_CLASS_MAX 16

/* Win32 messages (subset) */
#define WM_CREATE      1
#define WM_DESTROY     2
#define WM_SIZE        5
#define WM_PAINT       15
#define WM_CLOSE       16
#define WM_QUIT        18
#define WM_KEYDOWN     256
#define WM_KEYUP       257
#define WM_CHAR        258
#define WM_MOUSEMOVE   512
#define WM_LBUTTONDOWN 513
#define WM_LBUTTONUP   514
#define WM_RBUTTONDOWN 516
#define WM_RBUTTONUP   517

typedef UINTN (*WemuWndProc)(HANDLE, UINT, UINTN, INTN);   /* LRESULT CALLBACK WndProc */

typedef struct { UINT msg; UINTN wparam; INTN lparam; } WemuMsg;

typedef struct {
    int used; int w, h;
    UINT32 *px;
    char title[64];
    UINT32 bg;
    Window *sw;
    WemuWndProc wndproc;
    WemuMsg queue[WEMU_QUEUE_MAX]; int q_head, q_tail;
    char lines[16][80]; int n_lines;      /* simple text overlay */
} WemuWin;

/* ---- built-in child controls (BUTTON/EDIT/STATIC/CHECKBOX) ---- */
#define WEMU_CHILD_MAX 32
#define WEMU_CH_BUTTON   1
#define WEMU_CH_EDIT     2
#define WEMU_CH_STATIC   3
#define WEMU_CH_CHECKBOX 4
#define WEMU_CH_LISTBOX  5
#define WM_COMMAND_MSG   0x111   /* WM_COMMAND */
typedef struct {
    int used; int type;
    int parent;                /* WemuWin slot */
    int x, y, w, h; int id;
    char text[128];
    int checked;
    int clen;                  /* edit cursor length */
} WemuChild;
static WemuChild g_child[WEMU_CHILD_MAX];
#define WEMU_CHANDLE(i) ((HANDLE)(UINTN)(0x900 + (i)))
#define WEMU_CHINDEX(h) ((int)((UINTN)(h) - 0x900))
static int g_focus_child = -1;
static WemuWin g_wins[WEMU_WIN_MAX];
#define WEMU_WHANDLE(i) ((HANDLE)(UINTN)(0x800 + (i)))
#define WEMU_WINDEX(h)  ((int)((UINTN)(h) - 0x800))

typedef struct { int used; char name[64]; WemuWndProc wndproc; } WemuClass;
static WemuClass g_classes[WEMU_CLASS_MAX];

static int wemu_strcmp(const char *a, const char *b) {
    while (*a && *b) { if (*a != *b) return 1; a++; b++; } return *a != *b;
}
static int wemu_streq_ci(const char *a, const char *b) {
    while (*a && *b) {
        char ca=*a++, cb=*b++;
        if (ca>='A'&&ca<='Z') ca=(char)(ca-'A'+'a');
        if (cb>='A'&&cb<='Z') cb=(char)(cb-'A'+'a');
        if (ca!=cb) return 0;
    }
    return *a==0 && *b==0;
}
static void wemu_strncpy0(char *d, const char *s, int max) { int i=0; if(!s){d[0]=0;return;} while(s[i]&&i<max-1){d[i]=s[i];i++;} d[i]=0; }

static void wemu_post(HANDLE hwnd, UINT msg, UINTN wp, INTN lp) {
    int i = WEMU_WINDEX(hwnd);
    if (i < 0 || i >= WEMU_WIN_MAX || !g_wins[i].used) return;
    WemuWin *win = &g_wins[i];
    int next = (win->q_tail + 1) % WEMU_QUEUE_MAX;
    if (next == win->q_head) return;                 /* queue full: drop */
    win->queue[win->q_tail].msg = msg;
    win->queue[win->q_tail].wparam = wp;
    win->queue[win->q_tail].lparam = lp;
    win->q_tail = next;
}
static int wemu_pop(WemuWin *win, WemuMsg *out) {
    if (win->q_head == win->q_tail) return 0;
    *out = win->queue[win->q_head];
    win->q_head = (win->q_head + 1) % WEMU_QUEUE_MAX;
    return 1;
}

static int wemu_slot_for(Window *w) {
    for (int i=0;i<WEMU_WIN_MAX;i++) if (g_wins[i].used && g_wins[i].sw==w) return i;
    return -1;
}

static int wemu_find_class(const char *name) {
    if (!name) return -1;
    for (int i=0;i<WEMU_CLASS_MAX;i++)
        if (g_classes[i].used && wemu_streq_ci(g_classes[i].name, name)) return i;
    return -1;
}

/* ---- rendering ---- */
extern void gfx_fill_rect(int,int,int,int,UINT32);
extern void gfx_put_pixel(int,int,UINT32);
extern void gfx_draw_string(const char*,int,int,UINT32);

static void wemu_win_draw(Window *w, int cx, int cy, int cw, int ch) {
    WemuWin *win = (WemuWin*)w->state;
    UINT32 bg = win ? win->bg : RGB(240,240,240);
    gfx_fill_rect(cx, cy, cw, ch, bg);
    if (!win) return;
    int slot = wemu_slot_for(w);
    if (win->wndproc && slot >= 0) win->wndproc(WEMU_WHANDLE(slot), WM_PAINT, 0, 0);
    if (win->px) {
        int dw = win->w < cw ? win->w : cw;
        int dh = win->h < ch ? win->h : ch;
        for (int y=0;y<dh;y++) for (int x=0;x<dw;x++)
            gfx_put_pixel(cx+x, cy+y, win->px[y*win->w + x]);
    }
    /* render built-in child controls */
    int slot_ch = wemu_slot_for(w);
    if (slot_ch >= 0) {
        for (int ci=0; ci<WEMU_CHILD_MAX; ci++) {
            WemuChild *ch=&g_child[ci];
            if (!ch->used || ch->parent != slot_ch) continue;
            int x = cx + ch->x, y = cy + ch->y, w2 = ch->w, h = ch->h;
            if (ch->type == WEMU_CH_BUTTON) {
                gfx_fill_rounded_rect(x,y,w2,h,4, RGB(235,235,240));
                /* simple border */
                gfx_fill_rect(x,y,w2,1,RGB(120,120,130)); gfx_fill_rect(x,y+h-1,w2,1,RGB(120,120,130));
                gfx_fill_rect(x,y,1,h,RGB(120,120,130)); gfx_fill_rect(x+w2-1,y,1,h,RGB(120,120,130));
                int tw = gfx_string_width(ch->text,1); int tx = x + (w2 - tw)/2; int ty2 = y + (h - 12)/2;
                gfx_draw_string(ch->text, tx> x+4?tx:x+4, ty2, RGB(20,20,24));
            } else if (ch->type == WEMU_CH_EDIT) {
                gfx_fill_rect(x,y,w2,h,RGB(255,255,255));
                gfx_fill_rect(x,y,w2,1,RGB(120,120,130)); gfx_fill_rect(x,y+h-1,w2,1,RGB(120,120,130));
                gfx_fill_rect(x,y,1,h,RGB(120,120,130)); gfx_fill_rect(x+w2-1,y,1,h,RGB(120,120,130));
                gfx_draw_string(ch->text, x+4, y + (h-12)/2, RGB(20,20,24));
                if (g_focus_child == ci) { int cw = gfx_string_width(ch->text,1); gfx_fill_rect(x+4+cw, y+(h-12)/2, 1, 12, RGB(20,20,24)); }
            } else if (ch->type == WEMU_CH_CHECKBOX) {
                int bs=12; gfx_fill_rect(x,y+(h-bs)/2,bs,bs,RGB(255,255,255)); gfx_fill_rect(x,y+(h-bs)/2,bs,1,RGB(120,120,130)); gfx_fill_rect(x,y+(h-bs)/2+bs-1,bs,1,RGB(120,120,130)); gfx_fill_rect(x,y+(h-bs)/2,1,bs,RGB(120,120,130)); gfx_fill_rect(x+bs-1,y+(h-bs)/2,1,bs,RGB(120,120,130));
                if (ch->checked){ gfx_draw_string("x",x+2,y+(h-bs)/2,RGB(20,20,24)); }
                gfx_draw_string(ch->text, x+bs+6, y+(h-12)/2, RGB(20,20,24));
            } else { /* STATIC + LISTBOX fallback */
                gfx_draw_string(ch->text, x+2, y+(h-12)/2, RGB(20,20,24));
            }
        }
    }
    int ty = cy + 4;
    for (int i = 0; i < win->n_lines; i++) {
        gfx_draw_string(win->lines[i], cx + 6, ty, RGB(20,20,24));
        ty += 12; if (ty > cy + ch - 12) break;
    }
}

static int  wemu_key(Window *w, EFI_INPUT_KEY *k);
static void wemu_mouse(Window *w, int mx, int my, int kind);

App app_wemuwin = {
    .name="WEmu", .icon_kind=ICON_STORE, .accent_kind=1,
    .default_w=480, .default_h=320,
    .open=0, .draw=wemu_win_draw, .close=0,
    .key=wemu_key, .mouse=wemu_mouse, .tick=wemu_win_tick,
};

/* ---- input forwarding ---- */
/* App.key in kernel returns int; wrap */
static int wemu_key(Window *w, EFI_INPUT_KEY *k) {
    int slot = wemu_slot_for(w); if (slot<0 || !k) return 0;
    HANDLE h = WEMU_WHANDLE(slot);
    /* edit control focused: consume printable + backspace + enter */
    if (g_focus_child >= 0 && g_focus_child < WEMU_CHILD_MAX && g_child[g_focus_child].used
        && g_child[g_focus_child].type == WEMU_CH_EDIT && g_child[g_focus_child].parent == slot) {
        WemuChild *ch = &g_child[g_focus_child];
        char c = (char)k->UnicodeChar;
        int len=0; while(ch->text[len]) len++;
        if (c == 8){ if(len>0) ch->text[len-1]=0; return 1; }
        if (c == 13){ wemu_post(h, WM_COMMAND_MSG, (UINTN)ch->id, (INTN)(UINTN)WEMU_CHANDLE(g_focus_child)); return 1; }
        if (c >= 32 && c < 127){ if(len < 126){ ch->text[len]=c; ch->text[len+1]=0; } wemu_post(h, 258, (UINTN)c, 0); return 1; }
        /* swallow key when editing */
        return 1;
    }
    UINTN vk = k->UnicodeChar ? (UINTN)(k->UnicodeChar & 0xFF) : (UINTN)(k->ScanCode + 0x200);
    wemu_post(h, WM_KEYDOWN, vk, 0);
    wemu_post(h, WM_KEYUP,   vk, 0);
    if (k->UnicodeChar) wemu_post(h, WM_CHAR, (UINTN)(k->UnicodeChar & 0xFF), 0);
    return 1;
}
static void wemu_mouse(Window *w, int mx, int my, int kind) {
    int slot = wemu_slot_for(w); if (slot<0) return;
    HANDLE h = WEMU_WHANDLE(slot);
    INTN lp = (INTN)((mx & 0xFFFF) | ((my & 0xFFFF) << 16));
    /* built-in child controls hit test */
    if (kind == WM_MOUSE_PRESS) {
        int hit=-1;
        for (int ci=0;ci<WEMU_CHILD_MAX;ci++){ WemuChild *ch=&g_child[ci]; if(!ch->used||ch->parent!=slot) continue;
            if (mx>=ch->x && mx < ch->x+ch->w && my>=ch->y && my < ch->y+ch->h){ hit=ci; break; } }
        if (hit >= 0) {
            WemuChild *ch=&g_child[hit]; g_focus_child=hit;
            if (ch->type==WEMU_CH_BUTTON){ wemu_post(h, WM_COMMAND_MSG, (UINTN)ch->id, (INTN)(UINTN)WEMU_CHANDLE(hit)); }
            else if (ch->type==WEMU_CH_CHECKBOX){ ch->checked = !ch->checked; wemu_post(h, WM_COMMAND_MSG, (UINTN)ch->id, (INTN)(UINTN)WEMU_CHANDLE(hit)); }
            return;   /* don't also forward raw click */
        } else g_focus_child=-1;
    }
    if (kind == WM_MOUSE_PRESS)        wemu_post(h, WM_LBUTTONDOWN, 1, lp);
    else if (kind == WM_MOUSE_RELEASE) wemu_post(h, WM_LBUTTONUP,   0, lp);
    else if (kind == WM_MOUSE_HOVER)   wemu_post(h, WM_MOUSEMOVE,   0, lp);
    else if (kind == WM_MOUSE_RIGHT)   { wemu_post(h, WM_RBUTTONDOWN, 2, lp); wemu_post(h, WM_RBUTTONUP, 0, lp); }
}



/* ================= Win32 windowing APIs ================= */

/* window class registry */
static UINTN win_RegisterClassA(const void *wc) {
    if (!wc) return 0;
    const UINT8 *p = (const UINT8*)wc;
    WemuWndProc wp = *(WemuWndProc *)(p + 8);            /* WNDCLASSA.lpfnWndProc */
    const char *nm = *(const char *const*)(p + 40);       /* WNDCLASSA.lpszClassName */
    int slot=-1; for (int i=0;i<WEMU_CLASS_MAX;i++) if(!g_classes[i].used){slot=i;break;}
    if (slot<0 || !nm) return 0;
    memset(&g_classes[slot],0,sizeof(g_classes[slot]));
    g_classes[slot].used=1; g_classes[slot].wndproc=wp; wemu_strncpy0(g_classes[slot].name,nm,64);
    return 1;   /* ATOM */
}
static UINTN win_RegisterClassExA(const void *wcx) {
    if (!wcx) return 0;
    const UINT8 *p = (const UINT8*)wcx;
    WemuWndProc wp = *(WemuWndProc *)(p + 8);            /* WNDCLASSEXA.lpfnWndProc */
    const char *nm = *(const char *const*)(p + 64);       /* WNDCLASSEXA.lpszClassName */
    int slot=-1; for (int i=0;i<WEMU_CLASS_MAX;i++) if(!g_classes[i].used){slot=i;break;}
    if (slot<0 || !nm) return 0;
    memset(&g_classes[slot],0,sizeof(g_classes[slot]));
    g_classes[slot].used=1; g_classes[slot].wndproc=wp; wemu_strncpy0(g_classes[slot].name,nm,64);
    return 1;
}

static int wemu_strcmp_ci(const char *a, const char *b){ while(*a&&*b){ char ca=*a++,cb=*b++; if(ca>='A'&&ca<='Z')ca+=32; if(cb>='A'&&cb<='Z')cb+=32; if(ca!=cb)return 1; } return *a!=*b; }

static HANDLE win_CreateWindowExA(DWORD ex, LPCSTR cls, LPCSTR name, DWORD style,
                                  int x, int y, int w, int h, HANDLE parent, HANDLE menu, HANDLE inst, void *param) {
    (void)ex;(void)style;(void)x;(void)y;(void)menu;(void)inst;(void)param;

    /* ---- built-in child controls attached to a WEmu parent ---- */
    int ch_type = 0;
    if (cls) {
        if (!wemu_strcmp_ci(cls,"BUTTON")) { /* BS_CHECKBOX(2)/BS_AUTOCHECKBOX(3) */ int bs=style&0xF; ch_type = (bs==2 || bs==3 || bs==4) ? WEMU_CH_CHECKBOX : WEMU_CH_BUTTON; }
        else if (!wemu_strcmp_ci(cls,"EDIT")) ch_type = WEMU_CH_EDIT;
        else if (!wemu_strcmp_ci(cls,"STATIC")) ch_type = WEMU_CH_STATIC;
        else if (!wemu_strcmp_ci(cls,"LISTBOX") || !wemu_strcmp_ci(cls,"COMBOBOX")) ch_type = WEMU_CH_LISTBOX;
    }
    if (ch_type && parent) {
        int pslot = WEMU_WINDEX(parent);
        if (pslot >= 0 && pslot < WEMU_WIN_MAX && g_wins[pslot].used) {
            int ci=-1; for (int i=0;i<WEMU_CHILD_MAX;i++) if(!g_child[i].used){ci=i;break;}
            if (ci >= 0) {
                WemuChild *ch=&g_child[ci]; memset(ch,0,sizeof(*ch));
                ch->used=1; ch->type=ch_type; ch->parent=pslot;
                ch->x = x; ch->y = y; ch->w = w>4?w:4; ch->h = h>4?h:4; ch->id = (int)menu;
                if (name){int k=0;while(name[k]&&k<127){ch->text[k]=name[k];k++;}ch->text[k]=0;}
                /* child window handle */
                HANDLE chw = WEMU_CHANDLE(ci);
                /* send WM_CREATE-ish; skip */
                return chw;
            }
        }
    }

    int slot=-1; for (int i=0;i<WEMU_WIN_MAX;i++) if(!g_wins[i].used){slot=i;break;}
    if (slot<0) return 0;
    WemuWin *win=&g_wins[slot]; memset(win,0,sizeof(*win));
    win->used=1; win->w = w>32?w:320; win->h = h>32?h:240; win->bg=RGB(240,240,240);
    if (win->w>2048) win->w=2048; if (win->h>2048) win->h=2048;
    if (name) wemu_strncpy0(win->title,name,64);
    int ci = wemu_find_class(cls);
    win->wndproc = (ci>=0) ? g_classes[ci].wndproc : 0;
    win->px = (UINT32*)kmalloc((UINTN)win->w * win->h * 4);
    if (win->px) { for (int k=0;k<win->w*win->h;k++) win->px[k]=win->bg; }
    Window *sw = wm_create(&app_wemuwin);
    if (!sw) { if(win->px) kfree(win->px); memset(win,0,sizeof(*win)); return 0; }
    sw->state = win;
    sw->w = win->w + 16; sw->h = win->h + 48;
    win->sw = sw;
    HANDLE hw = WEMU_WHANDLE(slot);
    if (win->wndproc) win->wndproc(hw, WM_CREATE, 0, (INTN)(UINTN)param);
    return hw;
}
static HANDLE win_CreateWindowA(LPCSTR cls, LPCSTR name, DWORD style, int x,int y,int w,int h, HANDLE parent, HANDLE menu, HANDLE inst, void *param) {
    return win_CreateWindowExA(0, cls, name, style, x, y, w, h, parent, menu, inst, param);
}

static int  win_ShowWindow(HANDLE h, int cmd) { (void)cmd; (void)h; return 1; }
static BOOL win_UpdateWindow(HANDLE h) { int i=WEMU_WINDEX(h); if(i>=0&&i<WEMU_WIN_MAX&&g_wins[i].used) wemu_post(h,WM_PAINT,0,0); return WIN_TRUE; }
static BOOL win_DestroyWindow(HANDLE h) {
    int i = WEMU_WINDEX(h); if (i<0||i>=WEMU_WIN_MAX||!g_wins[i].used) return WIN_FALSE;
    WemuWin *win=&g_wins[i];
    if (win->wndproc) win->wndproc(h, WM_DESTROY, 0, 0);
    if (win->sw) wm_close(win->sw);
    if (win->px) kfree(win->px);
    memset(win,0,sizeof(*win));
    return WIN_TRUE;
}
static BOOL win_SetWindowTextA(HANDLE h, LPCSTR text) {
    /* child controls */
    { int ci = WEMU_CHINDEX(h); if (ci>=0 && ci<WEMU_CHILD_MAX && g_child[ci].used){ int k=0; if(text) while(text[k]&&k<127){g_child[ci].text[k]=text[k];k++;} g_child[ci].text[k]=0; return WIN_TRUE; } }
    int i = WEMU_WINDEX(h); if (i<0||i>=WEMU_WIN_MAX||!g_wins[i].used) return WIN_FALSE;
    WemuWin *win=&g_wins[i]; wemu_strncpy0(win->title,text?text:"",64);
    return WIN_TRUE;
}
static BOOL win_GetClientRect(HANDLE h, void *rect) {
    int i = WEMU_WINDEX(h); if (i<0||i>=WEMU_WIN_MAX||!g_wins[i].used) return WIN_FALSE;
    int *r=(int*)rect; r[0]=0; r[1]=0; r[2]=g_wins[i].w; r[3]=g_wins[i].h; return WIN_TRUE;
}
static BOOL win_GetWindowRect(HANDLE h, void *rect) {
    int i = WEMU_WINDEX(h); if (i<0||i>=WEMU_WIN_MAX||!g_wins[i].used) return WIN_FALSE;
    int *r=(int*)rect; int x=8,y=40; if(g_wins[i].sw){x=g_wins[i].sw->x;y=g_wins[i].sw->y;}
    r[0]=x; r[1]=y; r[2]=x+g_wins[i].w; r[3]=y+g_wins[i].h; return WIN_TRUE;
}
static BOOL win_MoveWindow(HANDLE h,int x,int y,int w,int hh,BOOL repaint){
    int i=WEMU_WINDEX(h); if(i<0||i>=WEMU_WIN_MAX||!g_wins[i].used) return WIN_FALSE; (void)repaint;
    WemuWin *win=&g_wins[i]; if(win->sw){win->sw->x=x;win->sw->y=y;win->sw->w=w+16;win->sw->h=hh+48;} return WIN_TRUE;
}
static BOOL win_SetWindowPos(HANDLE h,HANDLE after,int x,int y,int w,int hh,UINT flags){(void)after;(void)flags;return win_MoveWindow(h,x,y,w,hh,1);}
static BOOL win_InvalidateRect(HANDLE h, const void *rect, BOOL erase){(void)rect;(void)erase; wemu_post(h,WM_PAINT,0,0); return WIN_TRUE;}
static UINTN win_DefWindowProcA(HANDLE h,UINT msg,UINTN wp,UINTN lp){
    if (msg==WM_CLOSE){ win_DestroyWindow(h); return 0; }
    (void)wp;(void)lp; return 0;
}
static BOOL win_IsWindow(HANDLE h){int i=WEMU_WINDEX(h);return i>=0&&i<WEMU_WIN_MAX&&g_wins[i].used;}

/* ---- message loop ---- */
static BOOL win_GetMessageA(void *msg, HANDLE h, UINT a, UINT b) {
    (void)a;(void)b;
    if (!msg) return WIN_FALSE;
    UINT8 *m=(UINT8*)msg; for (int i=0;i<32;i++) m[i]=0;
    /* scan windows for a pending message */
    for (int scan=0; scan<WEMU_WIN_MAX; scan++) {
        int slot = h ? WEMU_WINDEX(h) : scan;
        if (slot<0||slot>=WEMU_WIN_MAX||!g_wins[slot].used) { if (h) return WIN_FALSE; else continue; }
        WemuWin *win=&g_wins[slot];
        WemuMsg wm;
        if (wemu_pop(win,&wm)) {
            if (wm.msg == WM_QUIT) { *(UINT*)(m+8)=WM_QUIT; *(UINTN*)(m+16)=wm.wparam; return WIN_FALSE; }
            *(HANDLE*)(m+0)=WEMU_WHANDLE(slot);
            *(UINT*)(m+8)=wm.msg;
            *(UINTN*)(m+16)=wm.wparam;
            *(INTN*)(m+24)=wm.lparam;
            return WIN_TRUE;
        }
        if (h) return WIN_FALSE;
    }
    /* nothing pending: let WM keep painting; block briefly */
    { extern void thread_sleep_ms(UINTN); thread_sleep_ms(4); }
    return WIN_TRUE;   /* return a null message rather than exiting */
}
static BOOL win_PeekMessageA(void *msg,HANDLE h,UINT a,UINT b,UINT rm){(void)a;(void)b;(void)rm;return WIN_FALSE;}
static BOOL win_TranslateMessage(const void *msg){(void)msg;return WIN_FALSE;}
static UINTN win_DispatchMessageA(const void *msg) {
    if (!msg) return 0;
    const UINT8 *m=(const UINT8*)msg;
    HANDLE hwnd=*(HANDLE*)(m+0); UINT msg2=*(const UINT*)(m+8); UINTN wp=*(UINTN*)(m+16); INTN lp=*(INTN*)(m+24);
    int i=WEMU_WINDEX(hwnd); if(i<0||i>=WEMU_WIN_MAX||!g_wins[i].used) return 0;
    WemuWin *win=&g_wins[i];
    if (win->wndproc) return win->wndproc(hwnd,msg2,wp,lp);
    return 0;
}
static BOOL win_PostMessageA(HANDLE h,UINT msg,UINTN wp,INTN lp){ wemu_post(h,msg,wp,lp); return WIN_TRUE; }
static UINTN win_SendMessageA(HANDLE h,UINT msg,UINTN wp,INTN lp){
    /* button controls */
    { int ci=WEMU_CHINDEX(h); if(ci>=0&&ci<WEMU_CHILD_MAX&&g_child[ci].used){
        WemuChild *ch=&g_child[ci];
        if (msg==0xF0 /*BM_GETCHECK*/) return ch->checked ? 1 : 0;
        if (msg==0xF1 /*BM_SETCHECK*/){ ch->checked = wp?1:0; return 0; }
        if (msg==0xF5 /*BM_CLICK*/){ if(ch->parent>=0&&ch->parent<WEMU_WIN_MAX&&g_wins[ch->parent].used) wemu_post(WEMU_WHANDLE(ch->parent), WM_COMMAND_MSG,(UINTN)ch->id,(INTN)h); return 0; }
        if (msg==12 /*WM_SETTEXT*/){ if(lp){int k=0;const char*t=(const char*)(UINTN)lp;while(t[k]&&k<127){ch->text[k]=t[k];k++;}ch->text[k]=0;} return 1; }
        if (msg==13 /*WM_GETTEXT*/){ if(lp&&wp>0){int k=0;char*t=(char*)(UINTN)lp;int max=(int)wp;while(ch->text[k]&&k<max-1){t[k]=ch->text[k];k++;}t[k]=0;return k;} return 0; }
        return 0; } }
    int i=WEMU_WINDEX(h); if(i<0||i>=WEMU_WIN_MAX||!g_wins[i].used) return 0;
    WemuWin *win=&g_wins[i]; if(win->wndproc) return win->wndproc(h,msg,wp,lp); return 0;
}
static void  win_PostQuitMessage(int code){ for(int i=0;i<WEMU_WIN_MAX;i++) if(g_wins[i].used){ wemu_post(WEMU_WHANDLE(i),WM_QUIT,(UINTN)code,0); return; } }

/* DC + painting */
static HANDLE win_GetDC(HANDLE h){ return h; }
static int   win_ReleaseDC(HANDLE h, HANDLE dc){(void)h;(void)dc;return 1;}
static int   win_ReleaseDC_leak(HANDLE h){(void)h;return 1;}

static HANDLE win_BeginPaint(HANDLE h, void *ps){ if(ps){UINT8*p=(UINT8*)ps;for(int i=0;i<32;i++)p[i]=0;} return h; }
static BOOL   win_EndPaint(HANDLE h, const void *ps){(void)h;(void)ps;return WIN_TRUE;}

/* brush / color helpers */
static UINT32 wemu_colref_to_rgb(UINT32 c){
    UINT32 r=c&0xFF, g=(c>>8)&0xFF, b=(c>>16)&0xFF; return RGB(r,g,b);
}
static HANDLE win_CreateSolidBrush(UINT32 color){ /* COLORREF in */ return (HANDLE)(UINTN)color; }
static HANDLE win_GetStockObject(int which){
    UINT32 col = RGB(255,255,255);
    switch(which){
    case 0: col=RGB(255,255,255); break;   /* WHITE_BRUSH */
    case 1: col=RGB(192,192,192); break;   /* LTGRAY_BRUSH */
    case 2: col=RGB(128,128,128); break;   /* GRAY_BRUSH */
    case 3: col=RGB(64,64,64);    break;   /* DKGRAY_BRUSH */
    case 4: col=RGB(0,0,0);       break;   /* BLACK_BRUSH */
    default: col=RGB(255,255,255); break;
    }
    return (HANDLE)(UINTN)col;   /* we hand back colour as brush */
}
static BOOL win_DeleteObject(HANDLE o){(void)o;return WIN_TRUE;}


static UINT32 wemu_brush_color(HANDLE brush, UINT32 dflt){
    UINT32 v=(UINT32)(UINTN)brush;
    if (!v) return dflt;
    if (v==1||v==2||v==3||v==4||v==0xFFFFFFFFu||v==RGB(255,255,255)) { /* stock-like */ }
    /* Our GetStockObject returns actual colours; CreateSolidBrush returns COLORREF.
     * Stock ids < 32 map via win_GetStockObject. */
    if (v < 32) { UINT32 c=(UINT32)(UINTN)win_GetStockObject((int)v); return c==v ? dflt : c; }
    /* COLORREF in Windows is BGR packed; convert. But CreateSolidBrush gave us
     * COLORREF; convert to StrangeOS RGB. */
    return wemu_colref_to_rgb(v);
}

static BOOL win_FillRect(HANDLE hdc, const int *rect, HANDLE brush) {
    int i = WEMU_WINDEX(hdc); if (i<0||i>=WEMU_WIN_MAX||!g_wins[i].used||!rect) return WIN_FALSE;
    WemuWin *win=&g_wins[i]; if (!win->px) return WIN_TRUE;
    UINT32 col = wemu_brush_color(brush, win->bg);
    int x0=rect[0],y0=rect[1],x1=rect[2],y1=rect[3];
    if (x0<0)x0=0; if(y0<0)y0=0; if(x1>win->w)x1=win->w; if(y1>win->h)y1=win->h;
    for (int y=y0;y<y1;y++) for (int x=x0;x<x1;x++) win->px[y*win->w+x]=col;
    return WIN_TRUE;
}

static UINT32 g_wemu_text_col = 0x000000;
static UINT32 g_wemu_bk_col = 0xFFFFFF;
static UINT32 win_SetTextColor(HANDLE hdc,UINT32 c){(void)hdc; UINT32 old=g_wemu_text_col; g_wemu_text_col=wemu_colref_to_rgb(c); return old;}
static UINT32 win_SetBkColor(HANDLE hdc,UINT32 c){(void)hdc; UINT32 old=g_wemu_bk_col; g_wemu_bk_col=wemu_colref_to_rgb(c); return old;}

static const UINT8 g_wemu_font5x7[96][5] = {
{0x00,0x00,0x00,0x00,0x00},{0x00,0x00,0x5F,0x00,0x00},{0x00,0x07,0x00,0x07,0x00},{0x14,0x7F,0x14,0x7F,0x14},
{0x24,0x2A,0x7F,0x2A,0x12},{0x23,0x13,0x08,0x64,0x62},{0x36,0x49,0x55,0x22,0x50},{0x00,0x05,0x03,0x00,0x00},
{0x00,0x1C,0x22,0x41,0x00},{0x00,0x41,0x22,0x1C,0x00},{0x14,0x08,0x3E,0x08,0x14},{0x08,0x08,0x3E,0x08,0x08},
{0x00,0x50,0x30,0x00,0x00},{0x08,0x08,0x08,0x08,0x08},{0x00,0x60,0x60,0x00,0x00},{0x20,0x10,0x08,0x04,0x02},
{0x3E,0x51,0x49,0x45,0x3E},{0x00,0x42,0x7F,0x40,0x00},{0x42,0x61,0x51,0x49,0x46},{0x21,0x41,0x45,0x4B,0x31},
{0x18,0x14,0x12,0x7F,0x10},{0x27,0x45,0x45,0x45,0x39},{0x3C,0x4A,0x49,0x49,0x30},{0x01,0x71,0x09,0x05,0x03},
{0x36,0x49,0x49,0x49,0x36},{0x06,0x49,0x49,0x29,0x1E},{0x00,0x36,0x36,0x00,0x00},{0x00,0x56,0x36,0x00,0x00},
{0x08,0x14,0x22,0x41,0x00},{0x14,0x14,0x14,0x14,0x14},{0x00,0x41,0x22,0x14,0x08},{0x02,0x01,0x51,0x09,0x06},
{0x32,0x49,0x79,0x41,0x3E},{0x7E,0x11,0x11,0x11,0x7E},{0x7F,0x49,0x49,0x49,0x36},{0x3E,0x41,0x41,0x41,0x22},
{0x7F,0x41,0x41,0x22,0x1C},{0x7F,0x49,0x49,0x49,0x41},{0x7F,0x09,0x09,0x09,0x01},{0x3E,0x41,0x49,0x49,0x7A},
{0x7F,0x08,0x08,0x08,0x7F},{0x00,0x41,0x7F,0x41,0x00},{0x20,0x40,0x41,0x3F,0x01},{0x7F,0x08,0x14,0x22,0x41},
{0x7F,0x40,0x40,0x40,0x40},{0x7F,0x02,0x0C,0x02,0x7F},{0x7F,0x04,0x08,0x10,0x7F},{0x3E,0x41,0x41,0x41,0x3E},
{0x7F,0x09,0x09,0x09,0x06},{0x3E,0x41,0x51,0x21,0x5E},{0x7F,0x09,0x19,0x29,0x46},{0x46,0x49,0x49,0x49,0x31},
{0x01,0x01,0x7F,0x01,0x01},{0x3F,0x40,0x40,0x40,0x3F},{0x1F,0x20,0x40,0x20,0x1F},{0x3F,0x40,0x38,0x40,0x3F},
{0x63,0x14,0x08,0x14,0x63},{0x07,0x08,0x70,0x08,0x07},{0x61,0x51,0x49,0x45,0x43},{0x00,0x7F,0x41,0x41,0x00},
{0x02,0x04,0x08,0x10,0x20},{0x00,0x41,0x41,0x7F,0x00},{0x04,0x02,0x01,0x02,0x04},{0x40,0x40,0x40,0x40,0x40},
{0x00,0x01,0x02,0x04,0x00},{0x20,0x54,0x54,0x54,0x78},{0x7F,0x48,0x44,0x44,0x38},{0x38,0x44,0x44,0x44,0x20},
{0x38,0x44,0x44,0x48,0x7F},{0x38,0x54,0x54,0x54,0x18},{0x08,0x7E,0x09,0x01,0x02},{0x0C,0x52,0x52,0x52,0x3E},
{0x7F,0x08,0x04,0x04,0x78},{0x00,0x44,0x7D,0x40,0x00},{0x20,0x40,0x44,0x3D,0x00},{0x7F,0x10,0x28,0x44,0x00},
{0x00,0x41,0x7F,0x40,0x00},{0x7C,0x04,0x18,0x04,0x78},{0x7C,0x08,0x04,0x04,0x78},{0x38,0x44,0x44,0x44,0x38},
{0x7C,0x14,0x14,0x14,0x08},{0x08,0x14,0x14,0x18,0x7C},{0x7C,0x08,0x04,0x04,0x08},{0x48,0x54,0x54,0x54,0x20},
{0x04,0x3F,0x44,0x40,0x20},{0x3C,0x40,0x40,0x20,0x7C},{0x1C,0x20,0x40,0x20,0x1C},{0x3C,0x40,0x30,0x40,0x3C},
{0x44,0x28,0x10,0x28,0x44},{0x0C,0x50,0x50,0x50,0x3C},{0x44,0x64,0x54,0x4C,0x44},{0x00,0x08,0x36,0x41,0x00},
{0x00,0x00,0x7F,0x00,0x00},{0x00,0x41,0x36,0x08,0x00},{0x10,0x08,0x08,0x10,0x08},{0x00,0x00,0x00,0x00,0x00}
};
static void wemu_draw_char5x7(WemuWin *win, int x, int y, char c, UINT32 col){
    if(!win||!win->px) return;
    unsigned char uc=(unsigned char)c; if(uc<32||uc>127) uc='?';
    const UINT8 *g=g_wemu_font5x7[uc-32];
    for(int cx=0;cx<5;cx++){
        UINT8 bits=g[cx];
        for(int cy=0;cy<7;cy++){
            if(bits & (1u<<cy)){
                int px=x+cx, py=y+cy;
                if(px>=0&&py>=0&&px<win->w&&py<win->h) win->px[py*win->w+px]=col;
            }
        }
    }
}
static BOOL win_TextOutA(HANDLE hdc, int x, int y, LPCSTR s, int len) {
    int i = WEMU_WINDEX(hdc); if (i<0||i>=WEMU_WIN_MAX||!g_wins[i].used||!s) return WIN_FALSE;
    WemuWin *win=&g_wins[i];
    if (len < 0) { len=0; while(s[len]) len++; }
    for(int k=0;k<len && s[k];k++) wemu_draw_char5x7(win, x + k*6, y, s[k], g_wemu_text_col);
    if (win->n_lines < 16) {
        int n=len<79?len:79; int k=0;
        while(k<n && s[k]){win->lines[win->n_lines][k]=s[k];k++;} win->lines[win->n_lines][k]=0;
        win->n_lines++;
    }
    return WIN_TRUE;
}
static BOOL win_DrawTextA(HANDLE hdc, LPCSTR s, int len, void *rect, UINT fmt){(void)rect;(void)fmt; return win_TextOutA(hdc,4,4,s?s:"",len);}

/* resources (basic no-op stand-ins that return valid-looking handles) */
static HANDLE win_LoadIconA(HANDLE h, LPCSTR name){(void)h;(void)name;return (HANDLE)(UINTN)1;}
static HANDLE win_LoadCursorA(HANDLE h, LPCSTR name){(void)h;(void)name;return (HANDLE)(UINTN)1;}
static HANDLE win_LoadImageA(HANDLE h, LPCSTR name,UINT type,int cx,int cy,UINT fl){(void)h;(void)name;(void)type;(void)cx;(void)cy;(void)fl;return (HANDLE)(UINTN)1;}
static HANDLE win_GetSysColorBrush(int idx){ return win_GetStockObject(0); }
static UINT32 win_GetSysColor(int idx){(void)idx;return 0xF0F0F0u;}
static int    win_GetSystemMetrics(int idx){ if(idx==0||idx==1) return 1920; if(idx==1) return 1080; return 0; }
static int    win_ShowCursor(BOOL show){(void)show;return 1;}
static HANDLE win_SetCursor(HANDLE c){return c;}
static HANDLE win_SetFocus(HANDLE h){return h;}
static HANDLE win_GetFocus(void){ return 0; }
static BOOL   win_SetForegroundWindow(HANDLE h){(void)h;return WIN_TRUE;}
static BOOL   win_ScreenToClient(HANDLE h, void *pt){(void)h;(void)pt;return WIN_TRUE;}
static BOOL   win_ClientToScreen(HANDLE h, void *pt){(void)h;(void)pt;return WIN_TRUE;}
static int    win_MessageBoxA(void *h, LPCSTR text, LPCSTR cap, UINT type);  /* alias check */

/* string helpers */
static char *win_lstrcpyA(char *dst, LPCSTR src){ char *d=dst; const char *s=src?src:""; while((*d++=*s++)); return dst; }
/* memory */
static HANDLE win_LocalAlloc(UINT flags, SIZE_T sz){(void)flags;void *p=kmalloc(sz?sz:1); return p;}
static HANDLE win_LocalFree(HANDLE h){if(h)kfree(h);return 0;}
static HANDLE win_GlobalAlloc(UINT flags, SIZE_T sz){(void)flags;void *p=kmalloc(sz?sz:1); return p;}
static HANDLE win_GlobalFree(HANDLE h){if(h)kfree(h);return 0;}


/* ===== Win10-era extras ===== */

/* UTF-16LE -> ASCII (best effort, strips high bytes, NUL-safe) */
static void wemu_w2a(const UINT16 *w, char *out, int max) {
    int i=0; if (!w) { if(max>0) out[0]=0; return; }
    while (w[i] && i < max - 1) { UINT16 ch=w[i]; out[i] = (ch < 128) ? (char)ch : '?'; i++; }
    out[i]=0;
}
/* ASCII -> UTF-16LE */
static void wemu_a2w(const char *a, UINT16 *w, int max) {
    int i=0; if (!a) { if(max>0) w[0]=0; return; }
    while (a[i] && i < max - 1) { w[i] = (UINT8)a[i]; i++; }
    w[i]=0;
}

/* ---- version / system ---- */
static BOOL win_GetVersionExA(void *info) {
    UINT8 *p=(UINT8*)info; if(!p) return WIN_FALSE;
    /* OSVERSIONINFOA: dwOSVersionInfoSize@0 dwMajor@4 dwMinor@8 dwBuild@12 dwPlatform@16 szCSD@20 */
    *(DWORD*)(p+4) = 10; *(DWORD*)(p+8) = 0; *(DWORD*)(p+12) = 19045; *(DWORD*)(p+16) = 2;
    p[20]=0; return WIN_TRUE;
}
static BOOL win_GetVersionExW(void *info){ return win_GetVersionExA(info); }
static UINTN win_RtlGetVersion(void *info){ return win_GetVersionExA(info) ? 0 : (UINTN)-1; }

static void win_GetSystemInfo(void *si) {
    UINT8 *p=(UINT8*)si; if(!p) return; for (int i=0;i<48;i++) p[i]=0;
    *(DWORD*)(p+4) = 4096;      /* dwPageSize */
    *(DWORD*)(p+32) = 8;        /* dwNumberOfProcessors (approx; we run one) */
    *(DWORD*)(p+32) = 1;
}
static BOOL win_GlobalMemoryStatusEx(void *mem) {
    UINT8 *p=(UINT8*)mem; if(!p) return WIN_FALSE;
    /* MEMORYSTATUSEX: dwLength@0 dwMemoryLoad@4 ullTotalPhys@8 ullAvailPhys@16
       ullTotalPageFile@24 ullAvailPageFile@32 ullTotalVirtual@40 ullAvailVirtual@48 ullAvailExtended@56 */
    *(UINT64*)(p+8)  = 4ULL*1024*1024*1024;   /* total phys 4G */
    *(UINT64*)(p+16) = 2ULL*1024*1024*1024;   /* avail phys */
    *(UINT64*)(p+24) = *(UINT64*)(p+8); *(UINT64*)(p+32)=*(UINT64*)(p+16);
    *(UINT64*)(p+40) = 0x0000FFFFFFFFFFFFULL; *(UINT64*)(p+48)=0x0000FFFFFFFFFFF0ULL;
    *(DWORD*)(p+4) = 50;
    return WIN_TRUE;
}

static BOOL win_GetComputerNameA(LPSTR buf, DWORD *sz) {
    const char *n="STRANGEOS";
    DWORD need=0; while(n[need]) need++; need++;
    if (!sz) return WIN_FALSE;
    if (!buf || *sz < need) { *sz = need; return WIN_FALSE; }
    for (DWORD i=0;i<need;i++) buf[i]=n[i]; *sz=need-1; return WIN_TRUE;
}
static BOOL win_GetComputerNameW(UINT16 *buf, DWORD *sz) {
    char tmp[64]; DWORD t=sizeof tmp;
    if (!win_GetComputerNameA(tmp,&t)) return WIN_FALSE;
    wemu_a2w(tmp, buf, *sz); *sz = 0; while (buf[*sz]) (*sz)++; return WIN_TRUE;
}
static BOOL win_GetUserNameA(LPSTR buf, DWORD *sz) {
    const char *n="user"; DWORD need=5;
    if (!sz) return WIN_FALSE; if (*sz < need){*sz=need;return WIN_FALSE;}
    for(DWORD i=0;i<need;i++) buf[i]=n[i]; *sz=need-1; return WIN_TRUE;
}

/* paths */
static DWORD win_GetTempPathA(DWORD sz, LPSTR buf){ const char *t="/TMP/"; DWORD n=0; while(t[n])n++; n++; if(sz<n)return n; for(DWORD i=0;i<n;i++)buf[i]=t[i]; return n-1; }
static DWORD win_GetWindowsDirectoryA(LPSTR buf,DWORD sz){ const char *t="C:/WINDOWS"; DWORD n=0; while(t[n])n++; n++; if(sz<n)return n; for(DWORD i=0;i<n;i++)buf[i]=t[i]; return n-1; }
static DWORD win_GetSystemDirectoryA(LPSTR buf,DWORD sz){ const char *t="C:/WINDOWS/system32"; DWORD n=0; while(t[n])n++; n++; if(sz<n)return n; for(DWORD i=0;i<n;i++)buf[i]=t[i]; return n-1; }
static DWORD win_GetModuleFileNameA(HANDLE h,LPSTR buf,DWORD sz){ const char *t="C:/program.exe"; DWORD n=0; while(t[n])n++;n++; if(sz<n)n=sz; for(DWORD i=0;i+1<n;i++)buf[i]=t[i]; if(n)buf[n-1]=0; return n-1; }
static DWORD win_GetModuleFileNameW(HANDLE h,UINT16 *buf,DWORD sz){ char tmp[128]; win_GetModuleFileNameA(h,tmp,sizeof tmp); wemu_a2w(tmp,buf,(int)sz); return 0; }
static DWORD win_GetFullPathNameA(LPCSTR name,DWORD sz,LPSTR buf,char **filepart){ if(!name||!buf)return 0; DWORD n=0; while(name[n])n++; n++; if(sz<n)return n; for(DWORD i=0;i<n;i++)buf[i]=name[i]; if(filepart){*filepart=buf; for(char *p=buf;*p;p++) if(*p=='/'||*p=='\\')*filepart=p+1;} return n-1; }
static DWORD win_ExpandEnvironmentStringsA(LPCSTR in,LPSTR out,DWORD sz){ if(!in||!out||sz==0)return 0; DWORD i=0; while(in[i]&&i<sz-1){out[i]=in[i];i++;} out[i]=0; return i+1; }


/* DPI */
static BOOL win_SetProcessDPIAware(void){ return WIN_TRUE; }
static int  win_SetProcessDpiAwareness(int a){(void)a;return 0;}
static int  win_GetDpiForWindow(HANDLE h){(void)h;return 96;}
static int  win_GetDpiForSystem(void){return 96;}

/* ---- threads ---- */
/* real Win32 threads on top of kernel threads */
typedef DWORD (*Win32ThreadProc)(void*);
typedef struct { Win32ThreadProc fn; void *param; } WemuThrCtx;
static volatile UINTN g_wemu_tid_next = 1;

static void wemu_thr_trampoline(void *arg) {
    WemuThrCtx *tc = (WemuThrCtx*)arg;
    Win32ThreadProc fn = tc->fn; void *param = tc->param;
    kfree(tc);
    if (fn) fn(param);              /* return value not tracked */
}

static HANDLE win_CreateThread(void *sa, SIZE_T stack, void *fn, void *param, DWORD flags, DWORD *tid) {
    (void)sa;(void)stack;(void)flags;
    if (!fn) return 0;
    WemuThrCtx *tc = (WemuThrCtx*)kmalloc(sizeof *tc); if (!tc) return 0;
    tc->fn = (Win32ThreadProc)fn; tc->param = param;
    UINTN id = __sync_add_and_fetch((UINTN*)&g_wemu_tid_next, 1);
    Thread *t = thread_create("wemu-thr", wemu_thr_trampoline, tc);
    if (!t) { kfree(tc); return 0; }
    if (tid) *tid = (DWORD)id;
    return (HANDLE)(UINTN)(0x500 + id);
}
static DWORD win_WaitForSingleObject(HANDLE h,DWORD ms){(void)h;(void)ms;return 0;}   /* WAIT_OBJECT_0 */
static DWORD win_WaitForMultipleObjects(DWORD n,const HANDLE *h,BOOL all,DWORD ms){(void)n;(void)h;(void)all;(void)ms;return 0;}
static HANDLE win_CreateEventA(void *sa,BOOL manual,BOOL init,LPCSTR name){(void)sa;(void)manual;(void)init;(void)name;return (HANDLE)(UINTN)0x300;}
static HANDLE win_CreateEventW(void *sa,BOOL manual,BOOL init,const UINT16 *name){(void)sa;(void)manual;(void)init;(void)name;return (HANDLE)(UINTN)0x300;}
static BOOL win_SetEvent(HANDLE h){(void)h;return WIN_TRUE;}
static BOOL win_ResetEvent(HANDLE h){(void)h;return WIN_TRUE;}
static HANDLE win_CreateMutexA(void *sa,BOOL init,LPCSTR name){(void)sa;(void)init;(void)name;return (HANDLE)(UINTN)0x400;}
static BOOL win_ReleaseMutex(HANDLE h){(void)h;return WIN_TRUE;}
static DWORD g_tls_next = 1;
static void *g_tls_vals[64];
static DWORD win_TlsAlloc(void){ DWORD i=g_tls_next++; if(i<64) g_tls_vals[i]=0; return i; }
static BOOL win_TlsSetValue(DWORD i,void *v){ if(i<64) g_tls_vals[i]=v; return WIN_TRUE; }
static void *win_TlsGetValue(DWORD i){ if(i<64) return g_tls_vals[i]; return 0; }
static BOOL win_TlsFree(DWORD i){ if(i<64) g_tls_vals[i]=0; return WIN_TRUE; }
static DWORD win_FlsAlloc(void *cb){ (void)cb; return win_TlsAlloc(); }
static BOOL win_FlsSetValue(DWORD i,void *v){ return win_TlsSetValue(i,v); }
static void *win_FlsGetValue(DWORD i){ return win_TlsGetValue(i); }
static BOOL win_FlsFree(DWORD i){ return win_TlsFree(i); }
static void win_InitializeSListHead(void *h){ if(h) memset(h,0,16); }
static void win_RtlCaptureContext(void *ctx){ if(ctx) memset(ctx,0,1232); }
static void *win_RtlLookupFunctionEntry(UINT64 pc, UINT64 *base, void *hist){ (void)pc; if(base)*base=0; (void)hist; return 0; }
static void *win_RtlVirtualUnwind(DWORD type, UINT64 base, UINT64 pc, void *entry, void *ctx, void **handler, UINT64 *est, void *kn){ (void)type;(void)base;(void)pc;(void)entry;(void)ctx; if(handler)*handler=0; if(est)*est=0; (void)kn; return 0; }
static void win_RtlUnwindEx(void *tgt, void *rip, void *rec, void *ret, void *ctx, void *hist){ (void)tgt;(void)rip;(void)rec;(void)ret;(void)ctx;(void)hist; }
static UINTN win_InterlockedIncrement(UINTN *p){return __sync_add_and_fetch(p,1);}
static UINTN win_InterlockedDecrement(UINTN *p){return __sync_sub_and_fetch(p,1);}
static UINTN win_InterlockedExchange(UINTN *p,UINTN v){return __sync_lock_test_and_set(p,v);}

/* ---- time ---- */
static BOOL win_QueryPerformanceCounter(INT64 *out){ if(!out)return WIN_FALSE; extern UINT64 net_tsc(void); *out=(INT64)net_tsc(); return WIN_TRUE; }
static BOOL win_QueryPerformanceFrequency(INT64 *out){ if(!out)return WIN_FALSE; *out=1000000; return WIN_TRUE; }
static void win_GetSystemTime(void *t){ if(!t)return; UINT8*p=(UINT8*)t; for(int i=0;i<16;i++)p[i]=0; *(UINT16*)p=2026; *(UINT16*)(p+2)=1; *(UINT16*)(p+4)=1; }
static void win_GetLocalTime(void *t){ win_GetSystemTime(t); }
static void win_GetSystemTimeAsFileTime(void *ft){ if(!ft)return; UINT8*p=(UINT8*)ft; *(UINT64*)p=132000000000000000ULL; }

/* ---- in-memory registry (session; not persisted to disk) ---- */
#define ERROR_FILE_NOT_FOUND 2
#define ERROR_SUCCESS 0
#define ERROR_NO_MORE_ITEMS 259
#define REG_SZ 1
#define REG_BINARY 3
#define REG_DWORD 4
#define REG_MULTI_SZ 7

#define WEMU_REG_KEY_MAX 32
#define WEMU_REG_VAL_MAX 128
typedef struct { int used; char full[160]; } WemuRegKey;
typedef struct { int used; char full[160]; char name[64]; DWORD type; DWORD size; UINT8 data[256]; } WemuRegVal;
static WemuRegKey g_regkeys[WEMU_REG_KEY_MAX];
static WemuRegVal g_regvals[WEMU_REG_VAL_MAX];

static const char *wemu_hroot(HANDLE root){
    UINTN v=(UINTN)root;
    if (v==0x80000000u) return "HKLM";
    if (v==0x80000001u) return "HKCU";
    if (v==0x80000002u) return "HKCR";
    if (v==0x80000003u) return "HKU";
    if (v==0x80000005u) return "HKCC";
    return "HKLM";
}
static void wemu_regkey_full(HANDLE root, const char *sub, char *out, int max){
    const char *r=wemu_hroot(root); int k=0;
    while(*r && k<max-1) out[k++]=*r++; 
    if (k < max-1) out[k++]='\\';
    if (sub){ const char *s=sub; while(*s && k<max-1){ out[k++]=*s; s++; } }
    out[k]=0;
}
static int wemu_reg_ieq(const char *a, const char *b){ while(*a&&*b){ char ca=*a++,cb=*b++; if(ca>='A'&&ca<='Z')ca+=32; if(cb>='A'&&cb<='Z')cb+=32; if(ca!=cb)return 0; } return *a==0&&*b==0; }
static int wemu_reg_find_key(const char *full){ for(int i=0;i<WEMU_REG_KEY_MAX;i++) if(g_regkeys[i].used && wemu_reg_ieq(g_regkeys[i].full,full)) return i; return -1; }
static int wemu_reg_find_val(const char *full, const char *name){ for(int i=0;i<WEMU_REG_VAL_MAX;i++) if(g_regvals[i].used && wemu_reg_ieq(g_regvals[i].full,full) && wemu_reg_ieq(g_regvals[i].name,name?name:"")) return i; return -1; }

#define WEMU_REG_FILE "WEMU_REG.TXT"
static int g_reg_loaded = 0;

static char wemu_hex_digit(int v){ return (char)(v < 10 ? '0'+v : 'A'+v-10); }
static int wemu_hex_val(char c){ if(c>='0'&&c<='9')return c-'0'; if(c>='a'&&c<='f')return c-'a'+10; if(c>='A'&&c<='F')return c-'A'+10; return -1; }

static int wemu_reg_strlen(const char *s){ int n=0; while(s[n])n++; return n; }

/* serialize registry to /WEMU_REG.TXT */
static void wemu_reg_persist(void){
    if(!g_root_fs) return;
    static char out[49152]; int k=0;
    int outmax = (int)sizeof(out)-1;
    for(int i=0;i<WEMU_REG_KEY_MAX && k<outmax-2;i++){
        if(!g_regkeys[i].used) continue;
        out[k++]='K'; out[k++]='\t'; int j=0; while(g_regkeys[i].full[j]&&k<outmax-4){out[k++]=g_regkeys[i].full[j];j++;} out[k++]='\n';
    }
    for(int i=0;i<WEMU_REG_VAL_MAX && k<outmax-2;i++){
        if(!g_regvals[i].used) continue;
        WemuRegVal *v=&g_regvals[i];
        out[k++]='V'; out[k++]='\t';
        int j=0; while(v->full[j]&&k<outmax-4){out[k++]=v->full[j];j++;} out[k++]='\t';
        j=0; while(v->name[j]&&k<outmax-4){out[k++]=v->name[j];j++;} out[k++]='\t';
        /* type */
        unsigned t=v->type; char tmp[12];int tn=0; if(!t)tmp[tn++]='0'; while(t){tmp[tn++]='0'+t%10;t/=10;} while(tn&&k<outmax-4)out[k++]=tmp[--tn]; out[k++]='\t';
        /* size */
        unsigned z=v->size; tn=0; if(!z)tmp[tn++]='0'; while(z){tmp[tn++]='0'+z%10;z/=10;} while(tn&&k<outmax-4) out[k++]=tmp[--tn]; out[k++]='\t';
        /* hex data */
        for(DWORD b=0;b<v->size && k<outmax-4;b++){ out[k++]=wemu_hex_digit(v->data[b]>>4); out[k++]=wemu_hex_digit(v->data[b]&0xF); }
        out[k++]='\n';
    }
    out[k]=0;
    fat32_write_file(g_root_fs, g_root_fs->root_cluster, WEMU_REG_FILE, out, (UINT32)k);
}

/* find a tab field; returns length, advances *p past it. */
static int wemu_reg_field(const char **p, const char *end, const char **field, int *flen){
    const char *s=*p; if(s>=end)return 0; const char *start=s; while(s<end && *s!='\t' && *s!='\n') s++; *field=start; *flen=(int)(s-start); if(s<end && *s=='\t') s++; *p=s; return 1; }
static int wemu_reg_parse_num(const char *s, int len, unsigned *out){ unsigned v=0; for(int i=0;i<len;i++){ if(s[i]<'0'||s[i]>'9')return 0; v=v*10+(unsigned)(s[i]-'0'); } *out=v; return 1; }

static void wemu_reg_load(void){
    if(g_reg_loaded) return; g_reg_loaded=1; if(!g_root_fs) return;
    UINT32 clus = fat32_lookup(g_root_fs, g_root_fs->root_cluster, WEMU_REG_FILE); if(!clus) return;
    /* find file size: read into big buffer */
    static char in[49152]; UINTN got=0;
    /* fat32_read_file needs size; read cluster scan... just read up to sizeof(in). We don't have file size handy; read a big chunk and let out_read cap. */
    if (fat32_read_at(g_root_fs, clus, 0x7FFFFFFFu, 0, in, sizeof(in)-1, &got)!=0) return;   /* read_at with offset; tolerate short */
    if (got==0 || got > sizeof(in)-1) got = sizeof(in)-1; in[got]=0;
    const char *p=in; const char *end=in+got;
    while(p<end){
        /* read tag */
        const char *tag=p; const char *line_start=p; (void)tag; (void)line_start;
        if(*p=='K'){
            p++; if(p<end&&*p=='\t')p++;
            const char *f;int fl; if(!wemu_reg_field(&p,end,&f,&fl)) break;
            /* copy full */
            char full[160];int k=0; while(k<fl && k<159){full[k]=f[k];k++;} full[k]=0;
            /* skip to end of line */
            while(p<end && *p!='\n') p++; if(p<end)p++;
            /* create key */
            int ki=wemu_reg_find_key(full); if(ki<0){ for(int i=0;i<WEMU_REG_KEY_MAX;i++) if(!g_regkeys[i].used){ki=i;g_regkeys[i].used=1;int m=0;while(full[m]&&m<159){g_regkeys[ki].full[m]=full[m];m++;} g_regkeys[ki].full[m]=0; break;} }
        } else if(*p=='V'){
            p++; if(p<end&&*p=='\t')p++;
            const char *full_f;int full_len; const char *name_f;int name_len; const char *type_f;int type_len; const char *size_f;int size_len; const char *hex_f;int hex_len;
            if(!wemu_reg_field(&p,end,&full_f,&full_len)) break;
            if(!wemu_reg_field(&p,end,&name_f,&name_len)) break;
            if(!wemu_reg_field(&p,end,&type_f,&type_len)) break;
            if(!wemu_reg_field(&p,end,&size_f,&size_len)) break;
            /* hex runs to EOL or tab? to EOL */
            hex_f=p; while(p<end && *p!='\n') p++; hex_len=(int)(p-hex_f); if(p<end)p++;
            unsigned type=0,size=0; wemu_reg_parse_num(type_f,type_len,&type); wemu_reg_parse_num(size_f,size_len,&size);
            char full[160];int k=0; while(k<full_len&&k<159){full[k]=full_f[k];k++;} full[k]=0;
            char name[64]; k=0; while(k<name_len&&k<63){name[k]=name_f[k];k++;} name[k]=0;
            int vi=wemu_reg_find_val(full,name); if(vi<0){ for(int i=0;i<WEMU_REG_VAL_MAX;i++) if(!g_regvals[i].used){vi=i;break;} }
            if(vi>=0){ WemuRegVal *v=&g_regvals[vi]; memset(v,0,sizeof(*v)); v->used=1; v->type=type; int m=0; while(full[m]&&m<159){v->full[m]=full[m];m++;} v->full[m]=0; m=0; while(name[m]&&m<63){v->name[m]=name[m];m++;} v->name[m]=0;
                DWORD sz=size; if(sz>255)sz=255; v->size=sz;
                for(DWORD b=0;b<sz && b*2+1 < (DWORD)hex_len;b++){ int hi=wemu_hex_val(hex_f[b*2]); int lo=wemu_hex_val(hex_f[b*2+1]); if(hi<0||lo<0)break; v->data[b]=(UINT8)((hi<<4)|lo); }
            }
        } else { while(p<end&&*p!='\n')p++; if(p<end)p++; }
    }
}

static int win_RegOpenKeyExA(HANDLE root,LPCSTR sub,DWORD opt,DWORD sam,HANDLE *out){ wemu_reg_load();(void)opt;(void)sam;
    char full[160]; wemu_regkey_full(root,sub?sub:"",full,sizeof full);
    int ki = wemu_reg_find_key(full);
    if (ki < 0) { /* match any value under it? */ return ERROR_FILE_NOT_FOUND; }
    if (out) *out = (HANDLE)(UINTN)(0x10000 + ki); return ERROR_SUCCESS; }
static int win_RegOpenKeyExW(HANDLE root,const UINT16 *sub,DWORD opt,DWORD sam,HANDLE *out){(void)opt;(void)sam;
    char a[128]; if(sub)wemu_w2a(sub,a,sizeof a); else a[0]=0; return win_RegOpenKeyExA(root,a,opt,sam,out); }
static int win_RegOpenKeyA(HANDLE root,LPCSTR sub,HANDLE *out){return win_RegOpenKeyExA(root,sub,0,0,out);}
static int win_RegCloseKey(HANDLE h){(void)h;return ERROR_SUCCESS;}

/* translate an open key handle (0x10000+ki) back to full key name */
static int wemu_reg_hkey_to_full(HANDLE h, char *out, int max){
    UINTN v=(UINTN)h;
    if (v >= 0x10000 && v < 0x10000 + WEMU_REG_KEY_MAX) { int ki=(int)(v-0x10000); if(g_regkeys[ki].used){ int k=0; while(g_regkeys[ki].full[k]&&k<max-1){out[k]=g_regkeys[ki].full[k];k++;} out[k]=0; return 1; } }
    /* raw root+sub not supported; treat handle as full */ return 0;
}

static int win_RegQueryValueExA(HANDLE h,LPCSTR name,DWORD *res,DWORD *type,UINT8 *data,DWORD *sz){ wemu_reg_load();
    (void)res; char full[160]; if(!wemu_reg_hkey_to_full(h,full,sizeof full)) return ERROR_FILE_NOT_FOUND;
    int vi = wemu_reg_find_val(full, name?name:""); if (vi < 0) return ERROR_FILE_NOT_FOUND;
    WemuRegVal *v=&g_regvals[vi];
    if (type) *type=v->type;
    DWORD want = v->size; if (sz){ DWORD cap=*sz; *sz=want; if(!data) return ERROR_SUCCESS; if (cap < want) return 234 /*ERROR_MORE_DATA*/; }
    if (data){ for(DWORD i=0;i<v->size && i<256;i++) data[i]=v->data[i]; }
    return ERROR_SUCCESS;
}
static int win_RegQueryValueExW(HANDLE h,const UINT16 *name,DWORD *res,DWORD *type,UINT8 *data,DWORD *sz){(void)h;(void)name;(void)res;(void)type;(void)data;(void)sz;return ERROR_FILE_NOT_FOUND;}

static int win_RegCreateKeyExA(HANDLE root,LPCSTR sub,DWORD res,LPSTR cls,DWORD opt,DWORD sam,void *sa,HANDLE *out,DWORD *disp){ wemu_reg_load();
    (void)res;(void)cls;(void)opt;(void)sam;(void)sa;
    char full[160]; wemu_regkey_full(root,sub?sub:"",full,sizeof full);
    int ki=wemu_reg_find_key(full);
    if (ki < 0){ for(int i=0;i<WEMU_REG_KEY_MAX;i++) if(!g_regkeys[i].used){ki=i;break;} if(ki<0)return 1; int k=0; while(full[k]&&k<159){g_regkeys[ki].full[k]=full[k];k++;} g_regkeys[ki].full[k]=0; g_regkeys[ki].used=1; if(disp)*disp=1; wemu_reg_persist(); }
    else if (disp) *disp=2;
    if (out) *out=(HANDLE)(UINTN)(0x10000 + ki); return ERROR_SUCCESS;
}
static int win_RegSetValueExA(HANDLE h,LPCSTR name,DWORD res,DWORD type,const UINT8 *data,DWORD size){ wemu_reg_load();
    (void)res; char full[160]; if(!wemu_reg_hkey_to_full(h,full,sizeof full)) return ERROR_FILE_NOT_FOUND;
    int vi=wemu_reg_find_val(full,name?name:"");
    if (vi < 0){ for(int i=0;i<WEMU_REG_VAL_MAX;i++) if(!g_regvals[i].used){vi=i;break;} if(vi<0)return 1; }
    WemuRegVal *v=&g_regvals[vi]; memset(v,0,sizeof(*v)); v->used=1; v->type=type; int k=0; while(full[k]&&k<159){v->full[k]=full[k];k++;} v->full[k]=0;
    k=0; const char *nm=name?name:""; while(nm[k]&&k<63){v->name[k]=nm[k];k++;} v->name[k]=0;
    if (size > 255) size=255; v->size=size; if(data){ for(DWORD i=0;i<size;i++) v->data[i]=data[i]; }
    wemu_reg_persist(); return ERROR_SUCCESS;
}
static int win_RegSetValueA(HANDLE root,LPCSTR sub,DWORD type,LPCSTR data,DWORD size){ HANDLE k; if(win_RegCreateKeyExA(root,sub?sub:"",0,0,0,0,0,&k,0)!=ERROR_SUCCESS) return 1; (void)type; return win_RegSetValueExA(k,"",0,REG_SZ,(const UINT8*)(data?data:""),size); }
static int win_RegDeleteValueA(HANDLE h,LPCSTR name){ wemu_reg_load(); char full[160]; if(!wemu_reg_hkey_to_full(h,full,sizeof full)) return ERROR_FILE_NOT_FOUND; int vi=wemu_reg_find_val(full,name?name:""); if(vi<0)return ERROR_FILE_NOT_FOUND; memset(&g_regvals[vi],0,sizeof(g_regvals[vi])); wemu_reg_persist(); return ERROR_SUCCESS; }

/* ---- COM (safe no-ops) ---- */
static int win_CoInitialize(void *reserved){(void)reserved;return 0;}
static int win_CoInitializeEx(void *reserved,DWORD coinit){(void)reserved;(void)coinit;return 0;}
static void win_CoUninitialize(void){}
static int win_CoCreateInstance(const void *clsid,void *unkOuter,DWORD ctx,const void *iid,void *out){(void)clsid;(void)unkOuter;(void)ctx;(void)iid;if(out)*(void**)out=0;return (int)-1;}

/* ---- format / process / shell ---- */
static DWORD win_FormatMessageA(DWORD fl,const void *src,DWORD id,DWORD lang,LPSTR buf,DWORD sz,void *args){(void)fl;(void)src;(void)id;(void)lang;(void)args; const char *m="WEmu error"; DWORD i=0; if(!buf||!sz)return 0; while(m[i]&&i<sz-1){buf[i]=m[i];i++;} buf[i]=0; return i;}
static BOOL win_CreateProcessA(LPCSTR app,LPSTR cmd,void *psa,void *tsa,BOOL inh,DWORD fl,void *env,LPCSTR dir,void *si,void *pi){(void)app;(void)cmd;(void)psa;(void)tsa;(void)inh;(void)fl;(void)env;(void)dir;(void)si;(void)pi; return WIN_FALSE;}
static BOOL win_CreateProcessW(const UINT16 *app,UINT16 *cmd,void *psa,void *tsa,BOOL inh,DWORD fl,void *env,const UINT16 *dir,void *si,void *pi){(void)app;(void)cmd;(void)psa;(void)tsa;(void)inh;(void)fl;(void)env;(void)dir;(void)si;(void)pi; return WIN_FALSE;}
static UINTN win_ShellExecuteA(void *h,LPCSTR op,LPCSTR file,LPCSTR params,LPCSTR dir,int show){(void)h;(void)op;(void)file;(void)params;(void)dir;(void)show;return 33;}
static BOOL win_SHGetFolderPathA(void *h,int csidl,void *token,DWORD fl,LPSTR out){(void)h;(void)csidl;(void)token;(void)fl; const char *t="C:/"; int i=0; while(t[i]){out[i]=t[i];i++;} out[i]=0; return 0;}

/* ---- wide windowing ---- */
static HANDLE win_RegisterClassExW(const void *wcx) {
    /* convert WNDCLASSEXW into ASCII class name + reuse RegisterClassExA layout */
    if (!wcx) return 0;
    const UINT8 *p=(const UINT8*)wcx;
    /* build an ASCII WNDCLASSEXA-shaped block */
    UINT8 a[80]; for (int i=0;i<80;i++) a[i]=0;
    /* copy all non-string fields through */
    for (int i=0;i<8;i++) a[i]=p[i];
    *(void**)(a+8)  = *(void**)(p+8);      /* lpfnWndProc */
    *(void**)(a+24) = *(void**)(p+24);     /* hInstance */
    *(void**)(a+32) = *(void**)(p+32);     /* hIcon */
    *(void**)(a+40) = *(void**)(p+40);     /* hCursor */
    *(void**)(a+48) = *(void**)(p+48);     /* hbrBackground */
    /* lpszMenuName W -> A skipped */
    const UINT16 *clsW = *(const UINT16 *const*)(p + 64);
    char clsA[64]; wemu_w2a(clsW, clsA, 64);
    static char clsA_store[64]; wemu_w2a(clsW, clsA_store, 64);
    /* reuse our A register */
    /* build a static LPCSTR clsA_store */
    /* use RegisterClassExA reading from our fabricated block */
    /* patch our helper instead: call register with name */
    /* quick path: implement here */
    WemuWndProc wp = *(WemuWndProc*)(p + 8);
    int slot=-1; for (int i=0;i<WEMU_CLASS_MAX;i++) if(!g_classes[i].used){slot=i;break;}
    if (slot<0 || !clsW) return 0;
    memset(&g_classes[slot],0,sizeof(g_classes[slot]));
    g_classes[slot].used=1; g_classes[slot].wndproc=wp; wemu_strncpy0(g_classes[slot].name,clsA,64);
    return (HANDLE)(UINTN)1;
}
static HANDLE win_RegisterClassW(const void *wc){ return win_RegisterClassExW(wc); }   /* layout differs; best effort */
static HANDLE win_CreateWindowExW(DWORD ex, const UINT16 *cls, const UINT16 *name, DWORD style,
                                  int x,int y,int w,int h, HANDLE parent, HANDLE menu, HANDLE inst, void *param) {
    char clsA[64], nameA[128];
    wemu_w2a(cls, clsA, sizeof clsA); wemu_w2a(name, nameA, sizeof nameA);
    return win_CreateWindowExA(ex, clsA, nameA, style, x,y,w,h,parent,menu,inst,param);
}
static HANDLE win_CreateWindowW(const UINT16 *cls,const UINT16 *name,DWORD style,int x,int y,int w,int h,HANDLE p,HANDLE m,HANDLE i,void *param){
    return win_CreateWindowExW(0,cls,name,style,x,y,w,h,p,m,i,param);
}
static UINTN win_DefWindowProcW(HANDLE h,UINT msg,UINTN wp,INTN lp){ return win_DefWindowProcA(h,msg,wp,(UINTN)lp); }
static BOOL win_SetWindowTextW(HANDLE h, const UINT16 *text){ char a[128]; wemu_w2a(text,a,sizeof a); return win_SetWindowTextA(h,a); }
static BOOL win_GetMessageW(void *msg,HANDLE h,UINT a,UINT b){ return win_GetMessageA(msg,h,a,b); }
static UINTN win_DispatchMessageW(const void *msg){ return win_DispatchMessageA(msg); }
static BOOL win_PostMessageW(HANDLE h,UINT msg,UINTN wp,INTN lp){ return win_PostMessageA(h,msg,wp,lp); }
static UINTN win_SendMessageW(HANDLE h,UINT msg,UINTN wp,INTN lp){ return win_SendMessageA(h,msg,wp,lp); }
static BOOL win_PeekMessageW(void *msg,HANDLE h,UINT a,UINT b,UINT rm){(void)msg;(void)h;(void)a;(void)b;(void)rm;return WIN_FALSE;}
static HANDLE win_LoadIconW(HANDLE h, const UINT16 *name){(void)h;(void)name;return (HANDLE)(UINTN)1;}
static HANDLE win_LoadCursorW(HANDLE h, const UINT16 *name){(void)h;(void)name;return (HANDLE)(UINTN)1;}

/* window long */
static int win_SetWindowLongA(HANDLE h,int i,int v){(void)h;(void)i;(void)v;return 0;}
static int win_GetWindowLongA(HANDLE h,int i){(void)h;(void)i;return 0;}
static UINTN win_SetWindowLongPtrA(HANDLE h,int i,UINTN v){(void)h;(void)i;(void)v;return 0;}
static UINTN win_GetWindowLongPtrA(HANDLE h,int i){(void)h;(void)i;return 0;}
static int win_SetWindowLongW(HANDLE h,int i,int v){return win_SetWindowLongA(h,i,v);}
static int win_GetWindowLongW(HANDLE h,int i){return win_GetWindowLongA(h,i);}

/* ---- wide file ---- */
static HANDLE win_CreateFileW(const UINT16 *name,DWORD acc,DWORD share,void *sa,DWORD disp,DWORD fl,HANDLE tmpl){
    char a[256]; wemu_w2a(name,a,sizeof a); return win_CreateFileA(a,acc,share,sa,disp,fl,tmpl);
}
static BOOL win_DeleteFileW(const UINT16 *name){ char a[256]; wemu_w2a(name,a,sizeof a); return win_DeleteFileA(a); }
static BOOL win_CreateDirectoryW(const UINT16 *name,void *sa){ char a[256]; wemu_w2a(name,a,sizeof a); return win_CreateDirectoryA(a,sa); }
static DWORD win_GetFileAttributesW(const UINT16 *name){ char a[256]; wemu_w2a(name,a,sizeof a); return win_GetFileAttributesA(a); }
static BOOL wemu_copy_file(const char *srcname, const char *dstname, int noover, int remove_src) {
    if (!g_root_fs || !srcname || !dstname) return WIN_FALSE;
    char sp[160], dp[160]; wemu_winpath(srcname,sp,sizeof sp); wemu_winpath(dstname,dp,sizeof dp);
    char sleaf[FAT32_NAME_MAX]; char sdir_case[128]; UINT32 sdir=g_root_fs->root_cluster;
    if (fsb_resolve(g_root_fs,sp,&sdir,sleaf,sizeof sleaf,sdir_case,sizeof sdir_case)!=0 || !sleaf[0]) return WIN_FALSE;
    Fat32Entry e; if (fsb_find(g_root_fs,sdir,sleaf,&e)!=0 || (e.attr&0x10)) return WIN_FALSE;
    UINT32 sz=e.size; if (sz > 4*1024*1024) sz=4*1024*1024;
    char *data=(char*)kmalloc(sz?sz:1); if(!data) return WIN_FALSE;
    UINTN rd=0; if (sz && fat32_read_file(g_root_fs,e.first_cluster,sz,data,sz,&rd)!=0){kfree(data);return WIN_FALSE;}
    UINT32 realsize=(UINT32)rd;

    char dleaf[FAT32_NAME_MAX]; char ddir_case[128]; UINT32 ddir=g_root_fs->root_cluster;
    if (fsb_resolve(g_root_fs,dp,&ddir,dleaf,sizeof dleaf,ddir_case,sizeof ddir_case)!=0 || !dleaf[0]){kfree(data);return WIN_FALSE;}
    if (noover){ Fat32Entry x; if (fsb_find(g_root_fs,ddir,dleaf,&x)==0){kfree(data);return WIN_FALSE;} }
    else { Fat32Entry x; if (fsb_find(g_root_fs,ddir,dleaf,&x)==0) fat32_delete(g_root_fs,ddir,dleaf); }
    int wrc=fat32_write_file(g_root_fs,ddir,dleaf,data,realsize); kfree(data);
    if (wrc!=0) return WIN_FALSE;
    if (remove_src) fat32_delete(g_root_fs,sdir,sleaf);
    return WIN_TRUE;
}
static BOOL win_MoveFileA(LPCSTR a,LPCSTR b){ return wemu_copy_file(a,b,0,1); }
static BOOL win_MoveFileW(const UINT16 *a,const UINT16 *b){ char a1[256],b1[256]; wemu_w2a(a,a1,sizeof a1); wemu_w2a(b,b1,sizeof b1); return win_MoveFileA(a1,b1); }
static BOOL win_CopyFileA(LPCSTR a,LPCSTR b,BOOL noover){ return wemu_copy_file(a,b,noover,0); }
static BOOL win_CopyFileW(const UINT16 *a,const UINT16 *b,BOOL noover){ char a1[256],b1[256]; wemu_w2a(a,a1,sizeof a1); wemu_w2a(b,b1,sizeof b1); return win_CopyFileA(a1,b1,noover); }
static BOOL win_GetFileSizeEx(HANDLE h,INT64 *out){ if(!out)return WIN_FALSE; *out=(INT64)win_GetFileSize(h,0); return WIN_TRUE; }
static BOOL win_SetFilePointerEx(HANDLE h,INT64 move,INT64 *newp,DWORD method){ DWORD r=win_SetFilePointer(h,(INT32)move,0,method); if(newp)*newp=r; return WIN_TRUE; }

static int win_MessageBoxW(void *h, const void *textv, const void *capv, UINT type){
    const UINT16 *text=(const UINT16*)textv; const UINT16 *cap=(const UINT16*)capv;
    char t[256],c[128]; wemu_w2a(text,t,sizeof t); wemu_w2a(cap,c,sizeof c); return win_MessageBoxA(h,t,c,type);
}


/* ===== Win10 compatibility batch 2: timers, input state, window queries, GDI ===== */

/* ---------------- timers (WM_TIMER) ---------------- */
#define WM_TIMER_ID 275
#define WEMU_TIMER_MAX 32
typedef struct { int used; HANDLE hwnd; UINTN id; UINT period; UINT64 due; } WemuTimer;
static WemuTimer g_timers[WEMU_TIMER_MAX];

extern UINT64 pit_ticks(void);
static UINT64 wemu_now_ms(void){ return pit_ticks() * 10; }

static UINTN win_SetTimer(HANDLE hwnd, UINTN id, UINT period_ms, void *fn){(void)fn;
    int slot=-1; for(int i=0;i<WEMU_TIMER_MAX;i++) if(!g_timers[i].used){slot=i;break;}
    if (slot<0){ /* replace matching */ for(int i=0;i<WEMU_TIMER_MAX;i++) if(g_timers[i].used&&g_timers[i].hwnd==hwnd&&g_timers[i].id==id){slot=i;break;} }
    if (slot<0) return 0;
    if (period_ms < 10) period_ms = 10;
    g_timers[slot].used=1; g_timers[slot].hwnd=hwnd; g_timers[slot].id=id; g_timers[slot].period=period_ms;
    g_timers[slot].due=wemu_now_ms()+period_ms; return id;
}
static BOOL win_KillTimer(HANDLE hwnd, UINTN id){
    for(int i=0;i<WEMU_TIMER_MAX;i++) if(g_timers[i].used&&g_timers[i].hwnd==hwnd&&g_timers[i].id==id){g_timers[i].used=0;return WIN_TRUE;}
    return WIN_FALSE;
}
static void wemu_timers_pump(void){
    UINT64 now=wemu_now_ms();
    for(int i=0;i<WEMU_TIMER_MAX;i++) if(g_timers[i].used && now >= g_timers[i].due){
        wemu_post(g_timers[i].hwnd, WM_TIMER_ID, g_timers[i].id, 0);
        g_timers[i].due = now + g_timers[i].period;
    }
}
static void wemu_win_tick(Window *w){ (void)w; wemu_timers_pump(); }

/* ---------------- input state ---------------- */
/* keys/mouse tracked by WM; we expose safe defaults + injected state */
static int g_mouse_x = 0, g_mouse_y = 0;
static int win_GetKeyState(int vk){ (void)vk; return 0; }
static int win_GetAsyncKeyState(int vk){ (void)vk; return 0; }
static int win_MapVirtualKey(UINT code, UINT type){(void)type;return (int)code;}
static int win_VkKeyScan(int ch){(void)ch;return -1;}
static HANDLE win_SetCapture(HANDLE h){ return h; }
static BOOL win_ReleaseCapture(void){ return WIN_TRUE; }
static HANDLE win_GetCapture(void){ return 0; }
static BOOL win_GetCursorPos(void *pt){ int *p=(int*)pt; if(p){p[0]=g_mouse_x;p[1]=g_mouse_y;} return WIN_TRUE; }
static BOOL win_SetCursorPos(int x,int y){ g_mouse_x=x; g_mouse_y=y; return WIN_TRUE; }
static BOOL win_GetMessagePos_dummy(void); 
static DWORD win_GetMessagePos(void){ return (DWORD)((g_mouse_x & 0xFFFF) | ((g_mouse_y & 0xFFFF)<<16)); }

/* ---------------- rect geometry ---------------- */
static BOOL win_SetRect(int *r,int l,int t,int rr,int b){ if(!r)return WIN_FALSE; r[0]=l;r[1]=t;r[2]=rr;r[3]=b; return WIN_TRUE; }
static BOOL win_SetRectEmpty(int *r){ if(!r)return WIN_FALSE; r[0]=r[1]=r[2]=r[3]=0; return WIN_TRUE; }
static BOOL win_CopyRect(int *d,const int *s){ if(!d||!s)return WIN_FALSE; d[0]=s[0];d[1]=s[1];d[2]=s[2];d[3]=s[3]; return WIN_TRUE; }
static BOOL win_InflateRect(int *r,int dx,int dy){ if(!r)return WIN_FALSE; r[0]-=dx; r[1]-=dy; r[2]+=dx; r[3]+=dy; return WIN_TRUE; }
static BOOL win_OffsetRect(int *r,int dx,int dy){ if(!r)return WIN_FALSE; r[0]+=dx; r[2]+=dx; r[1]+=dy; r[3]+=dy; return WIN_TRUE; }
static BOOL win_IsRectEmpty(const int *r){ if(!r)return WIN_TRUE; return (r[2]<=r[0]) || (r[3]<=r[1]); }
static BOOL win_PtInRect(const int *r,int px,int py){ if(!r)return WIN_FALSE; return px>=r[0]&&px<r[2]&&py>=r[1]&&py<r[3]; }
static BOOL win_IntersectRect(int *d,const int *a,const int *b){
    if(!d||!a||!b) return WIN_FALSE;
    int l=a[0]>b[0]?a[0]:b[0], t=a[1]>b[1]?a[1]:b[1], r=a[2]<b[2]?a[2]:b[2], bb=a[3]<b[3]?a[3]:b[3];
    d[0]=l;d[1]=t;d[2]=r;d[3]=bb; return (l<r && t<bb); }
static BOOL win_UnionRect(int *d,const int *a,const int *b){
    if(!d||!a||!b) return WIN_FALSE;
    if (win_IsRectEmpty(a)){ *d=*(int*)b; for(int i=0;i<4;i++)((int*)d)[i]=((int*)b)[i]; return !win_IsRectEmpty(d); }
    if (win_IsRectEmpty(b)){ for(int i=0;i<4;i++)((int*)d)[i]=((int*)a)[i]; return !win_IsRectEmpty(d); }
    int l=a[0]<b[0]?a[0]:b[0], t=a[1]<b[1]?a[1]:b[1], r=a[2]>b[2]?a[2]:b[2], bb=a[3]>b[3]?a[3]:b[3];
    d[0]=l;d[1]=t;d[2]=r;d[3]=bb; return WIN_TRUE; }
static BOOL win_AdjustWindowRect(int *r,DWORD style,BOOL menu){ (void)style;(void)menu; return win_InflateRect(r,8,32); }
static BOOL win_AdjustWindowRectEx(int *r,DWORD style,BOOL menu,DWORD ex){ (void)ex; return win_AdjustWindowRect(r,style,menu); }
static int win_MapWindowPoints(HANDLE from,HANDLE to,void *pts,UINT n){(void)from;(void)to;(void)pts;(void)n;return 0;}
static HANDLE win_WindowFromPoint(int px,int py){(void)px;(void)py;return 0;}

/* ---------------- window queries ---------------- */
static HANDLE win_FindWindowA(LPCSTR cls,LPCSTR name){(void)cls;(void)name;return 0;}
static HANDLE win_FindWindowW(const UINT16 *cls,const UINT16 *name){(void)cls;(void)name;return 0;}
static int win_GetWindowTextA(HANDLE h,LPSTR buf,int max){ 
    { int ci=WEMU_CHINDEX(h); if(ci>=0&&ci<WEMU_CHILD_MAX&&g_child[ci].used&&buf&&max>0){ int k=0; while(g_child[ci].text[k]&&k<max-1){buf[k]=g_child[ci].text[k];k++;} buf[k]=0; return k; } }
    int i=WEMU_WINDEX(h); if(i<0||i>=WEMU_WIN_MAX||!g_wins[i].used||!buf||max<=0) return 0; int k=0; while(g_wins[i].title[k]&&k<max-1){buf[k]=g_wins[i].title[k];k++;} buf[k]=0; return k; }
static int win_GetWindowTextLengthA(HANDLE h){ int i=WEMU_WINDEX(h); if(i<0||i>=WEMU_WIN_MAX||!g_wins[i].used) return 0; int k=0; while(g_wins[i].title[k])k++; return k; }
static BOOL win_GetClassNameA(HANDLE h,LPSTR buf,int max){ (void)h; if(!buf||max<=0)return WIN_FALSE; const char *n="WEmu"; int k=0; while(n[k]&&k<max-1){buf[k]=n[k];k++;} buf[k]=0; return WIN_TRUE; }
static BOOL win_IsWindowVisible(HANDLE h){ int i=WEMU_WINDEX(h); return i>=0&&i<WEMU_WIN_MAX&&g_wins[i].used; }
static BOOL win_EnableWindow(HANDLE h,BOOL en){(void)h;(void)en;return WIN_TRUE;}
static BOOL win_BringWindowToTop(HANDLE h){ if(win_IsWindow(h)){ extern void wm_bring_to_front(Window*); int i=WEMU_WINDEX(h); if(g_wins[i].sw) wm_bring_to_front(g_wins[i].sw); } return WIN_TRUE; }
static HANDLE win_GetForegroundWindow(void){ for(int i=0;i<WEMU_WIN_MAX;i++) if(g_wins[i].used) return WEMU_WHANDLE(i); return 0; }
static HANDLE win_GetActiveWindow(void){ return win_GetForegroundWindow(); }
static HANDLE win_SetActiveWindow(HANDLE h){ return h; }
static HANDLE win_GetParent(HANDLE h){(void)h;return 0;}
static HANDLE win_SetParent(HANDLE h,HANDLE p){(void)p;return h;}
static HANDLE win_GetWindowDC(HANDLE h){ return h; }
static BOOL win_SystemParametersInfoA(UINT action,UINT p1,void *p2,UINT winini){(void)action;(void)p1;(void)p2;(void)winini;return WIN_TRUE;}
static DWORD win_GetWindowThreadProcessId(HANDLE h,DWORD *pid){(void)h;if(pid)*pid=1;return 1;}
static UINTN win_RegisterWindowMessageA(LPCSTR name){(void)name;return 0xC000;}
static BOOL win_WaitMessage(void){ extern void thread_sleep_ms(UINTN); thread_sleep_ms(4); return WIN_TRUE; }
static DWORD win_MsgWaitForMultipleObjects(DWORD n,const HANDLE *h,BOOL all,DWORD ms,DWORD wake){(void)n;(void)h;(void)all;(void)wake; extern void thread_sleep_ms(UINTN); if(ms>50)ms=50; thread_sleep_ms(ms); return 0x40; }
static BOOL win_PostThreadMessageA(DWORD tid,UINT msg,UINTN wp,INTN lp){(void)tid;(void)msg;(void)wp;(void)lp;return WIN_TRUE;}
static BOOL win_InSendMessage(void){return WIN_FALSE;}
/* NOTE SetCapture/ReleaseCapture/GetCapture/ShowCursor/SetCursor already registered */

/* ---------------- software GDI ---------------- */
#define WEMU_DC_MAX 16
#define WEMU_BMP_MAX 16
typedef struct { int used; int mem; HANDLE bmp; int cur_x, cur_y; UINT32 pen_color, text_color, bk_color; int bk_mode; } WemuDC;
typedef struct { int used; int w,h; UINT32 *px; } WemuBmp;
static WemuDC g_dcs[WEMU_DC_MAX];
static WemuBmp g_bmps[WEMU_BMP_MAX];

static int wemu_dc_of(HANDLE h){ int i=WEMU_WINDEX(h); if(i>=0&&i<WEMU_WIN_MAX&&g_wins[i].used) return i; return -1; }
static int wemu_dc_extra(HANDLE h){ /* mem dc handles: 0x1000+slot */ UINTN v=(UINTN)h; if(v>=0x1000 && v<0x1000+WEMU_DC_MAX) return (int)(v-0x1000); return -1; }
static int wemu_dc_any(HANDLE h){ int w=wemu_dc_of(h); if(w>=0) return w; int e=wemu_dc_extra(h); if(e>=0) return e; return -1; }
static UINT32 *wemu_dc_target_px(HANDLE h, int *w_out, int *h_out){
    int wi=wemu_dc_of(h); if(wi>=0){ if(w_out)*w_out=g_wins[wi].w; if(h_out)*h_out=g_wins[wi].h; return g_wins[wi].px; }
    int ei=wemu_dc_extra(h); if(ei>=0 && g_dcs[ei].used){ HANDLE b=g_dcs[ei].bmp; int bi=(int)((UINTN)b - 0x2000); if(bi>=0&&bi<WEMU_BMP_MAX&&g_bmps[bi].used){ if(w_out)*w_out=g_bmps[bi].w; if(h_out)*h_out=g_bmps[bi].h; return g_bmps[bi].px; } }
    return 0;
}

static HANDLE win_CreateCompatibleDC(HANDLE hdc){ (void)hdc; int slot=-1; for(int i=0;i<WEMU_DC_MAX;i++) if(!g_dcs[i].used){slot=i;break;} if(slot<0)return 0; memset(&g_dcs[slot],0,sizeof(g_dcs[slot])); g_dcs[slot].used=1; g_dcs[slot].mem=1; return (HANDLE)(UINTN)(0x1000+slot); }
static BOOL win_DeleteDC(HANDLE hdc){ int e=wemu_dc_extra(hdc); if(e>=0){g_dcs[e].used=0;g_dcs[e].bmp=0;} return WIN_TRUE; }
static HANDLE win_CreateCompatibleBitmap(HANDLE hdc,int w,int h){ (void)hdc; int slot=-1; for(int i=0;i<WEMU_BMP_MAX;i++) if(!g_bmps[i].used){slot=i;break;} if(slot<0||w<=0||h<=0)return 0; if(w>2048)w=2048; if(h>2048)h=2048; memset(&g_bmps[slot],0,sizeof(g_bmps[slot])); g_bmps[slot].w=w;g_bmps[slot].h=h; g_bmps[slot].px=(UINT32*)kmalloc((UINTN)w*h*4); if(!g_bmps[slot].px)return 0; for(int k=0;k<w*h;k++)g_bmps[slot].px[k]=RGB(255,255,255); g_bmps[slot].used=1; return (HANDLE)(UINTN)(0x2000+slot); }
static HANDLE win_CreateBitmap(int w,int h,UINT planes,UINT bpp,const void *bits){ (void)planes;(void)bpp;(void)bits; return win_CreateCompatibleBitmap(0,w,h); }
/* SelectObject patched: store bmp on mem DC. We replace prior simple SelectObject registration. */
static HANDLE win_SelectObject(HANDLE hdc, HANDLE obj){
    int e=wemu_dc_extra(hdc);
    if (e>=0){ HANDLE old=g_dcs[e].bmp; g_dcs[e].bmp=obj; return old; }
    return 0;
}

/* shapes into px */
static void wemu_px_set(UINT32 *px,int W,int H,int x,int y,UINT32 c){ if(px && x>=0&&y>=0&&x<W&&y<H) px[y*W+x]=c; }
static BOOL win_Rectangle(HANDLE hdc,int l,int t,int r,int b){
    int W=0,H=0; UINT32 *px=wemu_dc_target_px(hdc,&W,&H); if(!px) return WIN_FALSE;
    if(l<0)l=0; if(t<0)t=0; if(r>W)r=W; if(b>H)b=H;
    int col = RGB(0,0,0);
    int x1=r>l?r-1:l, y1=b>t?b-1:t;
    for (int x=l;x<r;x++){ wemu_px_set(px,W,H,x,t,col); wemu_px_set(px,W,H,x,y1,col); }
    for (int y=t;y<b;y++){ wemu_px_set(px,W,H,l,y,col); wemu_px_set(px,W,H,x1,y,col); }
    return WIN_TRUE;
}
static BOOL win_Ellipse(HANDLE hdc,int l,int t,int r,int b){
    int W=0,H=0; UINT32 *px=wemu_dc_target_px(hdc,&W,&H); if(!px)return WIN_FALSE;
    int cx=(l+r)/2, cy=(t+b)/2, rx=(r-l)/2, ry=(b-t)/2; if(rx<=0||ry<=0)return WIN_FALSE;
    UINT32 col=RGB(0,0,0);
    for(int ang=0; ang<360; ang++){
        /* simple scan: fill boundary with sampled points */
    }
    /* crude ellipse boundary */
    for(int y=t;y<b;y++) for(int x=l;x<r;x++){ int dx=x-cx, dy=y-cy; int v=(dx*dx*ry*ry + dy*dy*rx*rx); int vv=rx*rx*ry*ry; if(v>=vv-ry*rx*4 && v<=vv) wemu_px_set(px,W,H,x,y,col); }
    return WIN_TRUE;
}
static BOOL win_LineTo(HANDLE hdc,int x,int y){
    int W=0,H=0; UINT32 *px=wemu_dc_target_px(hdc,&W,&H); if(!px)return WIN_FALSE;
    int e=wemu_dc_extra(hdc); int wi=wemu_dc_of(hdc); int cx=0,cy=0;
    int curx=0,cury=0;
    if (wi>=0){ curx=g_wins[wi].w/2; } 
    if (e>=0){ curx=g_dcs[e].cur_x; cury=g_dcs[e].cur_y; }
    /* Bresenham */
    int x0=curx,y0=cury,x1=x,y1=y; int dx=x1>x0?x1-x0:x0-x1, dy=-(y1>y0?y1-y0:y0-y1); int sx=x0<x1?1:-1, sy=y0<y1?1:-1; int err=dx+dy;
    for(;;){ wemu_px_set(px,W,H,x0,y0,RGB(0,0,0)); if(x0==x1&&y0==y1)break; int e2=2*err; if(e2>=dy){err+=dy;x0+=sx;} if(e2<=dx){err+=dx;y0+=sy;} }
    if (e>=0){ g_dcs[e].cur_x=x; g_dcs[e].cur_y=y; }
    return WIN_TRUE;
}
static BOOL win_MoveToEx(HANDLE hdc,int x,int y,void *old){ int e=wemu_dc_extra(hdc); if(e>=0){ if(old){int*p=(int*)old;p[0]=g_dcs[e].cur_x;p[1]=g_dcs[e].cur_y;} g_dcs[e].cur_x=x; g_dcs[e].cur_y=y; } return WIN_TRUE; }
static BOOL win_PatBlt(HANDLE hdc,int x,int y,int w,int h,DWORD rop){ (void)rop; int W=0,H=0; UINT32 *px=wemu_dc_target_px(hdc,&W,&H); if(!px)return WIN_FALSE; for(int yy=y;yy<y+h;yy++)for(int xx=x;xx<x+w;xx++)wemu_px_set(px,W,H,xx,yy,RGB(255,255,255)); return WIN_TRUE; }
static BOOL win_FrameRect(HANDLE hdc,const int *r,HANDLE brush){(void)brush; if(!r)return WIN_FALSE; return win_Rectangle(hdc,r[0],r[1],r[2],r[3]); }

static BOOL win_BitBlt(HANDLE dst,int dx,int dy,int w,int h,HANDLE src,int sx,int sy,DWORD rop){
    (void)rop; /* SRCCOPY */
    int DW=0,DH=0,SW=0,SH=0; UINT32 *dpx=wemu_dc_target_px(dst,&DW,&DH); UINT32 *spx=wemu_dc_target_px(src,&SW,&SH);
    if(!dpx||!spx) return WIN_FALSE;
    for(int y=0;y<h;y++) for(int x=0;x<w;x++){
        int sxx=sx+x, syy=sy+y, dxx=dx+x, dyy=dy+y;
        if (sxx<0||syy<0||sxx>=SW||syy>=SH||dxx<0||dyy<0||dxx>=DW||dyy>=DH) continue;
        dpx[dyy*DW+dxx]=spx[syy*SW+sxx];
    }
    return WIN_TRUE;
}
static BOOL win_StretchBlt(HANDLE dst,int dx,int dy,int dw,int dh,HANDLE src,int sx,int sy,int sw,int sh,DWORD rop){
    (void)rop; int DW=0,DH=0,SW=0,SH=0; UINT32 *dpx=wemu_dc_target_px(dst,&DW,&DH); UINT32 *spx=wemu_dc_target_px(src,&SW,&SH);
    if(!dpx||!spx||dw<=0||dh<=0||sw<=0||sh<=0)return WIN_FALSE;
    for(int y=0;y<dh;y++)for(int x=0;x<dw;x++){ int sxx=sx + x*sw/dw, syy=sy + y*sh/dh, dxx=dx+x, dyy=dy+y; if(sxx<0||syy<0||sxx>=SW||syy>=SH||dxx<0||dyy<0||dxx>=DW||dyy>=DH)continue; dpx[dyy*DW+dxx]=spx[syy*SW+sxx]; }
    return WIN_TRUE;
}
static int win_GetObject(HANDLE obj,int sz,void *buf){ int bi=(int)((UINTN)obj - 0x2000); if(bi>=0&&bi<WEMU_BMP_MAX&&g_bmps[bi].used&&buf&&sz>=8){ /* BITMAP bmWidth@4 bmHeight@8 */ UINT8*p=(UINT8*)buf; *(DWORD*)(p+4)=(DWORD)g_bmps[bi].w; *(DWORD*)(p+8)=(DWORD)g_bmps[bi].h; return sz; } return 0; }

/* fonts (rendered as simple text overlay; metrics approximate) */
static HANDLE win_CreateFontA(int h,int w,int esc,int orient,int weight,DWORD italic,DWORD underline,DWORD strike,DWORD charset,DWORD out,DWORD clip,DWORD quality,DWORD pitch,LPCSTR face){(void)h;(void)w;(void)esc;(void)orient;(void)weight;(void)italic;(void)underline;(void)strike;(void)charset;(void)out;(void)clip;(void)quality;(void)pitch;(void)face;return (HANDLE)(UINTN)1;}
static HANDLE win_CreateFontIndirectA(const void *lf){(void)lf;return (HANDLE)(UINTN)1;}
static HANDLE win_CreatePen(int style,int width,UINT32 color){(void)style;(void)width;(void)color;return (HANDLE)(UINTN)1;}
static BOOL win_GetTextMetricsA(HANDLE hdc,void *tm){(void)hdc; if(!tm)return WIN_FALSE; UINT8*p=(UINT8*)tm; for(int i=0;i<52;i++)p[i]=0; *(int*)(p+0)=12; *(int*)(p+4)=10; *(int*)(p+8)=12; *(int*)(p+20)=6; return WIN_TRUE;}
static BOOL win_GetTextExtentPoint32A(HANDLE hdc,LPCSTR s,int len,void *sz){(void)hdc; int *p=(int*)sz; if(!p||!s)return WIN_FALSE; if(len<0){len=0;while(s[len])len++;} p[0]=len*6; p[1]=12; return WIN_TRUE;}
static int win_SetBkMode(HANDLE hdc,int mode){(void)hdc; int e=wemu_dc_extra(hdc); int old=0; if(e>=0){old=g_dcs[e].bk_mode;g_dcs[e].bk_mode=mode;} return old;}
static BOOL win_ExtTextOutA(HANDLE hdc,int x,int y,UINT opt,const int *rc,LPCSTR s,UINT len,const int *spacing){(void)opt;(void)rc;(void)spacing; if(!s)return WIN_FALSE; if(len==(UINT)-1){len=0;while(s[len])len++;} return win_TextOutA(hdc,x,y,s,(int)len);}


/* ---- FILE* streams bridged onto WemuFile ---- */
static HANDLE win_fopen(const char *name, const char *mode){
    if(!name || !mode) return 0;
    DWORD acc=0x80000000u /*GENERIC_READ*/, disp=3 /*OPEN_EXISTING*/;
    int plus=0; for(const char *p=mode;*p;p++) if(*p=='+') plus=1;
    if (mode[0]=='w'){ acc=0x40000000u; disp=2; if(plus) acc|=0x80000000u; }
    else if (mode[0]=='a'){ acc=0x40000000u; disp=4; /* OPEN_ALWAYS */ if(plus) acc|=0x80000000u; }
    else if (mode[0]=='r'){ acc=0x80000000u; disp=3; if(plus) acc|=0x40000000u; }
    HANDLE h = win_CreateFileA(name, acc, 0, 0, disp, 0x80, 0);
    if (h==INVALID_HANDLE_VALUE) return 0;
    if (mode[0]=='a'){ WemuFile *f=&g_files[WEMU_FINDEX(h)]; f->pos=f->size; }
    return h;
}
static int win_fclose(HANDLE h){ if(!h) return -1; win_CloseHandle(h); return 0; }
static int win_fgetc(HANDLE h){ if(!h)return -1; char c=0; DWORD rd=0; if(!win_ReadFile(h,&c,1,&rd,0)||rd==0) return -1; return (unsigned char)c; }
static int win_getc(HANDLE h){ return win_fgetc(h); }
static int win_fputc(int c, HANDLE h){ if(!h)return -1; char ch=(char)c; DWORD w=0; win_WriteFile(h,&ch,1,&w,0); return c; }
static int win_fputs(const char *s, HANDLE h){ if(!s||!h)return -1; DWORD n=0; while(s[n])n++; DWORD w=0; win_WriteFile(h,s,n,&w,0); return (int)w; }
static char *win_fgets(char *s, int n, HANDLE h){
    if(!s||n<=0||!h) return 0; int k=0;
    while(k < n-1){ int c=win_fgetc(h); if(c<0) break; s[k++]=(char)c; if(c=='\n') break; }
    if(k==0) return 0; s[k]=0; return s;
}
static SIZE_T win_fread(void *buf, SIZE_T sz, SIZE_T cnt, HANDLE h){ if(!buf||!h||sz==0)return 0; DWORD want=(DWORD)(sz*cnt); DWORD got=0; win_ReadFile(h,buf,want,&got,0); return got/sz; }
static SIZE_T win_fwrite(const void *buf, SIZE_T sz, SIZE_T cnt, HANDLE h){ if(!buf||!h||sz==0)return 0; DWORD want=(DWORD)(sz*cnt); DWORD w=0; win_WriteFile(h,buf,want,&w,0); return w/sz; }
static int win_fseek(HANDLE h, long off, int whence){ if(!h||!wemu_is_file(h))return -1; win_SetFilePointer(h,(INT32)off,0,(DWORD)whence); return 0; }
static long win_ftell(HANDLE h){ if(!h||!wemu_is_file(h))return -1; return (long)g_files[WEMU_FINDEX(h)].pos; }
static void win_rewind(HANDLE h){ if(h&&wemu_is_file(h)) g_files[WEMU_FINDEX(h)].pos=0; }
static int win_feof(HANDLE h){ if(!h||!wemu_is_file(h))return 1; WemuFile *f=&g_files[WEMU_FINDEX(h)]; return f->pos >= f->size; }
static int win_ferror(HANDLE h){(void)h;return 0;}
static int win_fflush(HANDLE h){ if(h&&wemu_is_file(h)) wemu_file_flush(&g_files[WEMU_FINDEX(h)]); return 0; }
static int win_remove_file(const char *name){ return win_DeleteFileA(name) ? 0 : -1; }
static int win_rename_file(const char *a, const char *b){ return win_MoveFileA(a,b) ? 0 : -1; }

/* ===== console/file/time/CRT additions ===== */
static int win_CharLowerA(char *s){ if(!s)return 0; if((UINTN)s < 0x10000) return (int)s + 32; /* LOWORD form */ char *p=s; while(*p){ if(*p>='A'&&*p<='Z')*p+=32; p++; } return 0; }
static int win_CharLowerW_ret(UINT16 *s); 
static UINT16 *win_CharLowerW(UINT16 *s){ if(!s)return s; if((UINTN)s < 0x10000) return (UINT16*)s; UINT16 *p=s; while(*p){ if(*p>='A'&&*p<='Z')*p+=32; p++; } return s; }
static int win_CharUpperA(char *s){ if(!s)return 0; if((UINTN)s < 0x10000) return (int)s - 32; char *p=s; while(*p){ if(*p>='a'&&*p<='z')*p-=32; p++; } return 0; }
static UINT16 *win_CharUpperW(UINT16 *s){ if(!s)return s; if((UINTN)s < 0x10000) return (UINT16*)s; UINT16 *p=s; while(*p){ if(*p>='a'&&*p<='z')*p-=32; p++; } return s; }
static char *win_CharNextA(const char *p){ if(!p||!*p)return (char*)p; return (char*)p + 1; }
static char *win_CharPrevA(const char *start, const char *p){ if(!start||!p||p<=start)return (char*)p; return (char*)p - 1; }
static char *win_CharPrevExA(UINT16 codepage, const char *start, const char *p, DWORD fl){(void)codepage;(void)fl; return win_CharPrevA(start,p);}

/* FILETIME (100ns since 1601) helpers. Our RTC gives Unix epoch seconds. */
static UINT64 wemu_filetime_now(void){ return 132000000000000000ULL; }
static int win_CompareFileTime(const UINT64 *a, const UINT64 *b){ if(!a||!b)return 0; return *a < *b ? -1 : *a > *b ? 1 : 0; }
static BOOL win_DosDateTimeToFileTime(UINT16 d,UINT16 t,UINT64 *ft){ (void)d;(void)t; if(!ft)return WIN_FALSE; *ft=132000000000000000ULL; return WIN_TRUE; }
static BOOL win_FileTimeToDosDateTime(const UINT64 *ft,UINT16 *d,UINT16 *t){ (void)ft; if(d)*d=0x21; if(t)*t=0; return WIN_TRUE; }
static BOOL win_FileTimeToLocalFileTime(const UINT64 *in,UINT64 *out){ if(!in||!out)return WIN_FALSE; *out=*in; return WIN_TRUE; }
static BOOL win_LocalFileTimeToFileTime(const UINT64 *in,UINT64 *out){ if(!in||!out)return WIN_FALSE; *out=*in; return WIN_TRUE; }
static BOOL win_FileTimeToSystemTime(const UINT64 *ft,void *st){(void)ft; if(!st)return WIN_FALSE; UINT8*p=(UINT8*)st; for(int i=0;i<16;i++)p[i]=0; *(UINT16*)p=2026; *(UINT16*)(p+2)=1; *(UINT16*)(p+4)=1; return WIN_TRUE;}
static BOOL win_SystemTimeToFileTime(const void *st,UINT64 *ft){(void)st; if(!ft)return WIN_FALSE; *ft=132000000000000000ULL; return WIN_TRUE;}
static BOOL win_GetFileTime(HANDLE h,UINT64 *created,UINT64 *accessed,UINT64 *written){(void)h; UINT64 v=132000000000000000ULL; if(created)*created=v; if(accessed)*accessed=v; if(written)*written=v; return WIN_TRUE;}
static BOOL win_SetFileTime(HANDLE h,const UINT64 *c,const UINT64 *a,const UINT64 *w){(void)h;(void)c;(void)a;(void)w;return WIN_TRUE;}

static BOOL win_FlushFileBuffers(HANDLE h){ if(h && wemu_is_file(h)) wemu_file_flush(&g_files[WEMU_FINDEX(h)]); return WIN_TRUE; }
static BOOL win_SetEndOfFile(HANDLE h){ if(!h||!wemu_is_file(h)) return WIN_FALSE; WemuFile *f=&g_files[WEMU_FINDEX(h)]; f->size=f->pos; f->dirty=1; return WIN_TRUE; }
static DWORD win_GetFileType(HANDLE h){ if(h==(HANDLE)(UINTN)WSTD_OUT||h==(HANDLE)(UINTN)WSTD_ERR||h==(HANDLE)(UINTN)WSTD_IN) return 3; if(wemu_is_file(h)) return 1; return 0; }
static BOOL win_GetFileInformationByHandle(HANDLE h,void *info){(void)h; if(!info)return WIN_FALSE; UINT8*p=(UINT8*)info; for(int i=0;i<52;i++)p[i]=0; *(DWORD*)(p+32)=1; *(DWORD*)(p+36)=wemu_is_file(h)?g_files[WEMU_FINDEX(h)].size:0; return WIN_TRUE;}
static BOOL win_LockFile(HANDLE h,DWORD o1,DWORD o2,DWORD l1,DWORD l2){(void)h;(void)o1;(void)o2;(void)l1;(void)l2;return WIN_TRUE;}
static BOOL win_UnlockFile(HANDLE h,DWORD o1,DWORD o2,DWORD l1,DWORD l2){(void)h;(void)o1;(void)o2;(void)l1;(void)l2;return WIN_TRUE;}
static BOOL win_GetFileAttributesExA(LPCSTR name,int level,void *info){(void)level; if(!info)return WIN_FALSE; UINT8*p=(UINT8*)info; for(int i=0;i<36;i++)p[i]=0; *(DWORD*)p=win_GetFileAttributesA(name); return WIN_TRUE;}
static BOOL win_SetFileAttributesA(LPCSTR name,DWORD attr){(void)name;(void)attr;return WIN_TRUE;}
static BOOL win_RemoveDirectoryA(LPCSTR name){(void)name;return WIN_FALSE;}
static BOOL win_GetTempFileNameA(LPCSTR dir,LPCSTR prefix,UINT uniq,LPSTR buf){ const char *d=dir?dir:"/"; int k=0; while(*d&&k<240){buf[k++]=*d++;} if(k==0||buf[k-1]!='/')buf[k++]='/'; const char *p=prefix?prefix:"TMP"; int j=0; while(*p&&j<3){buf[k++]=*p++;j++;} buf[k++]='1';buf[k++]='.';buf[k++]='T';buf[k++]='M';buf[k++]='P';buf[k]=0; return uniq?1:1; }
static DWORD win_GetTempPathA(DWORD sz,LPSTR buf);  /* already */ 

/* console */
static BOOL win_GetConsoleMode(HANDLE h,DWORD *mode){(void)h; if(mode)*mode=3; return WIN_TRUE;}
static BOOL win_SetConsoleMode(HANDLE h,DWORD mode){(void)h;(void)mode;return WIN_TRUE;}
static BOOL win_SetConsoleTitleA(LPCSTR s){(void)s;return WIN_TRUE;}
static DWORD win_GetConsoleTitleA(LPSTR buf,DWORD sz){ if(buf&&sz>0){const char*t="WEmu";DWORD i=0;while(t[i]&&i<sz-1){buf[i]=t[i];i++;}buf[i]=0;} return 4; }
static BOOL win_AllocConsole(void){return WIN_TRUE;}
static BOOL win_FreeConsole(void){return WIN_TRUE;}
static HANDLE win_GetConsoleWindow(void){ return WEMU_WHANDLE(0); }

/* codepages + locale basics */
static DWORD win_GetACP(void){ return 65001; }    /* pretend UTF-8/ASCII */
static DWORD win_GetOEMCP(void){ return 437; }
static BOOL win_GetCPInfo(DWORD cp, void *info){ (void)cp; if(!info)return WIN_FALSE; UINT8*p=(UINT8*)info; p[0]=1; p[4]=1; return WIN_TRUE; }
static BOOL win_AreFileApisANSI(void){ return WIN_TRUE; }
static int win_GetVersion(void){ return 0x0A000A00; }   /* Win10-ish */
static BOOL win_GetVersionEx(void *info){ return win_GetVersionExA(info); }   /* alias safe */

/* locale string ops (ASCII fold; not real ICU) */
static BOOL win_GetStringTypeA(DWORD type,LPCSTR s,int len,UINT16 *out){(void)type; if(!s||!out)return WIN_FALSE; if(len<0){len=0;while(s[len])len++;} for(int i=0;i<len;i++){ UINT16 f=0; char c=s[i]; if((c>='a'&&c<='z')||(c>='A'&&c<='Z'))f|=1; if(c>='0'&&c<='9')f|=4; if(c==' ')f|=8; out[i]=f; } return WIN_TRUE;}
static BOOL win_GetStringTypeW(DWORD type,const UINT16 *s,int len,UINT16 *out){(void)type; if(!s||!out)return WIN_FALSE; if(len<0){len=0;while(s[len])len++;} for(int i=0;i<len;i++){UINT16 c=s[i];UINT16 f=0; if((c>='a'&&c<='z')||(c>='A'&&c<='Z'))f|=1; if(c>='0'&&c<='9')f|=4; if(c==' ')f|=8; out[i]=f;} return WIN_TRUE;}
static int win_LCMapStringA(DWORD locale,DWORD flag,LPCSTR in,int inlen,LPSTR out,int outmax){(void)locale; if(!in||!out)return 0; if(inlen<0){inlen=0;while(in[inlen])inlen++;} int k=0; int tolower=(flag&0x100); int toupper=(flag&0x200); for(int i=0;i<inlen&&k<outmax-1;i++){char c=in[i]; if(tolower&&c>='A'&&c<='Z')c+=32; if(toupper&&c>='a'&&c<='z')c-=32; out[k++]=c;} out[k]=0; return k;}
static int win_LCMapStringW(DWORD locale,DWORD flag,const UINT16 *in,int inlen,UINT16 *out,int outmax){(void)locale; if(!in||!out)return 0; if(inlen<0){inlen=0;while(in[inlen])inlen++;} int k=0; int tolower=(flag&0x100); int toupper=(flag&0x200); for(int i=0;i<inlen&&k<outmax-1;i++){UINT16 c=in[i]; if(tolower&&c>='A'&&c<='Z')c+=32; if(toupper&&c>='a'&&c<='z')c-=32; out[k++]=c;} out[k]=0; return k;}
static int win_CompareStringA(DWORD locale,DWORD flag,LPCSTR a,int alen,LPCSTR b,int blen){(void)locale;(void)flag; if(!a||!b)return 0; if(alen<0){alen=0;while(a[alen])alen++;} if(blen<0){blen=0;while(b[blen])blen++;} int n=alen<blen?alen:blen; for(int i=0;i<n;i++){ if(a[i]!=b[i]) return a[i]<b[i]?1:3; } return alen==blen?2:alen<blen?1:3;}
static int win_CompareStringW(DWORD locale,DWORD flag,const UINT16 *a,int alen,const UINT16 *b,int blen){(void)locale;(void)flag; if(!a||!b)return 0; if(alen<0){alen=0;while(a[alen])alen++;} if(blen<0){blen=0;while(b[blen])blen++;} int n=alen<blen?alen:blen; for(int i=0;i<n;i++){ if(a[i]!=b[i]) return a[i]<b[i]?1:3; } return alen==blen?2:alen<blen?1:3;}

/* environment strings */
static char *win_GetEnvironmentStrings(void){ return (char*)""; }
static UINT16 *win_GetEnvironmentStringsW(void){ static UINT16 e[1]; e[0]=0; return e; }
static BOOL win_FreeEnvironmentStringsA(char *s){(void)s;return WIN_TRUE;}
static BOOL win_FreeEnvironmentStringsW(UINT16 *s){(void)s;return WIN_TRUE;}
static UINT16 g_cmdlineW[512];
static UINT16 *win_GetCommandLineW(void){ wemu_a2w(g_cmdline, g_cmdlineW, 512); return g_cmdlineW; }
static DWORD win_GetCurrentDirectoryW(DWORD sz,UINT16 *buf){ if(!buf||sz==0)return 0; UINT16*p=buf; p[0]='/'; p[1]=0; return 1; }
static DWORD win_GetFullPathNameW(const UINT16 *name,DWORD sz,UINT16 *buf,UINT16 **filepart){ if(!name||!buf||sz==0)return 0; /* crude */ UINT16*p=buf; for(DWORD i=0;name[i]&&i<sz-1;i++){p[i]=name[i];p[i+1]=0;} if(filepart)*filepart=p; return 1; }
static DWORD win_GetTempPathW(DWORD sz,UINT16 *buf){ if(!buf||sz==0)return 0; const UINT16*t=(const UINT16[]){'/',0}; buf[0]='/'; buf[1]=0; return 1; }
static DWORD win_GetWindowsDirectoryW(UINT16 *buf,DWORD sz){ if(!buf||sz==0)return 0; const char*t="C:\\WINDOWS"; wemu_a2w(t,buf,(int)sz); return 10; }
static BOOL win_GetProcessTimes(HANDLE h,UINT64 *c,UINT64 *e,UINT64 *k,UINT64 *u){(void)h; UINT64 v=132000000000000000ULL; if(c)*c=v; if(e)*e=v; if(k)*k=0; if(u)*u=v; return WIN_TRUE; }

/* safe pointer checks */
static BOOL win_IsBadReadPtr(const void *p,SIZE_T n){(void)p;(void)n;return WIN_FALSE;}
static BOOL win_IsBadWritePtr(void *p,SIZE_T n){(void)p;(void)n;return WIN_FALSE;}
static BOOL win_IsBadCodePtr(void *p){(void)p;return WIN_FALSE;}

/* heap extra */
static LPVOID win_HeapReAlloc(HANDLE h,DWORD fl,LPVOID p,SIZE_T sz){(void)h;(void)fl; if(!p)return kmalloc(sz); /* simple allocate+copy+free */ void *np=kmalloc(sz?sz:1); if(!np)return 0; memcpy(np,p,sz); kfree(p); return np; }
static SIZE_T win_HeapSize(HANDLE h,DWORD fl,const void *p){(void)h;(void)fl;(void)p; return 0; }
static BOOL win_HeapDestroy(HANDLE h){(void)h;return WIN_TRUE;}

/* semaphore (counting via noop; returns valid handle) */
static HANDLE win_CreateSemaphoreA(void *sa,INT32 initial,INT32 max,LPCSTR name){(void)sa;(void)initial;(void)max;(void)name;return (HANDLE)(UINTN)0x600;}
static BOOL win_ReleaseSemaphore(HANDLE h,INT32 release,INT32 *prev){(void)h;(void)release; if(prev)*prev=0; return WIN_TRUE;}

/* file mapping / view (safe stubs - backed by heap copy when possible) */
static HANDLE win_CreateFileMappingA(HANDLE file,void *sa,DWORD prot,DWORD sizeHi,DWORD sizeLo,LPCSTR name){(void)file;(void)sa;(void)prot;(void)name; (void)sizeHi;(void)sizeLo; return (HANDLE)(UINTN)0x700;}
static void *win_MapViewOfFile(HANDLE h,DWORD acc,DWORD offHi,DWORD offLo,SIZE_T bytes){(void)h;(void)acc;(void)offHi;(void)offLo;(void)bytes; return kmalloc(bytes?bytes:1);}
static BOOL win_UnmapViewOfFile(const void *p){ if(p) kfree((void*)p); return WIN_TRUE; }

/* ===== basic WinSock (winsock2, TCP; single connection underneath) ===== */
typedef UINT64 WIN_SOCKET;
#define WEMU_INVALID_SOCKET ((WIN_SOCKET)(UINTN)-1)
#define WEMU_SOCKET_ERROR (-1)
#define WEMU_SOCK_STREAM 1
#define WEMU_AF_INET 2
#define WEMU_IPPROTO_TCP 6

/* byte order */
static UINT16 win_htons(UINT16 x){ return (UINT16)((x>>8)|(x<<8)); }
static UINT16 win_ntohs(UINT16 x){ return win_htons(x); }
static UINT32 win_htonl(UINT32 x){ return ((x&0xFF)<<24)|((x&0xFF00)<<8)|((x>>8)&0xFF00)|((x>>24)&0xFF); }
static UINT32 win_ntohl(UINT32 x){ return win_htonl(x); }

static int win_WSAStartup(UINT16 version, void *wsadata){(void)version; if(wsadata){UINT8*p=(UINT8*)wsadata;for(int i=0;i<400;i++)p[i]=0;} return 0;}
static int win_WSACleanup(void){ return 0; }
static int win_WSAGetLastError(void); 
static int g_wsa_err = 0;
static int win_WSAGetLastError(void){ return g_wsa_err; }
static int win_WSASetLastError(int e){ g_wsa_err=e; return 0; }

static WIN_SOCKET win_socket(int af, int type, int proto){(void)proto; if(af!=WEMU_AF_INET||type!=WEMU_SOCK_STREAM){g_wsa_err=10047;return WEMU_INVALID_SOCKET;} return (WIN_SOCKET)0x5000;}
static int win_closesocket(WIN_SOCKET s){(void)s; return 0;}
static int win_shutdown(WIN_SOCKET s,int how){(void)s;(void)how;return 0;}

/* inet */
static UINT32 win_inet_addr(const char *cp){
    if(!cp) return 0xFFFFFFFFu;
    UINT32 parts[4]={0,0,0,0}; int n=0,v=0,digits=0;
    for(const char *p=cp;;p++){
        if(*p>='0'&&*p<='9'){v=v*10+(*p-'0');digits=1; if(v>255)return 0xFFFFFFFFu;}
        else if(*p=='.'||*p==0){ if(!digits||n>=4)return 0xFFFFFFFFu; parts[n++]=(UINT32)v; v=0;digits=0; if(*p==0)break; }
        else return 0xFFFFFFFFu;
    }
    if(n!=4) return 0xFFFFFFFFu;
    return parts[0] | (parts[1]<<8) | (parts[2]<<16) | (parts[3]<<24);   /* StrangeOS LSB-first IP */
}
static char *win_inet_ntoa(UINT32 ip){ static char buf[24]; int k=0; int a=ip&0xFF,b=(ip>>8)&0xFF,c=(ip>>16)&0xFF,d=(ip>>24)&0xFF; /* simple */ 
    int vals[4]={a,b,c,d}; for(int i=0;i<4;i++){ int v=vals[i]; char tmp[4];int t=0; if(!v)tmp[t++]='0'; while(v){tmp[t++]='0'+v%10;v/=10;} while(t)buf[k++]=tmp[--t]; if(i<3)buf[k++]='.'; } buf[k]=0; return buf; }
static int win_getaddrinfo(const char *node, const char *service, const void *hints, void **res){
    (void)hints; (void)service; if(!res) return -1; *res=0; 
    UINT32 ip=0; if(node){ if(win_inet_addr(node)!=0xFFFFFFFFu) ip=win_inet_addr(node); else if(net_dns(node,&ip)!=0){ g_wsa_err=11001; return 11001; } }
    /* return minimal addrinfo-like struct? we can't fill; just success indicator */
    static UINT8 fake_ai[64]; for(int i=0;i<64;i++)fake_ai[i]=0; *(UINT32*)(fake_ai+4)=WEMU_AF_INET; *(UINT32*)(fake_ai+16)=ip; *res=fake_ai; return 0;
}
static void win_freeaddrinfo(void *res){(void)res;}

static UINT32 wemu_host_ip(const char *host){ UINT32 ip=win_inet_addr(host); if(ip!=0xFFFFFFFFu) return ip; if(!host) return 0xFFFFFFFFu; UINT32 got=0; if(net_dns(host,&got)!=0) return 0xFFFFFFFFu; return got; }

typedef struct __attribute__((packed)) { UINT16 sin_family; UINT16 sin_port; UINT32 sin_addr; char sin_zero[8]; } WemuSockAddrIn;

static int win_connect(WIN_SOCKET s, const void *addr, int addrlen){
    (void)s;(void)addrlen; if(!addr){g_wsa_err=10014;return WEMU_SOCKET_ERROR;}
    const WemuSockAddrIn *sa=(const WemuSockAddrIn*)addr;
    UINT16 port = win_ntohs(sa->sin_port);   /* sin_port is network (big-endian) */
    UINT32 ip = sa->sin_addr;                /* already LSB-first numeric */
    if (net_tcp_connect(ip, port) != 0){ g_wsa_err=10060; return WEMU_SOCKET_ERROR; }
    return 0;
}
static int win_bind(WIN_SOCKET s, const void *addr, int addrlen){(void)s;(void)addr;(void)addrlen;return WEMU_SOCKET_ERROR;}
static int win_listen(WIN_SOCKET s,int backlog){(void)s;(void)backlog;return WEMU_SOCKET_ERROR;}
static WIN_SOCKET win_accept(WIN_SOCKET s, void *addr, int *addrlen){(void)s;(void)addr;(void)addrlen;return WEMU_INVALID_SOCKET;}

static int win_send(WIN_SOCKET s, const void *buf, int len, int flags){(void)s;(void)flags; if(!buf||len<=0)return 0; if(len>1400)len=1400; if(net_tcp_send(0,buf,len)<0){g_wsa_err=10054;return WEMU_SOCKET_ERROR;} return len;}
static int win_recv(WIN_SOCKET s, void *buf, int len, int flags){(void)s;(void)flags; if(!buf||len<=0)return 0; int r=net_tcp_recv(0,buf,len,5000); if(r<0){g_wsa_err=10054;return WEMU_SOCKET_ERROR;} return r;}
static int win_sendto(WIN_SOCKET s, const void *buf, int len, int flags, const void *to, int tolen){(void)to;(void)tolen; return win_send(s,buf,len,flags);}
static int win_recvfrom(WIN_SOCKET s, void *buf, int len, int flags, void *from, int *fromlen){(void)from;(void)fromlen; return win_recv(s,buf,len,flags);}

static int win_setsockopt(WIN_SOCKET s,int level,int name,const void *val,int len){(void)s;(void)level;(void)name;(void)val;(void)len;return 0;}
static int win_getsockopt(WIN_SOCKET s,int level,int name,void *val,int *len){(void)s;(void)level;(void)name;(void)val;(void)len;return 0;}
static int win_ioctlsocket(WIN_SOCKET s,UINT32 cmd,DWORD *argp){(void)s;(void)cmd;(void)argp;return 0;}
static int win_select(int nfds, void *r, void *w, void *e, const void *timeout){(void)nfds;(void)r;(void)w;(void)e;(void)timeout;return 1;}

/* gethostbyname minimal */
typedef struct { char *h_name; char **h_aliases; int h_addrtype; int h_length; char **h_addr_list; } WemuHostEnt;
static void *win_gethostbyname(const char *name){
    static WemuHostEnt he; static char addr[4]; static char *addrlist[2]; static char hostname[128];
    UINT32 ip=wemu_host_ip(name); if(ip==0xFFFFFFFFu) return 0;
    addr[0]=(char)(ip&0xFF); addr[1]=(char)((ip>>8)&0xFF); addr[2]=(char)((ip>>16)&0xFF); addr[3]=(char)((ip>>24)&0xFF);
    addrlist[0]=addr; addrlist[1]=0; int k=0; if(name)while(name[k]&&k<127){hostname[k]=name[k];k++;} hostname[k]=0;
    he.h_name=hostname; he.h_aliases=0; he.h_addrtype=WEMU_AF_INET; he.h_length=4; he.h_addr_list=addrlist; return &he;
}

/* ===== CRT batch ===== */
static int wc_tolower(int c){ if(c>='A'&&c<='Z') return c-'A'+'a'; return c; }
static int wc_toupper(int c){ if(c>='a'&&c<='z') return c-'a'+'A'; return c; }

static char *win_strcpy(char *d, const char *s){ char *r=d; if(!d||!s)return r; while((*d++=*s++)); return r; }
static char *win_strncpy(char *d, const char *s, SIZE_T n){ SIZE_T i=0; if(!d)return d; for(;i<n&&s&&s[i];i++)d[i]=s[i]; for(;i<n;i++)d[i]=0; return d; }
static char *win_strcat(char *d, const char *s){ char *p=d; if(!d||!s)return p; while(*d)d++; while((*d++=*s++)); return p; }
static char *win_strncat(char *d, const char *s, SIZE_T n){ char *p=d; if(!d)return p; while(*d)d++; SIZE_T i=0; if(s) for(;s[i]&&i<n;i++) d[i]=s[i]; d[i]=0; return p; }
static int   win_stricmp(const char *a, const char *b){ if(!a||!b)return 1; while(*a&&*b){ int ca=wc_tolower((unsigned char)*a), cb=wc_tolower((unsigned char)*b); if(ca!=cb)return ca-cb; a++;b++; } return wc_tolower((unsigned char)*a)-wc_tolower((unsigned char)*b); }
static int   win_memcmp(const void *a, const void *b, SIZE_T n){ const unsigned char *x=(const unsigned char*)a,*y=(const unsigned char*)b; for(SIZE_T i=0;i<n;i++){ if(x[i]!=y[i]) return (int)x[i]-(int)y[i]; } return 0; }
static void *win_memmove(void *d, const void *s, SIZE_T n){ unsigned char *dp=(unsigned char*)d; const unsigned char *sp=(const unsigned char*)s; if(dp==sp||n==0)return d; if(dp<sp){ for(SIZE_T i=0;i<n;i++)dp[i]=sp[i]; } else { for(SIZE_T i=n;i-->0;)dp[i]=sp[i]; } return d; }
static char *win_strchr(const char *s, int c){ if(!s)return 0; while(*s){ if(*s==c)return (char*)s; s++; } return c==0 ? (char*)s : 0; }
static char *win_strrchr(const char *s, int c){ if(!s)return 0; const char *last=0; while(*s){ if(*s==c)last=s; s++; } if(c==0)return (char*)s; return (char*)last; }
static char *win_strstr(const char *s, const char *sub){ if(!s||!sub)return 0; if(!*sub)return (char*)s; for(;*s;s++){ const char *a=s,*b=sub; while(*a && *b && *a==*b){a++;b++;} if(!*b)return (char*)s; } return 0; }
static char *win_strdup(const char *s){ if(!s)return 0; SIZE_T n=0; while(s[n])n++; char *r=(char*)kmalloc(n+1); if(!r)return 0; for(SIZE_T i=0;i<=n;i++)r[i]=s[i]; return r; }
static int win_atoi(const char *s){ if(!s)return 0; while(*s==' '||*s=='\t')s++; int neg=0; if(*s=='+'||*s=='-'){neg=(*s=='-');s++;} int v=0; while(*s>='0'&&*s<='9'){v=v*10+(*s-'0');s++;} return neg?-v:v; }
static long win_atol(const char *s){ return (long)win_atoi(s); }
static long win_strtol(const char *s, char **end, int base){ if(!s){if(end)*end=(char*)s;return 0;} while(*s==' '||*s=='\t')s++; int neg=0; if(*s=='+'||*s=='-'){neg=(*s=='-');s++;} if(base==0){ base=10; if(s[0]=='0'&&(s[1]=='x'||s[1]=='X')){base=16;s+=2;} else if(s[0]=='0') base=8; } long v=0; int any=0; for(;;){ int c=*s,d=-1; if(c>='0'&&c<='9')d=c-'0'; else if(c>='a'&&c<='z')d=c-'a'+10; else if(c>='A'&&c<='Z')d=c-'A'+10; if(d<0||d>=base)break; v=v*base+d; s++; any=1; } if(end)*end=(char*)(s); (void)any; return neg?-v:v; }
static unsigned long win_strtoul(const char *s, char **end, int base){ return (unsigned long)win_strtol(s,end,base); }

static int   wemu_rand_state = 1;
static int   win_rand(void){ wemu_rand_state = wemu_rand_state*1103515245 + 12345; return (int)((wemu_rand_state >> 16) & 0x7FFF); }
static void  win_srand(unsigned s){ wemu_rand_state = (int)s; }
static UINT64 win_time(void *t){ UINT64 v = wemu_now_ms()/1000; if(t) *(UINT32*)t=(UINT32)v; return v; }
static const char *win_getenv(const char *name){
    if(!name) return 0;
    if (win_stricmp(name,"PATH")==0) return "C:\\WINDOWS\\system32;C:\\WINDOWS";
    if (win_stricmp(name,"TEMP")==0 || win_stricmp(name,"TMP")==0) return "C:\\WINDOWS\\TEMP";
    if (win_stricmp(name,"USERPROFILE")==0) return "C:\\Users\\user";
    if (win_stricmp(name,"WINDIR")==0 || win_stricmp(name,"SystemRoot")==0) return "C:\\WINDOWS";
    return 0;
}

/* insertion sort qsort (correct, slower); bsearch */
static void win_qsort(void *base, SIZE_T n, SIZE_T size, int (*cmp)(const void*,const void*)){
    if(!base || size==0 || !cmp || n<2 || size > 128) return;
    unsigned char *b=(unsigned char*)base; unsigned char tmp[128];
    for(SIZE_T i=1;i<n;i++){
        memcpy(tmp, b+i*size, size);
        SIZE_T j=i;
        while(j>0 && cmp(b+(j-1)*size, tmp) > 0){ memcpy(b+j*size, b+(j-1)*size, size); j--; }
        memcpy(b+j*size, tmp, size);
    }
}
static void *win_bsearch(const void *key, const void *base, SIZE_T n, SIZE_T size, int (*cmp)(const void*,const void*)){
    if(!key||!base||!cmp||size==0) return 0; const unsigned char *b=(const unsigned char*)base; SIZE_T lo=0,hi=n;
    while(lo<hi){ SIZE_T mid=(lo+hi)/2; int r=cmp(key, b+mid*size); if(r==0) return (void*)(b+mid*size); if(r<0) hi=mid; else lo=mid+1; } return 0;
}

/* formatted output into a buffer */
static int wemu_fmt(char *out, int outcap, const char *fmt, void *args){
    UINT64 *ap = (UINT64*)args; int on=0;
    while (*fmt && on < outcap - 32) {
        if (*fmt != '%') { out[on++] = *fmt++; continue; }
        fmt++; if (*fmt == '%'){ out[on++]='%'; fmt++; continue; }
        if (*fmt=='-' || *fmt=='+' || *fmt==' ' || *fmt=='#' || *fmt=='0') fmt++;
        while (*fmt>='0'&&*fmt<='9') fmt++;
        if (*fmt=='.'){ fmt++; while(*fmt>='0'&&*fmt<='9')fmt++; }
        char spec=*fmt?*fmt:0;
        if (spec=='l'||spec=='h'){ fmt++; spec=*fmt?*fmt:0; if(spec=='l'||spec=='h'){fmt++;spec=*fmt?*fmt:0;} } else if (spec=='z'||spec=='j'||spec=='t'){fmt++;spec=*fmt?*fmt:0;}
        UINT64 v=0; if(spec){ v=*ap++; }
        if (spec=='s'){ const char *s=(const char*)(UINTN)v; if(!s)s="(null)"; while(*s && on<outcap-2) out[on++]=*s++; }
        else if (spec=='c'){ out[on++]=(char)v; }
        else if (spec=='d'||spec=='i'){ INT64 sv=(INT64)v; if(sv<0){out[on++]='-';sv=-sv;} char b[24]; int bn=0; if(!sv)b[bn++]='0'; while(sv){b[bn++]='0'+sv%10;sv/=10;} while(bn)out[on++]=b[--bn]; }
        else if (spec=='u'){ UINT64 uv=v; char b[24]; int bn=0; if(!uv)b[bn++]='0'; while(uv){b[bn++]='0'+uv%10;uv/=10;} while(bn)out[on++]=b[--bn]; }
        else if (spec=='x'||spec=='X'){ const char*H=spec=='x'?"0123456789abcdef":"0123456789ABCDEF"; UINT64 uv=v; char b[24]; int bn=0; if(!uv)b[bn++]='0'; while(uv){b[bn++]=H[uv&0xF];uv>>=4;} while(bn)out[on++]=b[--bn]; }
        else if (spec=='p'){ UINT64 uv=v; const char*H="0123456789abcdef"; out[on++]='0';out[on++]='x'; char b[24];int bn=0; if(!uv)b[bn++]='0'; while(uv){b[bn++]=H[uv&0xF];uv>>=4;} while(bn)out[on++]=b[--bn]; }
        else { out[on++]='%'; if(spec) out[on++]=spec; }
        if(spec) fmt++;
    }
    if (on < outcap) out[on]=0; else if (outcap>0) out[outcap-1]=0;
    return on;
}

/* UCRT __stdio_common_vsprintf(options, buffer, size, format, locale, args) */
static int wemu_vsprintf(UINT64 options, char *buf, SIZE_T size, const char *fmt, void *loc, void *args){
    (void)options;(void)loc; if(!buf||size==0) return 0; if(!fmt){buf[0]=0;return 0;} return wemu_fmt(buf,(int)size,fmt,args);
}
static int wemu_vsnprintf(UINT64 options, char *buf, SIZE_T size, const char *fmt, void *loc, void *args){ return wemu_vsprintf(options,buf,size,fmt,loc,args); }
static int win_sprintf(char *buf, const char *fmt, ...){ return wemu_fmt(buf,4096,fmt,(void*)((char*)&fmt+8)); }
static int win_snprintf(char *buf, SIZE_T size, const char *fmt, ...){ return wemu_fmt(buf,(int)size,fmt,(void*)((char*)&fmt+8)); }
static int win__snprintf(char *buf, SIZE_T size, const char *fmt, ...){ return wemu_fmt(buf,(int)size,fmt,(void*)((char*)&fmt+8)); }

/* minimal scanf into numbers + strings */
static int wemu_vsscanf(const char *in, const char *fmt, void *ap_raw){
    if(!in||!fmt) return 0; UINT64 *ap=(UINT64*)ap_raw; int conversions=0; const char *p=in;
    while(*fmt){
        if(*fmt==' '){ fmt++; while(*p==' '||*p=='\t')p++; continue; }
        if(*fmt!='%'){ if(*p==*fmt){p++;fmt++;continue;} break; }
        fmt++;
        int width=0; while(*fmt>='0'&&*fmt<='9'){width=width*10+(*fmt-'0');fmt++;} (void)width;
        char spec=*fmt?*fmt++:0;
        if(spec=='l'||spec=='h'){ /* consume length */ }
        if(spec=='d'||spec=='i'){ int v=win_atoi(p); if(*p=='-'||*p=='+')p++; while(*p>='0'&&*p<='9')p++; int *out=(int*)(UINTN)(*ap); ap++; if(out)*out=v; conversions++; }
        else if(spec=='u'){ unsigned v=(unsigned)win_atoi(p); while(*p>='0'&&*p<='9')p++; unsigned *out=(unsigned*)(UINTN)(*ap); ap++; if(out)*out=v; conversions++; }
        else if(spec=='x'){ char *endp=0; unsigned v=(unsigned)win_strtol(p,&endp,16); if(endp)p=endp; unsigned *out=(unsigned*)(UINTN)(*ap); ap++; if(out)*out=v; conversions++; }
        else if(spec=='s'){ char *out=(char*)(UINTN)(*ap); ap++; int k=0; if(out){ while(*p && *p!=' '&&*p!='\t'&&*p!='\n'){ out[k++]=*p++; if(width>0&&k>=width-1)break; } out[k]=0; } conversions++; }
        else if(spec=='c'){ char *out=(char*)(UINTN)(*ap); ap++; if(out)*out=*p; if(*p)p++; conversions++; }
        else if(spec=='%'){ if(*p=='%')p++; }
        else break;
    }
    return conversions;
}
static int wemu_vsscanf_ucrt(UINT64 options, const char *in, SIZE_T length, const char *fmt, void *loc, void *ap){ (void)options;(void)length;(void)loc; return wemu_vsscanf(in,fmt,ap); }
static int win_sscanf(const char *in, const char *fmt, ...){ return wemu_vsscanf(in,fmt,(void*)((char*)&fmt+8)); }
