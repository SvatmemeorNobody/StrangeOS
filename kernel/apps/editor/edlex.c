 

#include "edlex.h"

 

static int is_alpha(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}
static int is_digit(char c) { return c >= '0' && c <= '9'; }
static int is_alnum(char c) { return is_alpha(c) || is_digit(c); }
static int is_hex(char c) {
    return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}
static int is_space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f';
}

 
static const char *base_name(const char *path) {
    const char *s = path;
    for (const char *p = path; *p; p++)
        if (*p == '/' || *p == '\\') s = p + 1;
    return s;
}

static int ieq(const char *a, const char *b) {
    for (;;) {
        char x = *a++, y = *b++;
        if (x >= 'A' && x <= 'Z') x = (char)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = (char)(y - 'A' + 'a');
        if (x != y) return 0;
        if (!x) return 1;
    }
}

 
static int has_ext(const char *base, const char *ext) {
    int n = 0, m = 0;
    while (ext[n]) n++;
    while (base[m]) m++;
    if (m < n) return 0;
    return ieq(base + m - n, ext);
}

 

int edlex_lang_for(const char *path) {
    if (!path || !*path) return EDLANG_NONE;
    const char *b = base_name(path);

     
    if (ieq(b, "makefile") || ieq(b, "gnumakefile")) return EDLANG_MAKE;
    if (has_ext(b, ".mk")) return EDLANG_MAKE;

    if (has_ext(b, ".c"))  return EDLANG_C;
    if (has_ext(b, ".h"))  return EDLANG_C;
    if (has_ext(b, ".cpp") || has_ext(b, ".cc") || has_ext(b, ".cxx") ||
        has_ext(b, ".hpp") || has_ext(b, ".hh") || has_ext(b, ".hxx"))
        return EDLANG_CPP;
    if (has_ext(b, ".py")) return EDLANG_PY;
    if (has_ext(b, ".asm") || has_ext(b, ".s")) return EDLANG_ASM;
    if (has_ext(b, ".sh") || has_ext(b, ".bash") || has_ext(b, ".zsh"))
        return EDLANG_SH;
    if (has_ext(b, ".md")) return EDLANG_MD;
    return EDLANG_NONE;
}

const char *edlex_lang_name(int lang) {
    switch (lang) {
    case EDLANG_C:    return "C";
    case EDLANG_CPP:  return "C++";
    case EDLANG_PY:   return "Python";
    case EDLANG_ASM:  return "Assembly";
    case EDLANG_SH:   return "Shell";
    case EDLANG_MAKE: return "Make";
    case EDLANG_MD:   return "Markdown";
    default:          return "Plain Text";
    }
}

 

 
static const char *const C_KEY[] = {
    "auto","break","case","const","continue","default","do","else","enum",
    "extern","for","goto","if","inline","register","restrict","return",
    "sizeof","static","struct","switch","typedef","union","volatile","while",
    "NULL","true","false","asm","_Static_assert","_Thread_local","_Atomic"
};

 
static const char *const C_TYPE[] = {
    "void","char","short","int","long","float","double","signed","unsigned",
    "size_t","ssize_t","ptrdiff_t","intptr_t","uintptr_t","bool","_Bool","FILE",
    "int8_t","int16_t","int32_t","int64_t",
    "uint8_t","uint16_t","uint32_t","uint64_t",
    "u8","u16","u32","u64","s8","s16","s32","s64","usize","isize",
    "UINT8","UINT16","UINT32","UINT64","UINTN","INTN","BOOL"
};

 
static const char *const CPP_KEY[] = {
    "alignas","alignof","and","catch","class","co_await","co_return",
    "co_yield","concept","consteval","constexpr","constinit","decltype",
    "delete","dynamic_cast","explicit","export","false","friend","mutable",
    "namespace","new","noexcept","nullptr","operator","override","private",
    "protected","public","reinterpret_cast","requires","static_assert",
    "static_cast","template","this","throw","true","try","typeid","typename",
    "using","virtual"
};

