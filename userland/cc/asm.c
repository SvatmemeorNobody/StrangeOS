/* asm.c -- an x86-64 AT&T-syntax assembler, for the StrangeOS in-OS C compiler.
 *
 * See asm.h for the interface and the flat-image layout.
 *
 * WHAT IS IMPLEMENTED, AND WHY IT IS EXACTLY THAT
 *
 * The instruction set is the one chibicc/codegen.c emits, plus the few
 * neighbours that cost nothing to add and that a hand-written assembly file
 * might want.  It was ENUMERATED FROM THE SOURCE, not from a manual: every
 * mnemonic below appears in a println() in codegen.c, and the host test
 * (asmtest/) assembles real chibicc output and compares the bytes against GNU
 * as, byte for byte.
 *
 * Two passes, as the task requires:
 *
 *   Pass 1 (layout) walks the text, works out how long every statement is,
 *   assigns each statement an offset in its section, and records where every
 *   label ended up.  It then RELAXES the branches: a conditional jump or a
 *   jmp is two bytes if the target is close enough and five if it is not, and
 *   which one it is changes every offset after it, so the layout is iterated
 *   until it stops changing.  GNU as does the same thing, and does it the
 *   same way -- grow a branch from short to long, never the other way -- which
 *   is why the two agree byte for byte.
 *
 *   Pass 2 (encode) walks the text again and writes the bytes, resolving
 *   label references and computing RIP-relative displacements against
 *   (target - address of the NEXT instruction).
 *
 * NUMERIC LOCAL LABELS
 *
 * chibicc emits "1:" and "je 2f" and "jmp 1b", which is GAS's numeric local
 * label syntax: 1b is the most recent 1: and 1f is the next one.  They are
 * not ordinary symbols -- the same name may be defined many times in a file
 * -- so they get their own table, and the "b" and "f" forms are resolved by
 * position in the file rather than by name.
 *
 * NO FLOATING POINT, NO SSE, NO x87
 *
 * The StrangeOS kernel keeps no FPU state across a context switch, and the
 * toolchain is built -mno-sse, so there is nothing to execute a float
 * instruction with.  chibicc's tokenizer already refuses float CONSTANTS;
 * this assembler refuses the INSTRUCTIONS, with a message that names the
 * instruction, so a program that somehow reaches the code generator with a
 * float in it fails at assembly time with a clear reason rather than emitting
 * bytes that would fault at run time.
 *
 * NO HEAP
 *
 * There is no malloc here.  The assembler owns a static arena and hands out
 * pointers into it; a second asm_assemble() call resets the arena and
 * invalidates the first call's results.  That is not a limitation being
 * worked around -- it is what lets the same file compile on the host (against
 * glibc) and inside a .self program (against the freestanding libc) with no
 * #ifdefs.
 *
 * The libc functions used are memcpy, memset, memcmp, strlen, strcmp,
 * strcpy, strncpy, strchr, strrchr and strdup -- the intersection of the host
 * libc and the in-OS libc in userland/cc/include/string.h.  Everything else
 * (number formatting, symbol lookup) is here.
 */

#include "asm.h"

#include <string.h>
#include <stdarg.h>

/* ------------------------------------------------------------------ limits */

#define ASM_MAX_SYMS      4096
#define ASM_SYM_MAX       64
#define ASM_MAX_BRANCHES  32768
#define ASM_MAX_NUMLABS   4096
#define ASM_MAX_COMM      1024
#define ASM_ARENA_SIZE    (8 * 1024 * 1024)
#define ASM_INSN_MAX      32

#define SEC_TEXT 0
#define SEC_DATA 1
#define SEC_BSS  2
#define NSEC     3

 

 
static unsigned char g_arena[ASM_ARENA_SIZE];
static unsigned long g_arena_used;

static void arena_reset(void) {
  g_arena_used = 0;
}

static void *arena_alloc(unsigned long n) {
  unsigned long a = 8;
  while (a < n)
    a <<= 1;
  if (g_arena_used + a > ASM_ARENA_SIZE)
    return 0;
  void *p = &g_arena[g_arena_used];
  g_arena_used += a;
  memset(p, 0, n);
  return p;
}

 

typedef struct {
  char          name[ASM_SYM_MAX];
  int           defined;      /* a label was seen for it */
  int           sec;          /* section it lives in */
  unsigned long off;          /* offset within that section */
  unsigned long value;        /* flat address */
  int           referenced;   /* something referred to it */
  int           is_global;
  int           is_common;    /* allocated by .comm */
  unsigned long common_size;
  int           common_align;
  int           used;         /* occupied slot */
} Sym;

static Sym  g_syms[ASM_MAX_SYMS];
static int  g_nsyms;
static int  g_sym_hash[ASM_MAX_SYMS * 2];

static unsigned long str_hash(const char *s, int len) {
  unsigned long h = 5381;
  for (int i = 0; i < len; i++)
    h = h * 33u + (unsigned char)s[i];
  return h;
}

 
static int sym_get(const char *name, int len) {
  if (len <= 0 || len >= ASM_SYM_MAX)
    return -1;
  unsigned long h = str_hash(name, len) % (unsigned long)(ASM_MAX_SYMS * 2);
  int slot = -1;
  for (unsigned long i = 0; i < (unsigned long)(ASM_MAX_SYMS * 2); i++) {
    unsigned long at = (h + i) % (unsigned long)(ASM_MAX_SYMS * 2);
    int idx = g_sym_hash[at];
    if (idx < 0) {
      slot = (int)at;
      break;
    }
    if (g_syms[idx].used && (int)strlen(g_syms[idx].name) == len &&
        memcmp(g_syms[idx].name, name, (unsigned long)len) == 0)
      return idx;
  }
  if (slot < 0 || g_nsyms >= ASM_MAX_SYMS)
    return -1;
  int idx = g_nsyms++;
  memset(&g_syms[idx], 0, sizeof g_syms[idx]);
  memcpy(g_syms[idx].name, name, (unsigned long)len);
  g_syms[idx].name[len] = 0;
  g_syms[idx].used = 1;
  g_syms[idx].sec = -1;
  g_sym_hash[slot] = idx;
  return idx;
}

 

#define BR_SYM 0
#define BR_NUM 1

typedef struct {
  int           kind;      /* BR_SYM or BR_NUM */
  int           target;    /* symbol index, for BR_SYM */
  long          num;        
  int           numfwd;    /* 1 = "Nf", 0 = "Nb" */
  unsigned long seq;        
  int           tsec;      /* the resolved section */
  unsigned long toff;       
  unsigned char cls;        
  int           longlen;   /* the length of the long form */
  unsigned long off;        
  int           sec;        
} Br;

static Br g_brs[ASM_MAX_BRANCHES];
static int g_nbr;

 
typedef struct {
  long          num;
  int           sec;
  unsigned long off;
  unsigned long seq;
} NumLab;

static NumLab g_numlabs[ASM_MAX_NUMLABS];
static int    g_nnumlabs;

 
typedef struct {
  int           sym;
  unsigned long size;
  int           align;
} Comm;

static Comm g_comms[ASM_MAX_COMM];
static int  g_ncomm;

 
static int comm_before(const Comm *a, const Comm *b) {
  if (a->align != b->align)
    return a->align > b->align;
  if (a->size != b->size)
    return a->size > b->size;
  return strcmp(g_syms[a->sym].name, g_syms[b->sym].name) < 0;
}

 

typedef struct {
  const char *src;
  int         len;
  int         line;

  char       *err;
  int         err_cap;
  int         failed;
  const char *srcline;       
  int         srclinelen;

  /* layout */
  unsigned long sec_off[NSEC];       
  unsigned long sec_size[NSEC];     /* final size of each section */
  unsigned long sec_align[NSEC];     
  unsigned long base[NSEC];         /* flat address of each section */

   
  unsigned char *out[NSEC];
  unsigned long  out_cap[NSEC];

  const AsmLayout *lay;             /* the requested layout, if any */
  int           in_block;           /* inside a C-style block comment */
  char          linebuf[2048];       
  int           resolve;            /* pass 2 */
  int           br_cursor;          /* branch counter for this pass */
  int           comm_cursor;
  unsigned long seq;                 
} Ctx;

/* Place the three sections in the flat image.
 *
 * The default is the layout a StrangeOS .self wants and the one the compiler
 * driver builds by hand: the code, then the data, then the zeroed bss, with
 * no padding between them.  An explicit layout overrides it.
 *
 * This is called from the relaxation pass as well as from the emit pass, and
 * it MUST give the same answer in both: a branch that reaches into another
 * section is relaxed against the distance the emit pass will compute. */
static void set_bases(Ctx *c, const AsmLayout *lay) {
  unsigned long text_base = 0;
  unsigned long data_base = c->sec_size[SEC_TEXT];
  unsigned long bss_base = data_base + c->sec_size[SEC_DATA];
  if (lay) {
    if (lay->text_base >= 0)
      text_base = (unsigned long)lay->text_base;
    if (lay->data_base >= 0)
      data_base = (unsigned long)lay->data_base;
    if (lay->bss_base >= 0)
      bss_base = (unsigned long)lay->bss_base;
  }
  c->base[SEC_TEXT] = text_base;
  c->base[SEC_DATA] = data_base;
  c->base[SEC_BSS] = bss_base;
}

 

 
static int fmt_msg(char *buf, int cap, const char *f, va_list ap) {
  int n = 0;
  while (*f && n < cap - 1) {
    if (*f != '%') {
      buf[n++] = *f++;
      continue;
    }
    f++;
    int zero = 0, width = 0, prec = -1;
    if (*f == '.') {
      f++;
      if (*f == '*') {
        prec = va_arg(ap, int);
        f++;
      } else {
        prec = 0;
        while (*f >= '0' && *f <= '9') {
          prec = prec * 10 + (*f - '0');
          f++;
        }
      }
    }
    if (*f == '*') {
      width = va_arg(ap, int);
      f++;
    } else {
      if (*f == '0') {
        zero = 1;
        f++;
      }
      while (*f >= '0' && *f <= '9') {
        width = width * 10 + (*f - '0');
        f++;
      }
    }
    long l = 0;
    unsigned long u = 0;
    int base = 10;
    int is_signed = 0, is_char = 0, is_str = 0;
    switch (*f) {
    case 'd': is_signed = 1; l = va_arg(ap, long); break;
    case 'u': u = (unsigned long)va_arg(ap, long); break;
    case 'x': u = (unsigned long)va_arg(ap, long); base = 16; break;
    case 'c': is_char = 1; l = va_arg(ap, int); break;
    case 's': is_str = 1; break;
    case '%': buf[n++] = '%'; f++; continue;
    default: buf[n++] = '%'; if (*f) buf[n++] = *f++; continue;
    }
    if (*f)
      f++;

    if (is_str) {
      const char *s = va_arg(ap, const char *);
      if (!s)
        s = "(null)";
      while (*s && n < cap - 1) {
        if (prec >= 0 && prec-- == 0)
          break;
        buf[n++] = *s++;
      }
      continue;
    }
    if (is_char) {
      buf[n++] = (char)l;
      continue;
    }

    char tmp[32];
    int t = 0;
    int neg = 0;
    if (is_signed) {
      if (l < 0) {
        neg = 1;
        u = (unsigned long)(-l);
      } else {
        u = (unsigned long)l;
      }
    }
    if (u == 0) {
      tmp[t++] = '0';
    } else {
      char dig[24];
      int d = 0;
      while (u) {
        int dv = (int)(u % (unsigned long)base);
        dig[d++] = (char)(dv < 10 ? '0' + dv : 'a' + dv - 10);
        u /= (unsigned long)base;
      }
      while (d--)
        tmp[t++] = dig[d];
    }
    int pad = width - t - (neg ? 1 : 0);
    while (pad-- > 0 && n < cap - 1)
      buf[n++] = zero ? '0' : ' ';
    if (neg && n < cap - 1)
      buf[n++] = '-';
    for (int i = 0; i < t && n < cap - 1; i++)
      buf[n++] = tmp[i];
  }
  if (n < cap)
    buf[n] = 0;
  else if (cap > 0)
    buf[cap - 1] = 0;
  return n;
}

