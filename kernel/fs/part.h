#ifndef PART_H
#define PART_H

#include "../lib/efi.h"
#include "../hw/ata.h"

 

#define PART_MAX 16

#define PART_SCHEME_NONE  0    
#define PART_SCHEME_MBR   1
#define PART_SCHEME_GPT   2

 
#define PART_FS_NONE      0    /* no filesystem we can find here        */
#define PART_FS_FAT12     1
#define PART_FS_FAT16     2
#define PART_FS_FAT32     3
#define PART_FS_EXFAT     4
#define PART_FS_NTFS      5     
#define PART_FS_EXT2      6
#define PART_FS_EXT3      7
#define PART_FS_EXT4      8
#define PART_FS_ISO9660   9
#define PART_FS_SFS       10   /* StrangeFS                             */
#define PART_FS_UNKNOWN   11    

typedef struct {
    UINT8  scheme;        /* PART_SCHEME_* */
    UINT8  type;          /* MBR type byte; 0 for GPT */
    UINT8  fs;             
    int    is_esp;         
    int    has_fs;         
    int    is_fat32;       
    UINT32 first_lba;
    UINT32 sectors;
    UINT64 bytes;
    char   label[40];      
} PartInfo;

 
int part_scan(AtaDevice *dev, PartInfo *out, int max);

 
const char *part_scheme_name(UINT8 scheme);

 
const char *part_fs_name(UINT8 fs);

#endif
