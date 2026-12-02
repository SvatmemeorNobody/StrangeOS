/* ============================================================
 * asm -- a self-hosted x86-64 assembler, written as a .self.
 *
 *     asm <input.s> <output.bin>
 *
 * Two passes. The first collects labels and their offsets; the second emits
 * bytes. That is the whole design, and it is enough: a one-pass assembler with
 * fixups is a program that has to remember every forward reference it guessed
 * about, and a two-pass one never guesses at all.
 *
 * THE INSTRUCTION SET IS DELIBERATELY TINY. It is everything a .self needs to
 * talk to the kernel without a libc and nothing else:
 *
 *   nop  hlt  ret  syscall  int <imm>
 *   push <reg>   pop <reg>
 *   mov <reg>, <reg>     mov <reg>, <imm>
 *   add <reg>, <reg>     sub <reg>, <reg>
 *   cmp <reg>, <reg>
 *   jmp <label>   call <label>
 *   je  jne  jg  jl  jge  jle   <label>
 *
 * Registers are the 16 GPRs, lowercase. Immediates are decimal or 0x hex.
 * Labels end with ':' and are case-sensitive. '#' starts a comment.
 *
 * Output is a flat binary, not a .self -- packself.py wraps it, because a
 * assembler that also has to write a 96-byte header with an export table it
 * cannot fill in yet is an assembler with two jobs.
 *
 * ============================================================ */
#include "lib/libstrange.h"

 

 
static const char *REG_NAMES[16] = {
    "rax","rcx","rdx","rbx","rsp","rbp","rsi","rdi",
    "r8","r9","r10","r11","r12","r13","r14","r15"
};

 
static int is_op(const char *op, const char *name) {
    while (*name) { if (*op != *name) return 0; op++; name++; }
    return *op == 0;
}

static int reg(const char *s) {
    for (int i = 0; i < 16; i++)
        if (s[0] == REG_NAMES[i][0] && s[1] == REG_NAMES[i][1] &&
            s[2] == REG_NAMES[i][2] && s[3] == 0) return i;
    return -1;
}

 

#define MAX_LABELS 64

static struct { char name[32]; unsigned long addr; } g_labels[MAX_LABELS];
static int g_nlabels;

static long label_addr(const char *name) {
    for (int i = 0; i < g_nlabels; i++)
        if (g_labels[i].name[0] == name[0])
            { int j = 0; while (name[j] && name[j] == g_labels[i].name[j]) j++;
              if (name[j] == 0 && g_labels[i].name[j] == 0) return (long)g_labels[i].addr; }
    return -1;
}

/* ---- emit -------------------------------------------------------------- */

#define MAX_BYTES 65536

static unsigned char g_out[MAX_BYTES];
static unsigned long g_len;

static void emit(unsigned char b) { g_out[g_len++] = b; }
static void emit32(unsigned long v) {
    emit((unsigned char)(v & 0xFF)); emit((unsigned char)((v >> 8) & 0xFF));
    emit((unsigned char)((v >> 16) & 0xFF)); emit((unsigned char)((v >> 24) & 0xFF));
}
static void emit64(unsigned long v) { emit32((unsigned long)(v & 0xFFFFFFFFUL));
    emit32((unsigned long)(v >> 32)); }

 
static void emit_modrm(int src, int dst) { emit((unsigned char)(0xC0 | (src << 3) | dst)); }

/* REX prefix.
 *
 * ALWAYS emitted, and that is the fix. The first version emitted one only when
 * an operand was r8-r15, which is the rule for a 32-bit assembler and not for
 * this one: without REX.W, `mov rax, 0` assembles to B8 and means `mov eax, 0`,
 * `add rbx, rax` to 01 and means `add ecx, eax`. Every instruction came out
 * 32-bit and the file was the right SIZE -- 39 bytes instead of 40 -- so nothing
 * said the encoding was wrong except comparing the bytes against what the
 * instruction means.
 *
 * REX.W is the 64-bit operand-size bit and belongs on every ALU/mov in a
 * 64-bit assembler regardless of which registers are named. */
static void emit_rex(int a, int b) {
    emit((unsigned char)(0x48 | (a >= 8 ? 1 : 0) | (b >= 8 ? 4 : 0)));
}

 

