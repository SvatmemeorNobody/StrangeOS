#ifndef SFS_H
#define SFS_H

#include "../lib/efi.h"
#include "../hw/ata.h"

/* ============================================================
 * StrangeFS.
 *
 * A filesystem for the data partition. The ESP stays FAT -- OVMF is the firmware
 * and it reads the bootloader off it, so a volume the firmware cannot read is a
 * machine that does not boot. That is not a preference, it is what "the ESP" is.
 *
 * WHY AN INODE FILESYSTEM, given FAT32 is right there and works.
 *
 * Three reasons, and all three are features that FAT32 structurally cannot have:
 *
 *   1. TRUNCATE. Growing a file has to be able to leave a HOLE -- a range of
 *      offsets that reads as zero and occupies no blocks. FAT32 has no such
 *      thing: a file's chain is contiguous from its first cluster, so an 8 MB
 *      framebuffer that only ever has 8 KB written to it costs 8 MB, and a
 *      program cannot shrink a file it is streaming into. StrangeFS is sparse
 *      and truncate is exact in both directions.
 *   2. RENAME. FAT32 has no rename primitive at all, which is why the editor
 *      app does copy-then-delete and the Files app says so: a crash between the
 *      two loses the file. An inode is detached from its name, so renaming is
 *      one directory edit and cannot lose anything.
 *   3. LARGE FILES with no 8.3 name constraint. A name is up to 255 bytes here
 *      and is stored inline in the directory, not in a fixed-width slot.
 *
 * Cut and paste is then a rename for a move within a volume and a copy for one
 * across, which is what it means everywhere else.
 *
 * ============================================================
 * ON DISK
 * ============================================================
 *
 * All structures are little-endian and every one of them is a fixed width, so a
 * volume written on one machine reads on another. Nothing here is a pointer.
 *
 *   block 0            superblock
 *   block 1 .. bm      allocation bitmap, one bit per block
 *   block ib .. ie     inode table, SFS_INODE_SIZE bytes per inode
 *   block de .. end    file data
 *
 * BLOCK SIZE IS 4096, not the 512 the disk speaks in, because a block is then
 * exactly a page and a whole-block read or write is a single DMA-able unit with
 * no straddling. Every block I/O converts: sector = block * 8.
 *
 * The bitmap is one bit per block, so a 88 MB volume needs 22 KB for 180224
 * blocks -- six blocks. The superblock records where each table starts and how
 * big it is, so growing either is a version question rather than a hard-coded
 * address.
 */

#define SFS_MAGIC0 0x53545346u   /* 'STSF' */
#define SFS_MAGIC1 0x45474152u    
#define SFS_VERSION 1

#define SFS_BLOCK      4096u
#define SFS_SECTOR     512u
#define SFS_SPB        (SFS_BLOCK / SFS_SECTOR)   /* sectors per block */

#define SFS_INODE_SIZE 128
#define SFS_NAME_MAX   255

 
#define SFS_NDIRECT    12
 
#define SFS_IND_SIZE   (SFS_BLOCK / 4)

 
#define SFS_IFMTYPE    0xF000
#define SFS_IFREG      0x8000
#define SFS_IFDIR      0x4000

/* Permission bits, low 9. Deliberately Unix-shaped: it is the notation people
 * already read, and it costs nothing to be compatible with it. */
#define SFS_IRUSR 0400
#define SFS_IWUSR 0200
#define SFS_IXUSR 0100
#define SFS_IRGRP 0040
#define SFS_IWGRP 0020
#define SFS_IXGRP 0010
#define SFS_IROTH 0004
#define SFS_IWOTH 0002
#define SFS_IXOTH 0001

/* Directory entry types. */
#define SFS_DT_UNKNOWN 0
#define SFS_DT_REG     1
#define SFS_DT_DIR     2

 
#define SFS_BAD_INO  0
#define SFS_ROOT_INO 1
#define SFS_FIRST_INO 2

#pragma pack(push, 1)

typedef struct {
    UINT32 magic0, magic1;
    UINT32 version;
    UINT32 block_size;
    UINT64 total_blocks;
    UINT64 total_sectors;
    UINT32 bitmap_block;      /* first block of the bitmap          */
    UINT64 bitmap_blocks;
    UINT32 inode_table_block;
    UINT64 inode_table_blocks;
    UINT64 inode_count;
    UINT64 free_blocks;
    UINT64 free_inodes;
    UINT64 serial;             
    UINT64 mount_count;        
    UINT64 last_mounted;
    UINT32 state;              
    UINT32 reserved;
} SfsSuper;

typedef struct {
    UINT16 mode;
    UINT16 nlink;
    UINT32 uid, gid;
    UINT64 size;               
    UINT64 atime, mtime, ctime;
    UINT64 blocks;             
    UINT32 direct[SFS_NDIRECT];
    UINT32 indirect;           
    UINT32 dindirect;
     
    UINT8  reserved[20];
} SfsInode;

 
typedef struct {
    UINT64 ino;
    UINT16 name_len;
    UINT8  type;
    UINT8  reserved;
    /* char name[name_len] follows */
} SfsDirent;

#pragma pack(pop)

 
_Static_assert(sizeof(SfsInode) == SFS_INODE_SIZE,
               "SfsInode must be exactly one on-disk inode stride");
_Static_assert(sizeof(SfsSuper) <= SFS_BLOCK,
               "SfsSuper must fit in the superblock block");

 

typedef struct {
    AtaDevice *dev;
    UINT32     lba;             
    SfsSuper   sb;              
    UINT8      dirty;          /* set on any metadata write */
    UINT64     next_ino;        
} Sfs;

extern Sfs g_sfs;
extern int g_sfs_mounted;

 
int sfs_format(AtaDevice *dev, UINT32 lba, UINT64 sectors);

 
int sfs_mount(AtaDevice *dev, UINT32 lba);
int sfs_umount(void);

 
int sfs_check(char *why, int whysz);

 
int sfs_inode_get(Sfs *fs, UINT64 ino, SfsInode *out);
int sfs_inode_put(Sfs *fs, UINT64 ino, const SfsInode *in);

 
UINT64 sfs_lookup(Sfs *fs, UINT64 dir, const char *name);
 
int sfs_create(Sfs *fs, UINT64 dir, const char *name, int type, UINT32 mode,
               UINT64 *out_ino);
 
int sfs_unlink_entry(Sfs *fs, UINT64 dir, const char *name);

 
int sfs_rename(Sfs *fs, UINT64 from_dir, const char *from,
               UINT64 to_dir, const char *to);

int sfs_read(Sfs *fs, UINT64 ino, void *buf, UINT64 off, UINT64 len, UINT64 *got);
int sfs_write(Sfs *fs, UINT64 ino, const void *buf, UINT64 off, UINT64 len);

 
int sfs_truncate(Sfs *fs, UINT64 ino, UINT64 size);

 
int sfs_unlink(Sfs *fs, UINT64 dir, const char *name);

 
#define SFS_READDIR_MAX 256
typedef struct {
    char   name[SFS_NAME_MAX + 1];
    UINT64 ino;
    UINT8  type;
    UINT64 size;
} SfsDirInfo;
int sfs_list(Sfs *fs, UINT64 dir, SfsDirInfo *out, int max);

 
int sfs_copy_file(Sfs *fs, UINT64 from_ino, UINT64 to_dir, const char *to_name,
                  UINT64 *out_ino);

 
int sfs_selftest(AtaDevice *dev, UINT32 lba, UINT64 sectors);

#endif