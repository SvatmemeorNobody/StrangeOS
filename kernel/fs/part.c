#include "part.h"
#include "fat32.h"
#include "sfs.h"

 

 

 
static const UINT8 kEspGuid[16] = {
    0x28,0x73,0x2A,0xC1, 0x1F,0xF8, 0xD2,0x11,
    0xBA,0x4B, 0x00,0xA0,0xC9,0x3E,0xC9,0x3B
};
 
static const UINT8 kDataGuid[16] = {
    0xA2,0xA0,0xD0,0xEB, 0xE5,0xB9, 0x33,0x44,
    0x87,0xC0, 0x68,0xB6,0xB7,0x26,0x99,0xC7
};

static int guid_eq(const UINT8 *a, const UINT8 *b) {
    for (int i = 0; i < 16; i++) if (a[i] != b[i]) return 0;
    return 1;
}

/* GPT names are UTF-16LE. Copy the printable-ASCII half and stop at the first
 * NUL or non-ASCII code unit rather than emitting mojibake into the boot log --
 * a label made of replacement characters is worse than no label, because it
 * looks like a name. */
 
static void copy_gpt_label(char *dst, int dstsz, const UINT8 *src) {
    int o = 0;
    for (int i = 0; i < 36 && o < dstsz - 1; i++) {
        UINT16 c = (UINT16)(src[i * 2] | (src[i * 2 + 1] << 8));
        if (c == 0) break;
        if (c < 0x20 || c > 0x7E) { dst[o++] = '?'; continue; }
        dst[o++] = (char)c;
    }
    dst[o] = 0;
}

static int mem_eq(const UINT8 *b, const char *s, int n) {
    for (int i = 0; i < n; i++) if (b[i] != (UINT8)s[i]) return 0;
    return 1;
}

 
static void probe_fs(AtaDevice *dev, PartInfo *p) {
    UINT8 b[512];
    p->fs = PART_FS_NONE;
    p->has_fs = p->is_fat32 = 0;
    if (p->first_lba == 0) return;
    if (ata_read(dev, p->first_lba, 1, b) != 0) return;

     
    if (*(const UINT32 *)(b + 0x00) == SFS_MAGIC0 &&
        *(const UINT32 *)(b + 0x04) == SFS_MAGIC1 &&
        *(const UINT32 *)(b + 0x08) == SFS_VERSION &&
        *(const UINT32 *)(b + 0x0C) == SFS_BLOCK) {
        p->fs = PART_FS_SFS; p->has_fs = 1; return;
    }

    if (b[510] == 0x55 && b[511] == 0xAA) {
         
        if (mem_eq(b + 3, "EXFAT   ", 8)) {
            p->fs = PART_FS_EXFAT; p->has_fs = 1; return;
        }
        if (mem_eq(b + 3, "NTFS    ", 8)) {
            p->fs = PART_FS_NTFS; p->has_fs = 1; return;
        }

        UINT16 bps = *(const UINT16 *)(b + 0x0B);
        UINT8  spc = *(const UINT8  *)(b + 0x0D);
        if ((bps == 512 || bps == 1024 || bps == 2048 || bps == 4096) &&
            spc != 0 && (spc & (spc - 1)) == 0) {
            UINT64 root_ent  = *(const UINT16 *)(b + 0x11);
            UINT64 tot16     = *(const UINT16 *)(b + 0x13);
            UINT64 fatsz16   = *(const UINT16 *)(b + 0x16);
            UINT64 reserved  = *(const UINT16 *)(b + 0x0E);
            UINT64 nfats     = *(const UINT8  *)(b + 0x10);
            UINT64 tot32     = *(const UINT32 *)(b + 0x20);
            UINT64 fatsz32   = *(const UINT32 *)(b + 0x24);
            UINT64 tot       = tot16 ? tot16 : tot32;
            UINT64 fatsz     = fatsz16 ? fatsz16 : fatsz32;
            UINT64 root_sec  = (root_ent * 32 + bps - 1) / bps;
            UINT64 overhead  = reserved + nfats * fatsz + root_sec;
            UINT64 clusters  = (tot && tot > overhead && fatsz)
                                 ? (tot - overhead) / spc : 0;

             
            if (clusters) {
                p->has_fs = 1;
                p->fs = clusters < 4085  ? PART_FS_FAT12
                      : clusters < 65525 ? PART_FS_FAT16
                      :                   PART_FS_FAT32;
                p->is_fat32 = (p->fs == PART_FS_FAT32);
                return;
            }
        }
        p->fs = PART_FS_UNKNOWN; p->has_fs = 1; return;
    }

     
    if (ata_read(dev, p->first_lba + 2, 1, b) == 0 &&
        *(const UINT16 *)(b + 56) == 0xEF53) {
        UINT32 compat   = *(const UINT32 *)(b + 92);
        UINT32 incompat = *(const UINT32 *)(b + 96);
        p->has_fs = 1;
        p->fs = (incompat & 0x000002C0) ? PART_FS_EXT4   /* extents|64bit|flex_bg */
              : (compat   & 0x00000004) ? PART_FS_EXT3   /* has_journal            */
              :                           PART_FS_EXT2;
        return;
    }

     
    if (ata_read(dev, p->first_lba + 64, 1, b) == 0 &&
        b[0] == 1 && mem_eq(b + 1, "CD001", 5)) {
        p->fs = PART_FS_ISO9660; p->has_fs = 1; return;
    }
}