static const char *const CPP_TYPE[] = {
    "string","wstring","u8string","u16string","u32string","string_view",
    "vector","array","deque","list","forward_list","set","map","multiset",
    "multimap","unordered_set","unordered_map","pair","tuple","optional",
    "variant","any","shared_ptr","unique_ptr","weak_ptr","function",
    "ostream","istream","iostream"
};

 
static const char *const ASM_MNEM[] = {
    "nop","hlt","ret","syscall","int","push","pop","mov","add","sub","cmp",
    "jmp","call","je","jne","jg","jge","jl","jle"
};

static const char *const ASM_REG[] = {
    "rax","rcx","rdx","rbx","rsp","rbp","rsi","rdi",
    "r8","r9","r10","r11","r12","r13","r14","r15",
    "eax","ecx","edx","ebx","esp","ebp","esi","edi",
    "al","cl","dl","bl","ah","ch","dh","bh","si","di","sp","bp",
    "xmm0","xmm1","xmm2","xmm3"
};

 
static const char *const ASM_DIR[] = {
    "section","global","extern","bits","org","equ","db","dw","dd","dq",
    "resb","resw","resd","resq","times","align","byte","word","long","quad",
    "define","include","macro","endm","if","ifdef","ifndef","else","endif",
    "default","code64","cpu"
};

 
static const char *const SH_KEY[] = {
    "if","then","else","elif","fi","for","while","until","do","done",
    "case","esac","function","return","local","export","readonly","declare",
    "typeset","source","alias","set","unset","trap","shift","exit","break",
    "continue","select","time",
    "echo","printf","read","test","cd","ls","cp","mv","rm","grep","sed",
    "awk","cat","mkdir","make","git","command","eval","exec"
};

/* Python's keywords. */
static const char *const PY_KEY[] = {
    "False","None","True","and","as","assert","async","await","break",
    "class","continue","def","del","elif","else","except","finally","for",
    "from","global","if","import","in","is","lambda","nonlocal","not","or",
    "pass","raise","return","try","while","with","yield","match","case"
};

 
static const char *const PY_TYPE[] = {
    "abs","all","any","bin","bool","bytearray","bytes","callable","chr",
    "classmethod","compile","complex","delattr","dict","dir","divmod",
    "enumerate","eval","filter","float","format","frozenset","getattr",
    "globals","hasattr","hash","help","hex","id","input","int","isinstance",
    "issubclass","iter","len","list","locals","map","max","memoryview",
    "min","next","object","oct","open","ord","pow","print","property","range",
    "repr","reversed","round","set","setattr","slice","sorted","staticmethod",
    "str","sum","super","tuple","type","vars","zip","self","cls"
};

 
static const char *const PY_EXC[] = {
    "Exception","BaseException","ArithmeticError","AssertionError",
    "AttributeError","BufferError","EOFError","ImportError","IndexError",
    "KeyError","KeyboardInterrupt","LookupError","MemoryError",
    "NameError","NotImplementedError","OSError","OverflowError",
    "ReferenceError","RuntimeError","StopIteration","SyntaxError",
    "SystemError","TypeError","UnboundLocalError","UnicodeError",
    "ValueError","ZeroDivisionError","FileNotFoundError","PermissionError",
    "TimeoutError"
};

/* The makefile's own words. */
static const char *const MAKE_KEY[] = {
    "ifeq","ifneq","ifdef","ifndef","else","endif","include","-include",
    "define","endef","export","unexport","override","vpath","undefine",
    "private"
};

#define N(t) ((int)(sizeof(t) / sizeof((t)[0])))

static int word_in(const char *const *tab, int n, const char *s, int len) {
    for (int i = 0; i < n; i++) {
        const char *t = tab[i];
        int k = 0;
        while (k < len && t[k] && s[k] == t[k]) k++;
        if (k == len && t[k] == 0) return 1;
    }
    return 0;
}

 

typedef struct {
    int errors;
    int warnings;
} Diag;

 
static void fill(unsigned char *out, int from, int to, int tok) {
    if (!out) return;
    for (int k = from; k < to; k++) out[k] = (unsigned char)tok;
}

 
static void put(unsigned char *out, int i, int tok) {
    if (out) out[i] = (unsigned char)tok;
}

 
static int quoted(const char *p, int n, int i, int *closed) {
    char q = p[i];
    int e = i + 1;
    while (e < n && p[e] != q) {
        if (p[e] == '\\' && q == '"') e++;      /* backslash escapes only in "" */
        e++;
    }
    if (e < n) { *closed = 1; return e + 1; }
    *closed = 0;
    return n;
}

