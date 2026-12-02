 

#ifndef DISASM_H
#define DISASM_H

 
#define DISASM_TEXT_MAX 96

 
int disasm_one(const unsigned char *code, int avail, unsigned long addr,
               char *out, int out_max);

#endif /* DISASM_H */
