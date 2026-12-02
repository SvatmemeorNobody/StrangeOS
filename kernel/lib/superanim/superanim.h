#ifndef SUPERANIM_H
#define SUPERANIM_H

#include "../efi.h"

#define STA_MAGIC       "STANIM1\0"
#define STA_VERSION     1
#define STA_TYPE_PAPER_FOLD_REVEAL_LOGIN 1

#define STA_FLAG_HAS_2D        1
#define STA_FLAG_HAS_PHYSICS   2
#define STA_FLAG_HAS_3D_HINT   4

typedef struct {
    UINT32 t_ms;
    INT32  fold_permille;   /* 0..1000 reveal/open progress */
    INT32  crease_permille;  
    INT32  bend_permille;    
} SuperAnimFrame;

typedef struct {
    UINT32 version;
    UINT32 type;
    UINT32 duration_ms;
    UINT32 flags;
    UINT32 frame_count;
    SuperAnimFrame *frames;
} SuperAnim;

 
int superanim_load_path(const char *path, SuperAnim *out);
 
int superanim_parse(const void *data, UINTN size, SuperAnim *out);
void superanim_free(SuperAnim *a);

 
void superanim_sample(const SuperAnim *a, UINT32 t_ms,
                      int *fold, int *crease, int *bend);

 
int superanim_play_login(const SuperAnim *a);

#endif