/* ---- C and C++ ---- */

static void scan_c(const char *p, int n, int lang, unsigned int *carry,
                   unsigned char *out, Diag *d) {
    int i = 0;
    int depth = (int)(*carry >> EDL_DEPTH_SHIFT);
    int flags = (int)(*carry & (EDL_CARRY_COMMENT | EDL_CARRY_TRIPLE |
                                EDL_CARRY_RULE));
    int bol = 1;                        

    if (flags & EDL_CARRY_COMMENT) {
        int e = 0;
        while (e < n && !(p[e] == '*' && e + 1 < n && p[e + 1] == '/')) e++;
        fill(out, 0, e, EDT_COMMENT);
        i = e;
        if (i < n) {
            fill(out, i, i + 2, EDT_COMMENT);
            i += 2;
            flags &= ~EDL_CARRY_COMMENT;
        } else {
            flags |= EDL_CARRY_COMMENT;
        }
    }

    while (i < n) {
        char ch = p[i];

        if (is_space(ch)) { i++; continue; }

         
        if (ch == '#' && bol) { fill(out, i, n, EDT_PREP); i = n; break; }
        bol = 0;

        if (ch == '/' && i + 1 < n && p[i + 1] == '/') {
            fill(out, i, n, EDT_COMMENT); i = n; break;
        }
        if (ch == '/' && i + 1 < n && p[i + 1] == '*') {
            int e = i + 2;
            while (e < n && !(p[e] == '*' && e + 1 < n && p[e + 1] == '/')) e++;
            if (e < n) { fill(out, i, e + 2, EDT_COMMENT); i = e + 2; }
            else {
                 
                fill(out, i, n, EDT_COMMENT);
                flags |= EDL_CARRY_COMMENT;
                i = n;
                break;
            }
            continue;
        }
        if (ch == '"' || ch == '\'') {
            int closed = 0;
            int e = quoted(p, n, i, &closed);
            fill(out, i, e, EDT_STR);
            if (!closed && d) d->errors++;
            i = e;
            continue;
        }
        if (is_digit(ch) || (ch == '.' && i + 1 < n && is_digit(p[i + 1]))) {
            int e = i;
            if (ch == '0' && e + 1 < n && (p[e + 1] == 'x' || p[e + 1] == 'X') &&
                e + 2 < n && is_hex(p[e + 2])) {
                e += 2;
                while (e < n && is_hex(p[e])) e++;
            } else if (ch == '0' && e + 1 < n && (p[e + 1] == 'b' || p[e + 1] == 'B') &&
                       e + 2 < n && (p[e + 2] == '0' || p[e + 2] == '1')) {
                e += 2;
                while (e < n && (p[e] == '0' || p[e] == '1')) e++;
            } else {
                while (e < n && is_digit(p[e])) e++;
                 
                if (e < n && p[e] == '.' && e + 1 < n && is_digit(p[e + 1])) {
                    e++;
                    while (e < n && is_digit(p[e])) e++;
                }
                 
                if (e < n && (p[e] == 'e' || p[e] == 'E')) {
                    int j = e + 1;
                    if (j < n && (p[j] == '+' || p[j] == '-')) j++;
                    if (j < n && is_digit(p[j])) {
                        while (j < n && is_digit(p[j])) j++;
                        e = j;
                    }
                }
            }
             
            while (e < n && (p[e] == 'u' || p[e] == 'U' ||
                             p[e] == 'l' || p[e] == 'L')) e++;
            fill(out, i, e, EDT_NUM); i = e; continue;
        }
        if (is_alpha(ch) || ch == '_') {
            int e = i;
            while (e < n && (is_alnum(p[e]) || p[e] == '_')) e++;
            int t = EDT_PLAIN;
            if (word_in(C_KEY,  N(C_KEY),  p + i, e - i)) t = EDT_KEY;
            else if (word_in(C_TYPE, N(C_TYPE), p + i, e - i)) t = EDT_TYPE;
            else if (lang == EDLANG_CPP) {
                if (word_in(CPP_KEY,  N(CPP_KEY),  p + i, e - i)) t = EDT_KEY;
                else if (word_in(CPP_TYPE, N(CPP_TYPE), p + i, e - i)) t = EDT_TYPE;
            }
            fill(out, i, e, t); i = e; continue;
        }
         
        if (ch == '{') depth++;
        else if (ch == '}') {
            depth--;
            if (depth < 0) {
                if (d) d->errors++;
                depth = 0;
            }
        }
        put(out, i, EDT_OP);
        i++;
    }

    *carry = ((unsigned int)(depth & EDL_DEPTH_MAX) << EDL_DEPTH_SHIFT) |
             ((unsigned int)flags & (EDL_CARRY_COMMENT | EDL_CARRY_TRIPLE |
                                     EDL_CARRY_RULE));
}

