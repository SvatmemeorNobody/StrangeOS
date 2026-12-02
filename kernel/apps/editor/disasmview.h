 

#ifndef DISASMVIEW_H
#define DISASMVIEW_H

#include "../../lib/efi.h"

 
#define DV_ROWS_MAX   2048
#define DV_TEXT_MAX   96
#define DV_PATH_MAX   64     /* matches DV_PATH_MAX */

typedef struct {
    unsigned long addr;
    int           len;
    unsigned char bytes[16];
    char          text[DV_TEXT_MAX];
} DvRow;

typedef struct {
    DvRow rows[DV_ROWS_MAX];
    int   n;
    int   cur;            /* selected row */
    int   top;            /* first visible row */
    int   view;            
    char  path[DV_PATH_MAX];
    int   loaded;
} DvView;

 
int dv_load(DvView *v, const char *path, int *out_of_range);

 
int dv_reload(DvView *v);

int dv_move(DvView *v, int delta);
int dv_hit(const DvView *v, int my);
int dv_scroll_to(DvView *v, int i);

#endif /* DISASMVIEW_H */
