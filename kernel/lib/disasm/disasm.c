 

#include "disasm.h"

 
static const char *const REG64[16] = {
    "rax","rcx","rdx","rbx","rsp","rbp","rsi","rdi",
    "r8","r9","r10","r11","r12","r13","r14","r15"
};
static const char *const REG32[16] = {
    "eax","ecx","edx","ebx","esp","ebp","esi","edi",
    "r8d","r9d","r10d","r11d","r12d","r13d","r14d","r15d"
};
static const char *const REG16[16] = {
    "ax","cx","dx","bx","sp","bp","si","di",
    "r8w","r9w","r10w","r11w","r12w","r13w","r14w","r15w"
};
static const char *const REG8[16] = {
    "al","cl","dl","bl","ah","ch","dh","bh",
    "r8b","r9b","r10b","r11b","r12b","r13b","r14b","r15b"
};

/* ---- output cursor ----
 *
 * The first version passed (char *out, int max) around and returned a pointer
 * into the middle of the buffer on every call, so the next call was handed the
 * ORIGINAL max again and could write past the end. `mov rax, [rip+0x10]` is one
 * emit, a comma, a hex, a bracket and another hex -- five chained calls, and the
 * fifth had the whole buffer to write into from an offset cursor.
 *
 * ASan found it on the first real instruction, which is the entire argument for
 * running this on the host. It cannot be fixed by being careful at the call
 * sites: every site would have to compute the remaining space by hand and any
 * one of them forgetting is the same overflow. So the cursor carries it.
 */
typedef struct { char *p; int left; } Out;

static void out_init(Out *o, char *buf, int max) {
    o->p = buf;
    o->left = (max > 0) ? max : 0;
    if (o->left) o->p[0] = 0;
}

 
static void out_str(Out *o, const char *s) {
    if (o->left <= 0) return;
    int i = 0;
    while (s[i] && i < o->left - 1) { o->p[i] = s[i]; i++; }
    o->p[i] = 0;
    o->p += i;
    o->left -= i;
}

static int hexdigit(int v) { return v < 10 ? '0' + v : 'A' + (v - 10); }

 
static void out_hex(Out *o, unsigned long v) {
    char tmp[24];
    int n = 0;
    if (!v) tmp[n++] = '0';
    else { while (v) { tmp[n++] = (char)hexdigit((int)(v & 0xF)); v >>= 4; } }
    out_str(o, "0x");
    int i;
    for (i = n - 1; i >= 0; i--) {
        char one[2];
        one[0] = tmp[i];
        one[1] = 0;
        out_str(o, one);
    }
}

static void out_dec(Out *o, long v) {
    char tmp[24];
    int n = 0;
    unsigned long u = (v < 0) ? (unsigned long)(-v) : (unsigned long)v;
    if (!u) tmp[n++] = '0';
    while (u) { tmp[n++] = (char)('0' + (int)(u % 10)); u /= 10; }
    if (v < 0) out_str(o, "-");
    int i;
    for (i = n - 1; i >= 0; i--) {
        char one[2];
        one[0] = tmp[i];
        one[1] = 0;
        out_str(o, one);
    }
}

/* ---- ModRM ---- */
typedef struct {
    int mod, reg, rm;
    int len;           
    long disp;
    int has_disp;
    int is_reg;        
} Modrm;