/* ---- Python ---- */

 
static int py_str_prefix(const char *p, int n, int i) {
    int j = i;
    while (j < n && j < i + 2) {
        char c = p[j];
        if (c == 'r' || c == 'R' || c == 'b' || c == 'B' ||
            c == 'u' || c == 'U' || c == 'f' || c == 'F') { j++; continue; }
        break;
    }
    if (j == i) return 0;
    if (j < n && (p[j] == '"' || p[j] == '\'')) return j - i;
    return 0;
}

static void scan_py(const char *p, int n, unsigned int *carry,
                    unsigned char *out, Diag *d) {
    int i = 0;
    int flags = (int)(*carry & (EDL_CARRY_COMMENT | EDL_CARRY_TRIPLE |
                                EDL_CARRY_RULE));

     
    if (flags & EDL_CARRY_TRIPLE) {
        int e = 0;
        while (e + 2 < n) {
            if ((p[e] == '"' || p[e] == '\'') &&
                p[e + 1] == p[e] && p[e + 2] == p[e]) break;
            e++;
        }
        if (e + 2 < n) {
            fill(out, 0, e + 3, EDT_STR);
            i = e + 3;
            flags &= ~EDL_CARRY_TRIPLE;
        } else {
            fill(out, 0, n, EDT_STR);
            i = n;
        }
    }

    while (i < n) {
        char ch = p[i];
        if (is_space(ch)) { i++; continue; }
        if (ch == '#') { fill(out, i, n, EDT_COMMENT); i = n; break; }

        /* A decorator. */
        if (ch == '@' && (i == 0 || is_space(p[i - 1]))) {
            int e = i + 1;
            while (e < n && (is_alnum(p[e]) || p[e] == '_' || p[e] == '.')) e++;
            fill(out, i, e, EDT_PREP); i = e; continue;
        }

         
        {
            int pre = py_str_prefix(p, n, i);
            int q = i + pre;
            if (q < n && (p[q] == '"' || p[q] == '\'')) {
                /* A triple-quoted string? */
                if (q + 2 < n && p[q + 1] == p[q] && p[q + 2] == p[q]) {
                    int e = q + 3;
                    while (e + 2 < n && !(p[e] == p[q] && p[e + 1] == p[q] &&
                                          p[e + 2] == p[q])) e++;
                    if (e + 2 < n) {
                        fill(out, i, e + 3, EDT_STR);
                        i = e + 3;
                    } else {
                        fill(out, i, n, EDT_STR);
                        flags |= EDL_CARRY_TRIPLE;
                        i = n;
                    }
                    continue;
                }
                int closed = 0;
                int e = quoted(p, n, q, &closed);
                fill(out, i, e, EDT_STR);
                if (!closed && d) d->errors++;
                i = e;
                continue;
            }
        }

        if (is_digit(ch) || (ch == '.' && i + 1 < n && is_digit(p[i + 1]))) {
            int e = i;
            if (ch == '0' && e + 1 < n && (p[e + 1] == 'x' || p[e + 1] == 'X')) {
                e += 2;
                while (e < n && (is_hex(p[e]) || p[e] == '_')) e++;
            } else if (ch == '0' && e + 1 < n && (p[e + 1] == 'b' || p[e + 1] == 'B')) {
                e += 2;
                while (e < n && (p[e] == '0' || p[e] == '1' || p[e] == '_')) e++;
            } else if (ch == '0' && e + 1 < n && (p[e + 1] == 'o' || p[e + 1] == 'O')) {
                e += 2;
                while (e < n && ((p[e] >= '0' && p[e] <= '7') || p[e] == '_')) e++;
            } else {
                while (e < n && (is_digit(p[e]) || p[e] == '_')) e++;
                if (e < n && p[e] == '.' && e + 1 < n && is_digit(p[e + 1])) {
                    e++;
                    while (e < n && (is_digit(p[e]) || p[e] == '_')) e++;
                }
                if (e < n && (p[e] == 'e' || p[e] == 'E')) {
                    int j = e + 1;
                    if (j < n && (p[j] == '+' || p[j] == '-')) j++;
                    if (j < n && is_digit(p[j])) {
                        while (j < n && is_digit(p[j])) j++;
                        e = j;
                    }
                }
            }
             
            while (e < n && (p[e] == 'j' || p[e] == 'J' || p[e] == 'l' ||
                             p[e] == 'L')) e++;
            fill(out, i, e, EDT_NUM); i = e; continue;
        }
        if (is_alpha(ch) || ch == '_') {
            int e = i;
            while (e < n && (is_alnum(p[e]) || p[e] == '_')) e++;
            int t = EDT_PLAIN;
            if (word_in(PY_KEY,  N(PY_KEY),  p + i, e - i)) t = EDT_KEY;
            else if (word_in(PY_TYPE, N(PY_TYPE), p + i, e - i)) t = EDT_TYPE;
            else if (word_in(PY_EXC,  N(PY_EXC),  p + i, e - i)) t = EDT_TYPE;
            fill(out, i, e, t); i = e; continue;
        }
        put(out, i, EDT_OP);
        i++;
    }

    *carry = (unsigned int)flags;
}

