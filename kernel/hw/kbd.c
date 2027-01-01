#include "kbd.h"
#include "ps2.h"
#include "../lib/sysconfig/sysconf.h"

extern int usb_kbd_poll(void);

/* Modifier state */
static int g_shift = 0;
static int g_ctrl  = 0;
static int g_alt   = 0;
static int g_super = 0;
static int g_caps  = 0;
static int g_extended = 0;
static int  g_lang_ru = 0; /* 0=en, 1=ru */

void kbd_set_lang_ru(int on){ g_lang_ru = on?1:0; }
int  kbd_lang_ru(void){ return g_lang_ru; }


 
static const char g_ascii[128] = {
    0,    27,  '1','2','3','4','5','6','7','8','9','0','-','=','\b','\t',
    'q','w','e','r','t','y','u','i','o','p','[',']','\n',  0, 'a','s',
    'd','f','g','h','j','k','l',';','\'','`',  0, '\\','z','x','c','v',
    'b','n','m',',','.','/',  0,  '*',  0, ' ',  0,   0,   0,   0,   0,   0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0
};

static const char g_ascii_shift[128] = {
    0,    27,  '!','@','#','$','%','^','&','*','(',')','_','+','\b','\t',
    'Q','W','E','R','T','Y','U','I','O','P','{','}','\n',  0, 'A','S',
    'D','F','G','H','J','K','L',':','"','~',  0, '|','Z','X','C','V',
    'B','N','M','<','>','?',  0,  '*',  0, ' ',  0,   0,   0,   0,   0,   0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0
};

 
static UINT16 extended_to_uefi(UINT8 sc) {
    switch (sc) {
        case 0x48: return 0x01;   /* Up */
        case 0x50: return 0x02;   /* Down */
        case 0x4D: return 0x03;   /* Right */
        case 0x4B: return 0x04;   /* Left */
        case 0x47: return 0x05;   /* Home */
        case 0x4F: return 0x06;   /* End */
        case 0x49: return 0x07;   /* Page Up */
        case 0x51: return 0x08;   /* Page Down */
        case 0x52: return 0x09;   /* Insert */
        case 0x53: return 0x0A;   /* Delete */
        default:   return 0;
    }
}

void kbd_init(void) {
    g_shift = 0;
    g_ctrl  = 0;
    g_alt   = 0;
    g_super = 0;
    g_caps  = 0;
    g_extended = 0;
}

int kbd_mod_shift(void) { return g_shift; }
int kbd_mod_ctrl(void)  { return g_ctrl; }
int kbd_mod_alt(void)   { return g_alt; }
int kbd_mod_super(void) { return g_super; }

