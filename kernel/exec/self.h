#ifndef SELF_H
#define SELF_H

#include "../lib/efi.h"

#define SELF_HDR_SIZE 96

typedef struct __attribute__((packed)) {
    UINT8  magic[4];
    UINT32 version;
    UINT64 load_base;
    UINT64 entry_off;
    UINT64 text_size;
    UINT64 text_off;
    UINT64 bss_off;
    UINT64 bss_size;
    UINT8  reserved[40];
} SelfHeader;

 
typedef struct __attribute__((packed)) {
    UINT8  magic[4];
    UINT32 version;           /* 2 */
    UINT64 load_base;
    UINT64 entry_off;
    UINT64 text_size;
    UINT64 text_off;
    UINT64 bss_off;
    UINT64 bss_size;
    UINT64 dyn_off;           /* 0 = none */
    UINT64 dyn_size;
    UINT64 dyn_entry;          
    UINT64 exp_off;           /* 0 = none */
    UINT64 exp_size;
} SelfHeaderV2;

#define SELF_V1 1
#define SELF_V2 2

 
#define ST_OK       0
#define ST_EINVAL  -1      
#define ST_ENOENT  -2      
#define ST_EIO     -3     /* the FAT32 driver refused */
#define ST_EBADF   -4      
#define ST_EFBIG   -5      
#define ST_ENOSPC  -6      
#define ST_EMFILE  -7     /* all handles are in use */
#define ST_EACCES  -8      
#define ST_ENOTDIR -9      

 
#define ST_READ    0x1
#define ST_WRITE   0x2
#define ST_APPEND  0x4     

 
#define PROT_NONE  0
#define PROT_READ  1
#define PROT_WRITE 2
#define PROT_EXEC  4

#define MAP_PRIVATE   0x02
#define MAP_FIXED     0x10
#define MAP_ANONYMOUS 0x20

void self_init(void);
int  self_run(const char *path);

 
#define SELF_MODE_RING3 0
#define SELF_MODE_RING0 1

 
int  self_run_mode(const char *path, int mode);

 
int  self_run_privileged(const char *path);
int  self_exec_loaded(UINT64 entry, UINT64 img_base, UINT64 img_limit, UINT64 stk_base, UINT64 stk_limit, int mode);

 
UINT64 self_kill_trace(UINT32 stage);
void   self_tss_dump(void);
void   self_frame_dump(UINT64 base);

 
void self_gates_install(void);

/* Windowed SELF host (StrangeELF) */
int  self_win_launch(const char *path, int w, int h);
void self_win_surface(UINT32 **pix, int *w, int *h);
void self_win_key(EFI_INPUT_KEY k);
void self_win_close(void);
int  self_win_done(void);
int  self_win_active(void);

#endif