/* ---- assembly ---- */

static void scan_asm(const char *p, int n, unsigned int *carry,
                     unsigned char *out, Diag *d) {
    int i = 0;
    while (i < n) {
        char ch = p[i];
        if (ch == ' ' || ch == '\t') { i++; continue; }
        if (ch == '#' || ch == ';') { fill(out, i, n, EDT_COMMENT); i = n; break; }
        if (ch == '"' || ch == '\'') {
            int closed = 0;
            int e = quoted(p, n, i, &closed);
            fill(out, i, e, EDT_STR);
            if (!closed && d) d->errors++;
            i = e; continue;
        }
        if (is_alpha(ch) || ch == '_' || ch == '.' || ch == '$' || ch == '%') {
            int e = i;
            while (e < n && (is_alnum(p[e]) || p[e] == '_' ||
                             p[e] == '.' || p[e] == '$' || p[e] == '%')) e++;
            int t;
             
            if (e < n && p[e] == ':')      { t = EDT_LABEL; e++; }
            else if (word_in(ASM_MNEM, N(ASM_MNEM), p + i, e - i)) t = EDT_KEY;
            else if (word_in(ASM_REG,  N(ASM_REG),  p + i, e - i)) t = EDT_REG;
            else if (word_in(ASM_DIR,  N(ASM_DIR),  p + i, e - i)) t = EDT_PREP;
            else t = EDT_PLAIN;
            fill(out, i, e, t); i = e; continue;
        }
        if (is_digit(ch)) {
            int e = i;
            while (e < n && (is_alnum(p[e]) || p[e] == '_')) e++;
            fill(out, i, e, EDT_NUM); i = e; continue;
        }
        put(out, i, EDT_OP);
        i++;
    }
    *carry = 0;
}

/* ---- shell ---- */

static void scan_sh(const char *p, int n, unsigned int *carry,
                    unsigned char *out, Diag *d) {
    int i = 0;
    while (i < n) {
        char ch = p[i];
        if (ch == '#') { fill(out, i, n, EDT_COMMENT); i = n; break; }
        if (ch == ' ' || ch == '\t') { i++; continue; }
        if (ch == '"' || ch == '\'') {
            int closed = 0;
            int e = quoted(p, n, i, &closed);
            fill(out, i, e, EDT_STR);
            if (!closed && d) d->errors++;
            i = e; continue;
        }
        if (ch == '`') {
            int e = i + 1;
            while (e < n && p[e] != '`') e++;
            fill(out, i, e < n ? e + 1 : n, EDT_STR);
            i = e < n ? e + 1 : n;
            continue;
        }
        if (ch == '$') {
            int e = i + 1;
            if (e < n && (p[e] == '(' || p[e] == '{')) {
                char close = (p[e] == '(') ? ')' : '}';
                while (e < n && p[e] != close) e++;
                if (e < n) e++;
            } else {
                while (e < n && (is_alnum(p[e]) || p[e] == '_')) e++;
            }
            fill(out, i, e, EDT_TYPE); i = e; continue;
        }
        if (is_alpha(ch) || ch == '_') {
            int e = i;
            while (e < n && (is_alnum(p[e]) || p[e] == '_' ||
                             p[e] == '-' || p[e] == '.')) e++;
            int t = word_in(SH_KEY, N(SH_KEY), p + i, e - i) ? EDT_KEY : EDT_PLAIN;
            fill(out, i, e, t); i = e; continue;
        }
        put(out, i, EDT_OP);
        i++;
    }
    *carry = 0;
}

