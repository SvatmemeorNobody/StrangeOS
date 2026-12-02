#include "kbd.h"
#include "ps2.h"

extern int usb_kbd_poll(void);

/* Modifier state */
static int g_shift = 0;
static int g_ctrl  = 0;
static int g_alt   = 0;
static int g_super = 0;
static int g_caps  = 0;
static int g_extended = 0;

 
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
    int sc = ps2_kbd_poll();
    if (sc < 0) sc = usb_kbd_poll();
    if (sc < 0) return 0;

    UINT8 code = (UINT8)sc;

    /* Extended prefix */
    if (code == 0xE0) {
        g_extended = 1;
        return 0;
    }

     
    int released = (code & 0x80) ? 1 : 0;
    UINT8 base = code & 0x7F;

    /* Handle modifiers */
    if (base == 0x2A || base == 0x36) { g_shift = !released; return 0; }  /* Shift */
    if (base == 0x1D) { g_ctrl = !released; return 0; }                    /* Ctrl */
    if (base == 0x38) { g_alt  = !released; return 0; }                    /* Alt */

    if (base == 0x3A && !released) {   /* Caps Lock toggle on press */
        g_caps = !g_caps;
        return 0;
    }

     
    if (g_extended) {
        g_extended = 0;
         
        if (base == 0x5B || base == 0x5C) {
            g_super = !released;
            return 0;
        }
        if (released) return 0;
        {
            UINT16 uefi = extended_to_uefi(base);
            if (uefi) {
                out->ScanCode = uefi;
                out->UnicodeChar = 0;
                return 1;
            }
        }
        return 0;
    }

    /* Ignore other key releases — we only emit on press */
    if (released) {
        return 0;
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

    /* Printable ASCII */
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

    return 0;
}