static int parse_imm(const char *s, unsigned long *out) {
    if (!*s) return 0;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        unsigned long v = 0;
        for (int i = 2; s[i]; i++) {
            char c = s[i];
            if (c >= '0' && c <= '9') v = v * 16 + (unsigned long)(c - '0');
            else if (c >= 'a' && c <= 'f') v = v * 16 + (unsigned long)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v = v * 16 + (unsigned long)(c - 'A' + 10);
            else return 0;
        }
        *out = v;
        return 1;
    }
    unsigned long v = 0;
    for (int i = 0; s[i]; i++) {
        if (s[i] < '0' || s[i] > '9') return 0;
        v = v * 10 + (unsigned long)(s[i] - '0');
    }
    *out = v;
    return 1;
}

/* Trim leading whitespace. */
static const char *skip(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    return p;
}

 
static int tokenize(const char *line, char *argv[], int max) {
    int n = 0;
    char *p = (char *)skip(line);
    while (*p && n < max) {
        argv[n++] = p;
        while (*p && *p != ',' && *p != ' ' && *p != '\t') p++;
        if (*p) *p++ = 0;
        p = skip(p);
    }
    return n;
}

/* ---- instruction size: ONE source of truth ---------------------------
 *
 * Pass 1 needs every instruction's length to know where the labels land, and
 * pass 2 needs to encode them. When those are two separate pieces of code they
 * disagree -- and they did: pass 1 said `mov reg, imm` was 11 bytes (true
 * before REX.W was added, one byte too many afterwards) and that `cmp reg, imm`
 * was 7 (it is 4), while pass 2 emitted 10 and 4. Nothing crashed and the file
 * was the right size; the LABELS were simply in the wrong places, so `je done`
 * jumped into the middle of the nop and `jmp start` went one byte past the top
 * of the file. Only comparing the disassembly against the source showed it.
 *
 * So: one function, called by both passes. A disagreement between them is no
 * longer expressible. */
static int insn_size(const char *op, char *argv[], int n) {
    int r2 = (n >= 3) ? reg(argv[2]) : -1;
    if      (is_op(op, "nop") || is_op(op, "hlt") || is_op(op, "ret")) return 1;
    else if (is_op(op, "syscall")) return 2;
    else if (is_op(op, "int"))     return 2;
    else if (is_op(op, "push") || is_op(op, "pop"))
        return (reg(argv[1]) >= 8) ? 2 : 1;
    else if (is_op(op, "mov"))
        return (r2 >= 0) ? 3 : 10;                    /* 10 = REX + B8+r + imm64 */
    else if (is_op(op, "add") || is_op(op, "sub") || is_op(op, "cmp"))
        return (r2 >= 0) ? 3 : 4;                    /* 4 = REX + 83 /digit + ib */
    else if (is_op(op, "jmp") || is_op(op, "call"))  return 5;
    else if (is_op(op, "je")  || is_op(op, "jne") || is_op(op, "jg")  ||
             is_op(op, "jge") || is_op(op, "jl")  || is_op(op, "jle")) return 6;
    return 0;
}

 

static void pass1(const char *text) {
    const char *p = text;
    unsigned long addr = 0;
    char line[256];
    while (*p) {
        const char *nl = p;
        while (*nl && *nl != '\n') nl++;
        unsigned long len = (unsigned long)(nl - p);
        if (len >= sizeof(line)) len = sizeof(line) - 1;
        for (unsigned long i = 0; i < len; i++) line[i] = p[i];
        line[len] = 0;
        p = (*nl == '\n') ? nl + 1 : nl;

        /* Strip comments. */
        char *c = line;
        while (*c) { if (*c == '#') { *c = 0; break; } c++; }

        /* Label? */
        if (line[0] && line[0] != ' ' && line[0] != '\t') {
            char *colon = line;
            while (*colon && *colon != ':') colon++;
            if (*colon == ':') {
                *colon = 0;
                if (g_nlabels < MAX_LABELS) {
                    int i = 0;
                    while (line[i] && i < 31) { g_labels[g_nlabels].name[i] = line[i]; i++; }
                    g_labels[g_nlabels].name[i] = 0;
                    g_labels[g_nlabels].addr = addr;
                    g_nlabels++;
                }
                continue;
            }
        }

        char *argv[4];
        int n = tokenize(line, argv, 4);
        if (n < 1) continue;
        addr += (unsigned long)insn_size(argv[0], argv, n);
    }
}

/* ---- pass 2: emit ------------------------------------------------------ */

static int g_errors;

