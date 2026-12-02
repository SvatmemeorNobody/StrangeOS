 

#ifndef EDLEX_H
#define EDLEX_H

 
enum {
    EDLANG_NONE = 0,
    EDLANG_C,
    EDLANG_CPP,
    EDLANG_PY,
    EDLANG_ASM,
    EDLANG_SH,
    EDLANG_MAKE,
    EDLANG_MD,
    EDLANG_N
};

 
enum {
    EDT_PLAIN = 0, EDT_KEY, EDT_TYPE, EDT_NUM, EDT_STR,
    EDT_COMMENT, EDT_PREP, EDT_LABEL, EDT_REG, EDT_OP
};

 
#define EDL_CARRY_COMMENT 1u    /* inside a C block comment        */
#define EDL_CARRY_TRIPLE  2u     
#define EDL_CARRY_RULE    4u    /* inside a makefile rule          */
#define EDL_DEPTH_SHIFT    3
#define EDL_DEPTH_MAX      0x1FFFu

 
int edlex_lang_for(const char *path);

 
const char *edlex_lang_name(int lang);

 
unsigned int edlex_carry(const char *p, int n, unsigned int carry, int lang);

 
void edlex_line(const char *p, int n, int lang, unsigned int carry,
                unsigned char *out, unsigned int *out_carry);

 
#define EDLEX_LINE_MAX 512

 
void edlex_diagnose(const char *buf, int len, int lang,
                    int *errors, int *warnings);

 
typedef struct {
    unsigned int plain;
    unsigned int key;
    unsigned int type;
    unsigned int num;
    unsigned int str;
    unsigned int comment;
    unsigned int prep;
    unsigned int label;
    unsigned int reg;
    unsigned int op;
} EdPalette;

 
unsigned int edlex_colour(int tok, const EdPalette *pal);

#endif /* EDLEX_H */
