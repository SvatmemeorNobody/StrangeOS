 

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "chibicc.h"
#include "asm.h"
#include "../lib/sysapi.h"

 
#define SELF_HDR_SIZE   96
#define SELF_LOAD_BASE  0x40000000ULL
#define SELF_VERSION    2

static void put64(unsigned char *p, unsigned long long v) {
    for (int i = 0; i < 8; i++) p[i] = (unsigned char)(v >> (i * 8));
}

static void put32(unsigned char *p, unsigned int v) {
    for (int i = 0; i < 4; i++) p[i] = (unsigned char)(v >> (i * 8));
}

static void say(const char *s) { SYS->puts(s); }

static void fail(const char *what) {
    say("cc: ");
    say(what);
    say("\n");
    SYS->prog_exit();
}

 
static void write_self(const char *path, const unsigned char *image, int image_len,
                       int bss_len, int entry_off) {
    unsigned char hdr[SELF_HDR_SIZE];

    memcpy(hdr, "SELF", 4);
    put32(hdr + 4, SELF_VERSION);
    put64(hdr + 8,  SELF_LOAD_BASE);
    put64(hdr + 16, (unsigned long long)entry_off);
    put64(hdr + 24, (unsigned long long)image_len);   /* text_size */
    put64(hdr + 32, SELF_HDR_SIZE);                    /* text_off */
    put64(hdr + 40, (unsigned long long)image_len);     
    put64(hdr + 48, (unsigned long long)bss_len);      /* bss_size */
    put64(hdr + 56, 0);                                /* dyn_off: no dynlib */
    put64(hdr + 64, 0);                                /* dyn_size */
    put64(hdr + 72, 0);                                /* dyn_entry */
    put64(hdr + 80, 0);                                /* exp_off: no export table */
    put64(hdr + 88, 0);                                /* exp_size */

    int h = SYS->open(path, ST_WRITE | ST_APPEND);
    if (h < 0) {
        say("cc: cannot write ");
        say(path);
        say("\n");
        SYS->prog_exit();
    }
    SYS->write(h, hdr, SELF_HDR_SIZE);
    if (image_len > 0) SYS->write(h, image, (uint32_t)image_len);
    SYS->close(h);
}

void _start(void) {
    char *argv[8];
    int argc = SYS->get_argv(argv);

    const char *input = 0;
    const char *output = 0;

     
    strarray_push(&include_paths, "CCINC");

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!a) break;

        if (strcmp(a, "-o") == 0) {
            if (i + 1 >= argc) fail("-o needs a file name");
            output = argv[++i];
        } else if (strncmp(a, "-I", 2) == 0) {
            const char *dir = a[2] ? a + 2 : (++i < argc ? argv[i] : 0);
            if (!dir) fail("-I needs a directory");
            strarray_push(&include_paths, (char *)dir);
        } else if (strncmp(a, "-D", 2) == 0) {
            const char *def = a[2] ? a + 2 : (++i < argc ? argv[i] : 0);
            if (!def) fail("-D needs a name");
             
            char *eq = strchr((char *)def, '=');
            if (eq) {
                *eq = 0;
                define_macro((char *)def, eq + 1);
                *eq = '=';
            } else {
                define_macro((char *)def, (char *)"1");
            }
        } else if (strcmp(a, "--help") == 0) {
            say("usage: cc [-o out.self] [-I dir] [-D name[=value]] file.c\n");
            SYS->prog_exit();
        } else if (a[0] == '-') {
            say("cc: unknown option: ");
            say(a);
            say("\n");
            SYS->prog_exit();
        } else {
            if (input) fail("one input file at a time");
            input = a;
        }
    }

    if (!input) {
        say("usage: cc [-o out.self] [-I dir] [-D name[=value]] file.c\n");
        SYS->prog_exit();
    }
    if (!output) output = "OUT.SELF";

     
    init_macros();
    define_macro((char *)"__STDC_HOSTED__", (char *)"0");
    define_macro((char *)"__STRANGEOS__", (char *)"1");
    define_macro((char *)"__x86_64__", (char *)"1");
    define_macro((char *)"__x86_64", (char *)"1");
    define_macro((char *)"__amd64__", (char *)"1");

     
    Token *tok = tokenize_file((char *)input);
    if (!tok) fail("cannot read the input file");

    tok = preprocess(tok);
    Obj *prog = parse(tok);

     
    char *asm_text = 0;
    size_t asm_len = 0;
    FILE *mem = open_memstream(&asm_text, &asm_len);
    if (!mem) fail("out of memory");
    codegen(prog, mem);
    fflush(mem);

    AsmImage img;
    char err[256];
    err[0] = 0;
    if (asm_assemble(asm_text, (int)asm_len, &img, err, (int)sizeof(err)) != 0) {
        say("cc: assembler: ");
        say(err);
        say("\n");
        SYS->prog_exit();
    }

     
    int image_len = img.text_len + img.data_len;
    unsigned char *image = (unsigned char *)malloc((size_t)image_len + 1);
    if (!image) fail("out of memory");
    if (img.text_len) memcpy(image, img.text, (size_t)img.text_len);
    if (img.data_len) memcpy(image + img.text_len, img.data, (size_t)img.data_len);

    write_self(output, image, image_len, img.bss_len, img.entry_offset);

    say("cc: wrote ");
    say(output);
    say("\n");
    SYS->prog_exit();
}