static void finish(PartInfo *p, AtaDevice *dev, UINT32 first, UINT32 count) {
    p->first_lba = first;
    p->sectors   = count;
    p->bytes     = (UINT64)count * 512ULL;
    probe_fs(dev, p);
}

const char *part_scheme_name(UINT8 scheme) {
    switch (scheme) {
    case PART_SCHEME_MBR: return "mbr";
    case PART_SCHEME_GPT: return "gpt";
    default:              return "none";
    }
}

const char *part_fs_name(UINT8 fs) {
    switch (fs) {
    case PART_FS_NONE:    return "none";
    case PART_FS_FAT12:   return "fat12";
    case PART_FS_FAT16:   return "fat16";
    case PART_FS_FAT32:   return "fat32";
    case PART_FS_EXFAT:   return "exfat";
    case PART_FS_NTFS:    return "ntfs";
    case PART_FS_EXT2:    return "ext2";
    case PART_FS_EXT3:    return "ext3";
    case PART_FS_EXT4:    return "ext4";
    case PART_FS_ISO9660: return "iso9660";
    case PART_FS_SFS:     return "sfs";
    default:              return "unknown";
    }
}

/* ---- GPT ---- */
static int scan_gpt(AtaDevice *dev, PartInfo *out, int max, int n) {
    UINT8 hdr[512];
    if (ata_read(dev, 1, 1, hdr) != 0) return n;
    if (hdr[0] != 'E' || hdr[1] != 'F' || hdr[2] != 'I' || hdr[3] != ' ') return n;

    UINT64 ent_lba  = *(UINT64 *)(hdr + 0x48);
    UINT32 ent_size = *(UINT32 *)(hdr + 0x54);
    UINT32 num_ent  = *(UINT32 *)(hdr + 0x50);
    if (ent_size < 128 || ent_size > 4096) return n;
    if (num_ent == 0 || num_ent > 512) return n;

     
    UINT8 sec[512];
    for (UINT32 i = 0; i < num_ent && n < max; i++) {
        UINT32 off = i * ent_size;
        if (off / 512 != (off + ent_size - 1) / 512) continue;  /* straddles */
        if (ata_read(dev, (UINT32)(ent_lba + off / 512), 1, sec) != 0) continue;
        const UINT8 *e = sec + (off % 512);

        UINT8 type[16];
        for (int t = 0; t < 16; t++) type[t] = e[t];
        int allzero = 1;
        for (int t = 0; t < 16; t++) if (type[t]) { allzero = 0; break; }
        if (allzero) continue;                       /* unused slot */

        UINT64 first = *(UINT64 *)(e + 0x20);
        UINT64 last  = *(UINT64 *)(e + 0x28);
        if (first == 0 || last < first) continue;
        if (last - first + 1 > 0xFFFFFFFFULL) continue;

        PartInfo *p = &out[n++];
        for (int k = 0; k < (int)sizeof(*p); k++) ((UINT8 *)p)[k] = 0;
        p->scheme = PART_SCHEME_GPT;
        p->is_esp = guid_eq(type, kEspGuid);
        p->type   = guid_eq(type, kDataGuid) ? 0x0C : 0x00;
        copy_gpt_label(p->label, (int)sizeof(p->label), e + 0x38);
        finish(p, dev, (UINT32)first, (UINT32)(last - first + 1));
    }
    return n;
}

/* ---- whole disk ---- */
int part_scan(AtaDevice *dev, PartInfo *out, int max) {
    if (!dev || !out || max < 1) return -1;
    for (int i = 0; i < max; i++) ((UINT8 *)&out[i])[0] = 0;
    int n = 0;

     
    UINT8 mbr[512];
    if (ata_read(dev, 0, 1, mbr) != 0) return -2;
    if (mbr[510] != 0x55 || mbr[511] != 0xAA) {
        PartInfo *p = &out[0];
        for (int k = 0; k < (int)sizeof(*p); k++) ((UINT8 *)p)[k] = 0;
        p->scheme = PART_SCHEME_NONE;
        finish(p, dev, 0, (UINT32)(dev->sectors > 0xFFFFFFFFULL
                                  ? 0xFFFFFFFFULL : dev->sectors));
        return 1;
    }

    for (int i = 0; i < 4 && n < max; i++) {
        const UINT8 *e = mbr + 0x1BE + i * 16;
        UINT8 type = e[4];
        if (type == 0) continue;

         
        if (type == 0xEE) {
            n = scan_gpt(dev, out, max, n);
            if (n > 0) return n;
            continue;
        }

        PartInfo *p = &out[n++];
        for (int k = 0; k < (int)sizeof(*p); k++) ((UINT8 *)p)[k] = 0;
        p->scheme = PART_SCHEME_MBR;
        p->type   = type;
        p->is_esp = (type == 0xEF);
        finish(p, dev, *(UINT32 *)(e + 8), *(UINT32 *)(e + 12));
    }
    return n;
}
