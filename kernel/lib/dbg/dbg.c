#include "dbg.h"
#include "../console/fbcon.h"
#include "../../lib/efi.h"

 

 

static void dputc(char c) { fbcon_dbg_ch(c); }

static int streq(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

 
static int dhexquiet(UINT64 v, char *dst, int *lenp) {
    char tmp[16];
    int i = 0, k = 0;
    if (v == 0) tmp[i++] = '0';
    while (v && i < 16) { tmp[i++] = "0123456789abcdef"[v & 0xF]; v >>= 4; }
    while (i > 0 && k < 16) dst[k++] = tmp[--i];
    dst[k] = 0;
    *lenp = k;
    return k;
}

static void dputs(const char *s) { while (*s) dputc(*s++); }

static void dhex(UINT64 v, int digits) {
    const char *H = "0123456789abcdef";
    char tmp[16];
    int i = 0;
    if (v == 0) tmp[i++] = '0';
    while (v && i < 16) { tmp[i++] = H[v & 0xF]; v >>= 4; }
    while (i < digits && i < 16) tmp[i++] = '0';
    while (i > 0) dputc(tmp[--i]);
}

static void ddec(UINT64 v) {
    char tmp[24];
    int i = 0;
    if (v == 0) tmp[i++] = '0';
    while (v && i < 23) { tmp[i++] = (char)('0' + (v % 10)); v /= 10; }
    while (i > 0) dputc(tmp[--i]);
}

 

#define DBG_NOTES 24
#define DBG_NOTE_LEN 96

static char g_notes[DBG_NOTES][DBG_NOTE_LEN];
static volatile int g_note_n;
static volatile int g_note_dropped;

void dbg_init(void) {
    g_note_n = 0;
    g_note_dropped = 0;
}

 
void dbg_note(const char *fmt, ...) {
    __builtin_va_list ap;
    __builtin_va_start(ap, fmt);

    char *dst = g_notes[g_note_n % DBG_NOTES];
    const char *p = fmt;
    int i = 0;

    while (*p && i < DBG_NOTE_LEN - 2) {
        if (*p != '%') { dst[i++] = *p++; continue; }
        p++;
        if (*p == 's') {
            const char *s = __builtin_va_arg(ap, const char *);
            if (!s) s = "(null)";
            while (*s && i < DBG_NOTE_LEN - 2) dst[i++] = *s++;
        } else if (*p == 'x' || *p == 'p') {
            UINT64 v = (*p == 'x') ? __builtin_va_arg(ap, UINT64)
                                   : (UINT64)(UINTN)__builtin_va_arg(ap, void *);
            char tmp[16];
            int k = 0;
            if (v == 0) tmp[k++] = '0';
            while (v && k < 16) { tmp[k++] = "0123456789abcdef"[v & 0xF]; v >>= 4; }
            while (k > 0 && i < DBG_NOTE_LEN - 2) dst[i++] = tmp[--k];
        } else if (*p) {
            dst[i++] = '%';
            dst[i++] = *p++;
            continue;
        }
        if (*p) p++;
    }
    dst[i] = 0;
    __builtin_va_end(ap);

    g_note_n++;
    if (g_note_n > DBG_NOTES * 4) g_note_dropped++;
}

 
static void dnotes_dump(void) {
    int total = g_note_n;
    int start = total > DBG_NOTES ? total - DBG_NOTES : 0;
    dputs("\n--- last ");
    ddec((UINT64)(total - start));
    dputs(" note(s) ---\n");
    for (int i = start; i < total; i++)
        dputs(g_notes[i % DBG_NOTES]);
    if (g_note_dropped) { dputs("... "); ddec((UINT64)g_note_dropped); dputs(" older notes dropped\n"); }
}

 

static UINT64 g_r[16];
static UINT64 g_cr2;
static UINT64 g_cr3;
static UINT64 g_cr4;
static UINT64 g_cr0;
static UINT64 g_eflags;
static UINT64 g_cr4_efer;

 
void dbg_dump_regs(const char *ctx) {
    __asm__ __volatile__("movq %%rax, %0"  : "=r"(g_r[0]));
    __asm__ __volatile__("movq %%rcx, %0"  : "=r"(g_r[1]));
    __asm__ __volatile__("movq %%rdx, %0"  : "=r"(g_r[2]));
    __asm__ __volatile__("movq %%rbx, %0"  : "=r"(g_r[3]));
    __asm__ __volatile__("movq %%rsp, %0"  : "=r"(g_r[4]));
    __asm__ __volatile__("movq %%rbp, %0"  : "=r"(g_r[5]));
    __asm__ __volatile__("movq %%rsi, %0"  : "=r"(g_r[6]));
    __asm__ __volatile__("movq %%rdi, %0"  : "=r"(g_r[7]));
    __asm__ __volatile__("movq %%r8,  %0"  : "=r"(g_r[8]));
    __asm__ __volatile__("movq %%r9,  %0"  : "=r"(g_r[9]));
    __asm__ __volatile__("movq %%r10, %0"  : "=r"(g_r[10]));
    __asm__ __volatile__("movq %%r11, %0"  : "=r"(g_r[11]));
    __asm__ __volatile__("movq %%r12, %0"  : "=r"(g_r[12]));
    __asm__ __volatile__("movq %%r13, %0"  : "=r"(g_r[13]));
    __asm__ __volatile__("movq %%r14, %0"  : "=r"(g_r[14]));
    __asm__ __volatile__("movq %%r15, %0"  : "=r"(g_r[15]));
    __asm__ __volatile__("movq %%cr2, %0"  : "=r"(g_cr2));
    __asm__ __volatile__("movq %%cr3, %0"  : "=r"(g_cr3));
    __asm__ __volatile__("movq %%cr4, %0"  : "=r"(g_cr4));
    __asm__ __volatile__("movq %%cr0, %0"  : "=r"(g_cr0));
     
    __asm__ __volatile__("pushfq\n\tpopq %0" : "=r"(g_eflags));
     
    __asm__ __volatile__(
        "movl $0xc0000080, %%ecx\n\t"
        "rdmsr\n\t"
        "movq %%rax, %0"
        : "=r"(g_cr4_efer) :: "rcx");

    static const char *names[16] = {
        "rax","rcx","rdx","rbx","rsp","rbp","rsi","rdi",
        "r8 ","r9 ","r10","r11","r12","r13","r14","r15"
    };

    dputs("\n=== dbg: ");
    dputs(ctx ? ctx : "?");
    dputs(" ===\n");

    for (int row = 0; row < 2; row++)
        for (int i = row * 8; i < row * 8 + 8; i++) {
            dputs(" ");
            dputs(names[i]);
            dputs("=");
            dhex(g_r[i], 16);
            if (i % 4 == 3) dputs("\n");
        }
    dputs("\n");

    dputs(" cr0="); dhex(g_cr0, 16);
    dputs(" cr2="); dhex(g_cr2, 16);
    dputs(" cr3="); dhex(g_cr3, 16);
    dputs(" cr4="); dhex(g_cr4, 16);
    dputs("\n flags="); dhex(g_eflags, 16);

     
    dputs(" efer="); dhex(g_cr4_efer, 16);
    dputs(" NX="); dputs((g_cr4_efer & 1) ? "on" : "off");
    dputs("\n");
}

void dbg_backtrace(UINTN rbp, int max_frames) {
     
    UINTN self = (UINTN)__builtin_frame_address(0);
    if (rbp == 0) rbp = self;

    dputs("--- backtrace (rbp=");
    dhex((UINT64)rbp, 16);
    dputs(") ---\n");

    for (int i = 0; i < max_frames && rbp; i++) {
         
        if (rbp < 0x1000 || rbp > 0xFFFFFFFFULL) { dputs("  chain broken\n"); return; }
        const UINTN *frame = (const UINTN *)rbp;
        UINTN next = frame[0];
        UINTN ret  = frame[1];
        dputs("  #");
        ddec((UINT64)i);
        dputs(" ");
        dhex((UINT64)ret, 16);
        dputs("  ");
        dbg_sym_print((UINT64)ret);
        dputs("\n");
        if (next <= rbp) return;          /* walked backwards, or looped */
        rbp = next;
    }
}

void dbg_panic(const char *why) {
    dnotes_dump();
    dbg_dump_regs(why ? why : "panic");
    dbg_backtrace(0, 24);
    dputs("\n=== HALTED ===\n");
    for (;;) __asm__ __volatile__("hlt");
}
 

static int      g_sym_ready;
static UINT64   g_sym_delta;      /* runtime - rva */

int dbg_sym_anchor(const char *name, UINT64 runtime_addr) {
    g_sym_delta = 0;
    g_sym_ready = 0;

    for (unsigned i = 0; i < dbg_sym_count; i++) {
        const char *n = dbg_sym_blob + dbg_sym_tab[i].name_off;
        if (streq(n, name)) {
            g_sym_delta = runtime_addr - (UINT64)dbg_sym_tab[i].rva;
            g_sym_ready = 1;
            return 0;
        }
    }
    return -1;
}

int dbg_sym_ready(void) { return g_sym_ready; }

const char *dbg_sym(UINT64 addr, char *out, int max) {
    if (max < 24) return "?";
    if (!g_sym_ready || !dbg_sym_count || addr < g_sym_delta) {
        out[0] = '?'; out[1] = 0; return out;
    }

    UINT64 rva = addr - g_sym_delta;

     
    unsigned lo = 0, hi = dbg_sym_count;
    while (hi - lo > 1) {
        unsigned mid = lo + (hi - lo) / 2;
        if (dbg_sym_tab[mid].rva <= rva) lo = mid; else hi = mid;
    }
     
    if (dbg_sym_tab[lo].sec >= DBG_SEC_DATA) rva += dbg_sym_table_bytes;

     
    UINT64 off = rva - (UINT64)dbg_sym_tab[lo].rva;
    if (off > 0x10000) { out[0] = '?'; out[1] = 0; return out; }

    const char *n = dbg_sym_blob + dbg_sym_tab[lo].name_off;
    int i = 0;
    while (n[i] && i < max - 20) { out[i] = n[i]; i++; }

    out[i++] = '+';
    out[i++] = '0';
    out[i++] = 'x';

    char digits[20];
    int nd = 0;
    dhexquiet(off, digits, &nd);
    for (int j = 0; j < nd && i < max - 1; j++) out[i++] = digits[j];
    out[i] = 0;
    return out;
}

void dbg_sym_status(void) {
    if (!g_sym_ready) { dputs("dbg: symbols NOT armed\n"); return; }

     
    extern void kernel_main(void *st, void *ih);
    char sym[96];
    UINT64 self = (UINT64)(UINTN)&kernel_main;
    const char *got = dbg_sym(self, sym, sizeof sym);

    ddec((UINT64)dbg_sym_count);
    dputs(" symbols, image base ");
    dhex((UINT64)(self - g_sym_delta), 16);

    if (streq(got, "kernel_main+0x0")) {
        dputs(" -- verified\n");
    } else {
        dputs(" -- MISMATCH: kernel_main resolved as ");
        dputs(got);
        dputs("\n");
    }
}

void dbg_sym_print(UINT64 addr) {
    char sym[96];
    const char *s = dbg_sym(addr, sym, sizeof sym);
     
    if (s[0] == '?' && s[1] == 0) {
        dhex(addr, 16);
    } else {
        dputs(s);
        dputs(" @ ");
        dhex(addr, 16);
    }
}
