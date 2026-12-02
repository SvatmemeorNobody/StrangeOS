#include "lib/libstrange.h"

/* Byte-exactness probe for SYS->puts().
 *
 * The kernel logs every string a .self hands to puts() as
 *     puts 0xADDR [hh hh hh ...]
 * so check.zsh can compare the bytes against this exact literal without going
 * through printf (printf emits one syscall per character, which makes the trace
 * hard to read).
 *
 * The string is deliberately full of characters the kernel's console cannot
 * render or that would be mangled by an off-by-one terminator, so a truncated
 * or over-read copy shows up immediately as a hex mismatch.
 *
 * It is sent twice over, because kernel/exec/self.c's trace_str() hex-dumps at
 * most TRACE_CAP bytes of any one call:
 *
 *   1. as a single 93-byte call -- the kernel has to take the whole
 *      NUL-terminated string in one syscall and neither split it nor read past
 *      the terminator -- but only its first 24 bytes can ever reach the log;
 *   2. as four calls of 24 bytes or fewer, which puts every one of the 93 bytes
 *      on the wire and lets check.zsh compare all of them, in order, against
 *      the literal below.
 *
 * The chunking here and T_CHUNKS in tools/selfassert.py must stay identical.
 * That file asserts they concatenate back to kPayload, so a drift shows up as a
 * failed assertion rather than as a silently weaker test.
 */

#define TRACE_CAP 24

static const char kPayload[] =
    "t_puts:ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"
    "t_puts:!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~"
    "t_puts:END\n";

static const char *const kChunks[] = {
    "t_puts:ABCDEFGHIJKLMNOPQ",
    "RSTUVWXYZ0123456789t_put",
    "s:!\"#$%&'()*+,-./:;<=>?@",
    "[\\]^_`{|}~t_puts:END\n",
};

void _start(void) {
    SYS->puts(kPayload);

    for (int i = 0; i < (int)(sizeof(kChunks) / sizeof(kChunks[0])); i++)
        SYS->puts(kChunks[i]);

    SYS->puts("t_puts:done\n");
    SYS->gfx_present();
    wait_key();
}