int kbd_read_key(EFI_INPUT_KEY *out) {
    /* Loop so modifier/extended/release scancodes don't look like "no input". */
    for (int tries = 0; tries < 16; tries++) {
        int sc = ps2_kbd_poll();
        if (sc < 0) sc = usb_kbd_poll();
        if (sc < 0) return 0;

        UINT8 code = (UINT8)sc;

        /* Extended prefix */
        if (code == 0xE0) {
            g_extended = 1;
            continue;
        }

     
        int released = (code & 0x80) ? 1 : 0;
        UINT8 base = code & 0x7F;

        /* Handle modifiers */
        if (base == 0x2A || base == 0x36) {
            if (!released && g_alt) { g_lang_ru = !g_lang_ru; sysconf_set_lang(g_lang_ru?"ru":"en"); }
            g_shift = !released; continue;
        }  /* Shift */
        if (base == 0x1D) { g_ctrl = !released; continue; }                    /* Ctrl */
        if (base == 0x38) {
            if (!released && g_shift) { g_lang_ru = !g_lang_ru; sysconf_set_lang(g_lang_ru?"ru":"en"); }
            g_alt  = !released; continue;
        }                    /* Alt */

        if (base == 0x3A && !released) {   /* Caps Lock toggle on press */
            g_caps = !g_caps;
            continue;
        }

     
        if (g_extended) {
            g_extended = 0;
         
            if (base == 0x5B || base == 0x5C) {
                g_super = !released;
                continue;
            }
            if (released) continue;
            {
                UINT16 uefi = extended_to_uefi(base);
                if (uefi) {
                    out->ScanCode = uefi;
                    out->UnicodeChar = 0;
                    return 1;
                }
            }
            continue;
        }

        /* Ignore other key releases — we only emit on press */
        if (released) {
            continue;
        }

     
    if (base == 0x1C) {                          /* Enter */
        out->ScanCode = 0;
        out->UnicodeChar = 13;
        return 1;
    }
    if (base == 0x0E) {                          /* Backspace */
        out->ScanCode = 0;
        out->UnicodeChar = 8;
        return 1;
    }
    if (base == 0x01) {                          /* ESC */
        out->ScanCode = 0x17;
        out->UnicodeChar = 0;
        return 1;
    }
    if (base == 0x0F) {                          /* Tab */
        out->ScanCode = 0;
        out->UnicodeChar = 9;
        return 1;
    }

     
    if (g_alt && base == 0x3E) {
        out->ScanCode = KBD_SC_ALT_F4;
        out->UnicodeChar = 0;
        return 1;
    }

    /* Printable ASCII / RU layout */
    if (base < 128) {
        char c;
        int use_shift = g_shift;
        /* Caps Lock applies to letters */
        if (base >= 0x10 && base <= 0x19) {        /* Q row */
            if (g_caps) use_shift = !use_shift;
        } else if (base >= 0x1E && base <= 0x26) { /* A row */
            if (g_caps) use_shift = !use_shift;
        } else if (base >= 0x2C && base <= 0x32) { /* Z row */
            if (g_caps) use_shift = !use_shift;
        }

        c = use_shift ? g_ascii_shift[base] : g_ascii[base];
        if (g_lang_ru && c) {
            /* minimal RU JCUKEN mapping to 8-bit Cyrillic codepage 0x80.. */
            static const unsigned char ru_lo[26] = {
                /*a*/0xE4,/*b*/0xE8,/*c*/0xF1,/*d*/0xE2,/*e*/0xE5,/*f*/0xE0,/*g*/0xEF,/*h*/0xF0,/*i*/0xF8,/*j*/0xEE,/*k*/0xEB,/*l*/0xE4,/*m*/0xEC,/*n*/0xF2,/*o*/0xEE,/*p*/0xE7,/*q*/0xE9,/*r*/0xEA,/*s*/0xFB,/*t*/0xE5,/*u*/0xE3,/*v*/0xEC,/*w*/0xF6,/*x*/0xF7,/*y*/0xED,/*z*/0xFF
            };
            /* use a proper table by scancode */
            static const unsigned short ru_scan[128] = {
                [0x29]=0xB8, /* ё */
                [0x10]=0xE9,[0x11]=0xF6,[0x12]=0xF3,[0x13]=0xEA,[0x14]=0xE5,[0x15]=0xED,[0x16]=0xE3,[0x17]=0xF8,[0x18]=0xF9,[0x19]=0xE7,[0x1A]=0xF5,[0x1B]=0xFA,
                [0x1E]=0xF4,[0x1F]=0xFB,[0x20]=0xE2,[0x21]=0xE0,[0x22]=0xEF,[0x23]=0xF0,[0x24]=0xEE,[0x25]=0xEB,[0x26]=0xE4,[0x27]=0xE6,[0x28]=0xFD,
                [0x2C]=0xFF,[0x2D]=0xF7,[0x2E]=0xF1,[0x2F]=0xEC,[0x30]=0xE8,[0x31]=0xF2,[0x32]=0xFC,[0x33]=0xE1,[0x34]=0xFE,[0x35]='.',
            };
            static const unsigned short ru_scan_shift[128] = {
                [0x29]=0xA8, /* Ё */
                [0x10]=0xC9,[0x11]=0xD6,[0x12]=0xD3,[0x13]=0xCA,[0x14]=0xC5,[0x15]=0xCD,[0x16]=0xC3,[0x17]=0xD8,[0x18]=0xD9,[0x19]=0xC7,[0x1A]=0xD5,[0x1B]=0xDA,
                [0x1E]=0xD4,[0x1F]=0xDB,[0x20]=0xC2,[0x21]=0xC0,[0x22]=0xCF,[0x23]=0xD0,[0x24]=0xCE,[0x25]=0xCB,[0x26]=0xC4,[0x27]=0xC6,[0x28]=0xDD,
                [0x2C]=0xDF,[0x2D]=0xD7,[0x2E]=0xD1,[0x2F]=0xCC,[0x30]=0xC8,[0x31]=0xD2,[0x32]=0xDC,[0x33]=0xC1,[0x34]=0xDE,[0x35]=',',
            };
            unsigned short rc = use_shift ? ru_scan_shift[base] : ru_scan[base];
            if (rc) c = (char)rc;
            (void)ru_lo;
        }
        if (c) {
             
            if (g_ctrl) {
                UINT8 l = (UINT8)c;
                if (l >= 'a' && l <= 'z')      l = (UINT8)(l - 'a' + 1);
                else if (l >= 'A' && l <= 'Z') l = (UINT8)(l - 'A' + 1);
                out->ScanCode = 0;
                out->UnicodeChar = (CHAR16)l;
                return 1;
            }
            out->ScanCode = 0;
            out->UnicodeChar = (CHAR16)(UINT8)c;
            return 1;
        }
    }
    }
    return 0;
}