/* ---- makefile ---- */

static void scan_make(const char *p, int n, unsigned int *carry,
                      unsigned char *out, Diag *d) {
    int i = 0;
    int in_rule = (*carry & EDL_CARRY_RULE) ? 1 : 0;

     
    if (n == 0) {
        *carry = (unsigned int)(in_rule ? EDL_CARRY_RULE : 0);
        return;
    }

     
    int lead = 0;
    while (lead < n && (p[lead] == ' ' || p[lead] == '\t')) lead++;

    /* A comment, indented or not. */
    if (lead < n && p[lead] == '#') {
        fill(out, 0, n, EDT_COMMENT);
        *carry = 0;
        return;
    }

     
    if (n > 0 && p[0] == '\t') {
        while (i < n) {
            if (p[i] == '$' && i + 1 < n && (p[i + 1] == '(' || p[i + 1] == '{')) {
                char close = (p[i + 1] == '(') ? ')' : '}';
                int e = i + 2;
                while (e < n && p[e] != close) e++;
                if (e < n) e++;
                else if (d) d->errors++;      /* an unterminated $( */
                fill(out, i, e, EDT_TYPE);
                i = e;
                continue;
            }
            if (p[i] == '#') { fill(out, i, n, EDT_COMMENT); i = n; break; }
            i++;
        }
        *carry = EDL_CARRY_RULE;
        return;
    }

     
    if (lead > 0 && in_rule) {
        if (d) d->errors++;
        fill(out, 0, n, EDT_COMMENT);
        *carry = EDL_CARRY_RULE;
        return;
    }

    int first = 1;
    while (i < n) {
        char ch = p[i];
        if (ch == ' ' || ch == '\t') { i++; continue; }
        if (ch == '#') { fill(out, i, n, EDT_COMMENT); i = n; break; }
        if (ch == '$' && i + 1 < n && (p[i + 1] == '(' || p[i + 1] == '{')) {
            char close = (p[i + 1] == '(') ? ')' : '}';
            int e = i + 2;
            while (e < n && p[e] != close) e++;
            if (e < n) e++;
            else if (d) d->errors++;
            fill(out, i, e, EDT_TYPE); i = e; first = 0; continue;
        }
        if (ch == '"' || ch == '\'') {
            int closed = 0;
            int e = quoted(p, n, i, &closed);
            fill(out, i, e, EDT_STR);
            if (!closed && d) d->errors++;
            i = e; first = 0; continue;
        }
         
        if (is_alpha(ch) || ch == '_' || ch == '.') {
            int e = i;
            while (e < n && (is_alnum(p[e]) || p[e] == '_' || p[e] == '-' ||
                             p[e] == '.')) e++;
            int wl = e - i;
            if (first) {
                if (word_in(MAKE_KEY, N(MAKE_KEY), p + i, wl)) {
                    fill(out, i, e, EDT_KEY);
                    i = e; first = 0;
                    continue;
                }
                 
                int j = e;
                while (j < n && p[j] == ' ') j++;
                if (j < n && p[j] == ':' && !(j + 1 < n && p[j + 1] == '=')) {
                    fill(out, i, j + 1, EDT_LABEL);
                    in_rule = 1;
                    i = j + 1;
                    first = 0;
                    continue;
                }
                 
                j = e;
                while (j < n && (p[j] == ' ' || p[j] == '\t')) j++;
                if (j < n && (p[j] == '=' || p[j] == ':' || p[j] == '?')) {
                    fill(out, i, e, EDT_TYPE);
                    in_rule = 0;
                    i = e;
                    first = 0;
                    continue;
                }
            }
            fill(out, i, e, EDT_PLAIN);
            i = e; first = 0;
            continue;
        }
        put(out, i, EDT_OP);
        i++;
        first = 0;
    }
    *carry = (unsigned int)(in_rule ? EDL_CARRY_RULE : 0);
}

