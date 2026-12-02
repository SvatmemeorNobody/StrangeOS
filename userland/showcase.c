 
#include "lib/libstrange.h"

typedef unsigned long long u64;

 
void host_note(const char *msg);
u64 g_notes;

 
static u64 call_lib(const char *name, u64 a, u64 b) {
    u64 (*fn)(u64, u64) = (u64 (*)(u64, u64))st_dyn_bind(name);
    if (!fn) {
        printf("  dyn_bind(\"%s\") -> 0  (not found)\n", name);
        return 0;
    }
    u64 r = fn(a, b);
    printf("  dyn_bind(\"%s\") -> %p, %d op %d = %d\n",
           name, (void *)fn, (int)a, (int)b, (int)r);
    return r;
}

void _start(void) {
    printf("=== StrangeOS .self showcase ===\n\n");

     
    printf("1. the program\n");
    printf("   _start        %p\n", (void *)_start);
    printf("   SYS (SysTable) %p\n", (void *)SYS);
    printf("   screen        %dx%d\n", SYS->gfx_width(), SYS->gfx_height());
    printf("   tsc           %p  (hz %p)\n",
           (void *)SYS->tsc(), (void *)SYS->tsc_hz());

     
    printf("\n2. the dynamic linker (a library packed into this same file)\n");
    call_lib("dyn_base_add", 40, 2);
    call_lib("dyn_base_mul", 6, 7);
    call_lib("dyn_base_mix", 3, 4);
    call_lib("no_such_symbol", 1, 1);

     
    printf("\n3. the export table (this program's own globals, published)\n");
    printf("   host_note     %p\n", (void *)host_note);
    printf("   g_notes       %p = %d\n", (void *)&g_notes, (int)g_notes);

     
    printf("\n4. graphics\n");
    SYS->gfx_fill_rect(0, 0, SYS->gfx_width(), SYS->gfx_height(), RGB(12, 24, 48));
    SYS->gfx_fill_rounded_rect(40, 40, 380, 150, 12, RGB(20, 40, 80));
    SYS->gfx_draw_string_scaled("self is running", 60, 60, 3, RGB(255, 255, 255));
    SYS->gfx_draw_string_scaled("dynlinked from a packed library", 60, 110, 2,
                                RGB(160, 220, 255));
    SYS->gfx_present();

    printf("\n5. done -- returning from _start, so the desktop comes up\n");
}

 
void host_note(const char *msg) {
    printf("   [library callback] %s\n", msg);
    g_notes++;
}

u64 g_notes = 0;