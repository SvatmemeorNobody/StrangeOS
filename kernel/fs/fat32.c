#include "fat32.h"
#include "../lib/console/fbcon.h"

 

 
static int read_sector(Fat32 *fs, UINT32 lba, void *buf) {
    return ata_read(fs->dev, lba + fs->base_lba, 1, buf);
}

 
static UINT32 fat_next(Fat32 *fs, UINT32 cluster) {
    UINT32 fat_offset = cluster * 4;
    UINT32 sector     = fs->fat_start_lba + (fat_offset / fs->bytes_per_sector);
    UINT32 offset     = fat_offset % fs->bytes_per_sector;

    static UINT8 sec[512];
    if (fs->bytes_per_sector > 512) return 0x0FFFFFFF;
    if (read_sector(fs, sector, sec) != 0) return 0x0FFFFFFF;

    UINT32 v = *(UINT32 *)(sec + offset);
    return v & 0x0FFFFFFF;
}

static int cluster_to_lba(Fat32 *fs, UINT32 cluster, UINT32 *out_lba) {
    if (cluster < 2) return -1;
    *out_lba = fs->data_start_lba + (cluster - 2) * fs->sectors_per_cluster;
    return 0;
}

 
static int read_cluster(Fat32 *fs, UINT32 cluster, void *buf) {
    UINT32 lba = 0;
    if (cluster_to_lba(fs, cluster, &lba) != 0) return -1;

    UINT8 *p = (UINT8 *)buf;
    for (UINT32 i = 0; i < fs->sectors_per_cluster; i++) {
         
        if (read_sector(fs, lba + i, p + i * 512) != 0) return -2;
    }
    return 0;
}

/* ---------- mount ---------- */

 
static int looks_like_fat32(AtaDevice *dev, UINT32 lba) {
    UINT8 b[512];
    if (ata_read(dev, lba, 1, b) != 0) return 0;
    if (b[510] != 0x55 || b[511] != 0xAA) return 0;
    UINT16 bps = *(UINT16 *)(b + 0x0B);
    UINT8  spc = *(UINT8  *)(b + 0x0D);
    if (bps != 512 && bps != 1024 && bps != 2048 && bps != 4096) return 0;
    if (spc == 0 || (spc & (spc - 1)) != 0) return 0;   /* must be a power of 2 */

     
    if (*(UINT16 *)(b + 0x11) != 0) return 0;   /* RootEntCnt  != 0 -> FAT12/16 */
    if (*(UINT16 *)(b + 0x13) != 0) return 0;   /* TotSec16    != 0 -> FAT12/16 */
    if (*(UINT16 *)(b + 0x16) != 0) return 0;   /* FATSz16     != 0 -> FAT12/16 */
    if (*(UINT32 *)(b + 0x24) == 0) return 0;   /* FATSz32     == 0 -> FAT12/16 */
    return 1;
}

 
static int is_esp_type(UINT8 mbr_type) { return mbr_type == 0xEF; }

 
static int locate_gpt(AtaDevice *dev, Fat32 *fs) {
    UINT8 hdr[512];
    if (ata_read(dev, 1, 1, hdr) != 0) return -1;
    if (hdr[0] != 'E' || hdr[1] != 'F' || hdr[2] != 'I' || hdr[3] != ' ') return -1;

    UINT64 ent_lba  = *(UINT64 *)(hdr + 0x48);
    UINT32 ent_size = *(UINT32 *)(hdr + 0x54);
    UINT32 num_ent  = *(UINT32 *)(hdr + 0x50);
    if (ent_size < 128 || num_ent == 0 || num_ent > 256) return -1;

    for (UINT32 i = 0; i < num_ent; i++) {
         
        UINT8 sec[512];
        UINT32 off = i * ent_size;
        if (off % 512 + ent_size > 512) continue;          /* straddles */
        if (ata_read(dev, (UINT32)(ent_lba + off / 512), 1, sec) != 0) continue;
        const UINT8 *e = sec + (off % 512);

        UINT8 type[16];
        for (int t = 0; t < 16; t++) type[t] = e[t];

         
        static const UINT8 esp_guid[16] = {
            0x28,0x73,0x2A,0xC1, 0x1F,0xF8, 0xD2,0x11,
            0xBA,0x4B, 0x00,0xA0,0xC9,0x3E,0xC9,0x3B
        };
        int is_esp = 1;
        for (int t = 0; t < 16; t++) if (type[t] != esp_guid[t]) { is_esp = 0; break; }
        if (is_esp) continue;

         

        UINT64 first_lba = *(UINT64 *)(e + 0x20);
        if (first_lba == 0 || first_lba > 0xFFFFFFFFULL) continue;
        if (!looks_like_fat32(dev, (UINT32)first_lba)) continue;

        fs->base_lba = (UINT32)first_lba;
        int k = 0;
        for (const char *t = "gpt partition "; *t && k < 70; t++) fs->where[k++] = *t;
        UINT32 n = i + 1;
        char dig[12]; int dn = 0;
        do { dig[dn++] = (char)('0' + n % 10); n /= 10; } while (n);
        while (dn > 0 && k < 78) fs->where[k++] = dig[--dn];
        fs->where[k] = 0;
        return 0;
    }
    return -1;
}