static void pass2(const char *text, char *fname) {
    const char *p = text;
    unsigned long addr = 0;
    char line[256];
    while (*p) {
        const char *nl = p;
        while (*nl && *nl != '\n') nl++;
        unsigned long len = (unsigned long)(nl - p);
        if (len >= sizeof(line)) len = sizeof(line) - 1;
        for (unsigned long i = 0; i < len; i++) line[i] = p[i];
        line[len] = 0;
        p = (*nl == '\n') ? nl + 1 : nl;

        char *c = line;
        while (*c) { if (*c == '#') { *c = 0; break; } c++; }

        if (line[0] && line[0] != ' ' && line[0] != '\t') {
            char *colon = line;
            while (*colon && *colon != ':') colon++;
            if (*colon == ':') { *colon = 0; continue; }
        }

        char *argv[4];
        int n = tokenize(line, argv, 4);
        if (n < 1) continue;
        const char *op = argv[0];

        if (op[0] == 'n' && op[1] == 'o' && op[2] == 'p' && op[3] == 0) { emit(0x90); addr += 1; }
        else if (op[0] == 'h' && op[1] == 'l' && op[2] == 't' && op[3] == 0) { emit(0xf4); addr += 1; }
        else if (op[0] == 'r' && op[1] == 'e' && op[2] == 't' && op[3] == 0) { emit(0xc3); addr += 1; }
        else if (op[0] == 's' && op[1] == 'y' && op[2] == 's') { emit(0x0f); emit(0x05); addr += 2; }
        else if (op[0] == 'i' && op[1] == 'n' && op[2] == 't' && op[3] == 0) {
            unsigned long imm = 0;
            if (n < 2 || !parse_imm(argv[1], &imm)) {
                printf("%s: int needs an immediate\n", fname); g_errors++; addr += 2; continue;
            }
            emit(0xcd); emit((unsigned char)imm); addr += 2;
        }
        else if (op[0] == 'p' && op[1] == 'u' && op[2] == 's' && op[3] == 'h' && op[4] == 0) {
            int r = reg(argv[1]);
            if (r < 0) { printf("%s: push needs a register\n", fname); g_errors++; continue; }
            if (r >= 8) emit(0x41);
            emit((unsigned char)(0x50 + (r & 7))); addr += 1;
        }
        else if (op[0] == 'p' && op[1] == 'o' && op[2] == 'p' && op[3] == 0) {
            int r = reg(argv[1]);
            if (r < 0) { printf("%s: pop needs a register\n", fname); g_errors++; continue; }
            if (r >= 8) emit(0x41);
            emit((unsigned char)(0x58 + (r & 7))); addr += 1;
        }
        else if (op[0] == 'm' && op[1] == 'o' && op[2] == 'v' && op[3] == 0) {
            if (n < 3) { printf("%s: mov needs two operands\n", fname); g_errors++; continue; }
            int dst = reg(argv[1]);
            int src = reg(argv[2]);
            if (dst < 0) { printf("%s: mov destination must be a register\n", fname); g_errors++; continue; }
            if (src >= 0) {
                emit_rex(src, dst);
                emit(0x89); emit_modrm(src, dst); addr += 3;
            } else {
                unsigned long imm = 0;
                if (!parse_imm(argv[2], &imm)) { printf("%s: bad immediate '%s'\n", fname, argv[2]); g_errors++; continue; }
                /* TEN bytes, not eleven: REX.W, the B8+r opcode, and an 8-byte
                 * immediate. The old count said eleven -- the length before
                 * REX.W was mandatory -- and each one put every label address
                 * in pass 1 a byte further on than pass 2 actually emitted, so
                 * after two movs every branch target was two bytes short of
                 * where it pointed. The file was the right size and the code
                 * inside it was right; only the jumps were wrong. */
                emit_rex(0, dst);
                emit((unsigned char)(0xb8 + (dst & 7))); emit64(imm); addr += 10;
            }
        }
        else if (is_op(op, "add") || is_op(op, "sub") || is_op(op, "cmp")) {
             
            int base = is_op(op, "add") ? 0x01 : is_op(op, "sub") ? 0x29 : 0x39;
            int dst = reg(argv[1]);
            int src = reg(argv[2]);
            if (dst < 0) { printf("%s: ", fname); printf(op);
                            printf(" needs a register first\n"); g_errors++; continue; }
            if (src >= 0) {
                emit_rex(src, dst);
                emit((unsigned char)base); emit_modrm(src, dst); addr += 3;
            } else {
                unsigned long imm = 0;
                if (!parse_imm(argv[2], &imm)) {
                    printf("%s: bad immediate "); printf(argv[2]); printf("\n");
                    g_errors++; continue;
                }
                 
                if (imm > 0x7F || imm > 0xFFFFFFFFUL) {
                    printf("%s: immediate too large for cmp/add/sub\n", fname);
                    g_errors++; continue;
                }
                 
                int ext = is_op(op, "add") ? 0 : is_op(op, "sub") ? 5 : 7;
                emit_rex(0, dst);
                emit(0x83);
                emit_modrm(ext, dst);
                emit((unsigned char)(imm & 0xFF)); addr += 4;
            }
        }
        else if (op[0] == 'j' && op[1] == 'm' && op[2] == 'p' && op[3] == 0) {
            long target = label_addr(argv[1]);
            if (target < 0) { printf("%s: unknown label '%s'\n", fname, argv[1]); g_errors++; continue; }
            emit(0xe9);
            emit32((unsigned long)(target - (long)addr - 5));
            addr += 5;
        }
        else if (op[0] == 'c' && op[1] == 'a' && op[2] == 'l' && op[3] == 'l' && op[4] == 0) {
            long target = label_addr(argv[1]);
            if (target < 0) { printf("%s: unknown label '%s'\n", fname, argv[1]); g_errors++; continue; }
            emit(0xe8);
            emit32((unsigned long)(target - (long)addr - 5));
            addr += 5;
        }
        else if (is_op(op,"je")||is_op(op,"jne")||is_op(op,"jg")||
                 is_op(op,"jge")||is_op(op,"jl")||is_op(op,"jle")) {
             
            int cc;
            if      (is_op(op,"je"))  cc = 0x84;   /* je  == jz */
            else if (is_op(op,"jne")) cc = 0x85;
            else if (is_op(op,"jg"))  cc = 0x8F;
            else if (is_op(op,"jge")) cc = 0x8D;
            else if (is_op(op,"jl"))  cc = 0x8C;
            else                      cc = 0x8E;   /* jle */
            long target = label_addr(argv[1]);
            if (target < 0) { printf("%s: unknown label ", fname); printf(argv[1]);
                               printf("\n"); g_errors++; continue; }
            emit(0x0f); emit((unsigned char)cc);
            emit32((unsigned long)(target - (long)addr - 6));
            addr += 6;
        }
        else {
            printf("%s: unknown instruction '"); printf(op); printf("'\n");
            g_errors++;
        }
    }
}

 

