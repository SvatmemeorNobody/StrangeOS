 

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../asm.h"

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: %s in.s out-prefix [text] [data] [bss]\n", argv[0]);
        return 2;
    }

    FILE *f = fopen(argv[1], "rb");
    if (!f) {
        fprintf(stderr, "asmtest: cannot open %s\n", argv[1]);
        return 2;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fprintf(stderr, "asmtest: cannot seek %s\n", argv[1]);
        return 2;
    }
    long n = ftell(f);
    if (n < 0) {
        fprintf(stderr, "asmtest: cannot size %s\n", argv[1]);
        return 2;
    }
    rewind(f);
    char *buf = (char *)malloc((size_t)n + 1);
    if (!buf) {
        fprintf(stderr, "asmtest: out of memory\n");
        return 2;
    }
    if (n > 0 && fread(buf, 1, (size_t)n, f) != (size_t)n) {
        fprintf(stderr, "asmtest: cannot read %s\n", argv[1]);
        return 2;
    }
    buf[n] = 0;
    fclose(f);

    AsmLayout lay;
    memset(&lay, 0, sizeof lay);
    lay.text_base = (argc > 3) ? strtol(argv[3], 0, 0) : 0;
    lay.data_base = (argc > 4) ? strtol(argv[4], 0, 0) : -1;
    lay.bss_base = (argc > 5) ? strtol(argv[5], 0, 0) : -1;

    AsmImage img;
    char err[512];
    err[0] = 0;
    if (asm_assemble_ex(buf, (int)n, &img, err, (int)sizeof err, &lay) != 0) {
        fprintf(stderr, "asmtest: assembler error: %s\n", err);
        return 1;
    }

    char path[1024];
    FILE *o;

    snprintf(path, sizeof path, "%s.text", argv[2]);
    o = fopen(path, "wb");
    if (!o) {
        fprintf(stderr, "asmtest: cannot write %s\n", path);
        return 2;
    }
    if (img.text_len)
        fwrite(img.text, 1, (size_t)img.text_len, o);
    fclose(o);

    snprintf(path, sizeof path, "%s.data", argv[2]);
    o = fopen(path, "wb");
    if (!o) {
        fprintf(stderr, "asmtest: cannot write %s\n", path);
        return 2;
    }
    if (img.data_len)
        fwrite(img.data, 1, (size_t)img.data_len, o);
    fclose(o);

    printf("text_len=%d data_len=%d bss_len=%d entry=%d data_off=%d bss_off=%d\n",
           img.text_len, img.data_len, img.bss_len, img.entry_offset, img.data_offset,
           img.bss_offset);
    return 0;
}