int fat32_locate(Fat32 *fs, AtaDevice *dev) {
    if (!fs || !dev) return -1;
    fs->base_lba = 0;

     
    if (looks_like_fat32(dev, 0)) {
        int k = 0;
        for (const char *t = "superfloppy, volume at LBA 0"; *t; t++) fs->where[k++] = *t;
        fs->where[k] = 0;
        return 0;
    }

    UINT8 mbr[512];
    if (ata_read(dev, 0, 1, mbr) != 0) return -2;
    if (mbr[510] != 0x55 || mbr[511] != 0xAA) return -3;   /* neither FAT nor MBR */

     
    for (int i = 0; i < 4; i++) {
        const UINT8 *e = mbr + 0x1BE + i * 16;
        UINT8 type = e[4];
        if (type == 0) continue;
        UINT32 start = *(UINT32 *)(e + 8);
        UINT32 count = *(UINT32 *)(e + 12);
        if (start == 0 || count == 0) continue;

         
        if (type == 0xEE) {
            if (locate_gpt(dev, fs) == 0) return 0;
            continue;
        }
         
        if (is_esp_type(type)) continue;
        if (!looks_like_fat32(dev, start)) continue;

        fs->base_lba = start;
        int k = 0;
        for (const char *t = "mbr partition "; *t && k < 70; t++) fs->where[k++] = *t;
        UINT32 n = i + 1;
        char dig[12]; int dn = 0;
        do { dig[dn++] = (char)('0' + n % 10); n /= 10; } while (n);
        while (dn > 0 && k < 78) fs->where[k++] = dig[--dn];
        fs->where[k] = 0;
        return 0;
    }
    fs->where[0] = 0;
    return -4;       
}

static int fat32_mount_at_impl(Fat32 *fs, AtaDevice *dev);

int fat32_mount(Fat32 *fs, AtaDevice *dev) {
    if (!fs || !dev) return -1;

     
    if (fat32_locate(fs, dev) != 0) {
         
        fs->base_lba = 0;
    }
    return fat32_mount_at_impl(fs, dev);
}

 
int fat32_mount_at(Fat32 *fs, AtaDevice *dev, UINT32 lba) {
    if (!fs || !dev) return -1;
    fs->base_lba = lba;
    int k = 0;
    for (const char *t = "explicit LBA "; *t && k < 70; t++) fs->where[k++] = *t;
    UINT32 n = lba;
    char dig[12]; int dn = 0;
    do { dig[dn++] = (char)('0' + n % 10); n /= 10; } while (n);
    while (dn > 0 && k < 78) fs->where[k++] = dig[--dn];
    fs->where[k] = 0;
    return fat32_mount_at_impl(fs, dev);
}