static int rd_modrm(const unsigned char *c, int avail, Modrm *m) {
    if (avail < 1) return 0;
    unsigned char b = c[0];
    m->mod  = (b >> 6) & 3;
    m->reg  = (b >> 3) & 7;
    m->rm   = b & 7;
    m->has_disp = 0;
    m->disp = 0;
    m->is_reg = (m->mod == 3);
    m->len = 1;

    if (m->mod == 3) return 1;

     
    if (m->rm == 4) {
        if (avail < 2) return 0;
        unsigned char sib = c[1];
        int index = (sib >> 3) & 7;
        int base  = sib & 7;
        if (m->mod == 0) {
             
            if (base == 5 && index == 4) {
                if (avail < 6) return 0;
                m->disp = (long)(int)((unsigned)c[2] | ((unsigned)c[3] << 8) |
                                      ((unsigned)c[4] << 16) | ((unsigned)c[5] << 24));
                m->has_disp = 1;
                m->len = 6;
                return 1;
            }
            m->len = 2;
            return 1;
        }
        if (m->mod == 1) {
            if (avail < 3) return 0;
            m->disp = (long)(signed char)c[2];
            m->has_disp = 1; m->len = 3; return 1;
        }
        if (avail < 6) return 0;
        m->disp = (long)(int)((unsigned)c[2] | ((unsigned)c[3] << 8) |
                              ((unsigned)c[4] << 16) | ((unsigned)c[5] << 24));
        m->has_disp = 1; m->len = 6; return 1;
    }

    if (m->mod == 0 && m->rm == 5) {
        if (avail < 5) return 0;
        m->disp = (long)(int)((unsigned)c[1] | ((unsigned)c[2] << 8) |
                              ((unsigned)c[3] << 16) | ((unsigned)c[4] << 24));
        m->has_disp = 1;
        m->len = 5;
        return 1;
    }
    if (m->mod == 1) {
        if (avail < 2) return 0;
        m->disp = (long)(signed char)c[1];
        m->has_disp = 1; m->len = 2; return 1;
    }
    if (m->mod == 2) {
        if (avail < 5) return 0;
        m->disp = (long)(int)((unsigned)c[1] | ((unsigned)c[2] << 8) |
                              ((unsigned)c[3] << 16) | ((unsigned)c[4] << 24));
        m->has_disp = 1; m->len = 5; return 1;
    }
    m->len = 1;
    return 1;
}

 
static const char *sib_text(const unsigned char *c, const Modrm *m,
                            const char **base) {
    unsigned char s = c[1];
    int scale = 1 << (s >> 6);
    int index = (s >> 3) & 7;
    int bse   = s & 7;
    static char buf[48];
    *base = 0;
    if (index == 4 && bse == 5 && m->mod == 0) {
         
        return 0;
    }
    Out O;
    out_init(&O, buf, (int)sizeof buf);
    if (index != 4) {
        out_str(&O, REG64[index]);
        out_str(&O, "*");
        out_dec(&O, scale);
        if (!(bse == 4 && m->mod == 0)) out_str(&O, "+");
    }
    if (!(bse == 4 && m->mod == 0)) {
        const char *bs = (bse == 5) ? "rbp" : REG64[bse];
        out_str(&O, bs);
        *base = bs;
    }
    if (m->has_disp) {
        if (m->disp < 0) { out_str(&O, "-"); out_dec(&O, -m->disp); }
        else { out_str(&O, "+"); out_dec(&O, m->disp); }
    }
    return buf;
}

 
static char *emit_rm(Out *O, const unsigned char *c, const Modrm *m,
                     int rex, int opsize) {
    (void)rex;       
    if (m->is_reg) {
        const char *r = (opsize == 8) ? REG64[m->rm]
                     : (opsize == 4) ? REG32[m->rm]
                     : (opsize == 2) ? REG16[m->rm] : REG8[m->rm];
        out_str(O, r);
        return O->p;
    }
    if (m->rm == 4) {                       /* SIB */
        const char *base = 0;
        const char *t = sib_text(c, m, &base);
        if (!t) {                            
            out_str(O, "[");
            out_hex(O, (unsigned long)m->disp);
            out_str(O, "]");
            return O->p;
        }
        out_str(O, "[");
        out_str(O, t);
        out_str(O, "]");
        return O->p;
    }
     
    if (m->mod == 0 && m->rm == 5) {
         
        out_str(O, "[rip");
        if (m->disp < 0) { out_str(O, "-"); out_dec(O, -m->disp); }
        else { out_str(O, "+"); out_dec(O, m->disp); }
        out_str(O, "]");
        return O->p;
    }
    const char *base = (m->rm == 4) ? "rsp" : REG64[m->rm];
    out_str(O, "[");
    out_str(O, base);
    if (m->has_disp) {
        if (m->disp < 0) { out_str(O, "-"); out_dec(O, -m->disp); }
        else { out_str(O, "+"); out_dec(O, m->disp); }
    }
    out_str(O, "]");
    return O->p;
}