static void set_err(Ctx *c, int line, const char *fmt, ...) {
  if (c->failed)
    return;
  c->failed = 1;
  if (!c->err || c->err_cap <= 0)
    return;
  char body[512];
  va_list ap;
  va_start(ap, fmt);
  fmt_msg(body, (int)sizeof body, fmt, ap);
  va_end(ap);

  char *p = c->err;
  int cap = c->err_cap;
  int i = 0;
  if (line > 0) {
    const char *pfx = "asm: line ";
    while (*pfx && i < cap - 1)
      p[i++] = *pfx++;
    char num[16];
    int k = 0;
    int v = line;
    if (v == 0) {
      num[k++] = '0';
    } else {
      char rev[16];
      int r = 0;
      while (v > 0 && r < 15) {
        rev[r++] = (char)('0' + v % 10);
        v /= 10;
      }
      while (r--)
        num[k++] = rev[r];
    }
    while (k-- && i < cap - 1)
      p[i++] = num[k];
    if (i < cap - 1)
      p[i++] = ':';
    if (i < cap - 1)
      p[i++] = ' ';
  }
  int j = 0;
  while (body[j] && i < cap - 1)
    p[i++] = body[j++];
  if (c->srcline && i < cap - 40) {
    int k = 0;
    while (i < cap - 1 && k < c->srclinelen) {
      char ch = c->srcline[k];
      if (ch == '\n' || ch == '\r')
        ch = ' ';
      p[i++] = ch;
      k++;
    }
  }
  p[i] = 0;
}

 

static void put8(unsigned char **p, unsigned v) {
  *(*p)++ = (unsigned char)(v & 0xffu);
}

static void put16(unsigned char **p, unsigned v) {
  put8(p, v);
  put8(p, v >> 8);
}

static void put32(unsigned char **p, unsigned long v) {
  put8(p, v);
  put8(p, v >> 8);
  put8(p, v >> 16);
  put8(p, v >> 24);
}

static void put64(unsigned char **p, unsigned long long v) {
  put32(p, (unsigned long)(v & 0xffffffffu));
  put32(p, (unsigned long)(v >> 32));
}

 

typedef struct {
  const char *name;
  int         num;
  int         size;   /* 1, 2, 4, 8 */
  int         high;    
} RegDef;

static const RegDef g_regs[] = {
    {"rax", 0, 8, 0}, {"eax", 0, 4, 0}, {"ax", 0, 2, 0}, {"al", 0, 1, 0}, {"ah", 0, 1, 1},
    {"rcx", 1, 8, 0}, {"ecx", 1, 4, 0}, {"cx", 1, 2, 0}, {"cl", 1, 1, 0}, {"ch", 1, 1, 1},
    {"rdx", 2, 8, 0}, {"edx", 2, 4, 0}, {"dx", 2, 2, 0}, {"dl", 2, 1, 0}, {"dh", 2, 1, 1},
    {"rbx", 3, 8, 0}, {"ebx", 3, 4, 0}, {"bx", 3, 2, 0}, {"bl", 3, 1, 0}, {"bh", 3, 1, 1},
    {"rsp", 4, 8, 0}, {"esp", 4, 4, 0}, {"sp", 4, 2, 0}, {"spl", 4, 1, 0},
    {"rbp", 5, 8, 0}, {"ebp", 5, 4, 0}, {"bp", 5, 2, 0}, {"bpl", 5, 1, 0},
    {"rsi", 6, 8, 0}, {"esi", 6, 4, 0}, {"si", 6, 2, 0}, {"sil", 6, 1, 0},
    {"rdi", 7, 8, 0}, {"edi", 7, 4, 0}, {"di", 7, 2, 0}, {"dil", 7, 1, 0},
    {"r8", 8, 8, 0}, {"r8d", 8, 4, 0}, {"r8w", 8, 2, 0}, {"r8b", 8, 1, 0},
    {"r9", 9, 8, 0}, {"r9d", 9, 4, 0}, {"r9w", 9, 2, 0}, {"r9b", 9, 1, 0},
    {"r10", 10, 8, 0}, {"r10d", 10, 4, 0}, {"r10w", 10, 2, 0}, {"r10b", 10, 1, 0},
    {"r11", 11, 8, 0}, {"r11d", 11, 4, 0}, {"r11w", 11, 2, 0}, {"r11b", 11, 1, 0},
    {"r12", 12, 8, 0}, {"r12d", 12, 4, 0}, {"r12w", 12, 2, 0}, {"r12b", 12, 1, 0},
    {"r13", 13, 8, 0}, {"r13d", 13, 4, 0}, {"r13w", 13, 2, 0}, {"r13b", 13, 1, 0},
    {"r14", 14, 8, 0}, {"r14d", 14, 4, 0}, {"r14w", 14, 2, 0}, {"r14b", 14, 1, 0},
    {"r15", 15, 8, 0}, {"r15d", 15, 4, 0}, {"r15w", 15, 2, 0}, {"r15b", 15, 1, 0},
    {0, 0, 0, 0},
};

static int find_reg(const char *name, int len) {
  for (int i = 0; g_regs[i].name; i++) {
    if ((int)strlen(g_regs[i].name) == len &&
        memcmp(g_regs[i].name, name, (unsigned long)len) == 0)
      return i;
  }
  return -1;
}

 

#define OPK_NONE    0
#define OPK_REG     1
#define OPK_IMM     2
#define OPK_MEM     3
#define OPK_NUMLAB  4

typedef struct {
  int  kind;
  int  reg;       /* register number */
  int  rsize;     /* 1, 2, 4, 8 */
  int  high;      /* ah/ch/dh/bh */
  long imm;
  int  sym;        
  long addend;
  /* memory */
  int  base, index, scale;
  int  is_rip;
  int  indirect;    
   
  long num;
  int  numfwd;
} Operand;

 

static int is_space(int c) {
  return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
}

static int is_digit(int c) {
  return c >= '0' && c <= '9';
}

static int is_ident_start(int c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '.';
}

static int is_ident_char(int c) {
  return is_ident_start(c) || (c >= '0' && c <= '9');
}