static int fat32_mount_at_impl(Fat32 *fs, AtaDevice *dev) {
    static UINT8 bpb[512];
    if (ata_read(dev, fs->base_lba, 1, bpb) != 0) return -2;

    /* Boot signature check */
    if (bpb[510] != 0x55 || bpb[511] != 0xAA) return -3;

    /* BPB fields */
    UINT16 bps       = *(UINT16 *)(bpb + 0x0B);
    UINT8  spc       = *(UINT8  *)(bpb + 0x0D);
    UINT16 reserved  = *(UINT16 *)(bpb + 0x0E);
    UINT8  nfats     = *(UINT8  *)(bpb + 0x10);
    UINT32 fatsz32   = *(UINT32 *)(bpb + 0x24);
    UINT32 rootclus  = *(UINT32 *)(bpb + 0x2C);

    if (bps == 0) return -4;
    if (spc == 0) return -5;
    if (fatsz32 == 0) return -6;   /* not FAT32 */

    fs->dev               = dev;
    fs->bytes_per_sector  = bps;
    fs->sectors_per_cluster = spc;
    fs->cluster_size      = bps * spc;
    fs->reserved_sectors  = reserved;
    fs->num_fats          = nfats;
    fs->fat_size_sectors  = fatsz32;
    fs->root_cluster      = rootclus;

    fs->fat_start_lba = reserved;
    fs->data_start_lba = reserved + nfats * fatsz32;

    return 0;
}

 

 
static void build_short_name(const UINT8 *de, char *out, int max) {
    int n = 0;
    for (int i = 0; i < 8; i++) {
        UINT8 c = de[i];
        if (c == ' ') break;
        if (n >= max - 1) break;
        out[n++] = (char)c;
    }
    if (de[8] != ' ') {
        if (n < max - 1) out[n++] = '.';
        for (int i = 8; i < 11; i++) {
            UINT8 c = de[i];
            if (c == ' ') break;
            if (n >= max - 1) break;
            out[n++] = (char)c;
        }
    }
    out[n] = 0;
}

 
static UINT8 lfn_checksum(const UINT8 *de) {
    UINT8 s = 0;
    for (int i = 0; i < 11; i++)
        s = (UINT8)(((s & 1) ? 0x80 : 0) + (s >> 1) + de[i]);
    return s;
}

 
static const int LFN_SLOT[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };

static int build_lfn_name(const UINT8 *lfn_entries, int count, const UINT8 *de,
                          char *out, int max) {
    UINT8 want = lfn_checksum(de);
    UINT32 seen = 0;                 
    int maxseq = 0;

    for (int e = 0; e < count; e++) {
        const UINT8 *p = lfn_entries + e * 32;
         
        if (p[11] != 0x0F) return 0;
        if (p[13] != want) return 0;             /* stale: belongs to another name */
        int seq = p[0] & 0x1F;
        if (seq < 1 || seq > 20) return 0;
        if (seen & (1u << (seq - 1))) return 0;   /* duplicate sequence */

        int base = (seq - 1) * 13;
        for (int i = 0; i < 13; i++) {
            UINT8 lo = p[LFN_SLOT[i]];
            UINT8 hi = p[LFN_SLOT[i] + 1];
             
            if (lo == 0x00 || (lo == 0xFF && hi == 0xFF)) continue;
            if (base + i >= max - 1) break;
            out[base + i] = (char)lo;             /* ASCII subset only */
        }
        seen |= 1u << (seq - 1);
        if (seq > maxseq) maxseq = seq;
    }

     
    if (maxseq == 0) return 0;
    if (seen != ((1u << maxseq) - 1u)) return 0;

     
    for (int i = 0; i < max - 1; i++)
        if (out[i] == 0) break;
    return 1;
}

 
int fat32_list(Fat32 *fs, UINT32 dir_cluster, Fat32Entry *out, int max_out) {
    static UINT8 cluster_buf[32 * 1024];   /* must be >= cluster_size */
     
    static UINT8 prev_buf[32 * 1024];
    static UINT8 lfn_run[20 * 32];         /* a gathered run, see below */
    int have_prev = 0;
    if (fs->cluster_size > sizeof(cluster_buf)) return -1;

    int n_out = 0;
    UINT32 c = dir_cluster;

    while (c >= 2 && c < 0x0FFFFFF8) {
        if (read_cluster(fs, c, cluster_buf) != 0) break;

        for (UINT32 off = 0; off < fs->cluster_size; off += 32) {
            UINT8 *de = cluster_buf + off;
            if (de[0] == 0x00) return n_out;      /* end of directory */
            if (de[0] == 0xE5) continue;          /* deleted */
            if (de[0] == 0x05) de[0] = 0xE5;      /* special case */

            UINT8 attr = de[11];

            if (attr == 0x0F) continue;           /* LFN fragment, handled below */
            if (attr & 0x08) continue;            /* volume label, skip */

             
            char name[FAT32_NAME_MAX] = {0};
            int lfn_count = 0;
            for (int back = 1; back <= 20; back++) {
                UINT32 d = (UINT32)back * 32;
                UINT8 *prev;
                if (off >= d) {
                    prev = cluster_buf + off - d;
                } else if (have_prev && fs->cluster_size + off >= d) {
                    prev = prev_buf + fs->cluster_size + off - d;
                } else {
                    break;
                }
                if (prev[11] != 0x0F) break;
                lfn_count = back;
            }
            if (lfn_count > 0) {
                 
                for (int i = 0; i < lfn_count; i++) {
                    UINT32 d = (UINT32)(i + 1) * 32;
                    UINT8 *src = (off >= d)
                               ? (cluster_buf + off - d)
                               : (prev_buf + fs->cluster_size + off - d);
                    for (int b = 0; b < 32; b++) lfn_run[i * 32 + b] = src[b];
                }
                 
                (void)build_lfn_name(lfn_run, lfn_count, de, name, FAT32_NAME_MAX);
            }
            if (name[0] == 0) {
                build_short_name(de, name, FAT32_NAME_MAX);
            }

            if (n_out < max_out) {
                Fat32Entry *e = &out[n_out];
                int i = 0;
                while (name[i] && i < FAT32_NAME_MAX - 1) {
                    e->name[i] = name[i]; i++;
                }
                e->name[i] = 0;
                e->attr = attr;
                e->first_cluster = ((UINT32)(*(UINT16 *)(de + 20)) << 16)
                                 |  (UINT32)(*(UINT16 *)(de + 26));
                e->size = *(UINT32 *)(de + 28);
                n_out++;
            }
        }

         
        for (UINT32 b = 0; b < fs->cluster_size; b++)
            prev_buf[b] = cluster_buf[b];
        have_prev = 1;

        UINT32 next = fat_next(fs, c);
        if (next >= 0x0FFFFFF8) break;
        c = next;
    }
    return n_out;
}

UINT32 fat32_lookup(Fat32 *fs, UINT32 dir_cluster, const char *name) {
    static Fat32Entry entries[FAT32_MAX_FILES];
    int n = fat32_list(fs, dir_cluster, entries, FAT32_MAX_FILES);
    for (int i = 0; i < n; i++) {
        /* Case-insensitive compare */
        const char *a = entries[i].name;
        const char *b = name;
        int ok = 1;
        while (*a && *b) {
            char ca = *a, cb = *b;
            if (ca >= 'A' && ca <= 'Z') ca += 32;
            if (cb >= 'A' && cb <= 'Z') cb += 32;
            if (ca != cb) { ok = 0; break; }
            a++; b++;
        }
        if (ok && *a == 0 && *b == 0) return entries[i].first_cluster;
    }
    return 0;
}

 

 
int fat32_read_at(Fat32 *fs, UINT32 first_cluster, UINT32 size,
                  UINT32 offset, void *buf, UINTN bufsize, UINTN *out_read) {
    if (!fs || !buf) return -1;
    if (out_read) *out_read = 0;
    if (offset >= size) return 0;

    static UINT8 cluster_buf[32 * 1024];
    if (fs->cluster_size > sizeof(cluster_buf)) return -2;

    UINT32 cs = fs->cluster_size;
    UINT8 *dst = (UINT8 *)buf;
    UINTN copied = 0;
    UINTN want = (UINTN)(size - offset);
    if (want > bufsize) want = bufsize;

     
    UINT32 c = first_cluster;
    UINT32 advance = offset / cs;
    for (UINT32 k = 0; k < advance; k++) {
        UINT32 next = fat_next(fs, c);
        if (next >= 0x0FFFFFF8 || next < 2) {
             
            if (out_read) *out_read = copied;
            return 0;
        }
        c = next;
    }
    UINT32 skip = offset % cs;         
    if (skip >= cs) skip = cs - 1;

    while (c >= 2 && c < 0x0FFFFFF8) {
        if (read_cluster(fs, c, cluster_buf) != 0) return -3;

        UINTN start = skip;
        skip = 0;                        

        if (start >= cs) break;
        UINTN chunk = cs - start;
        if (chunk > want) chunk = want;
        for (UINTN i = 0; i < chunk; i++) dst[copied + i] = cluster_buf[start + i];
        copied += chunk;
        want    -= chunk;

        if (want == 0) break;
        UINT32 next = fat_next(fs, c);
        if (next >= 0x0FFFFFF8) break;
        c = next;
    }

    if (out_read) *out_read = copied;
    return 0;
}