/* ---- markdown ---- */

static void scan_md(const char *p, int n, unsigned int *carry,
                    unsigned char *out, Diag *d) {
    (void)d;
    if (n > 0 && p[0] == '#') {
        int j = 0;
        while (j < n && p[j] == '#') j++;
        while (j < n && p[j] == ' ') j++;
        fill(out, 0, j, EDT_KEY);
        fill(out, j, n, EDT_STR);
        *carry = 0;
        return;
    }
    int inq = 0;
    for (int i = 0; i < n; i++) {
        if (p[i] == '`') { put(out, i, EDT_NUM); inq = !inq; }
        else if (inq)    put(out, i, EDT_NUM);
    }
    *carry = 0;
}

 

 
static void scan_line(const char *p, int n, int lang, unsigned int *carry,
                      unsigned char *out, Diag *d) {
    if (out) fill(out, 0, n, EDT_PLAIN);
    unsigned int c = *carry;

    switch (lang) {
    case EDLANG_C:
    case EDLANG_CPP: scan_c(p, n, lang, &c, out, d);    break;
    case EDLANG_PY:  scan_py(p, n, &c, out, d);         break;
    case EDLANG_ASM: scan_asm(p, n, &c, out, d);        break;
    case EDLANG_SH:  scan_sh(p, n, &c, out, d);         break;
    case EDLANG_MAKE:scan_make(p, n, &c, out, d);        break;
    case EDLANG_MD:  scan_md(p, n, &c, out, d);         break;
    default: c = 0; break;        /* plain text carries nothing */
    }
    *carry = c;
}

void edlex_line(const char *p, int n, int lang, unsigned int carry,
                unsigned char *out, unsigned int *out_carry) {
     
    unsigned int c = carry;
    scan_line(p, n, lang, &c, out, 0);
    *out_carry = c;
}

unsigned int edlex_carry(const char *p, int n, unsigned int carry, int lang) {
    unsigned int c = carry;
    scan_line(p, n, lang, &c, 0, 0);
    return c;
}

void edlex_diagnose(const char *buf, int len, int lang,
                    int *errors, int *warnings) {
    if (errors)   *errors = 0;
    if (warnings) *warnings = 0;
    if (!buf || len <= 0 || lang == EDLANG_NONE) return;

    Diag d = { 0, 0 };
    unsigned int carry = 0;
    int i = 0;
    while (i <= len) {
        int j = i;
        while (j < len && buf[j] != '\n') j++;
        int n = j - i;

         
        if (n > 120) d.warnings++;
        if (n > 0 && (buf[i + n - 1] == ' ' || buf[i + n - 1] == '\t'))
            d.warnings++;

        scan_line(buf + i, n, lang, &carry, 0, &d);
        if (j >= len) break;
        i = j + 1;
    }

     
    if (carry & EDL_CARRY_COMMENT) d.errors++;
    if (carry & EDL_CARRY_TRIPLE)  d.errors++;

     
    if (lang == EDLANG_C || lang == EDLANG_CPP) {
        int depth = (int)(carry >> EDL_DEPTH_SHIFT);
        if (depth > 0) d.errors++;
    }

    if (errors)   *errors = d.errors;
    if (warnings) *warnings = d.warnings;
}

unsigned int edlex_colour(int tok, const EdPalette *pal) {
    if (!pal) return 0;
    switch (tok) {
    case EDT_KEY:     return pal->key;
    case EDT_TYPE:    return pal->type;
    case EDT_NUM:     return pal->num;
    case EDT_STR:     return pal->str;
    case EDT_COMMENT: return pal->comment;
    case EDT_PREP:    return pal->prep;
    case EDT_LABEL:   return pal->label;
    case EDT_REG:     return pal->reg;
    case EDT_OP:      return pal->op;
    default:          return pal->plain;
    }
}
