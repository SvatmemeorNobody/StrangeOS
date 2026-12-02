 
#include "lib/libstrange.h"

#define SHAPE_SQUARE 0
#define SHAPE_SINE   1
#define SHAPE_TRI    2

 
static void wait_ms(int ms) {
    uint64_t hz = SYS->tsc_hz();
    uint64_t end = SYS->tsc() + (hz / 1000) * (uint64_t)ms;
    while (SYS->tsc() < end) { }
}

void _start(void) {
    SYS->gfx_fill_rect(0, 0, SYS->gfx_width(), SYS->gfx_height(),
                       RGB(8, 10, 20));
    SYS->gfx_draw_string_scaled("AUDIO TEST", 60, 60, 3, RGB(255, 230, 140));
    SYS->gfx_present();

    if (!SYS->audio_ready()) {
        SYS->gfx_draw_string("no audio codec found - see serial log",
                             60, 130, RGB(255, 120, 120));
        SYS->gfx_present();
        return;
    }

    SYS->gfx_draw_string("codec found, playing...", 60, 130,
                         RGB(140, 240, 170));
    SYS->gfx_present();

    SYS->audio_volume(70);

     
    int notes[6] = { 262, 330, 392, 523, 659, 784 };
    for (int i = 0; i < 6; i++) {
        SYS->audio_tone((uint32_t)notes[i], 220, SHAPE_SINE);
        wait_ms(300);
    }

     
    for (int f = 200; f <= 3000; f += 100) {
        SYS->audio_tone((uint32_t)f, 40, SHAPE_TRI);
        wait_ms(55);
    }
    for (int f = 3000; f >= 200; f -= 100) {
        SYS->audio_tone((uint32_t)f, 40, SHAPE_TRI);
        wait_ms(55);
    }

     
    SYS->audio_tone(440, 300, SHAPE_SQUARE);
    wait_ms(400);
    SYS->audio_tone(440, 300, SHAPE_SINE);
    wait_ms(400);

    SYS->gfx_draw_string("done - did you hear it?", 60, 180, RGB(230, 235, 245));
    SYS->gfx_draw_string("1 sine arpeggio, 2 sweeps, 3 square then sine",
                         60, 210, RGB(100, 112, 145));
    SYS->gfx_present();
}