int disasm_one(const unsigned char *code, int avail, unsigned long addr,
               char *out, int out_max) {
    if (!code || !out || out_max < 2 || avail < 1) { if (out && out_max) out[0] = 0; return 0; }
    out[0] = 0;

    int i = 0;
    int rex = 0, opsize = 4;

    /* ---- prefixes ---- */
    for (;;) {
        if (i >= avail) return 0;
        unsigned char b = code[i];
        if (b == 0x66)      { opsize = 2; i++; continue; }
        if (b == 0x67)      { i++; continue; }              /* address size: ignored */
        if (b == 0xF2 || b == 0xF3) { i++; continue; }      /* rep: ignored */
        if (b == 0x2E || b == 0x36 || b == 0x3E || b == 0x26 ||
            b == 0x64 || b == 0x65) { i++; continue; }      /* segment: ignored */
        if (b >= 0x40 && b <= 0x4F) { rex = b & 0x0F; i++; continue; }
        break;
    }
    if (i >= avail) return 0;

     
    if (rex & 0x08) opsize = 8;

     
    const char *const *reg_of_size = (opsize == 8) ? REG64
                                     : (opsize == 4) ? REG32
                                     : (opsize == 2) ? REG16 : REG8;

    Out O;
    out_init(&O, out, out_max);
    unsigned char op = code[i];
    static const char *const ALU[8] = {
        "add","or","adc","sbb","and","sub","xor","cmp"
    };

    /* ---- no ModRM needed ---- */
    switch (op) {
        case 0x90: out_str(&O, "nop");  return i + 1;
        case 0xF4: out_str(&O, "hlt");  return i + 1;
        case 0xC3: out_str(&O, "ret");  return i + 1;
        case 0xCB: out_str(&O, "retf"); return i + 1;
        case 0xCC: out_str(&O, "int3"); return i + 1;
        case 0xCD: {
            if (i + 1 >= avail) return 0;
            out_str(&O, "int ");
            out_hex(&O, code[i+1]);
            return i + 2;
        }
        case 0x0F: {
            if (i + 1 >= avail) return 0;
            unsigned char op2 = code[i+1];
            if (op2 == 0x05) { out_str(&O, "syscall"); return i + 2; }
            if (op2 == 0x0B) { out_str(&O, "ud2");    return i + 2; }
            /* jcc rel32: 0F 80..8F */
            if (op2 >= 0x80 && op2 <= 0x8F) {
                static const char *const CC[16] = {
                    "o","no","b","ae","e","ne","be","a",
                    "s","ns","p","np","l","ge","le","g"
                };
                if (i + 5 >= avail) return 0;
                long rel = (long)(int)((unsigned)code[i+2] | ((unsigned)code[i+3] << 8) |
                                       ((unsigned)code[i+4] << 16) | ((unsigned)code[i+5] << 24));
                out_str(&O, "j");
                out_str(&O, CC[op2 - 0x80]);
                out_str(&O, " ");
                 
                out_hex(&O, (unsigned long)((long)addr + i + 6 + rel));
                return i + 6;
            }
            out_str(&O, "(unsupported 0f)");
            out_hex(&O, op2);
            return i + 2;
        }
        default: break;
    }

     
    if (op >= 0xB8 && op <= 0xBF && opsize == 8) {
         
        if (i + 8 >= avail) return 0;
        out_str(&O, "mov ");
        out_str(&O, REG64[(op - 0xB8) | ((rex & 1) << 3)]);
        out_str(&O, " 0x");
        int k;
        for (k = 7; k >= 0; k--) {
            char one[3]; one[0] = hexdigit(code[i + 1 + k] >> 4);
            one[1] = hexdigit(code[i + 1 + k] & 0xF); one[2] = 0;
            out_str(&O, one);
        }
        return i + 9;
    }

    /* ---- push/pop ---- */
     
    if (op >= 0x50 && op <= 0x5F) {
        out_str(&O, (op < 0x58) ? "push " : "pop ");
         
        out_str(&O, REG64[(op & 7) | ((rex & 1) << 3)]);
        return i + 1;
    }

    /* ---- jmp/call rel32 ---- */
    if (op == 0xE9 || op == 0xE8) {
        if (i + 4 >= avail) return 0;
        long rel = (long)(int)((unsigned)code[i+1] | ((unsigned)code[i+2] << 8) |
                               ((unsigned)code[i+3] << 16) | ((unsigned)code[i+4] << 24));
        out_str(&O, (op == 0xE9) ? "jmp " : "call ");
        out_hex(&O, (unsigned long)((long)addr + i + 5 + rel));
        return i + 5;
    }
    if (op == 0xEB) {                       /* jmp rel8 */
        if (i + 1 >= avail) return 0;
        long rel = (long)(signed char)code[i+1];
        out_str(&O, "jmp ");
        out_hex(&O, (unsigned long)((long)addr + i + 2 + rel));
        return i + 2;
    }

    /* ---- shift group C0/C1 ---- */
    if (op == 0xC0 || op == 0xC1) {
        Modrm m;
        if (!rd_modrm(code + i + 1, avail - i - 1, &m)) return 0;
        static const char *const SH[8] = {
            "rol","ror","rcl","rcr","shl","shr","sal","sar"
        };
        out_str(&O, SH[m.reg & 7]);
        out_str(&O, " ");
        emit_rm(&O, code + i + 1, &m, rex, opsize);
        out_str(&O, ", ");
        out_hex(&O, code[i + 1 + m.len]);
        return i + 1 + m.len + 1;
    }

     
    if (op == 0x83) {
        Modrm m;
        if (!rd_modrm(code + i + 1, avail - i - 1, &m)) return 0;
        static const char *const ALU[8] = {
            "add","or","adc","sbb","and","sub","xor","cmp"
        };
        out_str(&O, ALU[m.reg & 7]);
        out_str(&O, " ");
        emit_rm(&O, code + i + 1, &m, rex, opsize);
        out_str(&O, ", ");
        out_hex(&O, code[i + 1 + m.len]);
        return i + 1 + m.len + 1;
    }

     
    if (op == 0x81) {
        Modrm m;
        if (!rd_modrm(code + i + 1, avail - i - 1, &m)) return 0;
        if (i + m.len + 3 >= avail) return 0;
        static const char *const ALU[8] = {
            "add","or","adc","sbb","and","sub","xor","cmp"
        };
        out_str(&O, ALU[m.reg & 7]);
        out_str(&O, " ");
        emit_rm(&O, code + i + 1, &m, rex, opsize);
        out_str(&O, ", 0x");
        unsigned long v = code[i+1+m.len] | ((unsigned)code[i+m.len+1] << 8) |
                          ((unsigned)code[i+m.len+2] << 16) | ((unsigned)code[i+m.len+3] << 24);
        if (opsize == 2) v &= 0xFFFF;
        out_hex(&O, v);
        return i + 1 + m.len + 4;
    }

     
    {
        Modrm m;

         
        if (op <= 0x3F && (op & 7) <= 3) {
            if (!rd_modrm(code + i + 1, avail - i - 1, &m)) return 0;
            int form = op & 7;
             
            int dreg = (m.reg & 7) | ((rex & 4) ? 8 : 0);
            out_str(&O, ALU[(op >> 3) & 7]);
            out_str(&O, " ");
             
            int reg_first = (form == 2 || form == 3);
            if (reg_first) {
                out_str(&O, reg_of_size[dreg]);
                out_str(&O, ", ");
                emit_rm(&O, code + i + 1, &m, rex, opsize);
            } else {
                emit_rm(&O, code + i + 1, &m, rex, opsize);
                out_str(&O, ", ");
                out_str(&O, reg_of_size[dreg]);
            }
             
            if (form == 4 || form == 6) {
                if (i + 1 + m.len + 1 >= avail) return 0;
                out_str(&O, ", 0x");
                out_hex(&O, code[i + 1 + m.len]);
                return i + 1 + m.len + 1;
            }
            if (form == 5 || form == 7) {
                if (i + 1 + m.len + 3 >= avail) return 0;
                unsigned long v = code[i+1+m.len] | ((unsigned)code[i+1+m.len+1] << 8) |
                                  ((unsigned)code[i+1+m.len+2] << 16) | ((unsigned)code[i+1+m.len+3] << 24);
                out_str(&O, ", 0x");
                out_hex(&O, v);
                return i + 1 + m.len + 4;
            }
            return i + 1 + m.len;
        }

        if (op == 0x84 || op == 0x85) {            /* test r/m, reg */
            if (!rd_modrm(code + i + 1, avail - i - 1, &m)) return 0;
            int dreg = (m.reg & 7) | ((rex & 4) ? 8 : 0);
            out_str(&O, "test ");
            emit_rm(&O, code + i + 1, &m, rex, opsize);
            out_str(&O, ", ");
            out_str(&O, reg_of_size[dreg]);
            return i + 1 + m.len;
        }

        if (op == 0x86 || op == 0x87) {            /* xchg */
            if (!rd_modrm(code + i + 1, avail - i - 1, &m)) return 0;
            int dreg = (m.reg & 7) | ((rex & 4) ? 8 : 0);
            out_str(&O, "xchg ");
            emit_rm(&O, code + i + 1, &m, rex, opsize);
            out_str(&O, ", ");
            out_str(&O, reg_of_size[dreg]);
            return i + 1 + m.len;
        }

        if (op == 0x8D) {                          /* lea reg, r/m */
            if (!rd_modrm(code + i + 1, avail - i - 1, &m)) return 0;
            int dreg = (m.reg & 7) | ((rex & 4) ? 8 : 0);
            out_str(&O, "lea ");
            out_str(&O, reg_of_size[dreg]);
            out_str(&O, ", ");
            emit_rm(&O, code + i + 1, &m, rex, opsize);
            return i + 1 + m.len;
        }

        if (op == 0x88 || op == 0x89) {            /* mov r/m, reg */
            if (!rd_modrm(code + i + 1, avail - i - 1, &m)) return 0;
            int dreg = (m.reg & 7) | ((rex & 4) ? 8 : 0);
            out_str(&O, "mov ");
            emit_rm(&O, code + i + 1, &m, rex, opsize);
            out_str(&O, ", ");
            out_str(&O, reg_of_size[dreg]);
            return i + 1 + m.len;
        }

        if (op == 0x8A || op == 0x8B) {            /* mov reg, r/m */
            if (!rd_modrm(code + i + 1, avail - i - 1, &m)) return 0;
            int dreg = (m.reg & 7) | ((rex & 4) ? 8 : 0);
            out_str(&O, "mov ");
            out_str(&O, reg_of_size[dreg]);
            out_str(&O, ", ");
            emit_rm(&O, code + i + 1, &m, rex, opsize);
            return i + 1 + m.len;
        }

        if (op == 0xC6 || op == 0xC7) {            /* mov r/m, imm */
            if (!rd_modrm(code + i + 1, avail - i - 1, &m)) return 0;
            out_str(&O, "mov ");
             
            emit_rm(&O, code + i + 1, &m, rex, (op == 0xC6) ? 1 : opsize);
            out_str(&O, ", 0x");
            if (op == 0xC6) {
                if (i + m.len + 1 >= avail) return 0;
                out_hex(&O, code[i + 1 + m.len]);
                return i + 1 + m.len + 1;
            }
            if (i + m.len + 3 >= avail) return 0;
            unsigned long v = code[i+1+m.len] | ((unsigned)code[i+m.len+1] << 8) |
                              ((unsigned)code[i+m.len+2] << 16) | ((unsigned)code[i+m.len+3] << 24);
            out_hex(&O, v);
            return i + 1 + m.len + 4;
        }
    }

     
    if (op >= 0xD0 && op <= 0xD3) {
        Modrm m;
        if (!rd_modrm(code + i + 1, avail - i - 1, &m)) return 0;
        static const char *const SH[8] = {
            "rol","ror","rcl","rcr","shl","shr","sal","sar"
        };
        out_str(&O, SH[m.reg & 7]);
        out_str(&O, " ");
        emit_rm(&O, code + i + 1, &m, rex, opsize);
        if (op & 1) out_str(&O, ", cl");
        return i + 1 + m.len;
    }

    out_str(&O, "(unsupported)");
    out_hex(&O, op);
    return i + 1;
}
