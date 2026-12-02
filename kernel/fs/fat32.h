#ifndef FAT32_H
#define FAT32_H

#include "../lib/efi.h"
#include "../hw/ata.h"

#define FAT32_MAX_FILES 128
#define FAT32_NAME_MAX  64

typedef struct {
    char     name[FAT32_NAME_MAX];   /* "long name" or 8.3 */
    UINT8    attr;                   /* 0x10 = dir, 0x20 = file */
    UINT32   first_cluster;
    UINT32   size;
} Fat32Entry;

typedef struct {
    AtaDevice *dev;                  /* backing block device */
    UINT32     bytes_per_sector;
    UINT32     sectors_per_cluster;
    UINT32     cluster_size;
    UINT32     reserved_sectors;
    UINT32     num_fats;
    UINT32     fat_size_sectors;
    UINT32     root_cluster;

    UINT32     base_lba;              
    char       where[80];             

    UINT32     fat_start_lba;        /* LBA of FAT table 0 */
    UINT32     data_start_lba;       /* LBA of cluster 2 */
    UINT32     total_clusters;
} Fat32;

int  fat32_mount(Fat32 *fs, AtaDevice *dev);         /* 0 = success */

 
int  fat32_mount_at(Fat32 *fs, AtaDevice *dev, UINT32 lba);

 
int  fat32_locate(Fat32 *fs, AtaDevice *dev);
int  fat32_list (Fat32 *fs, UINT32 dir_cluster,
                 Fat32Entry *out, int max_out);      /* returns count */
int  fat32_read_file(Fat32 *fs, UINT32 first_cluster,
                     UINT32 size, void *buf, UINTN bufsize,
                     UINTN *out_read);

 
int  fat32_read_at(Fat32 *fs, UINT32 first_cluster, UINT32 size,
                   UINT32 offset, void *buf, UINTN bufsize,
                   UINTN *out_read);                /* 0 = success */
UINT32 fat32_lookup(Fat32 *fs, UINT32 dir_cluster, const char *name);
/* Write APIs — 0 = success */
int fat32_write_file(Fat32 *fs, UINT32 dir_cluster, const char *name,
                     const void *data, UINT32 size);
int fat32_delete    (Fat32 *fs, UINT32 dir_cluster, const char *name);
int fat32_mkdir     (Fat32 *fs, UINT32 dir_cluster, const char *name);
#endif
