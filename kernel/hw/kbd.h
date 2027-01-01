#ifndef KBD_H
#define KBD_H

#include "../lib/efi.h"

void kbd_init(void);

 
int  kbd_read_key(EFI_INPUT_KEY *out);
void kbd_set_lang_ru(int on);
int  kbd_lang_ru(void);

 
int  kbd_mod_shift(void);
int  kbd_mod_ctrl(void);
int  kbd_mod_alt(void);
int  kbd_mod_super(void); /* Win/GUI key (E0 5B/5C) */

 
#define KBD_SC_ALT_F4 0x0B

#endif
