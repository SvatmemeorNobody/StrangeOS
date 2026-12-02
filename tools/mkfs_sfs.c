 
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../kernel/fs/sfs.h"

 
static const char kMsg[] =
    "StrangeFS: written by the host, read back in the guest";

static FILE *g_img;

int ata_read(AtaDevice *d, UINT32 lba, UINT8 count, void *buf) {
    (void)d;
    if (fflush(g_img) != 0) return -1;    
    if (fseek(g_img, (long)lba * 512, SEEK_SET) != 0) return -1;
    if (fread(buf, 512, count, g_img) != (size_t)count) return -1;
    return 0;
}

int ata_write(AtaDevice *d, UINT32 lba, UINT8 count, const void *buf) {
    (void)d;
    if (fseek(g_img, (long)lba * 512, SEEK_SET) != 0) return -1;
    if (fwrite(buf, 512, count, g_img) != (size_t)count) return -1;
    return 0;
}

 
void fbcon_dbg(const char *s) { fputs(s, stderr); }
void rtc_epoch(UINT32 *out)   { *out = (UINT32)time(0); }

int main(int argc, char **argv) {
    if (argc != 4) {
        fprintf(stderr, "usage: mkfs_sfs <image> <start-lba> <sectors>\n");
        return 2;
    }
    UINT32 lba     = (UINT32)strtoul(argv[2], 0, 0);
    UINT64 sectors = (UINT64)strtoull(argv[3], 0, 0);

    g_img = fopen(argv[1], "r+b");
    if (!g_img) { perror(argv[1]); return 1; }

    AtaDevice dev;
    memset(&dev, 0, sizeof dev);
    dev.present = 1;

    if (sfs_format(&dev, lba, sectors) != 0) {
        fprintf(stderr, "mkfs_sfs: sfs_format failed\n");
        fclose(g_img);
        return 1;
    }

    if (sfs_mount(&dev, lba) != 0) {
        fprintf(stderr, "mkfs_sfs: the volume we just formatted will not mount\n");
        fclose(g_img);
        return 1;
    }

    UINT64 ino = 0;
    if (sfs_create(&g_sfs, SFS_ROOT_INO, "README.TXT", SFS_DT_REG, 0644, &ino) != 0 ||
        sfs_write(&g_sfs, ino, kMsg, 0, sizeof(kMsg) - 1) != 0) {
        fprintf(stderr, "mkfs_sfs: seeding README.TXT failed\n");
        fclose(g_img);
        return 1;
    }

     
    char buf[64];
    UINT64 got = 0;
    if (sfs_read(&g_sfs, ino, buf, 0, sizeof(kMsg) - 1, &got) != 0 ||
        got != sizeof(kMsg) - 1 || memcmp(buf, kMsg, got) != 0) {
        fprintf(stderr, "mkfs_sfs: read-back mismatch (got %llu bytes)\n",
                (unsigned long long)got);
        fclose(g_img);
        return 1;
    }

    SfsDirInfo dl[8];
    int n = sfs_list(&g_sfs, SFS_ROOT_INO, dl, 8);
    if (n < 1 || strcmp(dl[0].name, "README.TXT") != 0) {
        fprintf(stderr, "mkfs_sfs: root listing wrong (n=%d)\n", n);
        fclose(g_img);
        return 1;
    }

    if (sfs_umount() != 0) {           
        fprintf(stderr, "mkfs_sfs: clean unmount failed\n");
        fclose(g_img);
        return 1;
    }
    fflush(g_img);
    fclose(g_img);

    printf("mkfs_sfs: lba=%u blocks=%llu root=%s (%llu bytes) clean unmount\n",
           lba, (unsigned long long)g_sfs.sb.total_blocks, dl[0].name,
           (unsigned long long)sizeof(kMsg) - 1);
    return 0;
}
