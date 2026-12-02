 
#ifndef HDA_H
#define HDA_H

#include "../lib/efi.h"

 
int   hda_init(void);
int   hda_ready(void);

 
int   hda_play(const UINT16 *frames, UINT32 count);
void  hda_stop(void);
void  hda_volume(int pct);
int   hda_tone(UINT32 freq, UINT32 ms, int shape);

#endif /* HDA_H */