static char *read_file(const char *path, unsigned long *out_len) {
    int h = SYS->open(path, ST_READ);
    if (h < 0) return 0;
     
    unsigned long cap = 262144;                 /* 256 KB of source is plenty */
    char *buf = (char *)SYS->mmap(0, cap, PROT_READ | PROT_WRITE,
                                  MAP_PRIVATE | MAP_ANONYMOUS);
    if (!buf || buf == (void *)-1) { SYS->close(h); return 0; }
    unsigned long len = 0;
    for (;;) {
        if (len + 512 >= cap) break;            /* refuse to run off the end */
        int got = SYS->read(h, buf + len, 512);
        if (got <= 0) break;
        len += (unsigned long)got;
    }
    buf[len] = 0;
    SYS->close(h);
    *out_len = len;
    return buf;
}

 

void _start(void) {
    EFI_INPUT_KEY k;
    if (st_poll_key(&k, 1) == 1) { /* drain */ }

    char *const *argv = g_argv;
    int argc = 0;
    while (argv[argc]) argc++;

     
    const char *inpath;
    const char *outpath;
    if (argc >= 3) { inpath = argv[1]; outpath = argv[2]; }
    else           { inpath = "/HELLO.S"; outpath = "/HELLO.BIN"; }

    unsigned long srclen = 0;
    char *src = read_file(inpath, &srclen);
    if (!src) { printf("asm: cannot open %s\n", inpath); st_exit(); }

    printf("asm: source read\n");
    pass1(src);
    printf("asm: labels found\n");
    pass2(src, (char *)inpath);

    if (g_errors) {
        printf("asm: %d error(s), no output written\n", g_errors);
        st_exit();
    }

    int oh = SYS->open(outpath, ST_WRITE);
    if (oh < 0) { printf("asm: cannot create %s\n", outpath); st_exit(); }
    if (SYS->write(oh, g_out, (uint32_t)g_len) < 0) {
        printf("asm: write failed\n"); SYS->close(oh); st_exit();
    }
    SYS->close(oh);
    printf("asm: wrote output to "); printf(outpath); printf("\n");
    st_exit();
}