int fat32_read_file(Fat32 *fs, UINT32 first_cluster, UINT32 size,
                    void *buf, UINTN bufsize, UINTN *out_read) {
    return fat32_read_at(fs, first_cluster, size, 0, buf, bufsize, out_read);
}
 

static int write_sector(Fat32 *fs, UINT32 lba, const void *buf) {
    return ata_write(fs->dev, lba + fs->base_lba, 1, buf);
}

 
static int fat_set_next(Fat32 *fs, UINT32 cluster, UINT32 value) {
    UINT32 off     = cluster * 4;
    UINT32 sec_idx = off / 512;
    UINT32 sec_off = off % 512;
    static UINT8 sec[512];

    for (UINT32 f = 0; f < fs->num_fats; f++) {
        UINT32 lba = fs->fat_start_lba + f * fs->fat_size_sectors + sec_idx;
        if (read_sector(fs, lba, sec) != 0) return -1;
        UINT32 cur = *(UINT32 *)(sec + sec_off);
        cur = (cur & 0xF0000000u) | (value & 0x0FFFFFFFu);
        *(UINT32 *)(sec + sec_off) = cur;
        if (write_sector(fs, lba, sec) != 0) return -2;
    }
    return 0;
}

 
static UINT32 fat_alloc_cluster(Fat32 *fs) {
    static UINT8 sec[512];
    UINT32 total = fs->fat_size_sectors;
    for (UINT32 s = 0; s < total; s++) {
        if (read_sector(fs, fs->fat_start_lba + s, sec) != 0) return 0;
        UINT32 *fat = (UINT32 *)sec;
        for (UINT32 i = 0; i < 128; i++) {
            if ((fat[i] & 0x0FFFFFFF) == 0) {
                UINT32 cl = s * 128 + i;
                if (cl < 2) continue;
                if (fat_set_next(fs, cl, 0x0FFFFFFF) != 0) return 0;
                return cl;
            }
        }
    }
    return 0;
}

 
static int write_cluster(Fat32 *fs, UINT32 cluster, const void *buf) {
    UINT32 lba = 0;
    if (cluster_to_lba(fs, cluster, &lba) != 0) return -1;
    const UINT8 *p = (const UINT8 *)buf;
    for (UINT32 i = 0; i < fs->sectors_per_cluster; i++) {
        if (write_sector(fs, lba + i, p + i * 512) != 0) return -2;
    }
    return 0;
}

 
static void name_to_83(const char *name, UINT8 out[11]) {
    for (int i = 0; i < 11; i++) out[i] = ' ';
    const char *dot = 0;
    for (const char *p = name; *p; p++) if (*p == '.') dot = p;

    int i = 0;
    for (const char *p = name; *p && p != dot && i < 8; p++, i++) {
        char c = *p;
        if (c >= 'a' && c <= 'z') c -= 32;
        out[i] = (UINT8)c;
    }
    if (dot) {
        int j = 8;
        for (const char *p = dot + 1; *p && j < 11; p++, j++) {
            char c = *p;
            if (c >= 'a' && c <= 'z') c -= 32;
            out[j] = (UINT8)c;
        }
    }
}

 
static void fat_free_chain(Fat32 *fs, UINT32 cluster) {
    while (cluster >= 2 && cluster < 0x0FFFFFF8) {
        UINT32 next = fat_next(fs, cluster);
        fat_set_next(fs, cluster, 0);
        cluster = next;
    }
}

 
static int find_free_slot(Fat32 *fs, UINT32 dir_cluster, UINT32 *out_lba, UINT32 *out_off) {
    static UINT8 cluster_buf[32 * 1024];
    if (fs->cluster_size > sizeof(cluster_buf)) return -1;

    UINT32 c = dir_cluster;
    while (c >= 2 && c < 0x0FFFFFF8) {
        UINT32 base_lba = 0;
        cluster_to_lba(fs, c, &base_lba);
        if (read_cluster(fs, c, cluster_buf) != 0) return -1;

        for (UINT32 off = 0; off < fs->cluster_size; off += 32) {
            UINT8 first = cluster_buf[off];
            if (first == 0x00 || first == 0xE5) {
                *out_lba = base_lba + (off / 512);
                *out_off = off % 512;
                return 0;
            }
        }
        c = fat_next(fs, c);
    }
    return -2;    
}

 
int fat32_delete(Fat32 *fs, UINT32 dir_cluster, const char *name) {
    static UINT8 cluster_buf[32 * 1024];
    if (fs->cluster_size > sizeof(cluster_buf)) return -1;

    UINT32 c = dir_cluster;
    while (c >= 2 && c < 0x0FFFFFF8) {
        UINT32 base_lba = 0;
        cluster_to_lba(fs, c, &base_lba);
        if (read_cluster(fs, c, cluster_buf) != 0) return -1;

        for (UINT32 off = 0; off < fs->cluster_size; off += 32) {
            UINT8 *de = cluster_buf + off;
            if (de[0] == 0x00) return -1;
            if (de[0] == 0xE5) continue;
            if (de[11] == 0x0F) continue;
            if (de[11] & 0x08) continue;

            char sn[16];
            build_short_name(de, sn, sizeof(sn));
            /* Case-insensitive compare */
            const char *a = sn, *b = name;
            int ok = 1;
            while (*a && *b) {
                char ca=*a, cb=*b;
                if (ca>='a'&&ca<='z') ca-=32;
                if (cb>='a'&&cb<='z') cb-=32;
                if (ca!=cb) { ok=0; break; }
                a++; b++;
            }
            if (!ok || *a || *b) continue;

            UINT32 first = ((UINT32)(*(UINT16 *)(de+20)) << 16)
                         |  (UINT32)(*(UINT16 *)(de+26));

            /* Mark entry deleted */
            UINT32 lba = base_lba + (off / 512);
            UINT32 so  = off % 512;
            static UINT8 sec[512];
            if (read_sector(fs, lba, sec) != 0) return -2;
            sec[so] = 0xE5;
            if (write_sector(fs, lba, sec) != 0) return -3;

            if (first >= 2) fat_free_chain(fs, first);
            return 0;
        }
        c = fat_next(fs, c);
    }
    return -4;
}

 
int fat32_write_file(Fat32 *fs, UINT32 dir_cluster, const char *name,
                     const void *data, UINT32 size) {
    if (!fs || !name || !data) return -1;

     
    fat32_delete(fs, dir_cluster, name);

    UINT8 shortname[11];
    name_to_83(name, shortname);

     
    UINT32 first = fat_alloc_cluster(fs);
    if (!first) return -2;

    /* Walk chain, writing data */
    UINT32 cur = first;
    UINT32 written = 0;
    static UINT8 buf[32 * 1024];
    if (fs->cluster_size > sizeof(buf)) return -3;

    while (written < size) {
        UINT32 chunk = size - written;
        if (chunk > fs->cluster_size) chunk = fs->cluster_size;
        for (UINT32 i = 0; i < fs->cluster_size; i++)
            buf[i] = (i < chunk) ? ((const UINT8 *)data)[written + i] : 0;
        if (write_cluster(fs, cur, buf) != 0) return -4;
        written += chunk;

        if (written < size) {
            UINT32 next = fat_alloc_cluster(fs);
            if (!next) return -5;
            if (fat_set_next(fs, cur, next) != 0) return -6;
            cur = next;
        }
    }

    /* Find slot for directory entry */
    UINT32 slot_lba, slot_off;
    if (find_free_slot(fs, dir_cluster, &slot_lba, &slot_off) != 0) return -7;

    static UINT8 sec[512];
    if (read_sector(fs, slot_lba, sec) != 0) return -8;

    UINT8 *de = sec + slot_off;
    for (int i = 0; i < 11; i++) de[i] = shortname[i];
    de[11] = 0x20;   /* ATTR_ARCHIVE */
    de[12] = 0;      /* NT reserved */
    de[13] = 0;      /* create time tenths */
    *(UINT16 *)(de + 14) = 0;
    *(UINT16 *)(de + 16) = 0;
    *(UINT16 *)(de + 18) = 0;
    *(UINT16 *)(de + 20) = (UINT16)(first >> 16);   /* cluster high */
    *(UINT16 *)(de + 22) = 0;
    *(UINT16 *)(de + 24) = 0;
    *(UINT16 *)(de + 26) = (UINT16)(first & 0xFFFF); /* cluster low */
    *(UINT32 *)(de + 28) = size;

    if (write_sector(fs, slot_lba, sec) != 0) return -9;
    return 0;
}