static int hexval(int c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

 
static int parse_number(const char *s, int len, long *out) {
  int i = 0;
  int neg = 0;
  if (i < len && (s[i] == '-' || s[i] == '+')) {
    neg = (s[i] == '-');
    i++;
  }
  if (i < len && s[i] == '\'') {
    i++;
    if (i >= len)
      return 0;
    int ch;
    if (s[i] == '\\' && i + 1 < len) {
      i++;
      switch (s[i]) {
      case 'n': ch = '\n'; break;
      case 't': ch = '\t'; break;
      case 'r': ch = '\r'; break;
      case '0': ch = 0; break;
      case '\\': ch = '\\'; break;
      case '\'': ch = '\''; break;
      default: ch = s[i]; break;
      }
      i++;
    } else {
      ch = (unsigned char)s[i];
      i++;
    }
    if (i >= len || s[i] != '\'')
      return 0;
    i++;
    if (i != len)
      return 0;
    *out = neg ? -ch : ch;
    return 1;
  }
  if (i >= len)
    return 0;

  unsigned long v = 0;
  if (s[i] == '0' && i + 1 < len && (s[i + 1] == 'x' || s[i + 1] == 'X')) {
    i += 2;
    int any = 0;
    while (i < len) {
      int d = hexval((unsigned char)s[i]);
      if (d < 0)
        break;
      v = v * 16u + (unsigned long)d;
      i++;
      any = 1;
    }
    if (!any)
      return 0;
  } else if (s[i] == '0' && i + 1 < len && (s[i + 1] == 'b' || s[i + 1] == 'B')) {
    i += 2;
    int any = 0;
    while (i < len && (s[i] == '0' || s[i] == '1')) {
      v = v * 2u + (unsigned long)(s[i] - '0');
      i++;
      any = 1;
    }
    if (!any)
      return 0;
  } else if (s[i] == '0' && i + 1 < len && s[i + 1] >= '0' && s[i + 1] <= '7') {
    i++;
    while (i < len && s[i] >= '0' && s[i] <= '7') {
      v = v * 8u + (unsigned long)(s[i] - '0');
      i++;
    }
  } else {
    int any = 0;
    while (i < len && is_digit((unsigned char)s[i])) {
      v = v * 10u + (unsigned long)(s[i] - '0');
      i++;
      any = 1;
    }
    if (!any)
      return 0;
  }
  if (i != len)
    return 0;
  *out = neg ? -(long)v : (long)v;
  return 1;
}

 
static int parse_numref(const char *s, int len, long *num, int *fwd) {
  if (len < 2)
    return 0;
  int i = 0;
  if (!is_digit((unsigned char)s[0]))
    return 0;
  long v = 0;
  while (i < len && is_digit((unsigned char)s[i])) {
    v = v * 10 + (s[i] - '0');
    i++;
  }
  if (i != len - 1)
    return 0;
  if (s[i] != 'b' && s[i] != 'f')
    return 0;
  *num = v;
  *fwd = (s[i] == 'f');
  return 1;
}

 
static int parse_expr(Ctx *c, const char *s, int len, int *sym, long *addend) {
  int i = 0;
  while (i < len && is_space((unsigned char)s[i]))
    i++;
  *sym = -1;
  *addend = 0;
  if (i >= len) {
    set_err(c, c->line, "empty expression");
    return 0;
  }

  if (is_ident_start((unsigned char)s[i])) {
    int start = i;
    while (i < len && is_ident_char((unsigned char)s[i]))
      i++;
    int idx = sym_get(s + start, i - start);
    if (idx < 0) {
      set_err(c, c->line, "symbol table full");
      return 0;
    }
    *sym = idx;
    g_syms[idx].referenced = 1;
    /* optional +/- number */
    int j = i;
    while (j < len && is_space((unsigned char)s[j]))
      j++;
    if (j < len && (s[j] == '+' || s[j] == '-')) {
      int sign = (s[j] == '-') ? -1 : 1;
      j++;
      while (j < len && is_space((unsigned char)s[j]))
        j++;
      long v;
      if (!parse_number(s + j, len - j, &v)) {
        set_err(c, c->line, "malformed expression after symbol");
        return 0;
      }
      *addend = sign * v;
    } else if (j < len) {
      set_err(c, c->line, "malformed symbol expression");
      return 0;
    }
    return 1;
  }

  long v;
  if (!parse_number(s + i, len - i, &v)) {
    set_err(c, c->line, "malformed expression");
    return 0;
  }
  *addend = v;
  return 1;
}

 
static int parse_operand(Ctx *c, const char *s, int len, Operand *o) {
  int i = 0, j = len;
  while (i < j && is_space((unsigned char)s[i]))
    i++;
  while (j > i && is_space((unsigned char)s[j - 1]))
    j--;
  if (i >= j) {
    set_err(c, c->line, "empty operand");
    return 0;
  }

  memset(o, 0, sizeof *o);
  o->kind = OPK_NONE;
  o->sym = -1;
  o->base = -1;
  o->index = -1;
  o->scale = 1;

  if (s[i] == '*') {
     
    o->indirect = 1;
    i++;
    while (i < j && is_space((unsigned char)s[i]))
      i++;
    if (i >= j) {
      set_err(c, c->line, "empty operand after *");
      return 0;
    }
  }

  if (s[i] == '%') {
    int start = ++i;
    while (i < j && is_ident_char((unsigned char)s[i]))
      i++;
    if (i < j && s[i] == '(') {
      set_err(c, c->line, "unsupported register: the x87 stack");
      return 0;
    }
    int ri = find_reg(s + start, i - start);
    if (ri < 0) {
      if (i - start > 3 && memcmp(s + start, "xmm", 3) == 0) {
        set_err(c, c->line,
                "unsupported instruction: SSE/x87 is not available on this target");
        return 0;
      }
      set_err(c, c->line, "unknown register: %.*s", i - start, s + start);
      return 0;
    }
    o->kind = OPK_REG;
    o->reg = g_regs[ri].num;
    o->rsize = g_regs[ri].size;
    o->high = g_regs[ri].high;
    return 1;
  }

  if (s[i] == '$') {
    i++;
    if (i >= j) {
      set_err(c, c->line, "empty immediate");
      return 0;
    }
    int sym;
    long add;
    if (!parse_expr(c, s + i, j - i, &sym, &add))
      return 0;
    o->kind = OPK_IMM;
    o->sym = sym;
    o->addend = add;
    o->imm = add;
    return 1;
  }

   
  {
    long num;
    int fwd;
    if (parse_numref(s + i, j - i, &num, &fwd)) {
      o->kind = OPK_NUMLAB;
      o->num = num;
      o->numfwd = fwd;
      return 1;
    }
  }

  /* memory, or a bare symbol */
  {
    int paren = -1;
    for (int k = i; k < j; k++) {
      if (s[k] == '(') {
        paren = k;
        break;
      }
    }
    if (paren < 0) {
      int sym;
      long add;
      if (!parse_expr(c, s + i, j - i, &sym, &add))
        return 0;
      o->kind = OPK_MEM;
      o->sym = sym;
      o->addend = add;
      return 1;
    }

    int sym = -1;
    long add = 0;
    if (paren > i) {
       
      if (!parse_expr(c, s + i, paren - i, &sym, &add))
        return 0;
    }
    o->kind = OPK_MEM;
    o->sym = sym;
    o->addend = add;

    int close = -1;
    int depth = 0;
    for (int k = paren; k < j; k++) {
      if (s[k] == '(')
        depth++;
      else if (s[k] == ')') {
        depth--;
        if (depth == 0) {
          close = k;
          break;
        }
      }
    }
    if (close < 0) {
      set_err(c, c->line, "unbalanced parentheses in operand");
      return 0;
    }
    int inner_s = paren + 1, inner_e = close;

     
    int part_s[3], part_e[3];
    int np = 0;
    part_s[0] = inner_s;
    for (int k = inner_s; k <= inner_e && np < 3; k++) {
      if (k == inner_e || s[k] == ',') {
        part_e[np] = k;
        np++;
        if (k < inner_e && np < 3)
          part_s[np] = k + 1;
      }
    }
    if (np < 1 || np > 3) {
      set_err(c, c->line, "malformed memory operand");
      return 0;
    }

    for (int p = 0; p < np; p++) {
      int a = part_s[p], b = part_e[p];
      while (a < b && is_space((unsigned char)s[a]))
        a++;
      while (b > a && is_space((unsigned char)s[b - 1]))
        b--;
      if (a >= b)
        continue;
      if (p == 2) {
        long v;
        if (!parse_number(s + a, b - a, &v)) {
          set_err(c, c->line, "malformed scale");
          return 0;
        }
        if (v != 1 && v != 2 && v != 4 && v != 8) {
          set_err(c, c->line, "the scale must be 1, 2, 4 or 8");
          return 0;
        }
        o->scale = (int)v;
        continue;
      }
      if (s[a] != '%') {
        set_err(c, c->line, "expected a register in a memory operand");
        return 0;
      }
      int rs = a + 1, re = rs;
      while (re < b && is_ident_char((unsigned char)s[re]))
        re++;
      if (re == rs) {
        set_err(c, c->line, "expected a register in a memory operand");
        return 0;
      }
      if (re - rs == 3 && memcmp(s + rs, "rip", 3) == 0) {
        if (p != 0) {
          set_err(c, c->line, "%%rip can only be the base of a memory operand");
          return 0;
        }
        o->is_rip = 1;
        continue;
      }
      int ri = find_reg(s + rs, re - rs);
      if (ri < 0) {
        set_err(c, c->line, "unknown register: %.*s", re - rs, s + rs);
        return 0;
      }
      if (p == 0)
        o->base = g_regs[ri].num;
      else
        o->index = g_regs[ri].num;
    }
    if (o->is_rip && o->index >= 0) {
      set_err(c, c->line, "cannot combine %%rip with an index register");
      return 0;
    }
    return 1;
  }
}

 

typedef enum {
  I_NONE = 0,
  I_MOV,
  I_LEA,
  I_ADD,
  I_SUB,
  I_AND,
  I_OR,
  I_XOR,
  I_CMP,
  I_TEST,
  I_SHL,
  I_SHR,
  I_SAR,
  I_NEG,
  I_NOT,
  I_INC,
  I_DEC,
  I_IMUL,
  I_MUL,
  I_IDIV,
  I_DIV,
  I_PUSH,
  I_POP,
  I_CALL,
  I_RET,
  I_LEAVE,
  I_JMP,
  I_JCC,
  I_SETCC,
  I_CDQ,
  I_CQO,
  I_CWD,
  I_CWDE,
  I_CDQE,
  I_XCHG,
  I_CMPXCHG,
  I_STOS,
  I_MOVS,
  I_MOVZX,
  I_MOVSX,
  I_MOVSXD,
  I_UNSUPPORTED,
} InsnId;

typedef struct {
  const char *name;
  InsnId     id;
  int        size;    
  int        cc;     /* condition code for jcc/setcc */
  int        srcsz;  /* for movzx/movsx/movsxd */
  int        dstsz;
} Mnem;

static int cc_of(const char *s) {
  if (!strcmp(s, "e") || !strcmp(s, "z")) return 4;
  if (!strcmp(s, "ne") || !strcmp(s, "nz")) return 5;
  if (!strcmp(s, "b") || !strcmp(s, "c") || !strcmp(s, "nae")) return 2;
  if (!strcmp(s, "ae") || !strcmp(s, "nb") || !strcmp(s, "nc")) return 3;
  if (!strcmp(s, "be") || !strcmp(s, "na")) return 6;
  if (!strcmp(s, "a") || !strcmp(s, "nbe")) return 7;
  if (!strcmp(s, "s")) return 8;
  if (!strcmp(s, "ns")) return 9;
  if (!strcmp(s, "p") || !strcmp(s, "pe")) return 10;
  if (!strcmp(s, "np") || !strcmp(s, "po")) return 11;
  if (!strcmp(s, "l") || !strcmp(s, "nge")) return 12;
  if (!strcmp(s, "ge") || !strcmp(s, "nl")) return 13;
  if (!strcmp(s, "le") || !strcmp(s, "ng")) return 14;
  if (!strcmp(s, "g") || !strcmp(s, "nle")) return 15;
  return -1;
}

 
static const Mnem g_mnems[] = {
    {"mov", I_MOV, 0, 0, 0, 0},
    {"movb", I_MOV, 1, 0, 0, 0},
    {"movw", I_MOV, 2, 0, 0, 0},
    {"movl", I_MOV, 4, 0, 0, 0},
    {"movq", I_MOV, 8, 0, 0, 0},
    {"movzb", I_MOVZX, 0, 0, 1, 0},
    {"movzbl", I_MOVZX, 0, 0, 1, 4},
    {"movzbq", I_MOVZX, 0, 0, 1, 8},
    {"movzw", I_MOVZX, 0, 0, 2, 0},
    {"movzwl", I_MOVZX, 0, 0, 2, 4},
    {"movzwq", I_MOVZX, 0, 0, 2, 8},
    {"movsbl", I_MOVSX, 0, 0, 1, 4},
    {"movsbq", I_MOVSX, 0, 0, 1, 8},
    {"movswl", I_MOVSX, 0, 0, 2, 4},
    {"movswq", I_MOVSX, 0, 0, 2, 8},
    {"movzx", I_MOVZX, 0, 0, 0, 0},
    {"movsx", I_MOVSX, 0, 0, 0, 0},
    {"movslq", I_MOVSXD, 0, 0, 4, 8},
    {"movsxd", I_MOVSXD, 0, 0, 4, 8},
    {"lea", I_LEA, 0, 0, 0, 0},
    {"add", I_ADD, 0, 0, 0, 0},
    {"addb", I_ADD, 1, 0, 0, 0},
    {"addw", I_ADD, 2, 0, 0, 0},
    {"addl", I_ADD, 4, 0, 0, 0},
    {"addq", I_ADD, 8, 0, 0, 0},
    {"sub", I_SUB, 0, 0, 0, 0},
    {"subb", I_SUB, 1, 0, 0, 0},
    {"subw", I_SUB, 2, 0, 0, 0},
    {"subl", I_SUB, 4, 0, 0, 0},
    {"subq", I_SUB, 8, 0, 0, 0},
    {"and", I_AND, 0, 0, 0, 0},
    {"andb", I_AND, 1, 0, 0, 0},
    {"andw", I_AND, 2, 0, 0, 0},
    {"andl", I_AND, 4, 0, 0, 0},
    {"andq", I_AND, 8, 0, 0, 0},
    {"or", I_OR, 0, 0, 0, 0},
    {"orb", I_OR, 1, 0, 0, 0},
    {"orw", I_OR, 2, 0, 0, 0},
    {"orl", I_OR, 4, 0, 0, 0},
    {"orq", I_OR, 8, 0, 0, 0},
    {"xor", I_XOR, 0, 0, 0, 0},
    {"xorb", I_XOR, 1, 0, 0, 0},
    {"xorw", I_XOR, 2, 0, 0, 0},
    {"xorl", I_XOR, 4, 0, 0, 0},
    {"xorq", I_XOR, 8, 0, 0, 0},
    {"cmp", I_CMP, 0, 0, 0, 0},
    {"cmpb", I_CMP, 1, 0, 0, 0},
    {"cmpw", I_CMP, 2, 0, 0, 0},
    {"cmpl", I_CMP, 4, 0, 0, 0},
    {"cmpq", I_CMP, 8, 0, 0, 0},
    {"test", I_TEST, 0, 0, 0, 0},
    {"testb", I_TEST, 1, 0, 0, 0},
    {"testw", I_TEST, 2, 0, 0, 0},
    {"testl", I_TEST, 4, 0, 0, 0},
    {"testq", I_TEST, 8, 0, 0, 0},
    {"shl", I_SHL, 0, 0, 0, 0},
    {"sal", I_SHL, 0, 0, 0, 0},
    {"shlb", I_SHL, 1, 0, 0, 0},
    {"shlw", I_SHL, 2, 0, 0, 0},
    {"shll", I_SHL, 4, 0, 0, 0},
    {"shlq", I_SHL, 8, 0, 0, 0},
    {"shr", I_SHR, 0, 0, 0, 0},
    {"shrb", I_SHR, 1, 0, 0, 0},
    {"shrw", I_SHR, 2, 0, 0, 0},
    {"shrl", I_SHR, 4, 0, 0, 0},
    {"shrq", I_SHR, 8, 0, 0, 0},
    {"sar", I_SAR, 0, 0, 0, 0},
    {"sarb", I_SAR, 1, 0, 0, 0},
    {"sarw", I_SAR, 2, 0, 0, 0},
    {"sarl", I_SAR, 4, 0, 0, 0},
    {"sarq", I_SAR, 8, 0, 0, 0},
    {"neg", I_NEG, 0, 0, 0, 0},
    {"negb", I_NEG, 1, 0, 0, 0},
    {"negw", I_NEG, 2, 0, 0, 0},
    {"negl", I_NEG, 4, 0, 0, 0},
    {"negq", I_NEG, 8, 0, 0, 0},
    {"not", I_NOT, 0, 0, 0, 0},
    {"notb", I_NOT, 1, 0, 0, 0},
    {"notw", I_NOT, 2, 0, 0, 0},
    {"notl", I_NOT, 4, 0, 0, 0},
    {"notq", I_NOT, 8, 0, 0, 0},
    {"inc", I_INC, 0, 0, 0, 0},
    {"incb", I_INC, 1, 0, 0, 0},
    {"incw", I_INC, 2, 0, 0, 0},
    {"incl", I_INC, 4, 0, 0, 0},
    {"incq", I_INC, 8, 0, 0, 0},
    {"dec", I_DEC, 0, 0, 0, 0},
    {"decb", I_DEC, 1, 0, 0, 0},
    {"decw", I_DEC, 2, 0, 0, 0},
    {"decl", I_DEC, 4, 0, 0, 0},
    {"decq", I_DEC, 8, 0, 0, 0},
    {"imul", I_IMUL, 0, 0, 0, 0},
    {"imulb", I_IMUL, 1, 0, 0, 0},
    {"imulw", I_IMUL, 2, 0, 0, 0},
    {"imull", I_IMUL, 4, 0, 0, 0},
    {"imulq", I_IMUL, 8, 0, 0, 0},
    {"mul", I_MUL, 0, 0, 0, 0},
    {"mulb", I_MUL, 1, 0, 0, 0},
    {"mulw", I_MUL, 2, 0, 0, 0},
    {"mull", I_MUL, 4, 0, 0, 0},
    {"mulq", I_MUL, 8, 0, 0, 0},
    {"idiv", I_IDIV, 0, 0, 0, 0},
    {"idivb", I_IDIV, 1, 0, 0, 0},
    {"idivw", I_IDIV, 2, 0, 0, 0},
    {"idivl", I_IDIV, 4, 0, 0, 0},
    {"idivq", I_IDIV, 8, 0, 0, 0},
    {"div", I_DIV, 0, 0, 0, 0},
    {"divb", I_DIV, 1, 0, 0, 0},
    {"divw", I_DIV, 2, 0, 0, 0},
    {"divl", I_DIV, 4, 0, 0, 0},
    {"divq", I_DIV, 8, 0, 0, 0},
    {"push", I_PUSH, 0, 0, 0, 0},
    {"pushq", I_PUSH, 8, 0, 0, 0},
    {"pushw", I_PUSH, 2, 0, 0, 0},
    {"pop", I_POP, 0, 0, 0, 0},
    {"popq", I_POP, 8, 0, 0, 0},
    {"popw", I_POP, 2, 0, 0, 0},
    {"call", I_CALL, 0, 0, 0, 0},
    {"ret", I_RET, 0, 0, 0, 0},
    {"leave", I_LEAVE, 0, 0, 0, 0},
    {"jmp", I_JMP, 0, 0, 0, 0},
    {"cdq", I_CDQ, 0, 0, 0, 0},
    {"cqo", I_CQO, 0, 0, 0, 0},
    {"cwd", I_CWD, 0, 0, 0, 0},
    {"cwde", I_CWDE, 0, 0, 0, 0},
    {"cdqe", I_CDQE, 0, 0, 0, 0},
    {"xchg", I_XCHG, 0, 0, 0, 0},
    {"cmpxchg", I_CMPXCHG, 0, 0, 0, 0},
    {"stosb", I_STOS, 1, 0, 0, 0},
    {"stosw", I_STOS, 2, 0, 0, 0},
    {"stosl", I_STOS, 4, 0, 0, 0},
    {"stosq", I_STOS, 8, 0, 0, 0},
    {"movsb", I_MOVS, 1, 0, 0, 0},
    {"movsw", I_MOVS, 2, 0, 0, 0},
    {"movsl", I_MOVS, 4, 0, 0, 0},
    {"movsq", I_MOVS, 8, 0, 0, 0},
    {0, I_NONE, 0, 0, 0, 0},
};

 
static const char *g_unsupported[] = {
    "movss", "movsd", "movaps", "movapd", "movups", "movupd", "movdqa", "movdqu",
    "xorps", "xorpd", "andps", "andpd", "orps", "orpd", "pxor", "ucomiss", "ucomisd",
    "comiss", "comisd", "addss", "addsd", "subss", "subsd", "mulss", "mulsd",
    "divss", "divsd", "sqrtss", "sqrtsd", "cvtsi2ss", "cvtsi2sd", "cvtsi2ssl",
    "cvtsi2sdl", "cvtsi2ssq", "cvtsi2sdq", "cvttss2si", "cvttsd2si", "cvttss2sil",
    "cvttsd2sil", "cvttss2siq", "cvttsd2siq", "cvtss2sd", "cvtsd2ss", "cvtdq2ps",
    "cvttps2dq", "fld", "fldt", "flds", "fldl", "fstp", "fstpt", "fstps", "fstpl",
    "fstpq", "fild", "fildl", "fildll", "fildq", "fistp", "fistps", "fistpl", "fistpq",
    "fadd", "faddp", "fsub", "fsubp", "fsubr", "fsubrp", "fmul", "fmulp", "fdiv",
    "fdivp", "fdivr", "fdivrp", "fchs", "fldz", "fldcw", "fnstcw", "fucomip",
    "fcomip", "fucomi", "fcomi", "fnsave", "frstor", "fninit", "fwait", "emms",
    0,
};

 

typedef struct {
  unsigned char lock;     /* 0xF0 */
  unsigned char legacy;   /* 0x66 */
  unsigned char rep;      /* 0xF3 */
  unsigned char rex;       
  int           force_rex; 
  unsigned char op[4];
  int           oplen;
  unsigned char modrm;
  int           has_modrm;   
  unsigned char sib;
  int           has_sib;
  unsigned char disp[4];
  int           displen;
  int           disp_kind;  
  int           disp_sym;   
  unsigned char imm[8];
  int           immlen;
} Enc;

static void enc_init(Enc *e) {
  memset(e, 0, sizeof *e);
}

static void enc_op(Enc *e, unsigned b) {
  if (e->oplen < 4)
    e->op[e->oplen++] = (unsigned char)b;
}

 
static int reg_needs_rex(int reg, int size) {
  return size == 1 && reg >= 4 && reg <= 7;
}

 
static void enc_modrm(Enc *e, int reg, Operand *rm, int size) {
  e->has_modrm = 1;
  if (reg >= 8)
    e->rex |= 0x4; /* R */
  if (reg_needs_rex(reg, size))
    e->force_rex = 1;

  if (rm->kind == OPK_REG) {
    e->modrm = (unsigned char)(0xC0 | ((reg & 7) << 3) | (rm->reg & 7));
    if (rm->reg >= 8)
      e->rex |= 0x1; /* B */
    if (reg_needs_rex(rm->reg, size))
      e->force_rex = 1;
    return;
  }

  int base = rm->base, index = rm->index, scale = rm->scale;
  long disp = rm->addend;

  if (rm->is_rip) {
    e->modrm = (unsigned char)(((reg & 7) << 3) | 5);
    e->displen = 4;
    e->disp_kind = 1;
    e->disp_sym = rm->sym;
    return;
  }

  if (base < 0) {
     
    e->modrm = (unsigned char)(((reg & 7) << 3) | 4);
    e->has_sib = 1;
    int sl = (scale == 8) ? 3 : (scale == 4) ? 2 : (scale == 2) ? 1 : 0;
    e->sib = (unsigned char)((sl << 6) | ((index >= 0 ? (index & 7) : 4) << 3) | 5);
    if (index >= 8)
      e->rex |= 0x2; /* X */
    e->displen = 4;
    unsigned char *p = e->disp;
    put32(&p, (unsigned long)disp);
    return;
  }

  if (base >= 8)
    e->rex |= 0x1; /* B */
  if (index >= 8)
    e->rex |= 0x2; /* X */

  int need_sib = ((base & 7) == 4) || (index >= 0);
  int mod;
  if (disp == 0 && (base & 7) != 5)
    mod = 0;
  else if (disp >= -128 && disp <= 127)
    mod = 1;
  else
    mod = 2;

  if (need_sib) {
    e->modrm = (unsigned char)((mod << 6) | ((reg & 7) << 3) | 4);
    e->has_sib = 1;
    int sl = (scale == 8) ? 3 : (scale == 4) ? 2 : (scale == 2) ? 1 : 0;
    e->sib = (unsigned char)((sl << 6) | ((index >= 0 ? (index & 7) : 4) << 3) | (base & 7));
  } else {
    e->modrm = (unsigned char)((mod << 6) | ((reg & 7) << 3) | (base & 7));
  }
  if (mod == 1) {
    e->displen = 1;
    e->disp[0] = (unsigned char)(unsigned long)disp;
  } else if (mod == 2) {
    e->displen = 4;
    unsigned char *p = e->disp;
    put32(&p, (unsigned long)disp);
  }
}

 
static int enc_flush(Enc *e, unsigned char *out) {
  unsigned char *p = out;
  if (e->lock)
    put8(&p, e->lock);
  if (e->legacy)
    put8(&p, e->legacy);
  if (e->rep)
    put8(&p, e->rep);
  if (e->rex || e->force_rex)
    put8(&p, (unsigned)(0x40 | e->rex));
  for (int i = 0; i < e->oplen; i++)
    put8(&p, e->op[i]);
  if (e->has_modrm)
    put8(&p, e->modrm);
  if (e->has_sib)
    put8(&p, e->sib);
  if (e->displen) {
    for (int i = 0; i < e->displen; i++)
      put8(&p, e->disp[i]);
  }
  for (int i = 0; i < e->immlen; i++)
    put8(&p, e->imm[i]);
  return (int)(p - out);
}

 
static int fits_imm8(long v) {
  return v >= -128 && v <= 127;
}

static int fits_imm32(long v) {
  return v >= -2147483647L - 1 && v <= 2147483647L;
}

 
static int osize_idx(int size) {
  return (size == 1) ? 0 : 1;
}

 
typedef struct {
  int base;   /* the /r opcode for "r/m, reg" */
  int alt;    /* the /r opcode for "reg, r/m" */
  int ext;     
  int acc;     
} AluOp;

static int alu_lookup(InsnId id, AluOp *a) {
  switch (id) {
  case I_ADD: a->base = 0x00; a->alt = 0x02; a->ext = 0; a->acc = 0x04; return 1;
  case I_OR:  a->base = 0x08; a->alt = 0x0A; a->ext = 1; a->acc = 0x0C; return 1;
  case I_AND: a->base = 0x20; a->alt = 0x22; a->ext = 4; a->acc = 0x24; return 1;
  case I_SUB: a->base = 0x28; a->alt = 0x2A; a->ext = 5; a->acc = 0x2C; return 1;
  case I_XOR: a->base = 0x30; a->alt = 0x32; a->ext = 6; a->acc = 0x34; return 1;
  case I_CMP: a->base = 0x38; a->alt = 0x3A; a->ext = 7; a->acc = 0x3C; return 1;
  default: return 0;
  }
}

 
static int infer_size(const Mnem *m, Operand *ops, int nops, int *out) {
  if (m->size) {
    *out = m->size;
    return 1;
  }
  int nreg = 0, size = 0;
  for (int i = 0; i < nops; i++) {
    if (ops[i].kind == OPK_REG) {
      nreg++;
      size = ops[i].rsize;
    }
  }
  if (nreg == 1) {
    *out = size;
    return 1;
  }
  if (nreg == 2) {
    int s1 = 0, s2 = 0, seen = 0;
    for (int i = 0; i < nops; i++) {
      if (ops[i].kind != OPK_REG)
        continue;
      if (!seen)
        s1 = ops[i].rsize;
      else
        s2 = ops[i].rsize;
      seen++;
    }
    if (s1 != s2)
      return 0;
    *out = s1;
    return 1;
  }
  *out = 0;
  return 0;
}

static void set_rex_size(Enc *e, int size) {
  if (size == 8)
    e->rex |= 0x8; /* W */
  else if (size == 2)
    e->legacy = 0x66;
}

 
static int encode_insn(Ctx *c, const Mnem *m, Operand *ops, int nops, int prefix,
                       unsigned char *out, int *disp_off, int *disp_len, int *disp_kind,
                       int *disp_sym) {
  Enc e;
  enc_init(&e);
  *disp_off = -1;
  *disp_len = 0;
  *disp_kind = 0;
  *disp_sym = -1;

  if (prefix == 1)
    e.lock = 0xF0;
  else if (prefix == 2)
    e.rep = 0xF3;
  else if (prefix == 3)
    e.legacy = 0x66;

  int size = 0;
  int id = m->id;

  switch (id) {
  case I_MOV: {
    if (nops != 2) {
      set_err(c, c->line, "mov needs two operands");
      return -1;
    }
    Operand *src = &ops[0], *dst = &ops[1];
    if (src->kind == OPK_IMM) {
      if (dst->kind != OPK_REG && dst->kind != OPK_MEM) {
        set_err(c, c->line, "mov: bad destination");
        return -1;
      }
      if (dst->kind == OPK_REG) {
        size = dst->rsize;
        if (m->size && m->size != size) {
          set_err(c, c->line, "mov: the suffix and the register size disagree");
          return -1;
        }
      } else {
         
        if (!m->size) {
          if (!fits_imm32(src->imm) || src->sym >= 0) {
            set_err(c, c->line,
                    "mov $imm, memory: the immediate does not fit in 32 bits, use movl or movq");
            return -1;
          }
          size = 4;
        } else {
          size = m->size;
        }
      }
      set_rex_size(&e, size);
      long v = src->imm;
      if (src->sym >= 0) {
        if (size != 4 && size != 8) {
          set_err(c, c->line, "mov $symbol, register: unsupported");
          return -1;
        }
      }
      if (size == 1) {
        if (dst->kind == OPK_REG) {
          enc_op(&e, 0xB0 + (dst->reg & 7));
          if (dst->reg >= 8)
            e.rex |= 0x1;
          if (reg_needs_rex(dst->reg, size))
            e.force_rex = 1;
        } else {
          enc_op(&e, 0xC6);
          enc_modrm(&e, 0, dst, size);
        }
        e.imm[0] = (unsigned char)(unsigned long)v;
        e.immlen = 1;
      } else if (size == 2) {
        if (dst->kind == OPK_REG) {
          e.legacy = 0x66;
          enc_op(&e, 0xB8 + (dst->reg & 7));
          if (dst->reg >= 8)
            e.rex |= 0x1;
        } else {
          e.legacy = 0x66;
          enc_op(&e, 0xC7);
          enc_modrm(&e, 0, dst, size);
        }
        e.imm[0] = (unsigned char)(unsigned long)v;
        e.imm[1] = (unsigned char)(unsigned long)(v >> 8);
        e.immlen = 2;
      } else if (size == 4) {
        if (dst->kind == OPK_REG) {
          enc_op(&e, 0xB8 + (dst->reg & 7));
          if (dst->reg >= 8)
            e.rex |= 0x1;
        } else {
          enc_op(&e, 0xC7);
          enc_modrm(&e, 0, dst, size);
        }
        unsigned char *p = e.imm;
        put32(&p, (unsigned long)v);
        e.immlen = 4;
      } else {
        if (dst->kind == OPK_REG) {
          if (fits_imm32(v) && src->sym < 0) {
            enc_op(&e, 0xC7);
            enc_modrm(&e, 0, dst, size);
            unsigned char *p = e.imm;
            put32(&p, (unsigned long)v);
            e.immlen = 4;
          } else {
            enc_op(&e, 0xB8 + (dst->reg & 7));
            if (dst->reg >= 8)
              e.rex |= 0x1;
            unsigned char *p = e.imm;
            put64(&p, (unsigned long long)v);
            e.immlen = 8;
          }
        } else {
          if (!fits_imm32(v) || src->sym >= 0) {
            set_err(c, c->line, "mov $imm, memory: the immediate does not fit in 32 bits");
            return -1;
          }
          enc_op(&e, 0xC7);
          enc_modrm(&e, 0, dst, size);
          unsigned char *p = e.imm;
          put32(&p, (unsigned long)v);
          e.immlen = 4;
        }
      }
      break;
    }
    if (src->kind == OPK_REG && dst->kind == OPK_REG) {
      size = src->rsize;
      if (dst->rsize != size) {
        set_err(c, c->line, "mov: the operand sizes differ");
        return -1;
      }
      set_rex_size(&e, size);
      enc_op(&e, (unsigned)(0x88 + osize_idx(size)));
      enc_modrm(&e, src->reg, dst, size);
      break;
    }
    if (src->kind == OPK_REG && dst->kind == OPK_MEM) {
      size = src->rsize;
      if (m->size && m->size != size) {
        set_err(c, c->line, "mov: the suffix and the register size disagree");
        return -1;
      }
      set_rex_size(&e, size);
      enc_op(&e, (unsigned)(0x88 + osize_idx(size)));
      enc_modrm(&e, src->reg, dst, size);
      break;
    }
    if (src->kind == OPK_MEM && dst->kind == OPK_REG) {
      size = dst->rsize;
      if (m->size && m->size != size) {
        set_err(c, c->line, "mov: the suffix and the register size disagree");
        return -1;
      }
      set_rex_size(&e, size);
      enc_op(&e, (unsigned)(0x8A + osize_idx(size)));
      enc_modrm(&e, dst->reg, src, size);
      break;
    }
    set_err(c, c->line, "mov: unsupported operand combination");
    return -1;
  }

  case I_MOVZX:
  case I_MOVSX: {
    if (nops != 2 || ops[1].kind != OPK_REG ||
        (ops[0].kind != OPK_REG && ops[0].kind != OPK_MEM)) {
      set_err(c, c->line, "%s needs a source and a register destination", m->name);
      return -1;
    }
    int ssz = m->srcsz ? m->srcsz : ops[0].rsize;
    int dsz = m->dstsz ? m->dstsz : ops[1].rsize;
    if (ssz != 1 && ssz != 2) {
      set_err(c, c->line, "%s: the source must be a byte or a word", m->name);
      return -1;
    }
    if (dsz != 4 && dsz != 8) {
      set_err(c, c->line, "%s: the destination must be a 32- or 64-bit register", m->name);
      return -1;
    }
    if (ops[0].kind == OPK_REG && ops[0].rsize != ssz) {
      set_err(c, c->line, "%s: the source register has the wrong size", m->name);
      return -1;
    }
    if (ops[1].rsize != dsz) {
      set_err(c, c->line, "%s: the destination register has the wrong size", m->name);
      return -1;
    }
    if (dsz == 8)
      e.rex |= 0x8;
    enc_op(&e, 0x0F);
    enc_op(&e, (id == I_MOVZX) ? (ssz == 1 ? 0xB6 : 0xB7)
                               : (ssz == 1 ? 0xBE : 0xBF));
    enc_modrm(&e, ops[1].reg, &ops[0], size);
    break;
  }

  case I_MOVSXD: {
    if (nops != 2 || ops[1].kind != OPK_REG) {
      set_err(c, c->line, "%s needs a register destination", m->name);
      return -1;
    }
    int ssz = m->srcsz ? m->srcsz : ops[0].rsize;
    if (ssz != 4 && ssz != 8) {
      set_err(c, c->line, "%s: the source must be 32 or 64 bits", m->name);
      return -1;
    }
    e.rex |= 0x8;
    enc_op(&e, 0x63);
    enc_modrm(&e, ops[1].reg, &ops[0], size);
    break;
  }

  case I_LEA: {
    if (nops != 2 || ops[0].kind != OPK_MEM || ops[1].kind != OPK_REG) {
      set_err(c, c->line, "lea needs a memory source and a register destination");
      return -1;
    }
    if (ops[1].rsize != 8) {
      set_err(c, c->line, "lea needs a 64-bit destination register");
      return -1;
    }
    e.rex |= 0x8;
    enc_op(&e, 0x8D);
    enc_modrm(&e, ops[1].reg, &ops[0], size);
    break;
  }

  case I_ADD: case I_SUB: case I_AND: case I_OR: case I_XOR: case I_CMP: {
    AluOp a;
    alu_lookup(id, &a);
    if (nops != 2) {
      set_err(c, c->line, "%s needs two operands", m->name);
      return -1;
    }
    Operand *src = &ops[0], *dst = &ops[1];
    if (!infer_size(m, ops, nops, &size)) {
       
      if (src->kind == OPK_IMM && dst->kind == OPK_MEM && !m->size) {
        size = 4;
      } else {
        set_err(c, c->line, "%s: cannot work out the operand size", m->name);
        return -1;
      }
    }
    set_rex_size(&e, size);
    if (src->kind == OPK_IMM) {
      long v = src->imm;
      if (src->sym >= 0) {
        set_err(c, c->line, "%s $symbol: unsupported", m->name);
        return -1;
      }
      int acc = (dst->kind == OPK_REG && dst->reg == 0);
      if (size == 1) {
        if (acc) {
           
          enc_op(&e, (unsigned)a.acc);
          e.imm[0] = (unsigned char)(unsigned long)v;
          e.immlen = 1;
        } else {
          enc_op(&e, 0x80);
          enc_modrm(&e, a.ext, dst, size);
          e.imm[0] = (unsigned char)(unsigned long)v;
          e.immlen = 1;
        }
      } else if (fits_imm8(v)) {
        enc_op(&e, 0x83);
        enc_modrm(&e, a.ext, dst, size);
        e.imm[0] = (unsigned char)(unsigned long)v;
        e.immlen = 1;
      } else if (!fits_imm32(v)) {
        set_err(c, c->line, "%s: the immediate does not fit in 32 bits", m->name);
        return -1;
      } else if (acc) {
         
        enc_op(&e, (unsigned)(a.acc + 1));
        unsigned char *p = e.imm;
        put32(&p, (unsigned long)v);
        e.immlen = 4;
      } else {
        enc_op(&e, 0x81);
        enc_modrm(&e, a.ext, dst, size);
        unsigned char *p = e.imm;
        put32(&p, (unsigned long)v);
        e.immlen = 4;
      }
      break;
    }
    if (src->kind == OPK_REG && dst->kind == OPK_REG && src->rsize != dst->rsize) {
      set_err(c, c->line, "%s: the operand sizes differ", m->name);
      return -1;
    }
    if (src->kind == OPK_REG) {
      enc_op(&e, (unsigned)(a.base + osize_idx(size)));
      enc_modrm(&e, src->reg, dst, size);
    } else if (src->kind == OPK_MEM && dst->kind == OPK_REG) {
      enc_op(&e, (unsigned)(a.alt + osize_idx(size)));
      enc_modrm(&e, dst->reg, src, size);
    } else {
      set_err(c, c->line, "%s: unsupported operand combination", m->name);
      return -1;
    }
    break;
  }

  case I_TEST: {
    if (nops != 2) {
      set_err(c, c->line, "test needs two operands");
      return -1;
    }
    if (!infer_size(m, ops, nops, &size)) {
      set_err(c, c->line, "test: cannot work out the operand size");
      return -1;
    }
    set_rex_size(&e, size);
    if (ops[0].kind == OPK_IMM) {
      long v = ops[0].imm;
      int acc = (ops[1].kind == OPK_REG && ops[1].reg == 0);
      if (size == 1) {
        if (acc) {
          enc_op(&e, 0xA8);
          e.imm[0] = (unsigned char)(unsigned long)v;
          e.immlen = 1;
        } else {
          enc_op(&e, 0xF6);
          enc_modrm(&e, 0, &ops[1], size);
          e.imm[0] = (unsigned char)(unsigned long)v;
          e.immlen = 1;
        }
      } else if (!fits_imm32(v)) {
        set_err(c, c->line, "test: the immediate does not fit in 32 bits");
        return -1;
      } else if (acc) {
        enc_op(&e, 0xA9);
        unsigned char *p = e.imm;
        put32(&p, (unsigned long)v);
        e.immlen = 4;
      } else {
        enc_op(&e, 0xF7);
        enc_modrm(&e, 0, &ops[1], size);
        unsigned char *p = e.imm;
        put32(&p, (unsigned long)v);
        e.immlen = 4;
      }
    } else if (ops[0].kind == OPK_REG) {
      enc_op(&e, (unsigned)(0x84 + osize_idx(size)));
      enc_modrm(&e, ops[0].reg, &ops[1], size);
    } else {
      set_err(c, c->line, "test: unsupported operand combination");
      return -1;
    }
    break;
  }

  case I_SHL: case I_SHR: case I_SAR: {
    if (nops != 2) {
      set_err(c, c->line, "a shift needs two operands");
      return -1;
    }
     
    if (ops[1].kind == OPK_REG) {
      size = ops[1].rsize;
    } else if (!infer_size(m, ops, nops, &size)) {
      set_err(c, c->line, "a shift cannot work out the operand size");
      return -1;
    }
    set_rex_size(&e, size);
    int ext = (id == I_SHL) ? 4 : (id == I_SHR) ? 5 : 7;
    Operand *src = &ops[0], *dst = &ops[1];
    if (src->kind == OPK_IMM) {
      long v = src->imm;
      if (v < 0 || v > 255) {
        set_err(c, c->line, "a shift count must be 0..255");
        return -1;
      }
      if (v == 1) {
        enc_op(&e, (unsigned)(0xD0 + osize_idx(size)));
        enc_modrm(&e, ext, dst, size);
      } else {
        enc_op(&e, (unsigned)(0xC0 + osize_idx(size)));
        enc_modrm(&e, ext, dst, size);
        e.imm[0] = (unsigned char)(unsigned long)v;
        e.immlen = 1;
      }
    } else if (src->kind == OPK_REG && src->reg == 1 && src->rsize == 1) {
      enc_op(&e, (unsigned)(0xD2 + osize_idx(size)));
      enc_modrm(&e, ext, dst, size);
    } else {
      set_err(c, c->line, "a shift count must be an immediate or %%cl");
      return -1;
    }
    break;
  }

  case I_NEG: case I_NOT: case I_INC: case I_DEC: case I_MUL: case I_DIV:
  case I_IDIV: {
    if (nops != 1) {
      set_err(c, c->line, "%s needs one operand", m->name);
      return -1;
    }
    if (!infer_size(m, ops, nops, &size)) {
      set_err(c, c->line, "%s: cannot work out the operand size", m->name);
      return -1;
    }
    set_rex_size(&e, size);
    int ext;
    int base;
    switch (id) {
    case I_NEG: ext = 3; base = 0xF6; break;
    case I_NOT: ext = 2; base = 0xF6; break;
    case I_INC: ext = 0; base = 0xFE; break;
    case I_DEC: ext = 1; base = 0xFE; break;
    case I_MUL: ext = 4; base = 0xF6; break;
    case I_DIV: ext = 6; base = 0xF6; break;
    default: ext = 7; base = 0xF6; break;
    }
    enc_op(&e, (unsigned)(base + osize_idx(size)));
    enc_modrm(&e, ext, &ops[0], size);
    break;
  }

  case I_IMUL: {
    if (nops == 2) {
      if (!infer_size(m, ops, nops, &size)) {
        set_err(c, c->line, "imul: cannot work out the operand size");
        return -1;
      }
      set_rex_size(&e, size);
      enc_op(&e, 0x0F);
      enc_op(&e, 0xAF);
      enc_modrm(&e, ops[1].reg, &ops[0], size);
    } else if (nops == 3) {
      if (ops[0].kind != OPK_IMM || ops[2].kind != OPK_REG) {
        set_err(c, c->line, "imul: unsupported operand combination");
        return -1;
      }
      size = ops[2].rsize;
      set_rex_size(&e, size);
      enc_op(&e, 0x6B);
      enc_modrm(&e, ops[2].reg, &ops[1], size);
      e.imm[0] = (unsigned char)(unsigned long)ops[0].imm;
      e.immlen = 1;
    } else {
      set_err(c, c->line, "imul needs two or three operands");
      return -1;
    }
    break;
  }

  case I_PUSH: case I_POP: {
    if (nops != 1) {
      set_err(c, c->line, "%s needs one operand", m->name);
      return -1;
    }
    if (ops[0].kind == OPK_REG) {
      int sz = m->size ? m->size : 8;
      if (sz == 2)
        e.legacy = 0x66;
      enc_op(&e, (unsigned)((id == I_PUSH ? 0x50 : 0x58) + (ops[0].reg & 7)));
      if (ops[0].reg >= 8)
        e.rex |= 0x1;
    } else if (ops[0].kind == OPK_IMM && id == I_PUSH) {
      enc_op(&e, 0x68);
      unsigned char *p = e.imm;
      put32(&p, (unsigned long)ops[0].imm);
      e.immlen = 4;
    } else {
      set_err(c, c->line, "%s: unsupported operand", m->name);
      return -1;
    }
    break;
  }

  case I_CALL: case I_JMP: {
    if (nops != 1) {
      set_err(c, c->line, "%s needs one operand", m->name);
      return -1;
    }
    Operand *o = &ops[0];
    int direct = !o->indirect &&
                 ((o->kind == OPK_NUMLAB) ||
                  (o->kind == OPK_MEM && o->sym >= 0 && !o->is_rip));
    if (!direct) {
      if (o->kind != OPK_REG && o->kind != OPK_MEM) {
        set_err(c, c->line, "%s: unsupported operand", m->name);
        return -1;
      }
      enc_op(&e, 0xFF);
      enc_modrm(&e, (id == I_CALL) ? 2 : 4, o, 8);
      break;
    }
    if (id == I_CALL) {
      enc_op(&e, 0xE8);
      e.displen = 4;
      e.disp_kind = 3;
      e.disp_sym = (o->kind == OPK_NUMLAB) ? -1 : o->sym;
      break;
    }
    {
      int bi = c->br_cursor;
       
      int cls = (bi >= 0 && bi < ASM_MAX_BRANCHES) ? g_brs[bi].cls : 0;
      if (cls == 0) {
        enc_op(&e, 0xEB);
        e.displen = 1;
      } else {
        enc_op(&e, 0xE9);
        e.displen = 4;
      }
      e.disp_kind = 2;
      e.disp_sym = (o->kind == OPK_NUMLAB) ? -1 : o->sym;
    }
    break;
  }

  case I_JCC: {
    if (nops != 1 || (ops[0].kind != OPK_NUMLAB &&
                      !(ops[0].kind == OPK_MEM && ops[0].sym >= 0))) {
      set_err(c, c->line, "%s needs a label", m->name);
      return -1;
    }
    int bi = c->br_cursor;
    int cls = (bi >= 0 && bi < ASM_MAX_BRANCHES) ? g_brs[bi].cls : 0;
    if (cls == 0) {
      enc_op(&e, (unsigned)(0x70 + m->cc));
      e.displen = 1;
    } else {
      enc_op(&e, 0x0F);
      enc_op(&e, (unsigned)(0x80 + m->cc));
      e.displen = 4;
    }
    e.disp_kind = 2;
    e.disp_sym = (ops[0].kind == OPK_NUMLAB) ? -1 : ops[0].sym;
    break;
  }

  case I_SETCC: {
    if (nops != 1 || ops[0].kind != OPK_REG || ops[0].rsize != 1) {
      set_err(c, c->line, "%s needs an 8-bit register", m->name);
      return -1;
    }
    enc_op(&e, 0x0F);
    enc_op(&e, (unsigned)(0x90 + m->cc));
    enc_modrm(&e, 0, &ops[0], size);
    break;
  }

  case I_CDQ:  enc_op(&e, 0x99); break;
  case I_CQO:  e.rex = 0x08; enc_op(&e, 0x99); break;
  case I_CWD:  e.legacy = 0x66; enc_op(&e, 0x99); break;
  case I_CWDE: enc_op(&e, 0x98); break;
  case I_CDQE: e.rex = 0x08; enc_op(&e, 0x98); break;
  case I_LEAVE: enc_op(&e, 0xC9); break;
  case I_RET: enc_op(&e, 0xC3); break;

  case I_XCHG: {
    if (nops != 2) {
      set_err(c, c->line, "xchg needs two operands");
      return -1;
    }
    if (!infer_size(m, ops, nops, &size)) {
      set_err(c, c->line, "xchg: cannot work out the operand size");
      return -1;
    }
    set_rex_size(&e, size);
    if (ops[0].kind == OPK_REG && ops[1].kind == OPK_REG) {
      enc_op(&e, (unsigned)(0x90 + (ops[1].reg & 7)));
      if (ops[1].reg >= 8)
        e.rex |= 0x1;
      break;
    }
    enc_op(&e, (unsigned)(0x86 + osize_idx(size)));
    enc_modrm(&e, ops[0].reg, &ops[1], size);
    break;
  }

  case I_CMPXCHG: {
    if (nops != 2) {
      set_err(c, c->line, "cmpxchg needs two operands");
      return -1;
    }
    if (!infer_size(m, ops, nops, &size)) {
      set_err(c, c->line, "cmpxchg: cannot work out the operand size");
      return -1;
    }
    set_rex_size(&e, size);
    enc_op(&e, 0x0F);
    enc_op(&e, 0xB1);
    enc_modrm(&e, ops[0].reg, &ops[1], size);
    break;
  }

  case I_STOS: {
    if (nops != 0) {
      set_err(c, c->line, "%s takes no operands", m->name);
      return -1;
    }
    int sz = m->size;
    if (sz == 2)
      e.legacy = 0x66;
    else if (sz == 8)
      e.rex |= 0x8;
    enc_op(&e, (unsigned)(sz == 1 ? 0xAA : 0xAB));
    break;
  }

  case I_MOVS: {
    if (nops != 0) {
      set_err(c, c->line, "%s takes no operands", m->name);
      return -1;
    }
    int sz = m->size;
    if (sz == 2)
      e.legacy = 0x66;
    else if (sz == 8)
      e.rex |= 0x8;
    enc_op(&e, (unsigned)(sz == 1 ? 0xA4 : 0xA5));
    break;
  }

  case I_UNSUPPORTED:
  default:
    set_err(c, c->line, "unsupported instruction: %s", m->name);
    return -1;
  }

   
  for (int i = 0; i < nops; i++) {
    if (ops[i].kind == OPK_REG && ops[i].high && (e.rex || e.force_rex)) {
      set_err(c, c->line, "the high byte register cannot be used with a REX prefix");
      return -1;
    }
  }

  int len = enc_flush(&e, out);
  *disp_off = -1;
  if (e.disp_kind) {
    /* find the displacement's offset in the emitted bytes */
    int pfx = (e.lock ? 1 : 0) + (e.legacy ? 1 : 0) + (e.rep ? 1 : 0) +
              (e.rex ? 1 : 0) + e.oplen + (e.has_modrm ? 1 : 0) + (e.has_sib ? 1 : 0);
    *disp_off = pfx;
    *disp_len = e.displen;
    *disp_kind = e.disp_kind;
    *disp_sym = e.disp_sym;
  }
  return len;
}

 

/* One statement, parsed. */
typedef struct {
  int         is_dir;
  char        name[32];
  InsnId      id;
  int         size;      /* operand size suffix */
  int         cc;
  int         srcsz, dstsz;
  Operand     ops[3];
  int         nops;
  int         prefix;     
  /* directive arguments */
  int         nargs;
  long        args[8];
  int         argsym[8];
  char        strarg[256];
  int         has_strarg;
} Stmt;

static int parse_mnemonic(Ctx *c, const char *name, int len, Mnem *m) {
  for (int i = 0; g_mnems[i].name; i++) {
    if ((int)strlen(g_mnems[i].name) == len &&
        memcmp(g_mnems[i].name, name, (unsigned long)len) == 0) {
      *m = g_mnems[i];
      return 1;
    }
  }
  /* conditional jumps and setcc */
  if (len >= 2 && name[0] == 'j' && name[1] != 'm') {
    int cc = cc_of(name + 1);
    if (cc >= 0) {
      m->name = name;
      m->id = I_JCC;
      m->size = 0;
      m->cc = cc;
      m->srcsz = m->dstsz = 0;
      return 1;
    }
  }
  if (len > 3 && name[0] == 's' && name[1] == 'e' && name[2] == 't') {
    int cc = cc_of(name + 3);
    if (cc >= 0) {
      m->name = name;
      m->id = I_SETCC;
      m->size = 0;
      m->cc = cc;
      m->srcsz = m->dstsz = 0;
      return 1;
    }
  }
  for (int i = 0; g_unsupported[i]; i++) {
    if ((int)strlen(g_unsupported[i]) == len &&
        memcmp(g_unsupported[i], name, (unsigned long)len) == 0) {
      m->name = name;
      m->id = I_UNSUPPORTED;
      m->size = 0;
      m->cc = 0;
      m->srcsz = m->dstsz = 0;
      return 1;
    }
  }
  set_err(c, c->line, "unknown instruction: %.*s", len, name);
  return 0;
}

 
static int split_operands(const char *s, int len, const char **starts, int *lens,
                          int maxops) {
  int n = 0, depth = 0, start = 0;
  if (len <= 0)
    return 0;  
  for (int i = 0; i <= len; i++) {
    if (i == len || (s[i] == ',' && depth == 0)) {
      if (n < maxops) {
        starts[n] = s + start;
        lens[n] = i - start;
      }
      n++;
      start = i + 1;
      if (i == len)
        break;
    } else if (s[i] == '(') {
      depth++;
    } else if (s[i] == ')') {
      depth--;
    }
  }
  return n;
}

 
static int dir_is_metadata(const char *name) {
  return !strcmp(name, ".file") || !strcmp(name, ".loc") || !strcmp(name, ".type") ||
         !strcmp(name, ".size") || !strcmp(name, ".ident") || !strcmp(name, ".weak") ||
         !strcmp(name, ".hidden") || !strcmp(name, ".extern");
}

static int parse_statement(Ctx *c, const char *line, int len, Stmt *st) {
  int i = 0, j = len;
  while (i < j && is_space((unsigned char)line[i]))
    i++;
  while (j > i && is_space((unsigned char)line[j - 1]))
    j--;
  if (i >= j)
    return 0;

  memset(st, 0, sizeof *st);
  for (int k = 0; k < 8; k++)
    st->argsym[k] = -1;
  st->strarg[0] = 0;

  if (line[i] == '.') {
    st->is_dir = 1;
    int s = i;
    while (i < j && is_ident_char((unsigned char)line[i]))
      i++;
    int nlen = i - s;
    if (nlen >= (int)sizeof st->name) {
      set_err(c, c->line, "the directive name is too long");
      return -1;
    }
    memcpy(st->name, line + s, (unsigned long)nlen);
    st->name[nlen] = 0;

    const char *rest = line + i;
    int rlen = j - i;
    while (rlen > 0 && is_space((unsigned char)rest[0])) {
      rest++;
      rlen--;
    }
    if (dir_is_metadata(st->name))
      return 1;

     
    {
      int q = -1;
      for (int k = 0; k < rlen; k++) {
        if (rest[k] == '"') {
          q = k;
          break;
        }
      }
      if (q >= 0) {
        int k = q + 1;
        while (k < rlen && rest[k] != '"')
          k++;
        int sl = (k < rlen) ? k - q - 1 : rlen - q - 1;
        if (sl >= (int)sizeof st->strarg)
          sl = (int)sizeof st->strarg - 1;
        memcpy(st->strarg, rest + q + 1, (unsigned long)sl);
        st->strarg[sl] = 0;
        st->has_strarg = 1;
         
        rlen = q;
      }
    }

    const char *starts[16];
    int lens[16];
    int n = split_operands(rest, rlen, starts, lens, 16);
    if (n > 16)
      n = 16;
    st->nargs = n;
    for (int k = 0; k < n; k++) {
      int sym;
      long add;
      if (!parse_expr(c, starts[k], lens[k], &sym, &add))
        return -1;
      st->args[k] = add;
      st->argsym[k] = sym;
    }
    return 1;
  }

  /* an instruction */
  {
    int s = i;
    while (i < j && is_ident_char((unsigned char)line[i]))
      i++;
    int nlen = i - s;
    if (nlen == 0) {
      set_err(c, c->line, "malformed statement");
      return -1;
    }
    char name[40];
    if (nlen >= (int)sizeof name) {
      set_err(c, c->line, "the instruction name is too long");
      return -1;
    }
    memcpy(name, line + s, (unsigned long)nlen);
    name[nlen] = 0;

    /* a prefix word */
    int prefix = 0;
    for (int round = 0; round < 2; round++) {
      if (!strcmp(name, "lock"))
        prefix = 1;
      else if (!strcmp(name, "rep") || !strcmp(name, "repz") || !strcmp(name, "repnz"))
        prefix = 2;
      else if (!strcmp(name, "data16"))
        prefix = 3;
      else
        break;
      while (i < j && is_space((unsigned char)line[i]))
        i++;
      s = i;
      while (i < j && is_ident_char((unsigned char)line[i]))
        i++;
      nlen = i - s;
      if (nlen >= (int)sizeof name) {
        set_err(c, c->line, "the instruction name is too long");
        return -1;
      }
      memcpy(name, line + s, (unsigned long)nlen);
      name[nlen] = 0;
    }
    st->prefix = prefix;

    Mnem m;
    if (!parse_mnemonic(c, name, nlen, &m))
      return -1;
    memcpy(st->name, name, (unsigned long)nlen + 1);
    st->id = m.id;
    st->size = m.size;
    st->cc = m.cc;
    st->srcsz = m.srcsz;
    st->dstsz = m.dstsz;

    const char *rest = line + i;
    int rlen = j - i;
    while (rlen > 0 && is_space((unsigned char)rest[0])) {
      rest++;
      rlen--;
    }
    if (rlen == 0) {
      st->nops = 0;
      return 1;
    }
    const char *starts[4];
    int lens[4];
    int n = split_operands(rest, rlen, starts, lens, 4);
    if (n > 3) {
      set_err(c, c->line, "too many operands");
      return -1;
    }
    st->nops = n;
    for (int k = 0; k < n; k++) {
      if (!parse_operand(c, starts[k], lens[k], &st->ops[k]))
        return -1;
    }
    return 1;
  }
}

 

static void sec_emit(Ctx *c, int sec, const unsigned char *bytes, int n) {
  if (n <= 0)
    return;
  unsigned long at = c->sec_off[sec];
  if (at + (unsigned long)n > c->out_cap[sec]) {
    set_err(c, c->line, "the section overflowed");
    return;
  }
  memcpy(c->out[sec] + at, bytes, (unsigned long)n);
  c->sec_off[sec] = at + (unsigned long)n;
}

static void sec_align(Ctx *c, int sec, unsigned long align) {
  if (align <= 1)
    return;
  unsigned long at = c->sec_off[sec];
  unsigned long n = (at + align - 1) / align * align;
  if (c->resolve) {
    unsigned char zeros[64];
    memset(zeros, 0, sizeof zeros);
    while (at < n) {
      unsigned long chunk = n - at;
      if (chunk > sizeof zeros)
        chunk = sizeof zeros;
      sec_emit(c, sec, zeros, (int)chunk);
      at += chunk;
      if (c->failed)
        return;
    }
  } else {
     
    c->sec_off[sec] = n;
  }
  if (align > c->sec_align[sec])
    c->sec_align[sec] = align;
}

 

 
static void layout_pass(Ctx *c) {
  for (int i = 0; i < NSEC; i++) {
    c->sec_off[i] = 0;
    c->sec_align[i] = 1;
  }
  c->br_cursor = 0;
  c->comm_cursor = 0;
  c->in_block = 0;
  g_nnumlabs = 0;
  c->seq = 0;

  int sec = SEC_TEXT;
  int pos = 0;
  c->line = 0;

  while (pos < c->len) {
    int eol = pos;
    while (eol < c->len && c->src[eol] != '\n')
      eol++;
    const char *line = c->src + pos;
    int llen = eol - pos;
    pos = (eol < c->len) ? eol + 1 : c->len;
    c->line++;
    c->seq++;
    c->srcline = line;
    c->srclinelen = llen;

     
    int k = 0, olen = 0;
    int in_str = 0;
    char *out = c->linebuf;
    while (k < llen) {
      if (c->in_block) {
        if (k + 1 < llen && line[k] == '*' && line[k + 1] == '/') {
          c->in_block = 0;
          k += 2;
          continue;
        }
        k++;
        continue;
      }
      if (line[k] == '/' && k + 1 < llen && line[k + 1] == '*') {
        c->in_block = 1;
        k += 2;
        continue;
      }
      if (line[k] == '"' && (k == 0 || line[k - 1] != '\\'))
        in_str = !in_str;
      else if (!in_str && (line[k] == '#' ||
                           (line[k] == '/' && k + 1 < llen && line[k + 1] == '/')))
        break;
      if (olen < (int)sizeof(c->linebuf) - 1)
        out[olen++] = line[k];
      k++;
    }
    out[olen] = 0;
    line = c->linebuf;
    llen = olen;

    int i2 = 0, j2 = llen;
    while (i2 < j2 && is_space((unsigned char)line[i2]))
      i2++;
    while (j2 > i2 && is_space((unsigned char)line[j2 - 1]))
      j2--;
    if (i2 >= j2)
      continue;

    /* labels */
    while (i2 < j2) {
      int save = i2;
      if (is_digit((unsigned char)line[i2])) {
        /* a numeric local label: "1:" */
        long v = 0;
        while (i2 < j2 && is_digit((unsigned char)line[i2])) {
          v = v * 10 + (line[i2] - '0');
          i2++;
        }
        if (i2 >= j2 || line[i2] != ':') {
          i2 = save;
          break;
        }
        if (g_nnumlabs < ASM_MAX_NUMLABS) {
          NumLab *nl = &g_numlabs[g_nnumlabs++];
          nl->num = v;
          nl->sec = sec;
          nl->off = c->sec_off[sec];
          nl->seq = c->seq;
        }
        i2++;
        while (i2 < j2 && is_space((unsigned char)line[i2]))
          i2++;
        continue;
      }
      if (!is_ident_start((unsigned char)line[i2]))
        break;
      int s2 = i2;
      while (i2 < j2 && is_ident_char((unsigned char)line[i2]))
        i2++;
      if (i2 >= j2 || line[i2] != ':') {
        i2 = save;
        break;
      }
      int idx = sym_get(line + s2, i2 - s2);
      if (idx < 0) {
        set_err(c, c->line, "the symbol table is full");
        return;
      }
      g_syms[idx].defined = 1;
      g_syms[idx].sec = sec;
      g_syms[idx].off = c->sec_off[sec];
      i2++;
      while (i2 < j2 && is_space((unsigned char)line[i2]))
        i2++;
    }
    if (i2 >= j2)
      continue;

    Stmt st;
    int r = parse_statement(c, line + i2, j2 - i2, &st);
    if (r < 0) {
       
      if (!c->failed)
        set_err(c, c->line, "malformed statement");
      return;
    }
    if (r == 0)
      continue;

    if (st.is_dir) {
      if (!strcmp(st.name, ".text")) {
        sec = SEC_TEXT;
      } else if (!strcmp(st.name, ".data") || !strcmp(st.name, ".rodata")) {
        sec = SEC_DATA;
      } else if (!strcmp(st.name, ".bss")) {
        sec = SEC_BSS;
      } else if (!strcmp(st.name, ".section")) {
        if (st.nargs < 1 || st.argsym[0] < 0) {
          set_err(c, c->line, ".section needs a section name");
          return;
        }
        const char *sn = g_syms[st.argsym[0]].name;
        if (!strcmp(sn, ".text"))
          sec = SEC_TEXT;
        else if (!strcmp(sn, ".data") || !strcmp(sn, ".rodata"))
          sec = SEC_DATA;
        else if (!strcmp(sn, ".bss"))
          sec = SEC_BSS;
        else {
          set_err(c, c->line, "unsupported section: %s", sn);
          return;
        }
      } else if (!strcmp(st.name, ".globl") || !strcmp(st.name, ".global")) {
        if (st.nargs >= 1 && st.argsym[0] >= 0)
          g_syms[st.argsym[0]].is_global = 1;
      } else if (!strcmp(st.name, ".local")) {
         
      } else if (dir_is_metadata(st.name)) {
         
      } else if (!strcmp(st.name, ".p2align")) {
        if (st.nargs >= 1 && st.args[0] > 0) {
          unsigned long a = 1;
          long v = st.args[0];
          while (v > 1) {
            a <<= 1;
            v--;
          }
          sec_align(c, sec, a);
        }
      } else if (!strcmp(st.name, ".align")) {
        if (st.nargs >= 1 && st.args[0] > 0)
          sec_align(c, sec, (unsigned long)st.args[0]);
      } else if (!strcmp(st.name, ".comm")) {
        if (st.nargs >= 1 && st.argsym[0] >= 0) {
          if (c->comm_cursor >= ASM_MAX_COMM) {
            set_err(c, c->line, "too many .comm symbols");
            return;
          }
          g_comms[c->comm_cursor].sym = st.argsym[0];
          g_comms[c->comm_cursor].size =
              (st.nargs >= 2 && st.args[1] > 0) ? (unsigned long)st.args[1] : 1;
          g_comms[c->comm_cursor].align =
              (st.nargs >= 3 && st.args[2] > 0) ? (int)st.args[2] : 1;
          c->comm_cursor++;
          g_syms[st.argsym[0]].is_common = 1;
        }
      } else if (!strcmp(st.name, ".byte") || !strcmp(st.name, ".short") ||
                 !strcmp(st.name, ".word") || !strcmp(st.name, ".long") ||
                 !strcmp(st.name, ".int") || !strcmp(st.name, ".quad")) {
        int w = !strcmp(st.name, ".byte") ? 1
                : (!strcmp(st.name, ".short") || !strcmp(st.name, ".word")) ? 2
                : (!strcmp(st.name, ".long") || !strcmp(st.name, ".int")) ? 4 : 8;
        for (int q = 0; q < st.nargs; q++) {
          long v = st.args[q];
          int sym = st.argsym[q];
          if (sym >= 0) {
            if (w != 8) {
              set_err(c, c->line, "%s: a symbol needs .quad", st.name);
              return;
            }
            v = 0; /* resolved in pass 2 */
          }
          unsigned char buf[8];
          unsigned char *p = buf;
          switch (w) {
          case 1: put8(&p, (unsigned long)v); break;
          case 2: put16(&p, (unsigned long)v); break;
          case 4: put32(&p, (unsigned long)v); break;
          default: put64(&p, (unsigned long long)v); break;
          }
          if (c->resolve) {
            if (sym >= 0) {
              if (!g_syms[sym].defined) {
                set_err(c, c->line, "undefined symbol: %s", g_syms[sym].name);
                return;
              }
              unsigned char *q2 = buf;
              put64(&q2, g_syms[sym].value + st.args[q]);
            }
            sec_emit(c, sec, buf, w);
          } else {
            c->sec_off[sec] += (unsigned long)w;
          }
        }
      } else if (!strcmp(st.name, ".space") || !strcmp(st.name, ".skip")) {
         
        long n = st.nargs >= 1 ? st.args[0] : 0;
        long fill = (st.nargs >= 2) ? st.args[1] : 0;
        if (n < 0)
          n = 0;
        if (c->resolve) {
          unsigned char bytes[64];
          memset(bytes, (int)(fill & 0xff), sizeof bytes);
          long left = n;
          while (left > 0) {
            int chunk = (int)(left > 64 ? 64 : left);
            sec_emit(c, sec, bytes, chunk);
            left -= chunk;
            if (c->failed)
              return;
          }
        } else {
          c->sec_off[sec] += (unsigned long)n;
        }
      } else if (!strcmp(st.name, ".zero")) {
        long n = st.nargs >= 1 ? st.args[0] : 0;
        if (n < 0)
          n = 0;
        if (c->resolve) {
          unsigned char zeros[64];
          memset(zeros, 0, sizeof zeros);
          long left = n;
          while (left > 0) {
            int chunk = (int)(left > 64 ? 64 : left);
            sec_emit(c, sec, zeros, chunk);
            left -= chunk;
            if (c->failed)
              return;
          }
        } else {
          c->sec_off[sec] += (unsigned long)n;
        }
      } else if (!strcmp(st.name, ".string") || !strcmp(st.name, ".asciz") ||
                 !strcmp(st.name, ".ascii")) {
        int l2 = (int)strlen(st.strarg);
        int extra = (strcmp(st.name, ".ascii") == 0) ? 0 : 1;
        if (c->resolve)
          sec_emit(c, sec, (const unsigned char *)st.strarg, l2 + extra);
        else
          c->sec_off[sec] += (unsigned long)(l2 + extra);
      } else if (!strcmp(st.name, ".value")) {
        long v = st.nargs >= 1 ? st.args[0] : 0;
        unsigned char buf[2];
        unsigned char *p = buf;
        put16(&p, (unsigned long)v);
        if (c->resolve)
          sec_emit(c, sec, buf, 2);
        else
          c->sec_off[sec] += 2;
      } else {
        set_err(c, c->line, "unknown directive: %s", st.name);
        return;
      }
      if (c->failed)
        return;
      continue;
    }

    /* an instruction */
    {
      Mnem m;
      memset(&m, 0, sizeof m);
      m.name = st.name;
      m.id = st.id;
      m.size = st.size;
      m.cc = st.cc;
      m.srcsz = st.srcsz;
      m.dstsz = st.dstsz;

      unsigned char buf[ASM_INSN_MAX];
      int dispoff, displen, dispkind, dispsym;
      int len = encode_insn(c, &m, st.ops, st.nops, st.prefix, buf, &dispoff, &displen,
                             &dispkind, &dispsym);
      if (len < 0)
        return;

       
      int is_branch = 0;
      if (m.id == I_JCC)
        is_branch = 1;
      else if (m.id == I_JMP && !st.ops[0].indirect &&
               (st.ops[0].kind == OPK_NUMLAB ||
                (st.ops[0].kind == OPK_MEM && st.ops[0].sym >= 0 &&
                 !st.ops[0].is_rip)))
        is_branch = 1;

      if (is_branch) {
        if (c->br_cursor >= ASM_MAX_BRANCHES) {
          set_err(c, c->line, "too many branches");
          return;
        }
        Br *br = &g_brs[c->br_cursor];
        unsigned char cls = br->cls;  
        memset(br, 0, sizeof *br);
        br->cls = cls;
        br->off = c->sec_off[sec];
        br->sec = sec;
        br->seq = c->seq;
        br->longlen = (m.id == I_JCC) ? 6 : 5;
        if (st.ops[0].kind == OPK_NUMLAB) {
          br->kind = BR_NUM;
          br->num = st.ops[0].num;
          br->numfwd = st.ops[0].numfwd;
          br->tsec = -1;
        } else {
          br->kind = BR_SYM;
          br->target = st.ops[0].sym;
          br->tsec = g_syms[st.ops[0].sym].sec;
          br->toff = g_syms[st.ops[0].sym].off;
        }
        c->br_cursor++;
      }

      if (c->resolve) {
         
        if (dispoff >= 0) {
          long target = 0;
          if (dispkind == 1 || dispkind == 3) {
            if (dispsym < 0 || !g_syms[dispsym].defined) {
              set_err(c, c->line, "undefined symbol");
              return;
            }
            target = (long)g_syms[dispsym].value;
          } else {
             
            Br *br = &g_brs[c->br_cursor - 1];
            if (br->kind == BR_SYM) {
              if (!g_syms[br->target].defined) {
                set_err(c, c->line, "undefined symbol: %s", g_syms[br->target].name);
                return;
              }
              target = (long)g_syms[br->target].value;
            } else {
              target = (long)(c->base[br->tsec] + br->toff);
            }
          }
          unsigned long next = c->base[sec] + c->sec_off[sec] + (unsigned long)len;
          long disp = target - (long)next;
          if (displen == 1) {
            if (disp < -128 || disp > 127) {
              set_err(c, c->line, "the branch displacement does not fit in 8 bits");
              return;
            }
            buf[dispoff] = (unsigned char)(unsigned long)disp;
          } else {
            unsigned char *p = buf + dispoff;
            put32(&p, (unsigned long)disp);
          }
        }
        sec_emit(c, sec, buf, len);
      } else {
        c->sec_off[sec] += (unsigned long)len;
      }
    }
  }

   
  for (int i = 1; i < c->comm_cursor; i++) {
    Comm key = g_comms[i];
    int j = i - 1;
    while (j >= 0 && comm_before(&key, &g_comms[j])) {
      g_comms[j + 1] = g_comms[j];
      j--;
    }
    g_comms[j + 1] = key;
  }
  for (int i = 0; i < c->comm_cursor; i++) {
    Comm *cm = &g_comms[i];
    unsigned long a = (unsigned long)(cm->align > 0 ? cm->align : 1);
    unsigned long at = c->sec_off[SEC_BSS];
    at = (at + a - 1) / a * a;
    c->sec_off[SEC_BSS] = at;
    g_syms[cm->sym].defined = 1;
    g_syms[cm->sym].sec = SEC_BSS;
    g_syms[cm->sym].off = at;
    c->sec_off[SEC_BSS] = at + cm->size;
  }

   
  for (int i = 0; i < g_nbr; i++) {
    Br *br = &g_brs[i];
    if (br->kind != BR_NUM)
      continue;
    int found = -1;
    if (br->numfwd) {
      for (int q = 0; q < g_nnumlabs; q++) {
        if (g_numlabs[q].num == br->num && g_numlabs[q].seq > br->seq) {
          found = q;
          break;
        }
      }
    } else {
      for (int q = g_nnumlabs - 1; q >= 0; q--) {
        if (g_numlabs[q].num == br->num && g_numlabs[q].seq < br->seq) {
          found = q;
          break;
        }
      }
    }
    if (found < 0) {
      set_err(c, c->line, "undefined numeric label: %ld%c", br->num,
              br->numfwd ? 'f' : 'b');
      return;
    }
    br->tsec = g_numlabs[found].sec;
    br->toff = g_numlabs[found].off;
  }

  g_nbr = c->br_cursor;
}

 

 
static int relax(Ctx *c) {
  for (int iter = 0; iter < 64; iter++) {
    layout_pass(c);
    if (c->failed)
      return -1;

    for (int i = 0; i < NSEC; i++)
      c->sec_size[i] = c->sec_off[i];

    /* the section bases */
    set_bases(c, c->lay);

    /* the symbol values */
    for (int i = 0; i < g_nsyms; i++) {
      if (g_syms[i].defined && g_syms[i].sec >= 0)
        g_syms[i].value = c->base[g_syms[i].sec] + g_syms[i].off;
    }

    int changed = 0;
    for (int i = 0; i < g_nbr; i++) {
      Br *br = &g_brs[i];
      unsigned long target;
      if (br->kind == BR_SYM) {
        if (br->target < 0 || !g_syms[br->target].defined) {
          set_err(c, c->line, "undefined symbol");
          return -1;
        }
        target = g_syms[br->target].value;
      } else {
        if (br->tsec < 0) {
          set_err(c, c->line, "undefined numeric label");
          return -1;
        }
        target = c->base[br->tsec] + br->toff;
      }
      unsigned long next = c->base[br->sec] + br->off + (br->cls == 0 ? 2 : (unsigned long)br->longlen);
      long disp = (long)(target - next);
      int want = (disp >= -128 && disp <= 127) ? 0 : 1;
      if (want != br->cls) {
        br->cls = (unsigned char)want;
        changed = 1;
      }
    }
    if (!changed)
      return 0;
  }
  set_err(c, c->line, "the branch relaxation did not converge");
  return -1;
}

 

int asm_assemble_ex(const char *src, int src_len, AsmImage *out, char *err,
                    int err_cap, const AsmLayout *lay) {
  if (!src || src_len < 0 || !out) {
    if (err && err_cap > 0) {
      const char *m = "asm: bad arguments";
      int i = 0;
      while (m[i] && i < err_cap - 1) {
        err[i] = m[i];
        i++;
      }
      err[i] = 0;
    }
    return -1;
  }

  Ctx c;
  memset(&c, 0, sizeof c);
  c.src = src;
  c.len = src_len;
  c.err = err;
  c.err_cap = err_cap;
  c.lay = lay;
  if (err && err_cap > 0)
    err[0] = 0;

  memset(out, 0, sizeof *out);
  out->entry_offset = -1;

  arena_reset();
  g_nsyms = 0;
  g_nbr = 0;
  g_ncomm = 0;
  g_nnumlabs = 0;
  memset(g_sym_hash, -1, sizeof g_sym_hash);
  memset(g_syms, 0, sizeof g_syms);
  memset(g_brs, 0, sizeof g_brs);

   
  if (relax(&c) < 0)
    goto fail;

  /* size the buffers */
  for (int i = 0; i < NSEC; i++) {
    c.out_cap[i] = c.sec_size[i] + 64;
    c.out[i] = arena_alloc(c.out_cap[i]);
    if (!c.out[i]) {
      set_err(&c, 0, "the assembler arena is exhausted");
      goto fail;
    }
  }

   
  set_bases(&c, lay);

   
  for (int i = 0; i < g_nsyms; i++) {
    if (g_syms[i].defined && g_syms[i].sec >= 0)
      g_syms[i].value = c.base[g_syms[i].sec] + g_syms[i].off;
  }

  /* pass 2: emit */
  c.resolve = 1;
  layout_pass(&c);
  if (c.failed)
    goto fail;

   
  for (int i = 0; i < g_nsyms; i++) {
    if (g_syms[i].referenced && !g_syms[i].defined) {
      set_err(&c, 0, "undefined symbol: %s", g_syms[i].name);
      goto fail;
    }
  }

  out->text = c.out[SEC_TEXT];
  out->text_len = (int)c.sec_size[SEC_TEXT];
  out->data = c.out[SEC_DATA];
  out->data_len = (int)c.sec_size[SEC_DATA];
  out->bss_len = (int)c.sec_size[SEC_BSS];
  out->data_offset = (int)c.base[SEC_DATA];
  out->bss_offset = (int)c.base[SEC_BSS];

  /* the entry symbol */
  {
    const char *ename = "main";
    if (lay && lay->entry_name)
      ename = lay->entry_name;
    int idx = sym_get(ename, (int)strlen(ename));
    if (idx >= 0 && g_syms[idx].defined && g_syms[idx].sec == SEC_TEXT) {
      out->entry_offset = (int)g_syms[idx].off;
      out->entry_name = (unsigned char *)ename;
    } else {
      out->entry_offset = -1;
      out->entry_name = (unsigned char *)ename;
    }
  }
  return 0;

fail:
  if (err && err_cap > 0 && err[0] == 0) {
    const char *m = "asm: failed";
    int i = 0;
    while (m[i] && i < err_cap - 1) {
      err[i] = m[i];
      i++;
    }
    err[i] = 0;
  }
  return -1;
}

int asm_assemble(const char *src, int src_len, AsmImage *out, char *err,
                 int err_cap) {
  return asm_assemble_ex(src, src_len, out, err, err_cap, 0);
}