int fat32_mkdir(Fat32 *fs, UINT32 dir_cluster, const char *name) {
    if (!fs || !name) return -1;
    fat32_delete(fs, dir_cluster, name);

    UINT8 shortname[11];
    name_to_83(name, shortname);

    UINT32 cl = fat_alloc_cluster(fs);
    if (!cl) return -2;

    /* Zero the cluster */
    static UINT8 buf[32 * 1024];
    if (fs->cluster_size > sizeof(buf)) return -3;
    for (UINT32 i = 0; i < fs->cluster_size; i++) buf[i] = 0;

    /* "." entry */
    UINT8 *dot = buf;
    for (int i = 0; i < 11; i++) dot[i] = ' ';
    dot[0] = '.'; dot[11] = 0x10;
    *(UINT16 *)(dot+20) = (UINT16)(cl >> 16);
    *(UINT16 *)(dot+26) = (UINT16)(cl & 0xFFFF);

     
    UINT8 *dotdot = buf + 32;
    for (int i = 0; i < 11; i++) dotdot[i] = ' ';
    dotdot[0] = '.'; dotdot[1] = '.'; dotdot[11] = 0x10;
     
    *(UINT16 *)(dotdot+20) = 0;
    *(UINT16 *)(dotdot+26) = 2;

    if (write_cluster(fs, cl, buf) != 0) return -4;

    /* Directory entry in parent */
    UINT32 slot_lba, slot_off;
    if (find_free_slot(fs, dir_cluster, &slot_lba, &slot_off) != 0) return -5;

    static UINT8 sec[512];
    if (read_sector(fs, slot_lba, sec) != 0) return -6;

    UINT8 *de = sec + slot_off;
    for (int i = 0; i < 11; i++) de[i] = shortname[i];
    de[11] = 0x10;   /* ATTR_DIRECTORY */
    de[12] = 0;
    de[13] = 0;
    *(UINT16 *)(de+14) = 0;
    *(UINT16 *)(de+16) = 0;
    *(UINT16 *)(de+18) = 0;
    *(UINT16 *)(de+20) = (UINT16)(cl >> 16);
    *(UINT16 *)(de+22) = 0;
    *(UINT16 *)(de+24) = 0;
    *(UINT16 *)(de+26) = (UINT16)(cl & 0xFFFF);
    *(UINT32 *)(de+28) = 0;

    if (write_sector(fs, slot_lba, sec) != 0) return -7;
    return 0;
}
