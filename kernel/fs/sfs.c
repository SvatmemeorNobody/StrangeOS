#include "sfs.h"
#include "../lib/console/fbcon.h"

 

Sfs g_sfs;
int g_sfs_mounted;

static UINT8 g_blk[SFS_BLOCK];      /* scratch 1 (rule 3) */
static UINT8 g_blk2[SFS_BLOCK];      

 
static UINT8 g_dirblk[SFS_BLOCK];

 

static UINT32 rd32(const UINT8 *p) {
    return (UINT32)p[0] | ((UINT32)p[1] << 8) | ((UINT32)p[2] << 16) |
           ((UINT32)p[3] << 24);
}
static UINT64 rd64(const UINT8 *p) {
    return (UINT64)rd32(p) | ((UINT64)rd32(p + 4) << 32);
}
static void wr32(UINT8 *p, UINT32 v) {
    p[0] = (UINT8)v; p[1] = (UINT8)(v >> 8);
    p[2] = (UINT8)(v >> 16); p[3] = (UINT8)(v >> 24);
}
static void wr64(UINT8 *p, UINT64 v) { wr32(p, (UINT32)v);
                                       wr32(p + 4, (UINT32)(v >> 32)); }

static void mem_zero(void *p, UINTN n) {
    UINT8 *d = (UINT8 *)p;
    for (UINTN i = 0; i < n; i++) d[i] = 0;
}

 

static int blk_read(Sfs *fs, UINT32 blk, void *buf) {
    if (blk == 0 || blk >= fs->sb.total_blocks) return -1;
    return ata_read(fs->dev, fs->lba + blk * SFS_SPB, SFS_SPB, buf);
}
static int blk_write(Sfs *fs, UINT32 blk, const void *buf) {
    if (blk == 0 || blk >= fs->sb.total_blocks) return -1;
    fs->dirty = 1;
    return ata_write(fs->dev, fs->lba + blk * SFS_SPB, SFS_SPB, buf);
}
static int blk_zero(Sfs *fs, UINT32 blk) {
    mem_zero(g_blk, SFS_BLOCK);
    return blk_write(fs, blk, g_blk);
}

 
static int sb_load(Sfs *fs) {
     
    mem_zero(g_blk, SFS_BLOCK);
    if (ata_read(fs->dev, fs->lba, SFS_SPB, g_blk) != 0) return -1;
    {
        const UINT8 *sp = g_blk;
        UINT8 *d = (UINT8 *)&fs->sb;
        for (UINTN i = 0; i < sizeof(SfsSuper); i++) d[i] = sp[i];
    }
    if (fs->sb.magic0 != SFS_MAGIC0 || fs->sb.magic1 != SFS_MAGIC1) return -2;
    if (fs->sb.version != SFS_VERSION) return -3;
    if (fs->sb.block_size != SFS_BLOCK) return -4;
    return 0;
}
static int sb_store(Sfs *fs) {
    mem_zero(g_blk, SFS_BLOCK);
    {
        const UINT8 *sp = (const UINT8 *)&fs->sb;
        for (UINTN i = 0; i < sizeof(SfsSuper); i++) g_blk[i] = sp[i];
    }
    fs->dirty = 1;
    return ata_write(fs->dev, fs->lba, SFS_SPB, g_blk);
}

 

 

static int bm_set(Sfs *fs, UINT64 blk, int on) {
    if (blk == 0 || blk >= fs->sb.total_blocks) return -1;
    UINT64 abs = fs->sb.bitmap_block + blk / 8;
    UINT64 bit = blk % 8;
    if (blk_read(fs, (UINT32)abs, g_blk) != 0) return -1;
    if (on) g_blk[bit / 8] |= (UINT8)(1u << (bit % 8));
    else    g_blk[bit / 8] &= (UINT8)~(1u << (bit % 8));
    return blk_write(fs, (UINT32)abs, g_blk);
}

 
static UINT64 bm_find_free(Sfs *fs, UINT64 from) {
    UINT64 blk = from < 2 ? 2 : from;
    while (blk < fs->sb.total_blocks) {
        UINT64 abs = fs->sb.bitmap_block + blk / 8;
        UINT64 lim = ((blk / 8) + 1) * 8;
        if (lim > fs->sb.total_blocks) lim = fs->sb.total_blocks;
        if (blk_read(fs, (UINT32)abs, g_blk) != 0) return 0;
        for (; blk < lim; blk++)
            if (!((g_blk[(blk % 8) / 8] >> (blk % 8)) & 1)) return blk;
    }
    return 0;
}

 

int sfs_inode_get(Sfs *fs, UINT64 ino, SfsInode *out) {
    if (!fs || !out || ino == 0 || ino >= fs->sb.inode_count)
        return -1;                       
    UINT64 first = fs->sb.inode_table_block + (ino * SFS_INODE_SIZE) / SFS_BLOCK;
    UINT32  off   = (UINT32)((ino * SFS_INODE_SIZE) % SFS_BLOCK);
    if (blk_read(fs, (UINT32)first, g_blk) != 0) return -1;
    const UINT8 *s = g_blk + off;
    UINT8 *d = (UINT8 *)out;
    for (UINTN i = 0; i < SFS_INODE_SIZE; i++) d[i] = s[i];
    return 0;
}

int sfs_inode_put(Sfs *fs, UINT64 ino, const SfsInode *in) {
    if (!fs || !in || ino == 0 || ino >= fs->sb.inode_count) return -1;
    UINT64 first = fs->sb.inode_table_block + (ino * SFS_INODE_SIZE) / SFS_BLOCK;
    UINT32  off   = (UINT32)((ino * SFS_INODE_SIZE) % SFS_BLOCK);
    if (blk_read(fs, (UINT32)first, g_blk) != 0) return -1;
    const UINT8 *s = (const UINT8 *)in;
    for (UINTN i = 0; i < SFS_INODE_SIZE; i++) g_blk[off + i] = s[i];
    return blk_write(fs, (UINT32)first, g_blk);
}

 
static UINT64 ino_alloc(Sfs *fs) {
    for (UINT64 i = fs->next_ino; i < fs->sb.inode_count; i++) {
        UINT64 first = fs->sb.inode_table_block + (i * SFS_INODE_SIZE) / SFS_BLOCK;
        if (blk_read(fs, (UINT32)first, g_blk) != 0) return 0;
        UINT32 off = (UINT32)((i * SFS_INODE_SIZE) % SFS_BLOCK);
        if ((g_blk[off] | (g_blk[off + 1] << 8)) == 0) {
            fs->next_ino = i + 1;
            fs->sb.free_inodes--;
            return i;
        }
    }
    return 0;
}

static int ino_free(Sfs *fs, UINT64 ino) {
    if (ino == 0 || ino >= fs->sb.inode_count) return -1;
    UINT64 first = fs->sb.inode_table_block + (ino * SFS_INODE_SIZE) / SFS_BLOCK;
    UINT32  off   = (UINT32)((ino * SFS_INODE_SIZE) % SFS_BLOCK);
    if (blk_read(fs, (UINT32)first, g_blk) != 0) return -1;
    for (UINTN i = 0; i < SFS_INODE_SIZE; i++) g_blk[off + i] = 0;
    if (blk_write(fs, (UINT32)first, g_blk) != 0) return -1;
    fs->sb.free_inodes++;
    return 0;
}

 

static int ind_get(Sfs *fs, UINT32 blk, UINT32 n, UINT32 *out) {
    if (blk == 0) { *out = 0; return 0; }
    if (blk_read(fs, blk, g_blk) != 0) return -1;
    *out = rd32(g_blk + n * 4);
    return 0;
}
static int ind_put(Sfs *fs, UINT32 blk, UINT32 n, UINT32 v) {
    if (blk_read(fs, blk, g_blk) != 0) return -1;
    wr32(g_blk + n * 4, v);
    return blk_write(fs, blk, g_blk);
}

static UINT32 blk_alloc(Sfs *fs) {
    UINT64 b = bm_find_free(fs, fs->sb.inode_table_block +
                               fs->sb.inode_table_blocks);
    if (b == 0) return 0;
    if (bm_set(fs, b, 1) != 0) return 0;
    blk_zero(fs, (UINT32)b);
    fs->sb.free_blocks--;
    return (UINT32)b;
}
static void blk_release(Sfs *fs, UINT32 b) {
    if (!b) return;
    bm_set(fs, b, 0);
    fs->sb.free_blocks++;
}

static int bmap_get(Sfs *fs, SfsInode *in, UINT64 n, UINT32 *out) {
    if (n < SFS_NDIRECT) { *out = in->direct[n]; return 0; }
    n -= SFS_NDIRECT;
    if (n < SFS_IND_SIZE) return ind_get(fs, in->indirect, (UINT32)n, out);
    n -= SFS_IND_SIZE;
    UINT32 l1 = (UINT32)(n / SFS_IND_SIZE), l0 = (UINT32)(n % SFS_IND_SIZE);
    UINT32 t;
    if (ind_get(fs, in->dindirect, l1, &t) != 0) return -1;
    return ind_get(fs, t, l0, out);
}

static int bmap_put(Sfs *fs, SfsInode *in, UINT64 n, UINT32 blk) {
    if (n < SFS_NDIRECT) { in->direct[n] = blk; return 0; }
    n -= SFS_NDIRECT;
    if (n < SFS_IND_SIZE) {
        if (in->indirect == 0) {
            UINT32 b = blk_alloc(fs);
            if (!b) return -1;
            in->indirect = b;
        }
        return ind_put(fs, in->indirect, (UINT32)n, blk);
    }
    n -= SFS_IND_SIZE;
    UINT32 l1 = (UINT32)(n / SFS_IND_SIZE), l0 = (UINT32)(n % SFS_IND_SIZE);
    UINT32 t;
    if (ind_get(fs, in->dindirect, l1, &t) != 0) return -1;
    if (!t) {
        t = blk_alloc(fs);
        if (!t) return -1;
        if (ind_put(fs, in->dindirect, l1, t) != 0) return -1;
    }
    return ind_put(fs, t, l0, blk);
}

 

int sfs_read(Sfs *fs, UINT64 ino, void *buf, UINT64 off, UINT64 len,
             UINT64 *got) {
    if (got) *got = 0;
    if (!fs || !buf) return -1;
    SfsInode in;
    if (sfs_inode_get(fs, ino, &in) != 0) return -1;
    if (off >= in.size) return 0;
    UINT8 *dst = (UINT8 *)buf;

    UINT64 end = off + len;
    if (end < off || end > in.size) end = in.size;      /* overflow-safe */

    for (UINT64 pos = off; pos < end; ) {
        UINT64 n    = pos / SFS_BLOCK;
        UINT64 room = SFS_BLOCK - (pos % SFS_BLOCK);
        UINT64 take = end - pos < room ? end - pos : room;
        UINT32 b;
        if (bmap_get(fs, &in, n, &b) != 0) return -1;
        if (!b) {
             
            for (UINT64 i = 0; i < take; i++) dst[pos - off + i] = 0;
        } else {
            if (blk_read(fs, b, g_blk) != 0) return -1;
            for (UINT64 i = 0; i < take; i++)
                dst[pos - off + i] = g_blk[(pos % SFS_BLOCK) + i];
        }
        pos += take;
    }
    if (got) *got = end - off;
    return 0;
}

int sfs_write(Sfs *fs, UINT64 ino, const void *buf, UINT64 off, UINT64 len) {
    if (!fs || (!buf && len)) return -1;
    SfsInode in;
    if (sfs_inode_get(fs, ino, &in) != 0) return -1;
    const UINT8 *src = (const UINT8 *)buf;

    UINT64 end = off + len;
    if (end < off) return -1;                       /* overflow */

    for (UINT64 pos = off; pos < end; ) {
        UINT64 n    = pos / SFS_BLOCK;
        UINT64 room = SFS_BLOCK - (pos % SFS_BLOCK);
        UINT64 take = end - pos < room ? end - pos : room;
        UINT32 b;
        if (bmap_get(fs, &in, n, &b) != 0) return -1;
        if (!b) {
             
            b = blk_alloc(fs);
            if (!b) return -2;                      /* full */
            if (bmap_put(fs, &in, n, b) != 0) return -1;
            in.blocks += SFS_SPB;
        }
        if (blk_read(fs, b, g_blk) != 0) return -1;
        for (UINT64 i = 0; i < take; i++)
            g_blk[(pos % SFS_BLOCK) + i] = src[pos - off + i];
        if (blk_write(fs, b, g_blk) != 0) return -1;
        pos += take;
    }
    if (end > in.size) in.size = end;
    return sfs_inode_put(fs, ino, &in);
}

 

static void ino_release_from(Sfs *fs, SfsInode *in, UINT64 keep) {
    UINT64 have = (in->size + SFS_BLOCK - 1) / SFS_BLOCK;
    for (UINT64 n = have; n > keep; ) {
        n--;
        UINT32 b;
        if (bmap_get(fs, in, n, &b) != 0) break;
        blk_release(fs, b);
        bmap_put(fs, in, n, 0);
        if (n < SFS_NDIRECT) in->blocks -= SFS_SPB;
    }
     
    if (in->indirect && keep <= SFS_NDIRECT) {
        blk_release(fs, in->indirect);
        in->indirect = 0;
    }
    if (in->dindirect && keep <= SFS_NDIRECT + SFS_IND_SIZE) {
        blk_release(fs, in->dindirect);
        in->dindirect = 0;
    }
}

int sfs_truncate(Sfs *fs, UINT64 ino, UINT64 size) {
    SfsInode in;
    if (sfs_inode_get(fs, ino, &in) != 0) return -1;
    if (size < in.size) ino_release_from(fs, &in,
                                         (size + SFS_BLOCK - 1) / SFS_BLOCK);
     
    in.size = size;
    return sfs_inode_put(fs, ino, &in);
}

 

static UINT32 dirent_bytes(UINT16 nlen) { return (UINT32)((12 + nlen + 3) & ~3u); }

 
static UINT16 name_len_of(const char *s) {
    UINT16 n = 0;
    while (s[n] && n < SFS_NAME_MAX) n++;
    return n;
}

 
static UINT64 dir_find(Sfs *fs, UINT64 dir, const char *name, UINT8 *type_out,
                       UINT64 *off_out) {
    if (!fs || !name) return 0;
    SfsInode in;
    if (sfs_inode_get(fs, dir, &in) != 0) return 0;
    if ((in.mode & SFS_IFMTYPE) != SFS_IFDIR) return 0;

    UINT64 base = 0;
    for (UINT64 n = 0; n * SFS_BLOCK < in.size; n++) {
        UINT32 b;
        if (bmap_get(fs, &in, n, &b) != 0 || !b) return 0;
        if (blk_read(fs, b, g_dirblk) != 0) return 0;

        UINT64 pos = 0;
         
        while (pos + 12 <= SFS_BLOCK && base + pos + 12 <= in.size) {
            UINT16 nlen = (UINT16)(g_dirblk[pos + 8] | (g_dirblk[pos + 9] << 8));
            if (nlen == 0) return 0;
            UINT32 ent = dirent_bytes(nlen);
            if (pos + ent > SFS_BLOCK) return 0;
            UINT64 ino = rd64(g_dirblk + pos);
            UINT8  typ = g_dirblk[pos + 10];

             
            {
                int match = 1;
                for (UINT16 i = 0; i < nlen; i++) {
                    char c = (char)g_dirblk[pos + 12 + i];
                    if (c == 0 || c != name[i]) { match = 0; break; }
                }
                if (match) {
                    if (type_out) *type_out = typ;
                    if (off_out) *off_out = base + pos;
                    return ino;
                }
            }
            pos += ent;
        }
        base += SFS_BLOCK;
    }
    return 0;
}

UINT64 sfs_lookup(Sfs *fs, UINT64 dir, const char *name) {
    return dir_find(fs, dir, name, 0, 0);
}

 
static int dir_append(Sfs *fs, UINT64 dir, UINT64 ino, const char *name,
                      UINT16 nlen, UINT8 type) {
    SfsInode in;
    if (sfs_inode_get(fs, dir, &in) != 0) return -1;
    UINT32 ent = dirent_bytes(nlen);
    if (ent > SFS_BLOCK) return -2;                  /* name too long */

     
    UINT64 n     = in.size / SFS_BLOCK;
    UINT64 pos   = in.size % SFS_BLOCK;
    if (pos + ent > SFS_BLOCK) { n++; pos = 0; }

    UINT32 b;
    if (bmap_get(fs, &in, n, &b) != 0 || !b) {
        b = blk_alloc(fs);
        if (!b) return -3;
        if (bmap_put(fs, &in, n, b) != 0) return -1;
        in.blocks += SFS_SPB;
    }
    if (blk_read(fs, b, g_blk) != 0) return -1;

    wr64(g_blk + pos, ino);
    wr32(g_blk + pos + 8, (UINT32)nlen | ((UINT32)type << 16));
    for (UINT16 i = 0; i < nlen; i++) g_blk[pos + 12 + i] = (UINT8)name[i];
    if (blk_write(fs, b, g_blk) != 0) return -1;

    in.size = n * SFS_BLOCK + pos + ent;
    return sfs_inode_put(fs, dir, &in);
}

 
static int dir_remove_at(Sfs *fs, UINT64 dir, UINT64 off, UINT32 len) {
    SfsInode in;
    if (sfs_inode_get(fs, dir, &in) != 0) return -1;

    UINT64 dst = off, src = off + len;
    while (src < in.size) {
        UINT64 dn = dst / SFS_BLOCK, sn = src / SFS_BLOCK;
        UINT32 db, sb;
        if (bmap_get(fs, &in, sn, &sb) != 0 || !sb) return -1;
        if (bmap_get(fs, &in, dn, &db) != 0 || !db) return -1;
        if (blk_read(fs, sb, g_blk2) != 0) return -1;
        if (blk_read(fs, db, g_blk) != 0) return -1;
        UINT64 room = SFS_BLOCK - (dst % SFS_BLOCK);
        UINT64 take = in.size - src < room ? in.size - src : room;
        for (UINT64 i = 0; i < take; i++)
            g_blk[(dst % SFS_BLOCK) + i] = g_blk2[(src % SFS_BLOCK) + i];
        if (blk_write(fs, db, g_blk) != 0) return -1;
        dst += take;
        src += take;
    }
    in.size -= len;
    return sfs_inode_put(fs, dir, &in);
}

int sfs_unlink_entry(Sfs *fs, UINT64 dir, const char *name) {
    UINT8  type = 0;
    UINT64 off = 0, ino;
    ino = dir_find(fs, dir, name, &type, &off);
    if (ino == 0) return -1;                         /* not found */
    if (name[0] == '.' && (name[1] == 0 || (name[1] == '.' && name[2] == 0)))
        return -2;                                   /* refuse . and .. */
    return dir_remove_at(fs, dir, off, dirent_bytes(name_len_of(name)));
}

int sfs_create(Sfs *fs, UINT64 dir, const char *name, int type, UINT32 mode,
               UINT64 *out_ino) {
    if (!fs || !name) return -1;
    UINT16 nlen = name_len_of(name);
    if (nlen == 0) return -1;
    if (dirent_bytes(nlen) > SFS_BLOCK) return -2;    /* name too long */
    if (dir_find(fs, dir, name, 0, 0) != 0) return -3;  /* exists */

    UINT64 ino = ino_alloc(fs);
    if (ino == 0) return -4;

    SfsInode in;
    mem_zero(&in, sizeof(in));
    in.mode   = (UINT16)((type == SFS_IFDIR ? SFS_IFDIR : SFS_IFREG) |
                         (mode & 0777));
    in.nlink  = 1;
    in.atime = in.mtime = in.ctime = fs->sb.last_mounted;

    if (sfs_inode_put(fs, ino, &in) != 0) return -5;

    if (type == SFS_IFDIR) {
         
        if (dir_append(fs, ino, ino, ".",  1, SFS_DT_DIR) != 0) return -6;
        if (dir_append(fs, ino, dir, "..", 2, SFS_DT_DIR) != 0) return -6;
    }
    if (dir_append(fs, dir, ino, name, nlen,
                   type == SFS_IFDIR ? SFS_DT_DIR : SFS_DT_REG) != 0)
        return -7;

    if (out_ino) *out_ino = ino;
    return 0;
}

int sfs_rename(Sfs *fs, UINT64 from_dir, const char *from,
               UINT64 to_dir, const char *to) {
    if (!fs || !from || !to) return -1;
    if (from[0] == '.' && (from[1] == 0 || (from[1] == '.' && from[2] == 0)))
        return -2;

    UINT8  type = 0;
    UINT64 off = 0, ino = dir_find(fs, from_dir, from, &type, &off);
    if (ino == 0) return -3;                         /* source is not there */

     
    if (dir_find(fs, to_dir, to, 0, 0) != 0) return -4;

    UINT16 nlen = name_len_of(to);
    if (nlen == 0 || dirent_bytes(nlen) > SFS_BLOCK) return -5;

     
    if (dir_append(fs, to_dir, ino, to, nlen, type) != 0) return -6;
    if (dir_remove_at(fs, from_dir, off, dirent_bytes(name_len_of(from))) != 0)
        return -7;
    return 0;
}

int sfs_list(Sfs *fs, UINT64 dir, SfsDirInfo *out, int max) {
    if (!fs || !out || max <= 0) return -1;
    SfsInode in;
    if (sfs_inode_get(fs, dir, &in) != 0) return -1;
    if ((in.mode & SFS_IFMTYPE) != SFS_IFDIR) return -2;

    int n = 0;
    UINT64 base = 0;
    for (UINT64 i = 0; i * SFS_BLOCK < in.size; i++) {
        UINT32 b;
        if (bmap_get(fs, &in, i, &b) != 0 || !b) break;
        if (blk_read(fs, b, g_dirblk) != 0) break;
        UINT64 pos = 0;
         
        while (pos + 12 <= SFS_BLOCK && base + pos + 12 <= in.size && n < max) {
            UINT16 nlen = (UINT16)(g_dirblk[pos + 8] | (g_dirblk[pos + 9] << 8));
            if (nlen == 0) goto done;
            UINT32 ent = dirent_bytes(nlen);
            if (pos + ent > SFS_BLOCK) goto done;
            UINT16 copy = nlen;
            if (copy > SFS_NAME_MAX) copy = SFS_NAME_MAX;
            for (UINT16 k = 0; k < copy; k++)
                out[n].name[k] = (char)g_dirblk[pos + 12 + k];
            out[n].name[copy] = 0;
            out[n].ino  = rd64(g_dirblk + pos);
            out[n].type = g_dirblk[pos + 10];
             
            SfsInode f;
            out[n].size = (sfs_inode_get(fs, out[n].ino, &f) == 0) ? f.size : 0;
            n++;
            pos += ent;
        }
        base += SFS_BLOCK;
    }
done:
    return n;
}

int sfs_copy_file(Sfs *fs, UINT64 from_ino, UINT64 to_dir, const char *to_name,
                  UINT64 *out_ino) {
    if (!fs || !to_name) return -1;
    SfsInode src;
    if (sfs_inode_get(fs, from_ino, &src) != 0) return -1;

    UINT64 dst;
    if (sfs_create(fs, to_dir, to_name, SFS_IFREG,
                   src.mode & 0777, &dst) != 0) return -2;

     
    static UINT8 buf[SFS_BLOCK];
    UINT64 off = 0;
    while (off < src.size) {
        UINT64 got = 0;
        if (sfs_read(fs, from_ino, buf, off, SFS_BLOCK, &got) != 0) return -3;
        if (!got) break;
        if (sfs_write(fs, dst, buf, off, got) != 0) return -4;
        off += got;
    }
    if (out_ino) *out_ino = dst;
    return 0;
}

 

static int ino_empty(Sfs *fs, UINT64 ino) {
    SfsInode in;
    if (sfs_inode_get(fs, ino, &in) != 0) return -1;
    ino_release_from(fs, &in, 0);
    return sfs_inode_put(fs, ino, &in);
}

int sfs_unlink(Sfs *fs, UINT64 dir, const char *name) {
    if (!fs || !name) return -1;
    if (name[0] == '.' && (name[1] == 0 || (name[1] == '.' && name[2] == 0)))
        return -2;
    UINT64 ino = dir_find(fs, dir, name, 0, 0);
    if (ino == 0) return -3;

     
    SfsInode in;
    if (sfs_inode_get(fs, ino, &in) == 0 && in.nlink > 1) {
        in.nlink--;
        sfs_inode_put(fs, ino, &in);
        return sfs_unlink_entry(fs, dir, name);
    }
    if (ino_empty(fs, ino) != 0) return -4;
    if (sfs_unlink_entry(fs, dir, name) != 0) return -4;
    ino_free(fs, ino);
    return 0;
}
 

static void now_secs(UINT32 *out) {
     
    *out = 0;
    extern void rtc_epoch(UINT32 *out);
    rtc_epoch(out);
}

int sfs_format(AtaDevice *dev, UINT32 lba, UINT64 sectors) {
    if (!dev) return -1;
    if (sectors < 64) return -2;               /* too small to be useful */

    Sfs fs;
    mem_zero(&fs, sizeof(fs));
    fs.dev = dev;
    fs.lba = lba;

    UINT64 total = sectors / SFS_SPB;         /* sectors -> blocks, floor */
    fs.sb.total_blocks  = total;
    fs.sb.total_sectors = sectors;
    fs.sb.block_size    = SFS_BLOCK;
    fs.sb.version       = SFS_VERSION;
    fs.sb.magic0        = SFS_MAGIC0;
    fs.sb.magic1        = SFS_MAGIC1;

     
    UINT64 bm_blocks = (total / 8 + SFS_BLOCK - 1) / SFS_BLOCK;
    if (bm_blocks < 1) bm_blocks = 1;
    UINT64 inode_count = 1024;
    UINT64 it_blocks = (inode_count * SFS_INODE_SIZE + SFS_BLOCK - 1) / SFS_BLOCK;

    fs.sb.bitmap_block       = 1;
    fs.sb.bitmap_blocks      = bm_blocks;
    fs.sb.inode_table_block  = 1 + (UINT32)bm_blocks;
    fs.sb.inode_table_blocks = it_blocks;
    fs.sb.inode_count        = inode_count;

    UINT64 meta_end = 1 + bm_blocks + it_blocks;
    if (total <= meta_end + 4) return -3;

    now_secs((UINT32 *)&fs.sb.serial);
    fs.sb.serial = (fs.sb.serial << 32) | (lba ^ 0x5A5A5A5Au);
    fs.sb.free_blocks  = total - meta_end;
    fs.sb.free_inodes  = inode_count - SFS_FIRST_INO;
    fs.sb.mount_count  = 0;
    fs.sb.state        = 0;
    fs.next_ino        = SFS_FIRST_INO;

     
    if (sb_store(&fs) != 0) return -4;

    UINT64 nbits = total;
    for (UINT64 blk = 0; blk < bm_blocks; blk++) {
        mem_zero(g_blk, SFS_BLOCK);
        UINT64 first_bit = blk * SFS_BLOCK * 8;
        for (UINT64 i = 0; i < SFS_BLOCK * 8; i++) {
            UINT64 bit = first_bit + i;
            if (bit >= nbits) break;
            int used = (bit < meta_end) ? 1 : 0;
            if (used) g_blk[i / 8] |= (UINT8)(1u << (i % 8));
        }
        if (blk_write(&fs, (UINT32)(fs.sb.bitmap_block + blk), g_blk) != 0)
            return -5;
    }

     
    for (UINT64 blk = 0; blk < it_blocks; blk++) {
        mem_zero(g_blk, SFS_BLOCK);
        if (blk_write(&fs, (UINT32)(fs.sb.inode_table_block + blk), g_blk) != 0)
            return -6;
    }
    SfsInode root;
    mem_zero(&root, sizeof(root));
    root.mode  = (UINT16)(SFS_IFDIR | 0755);
    root.nlink = 2;                     
    root.atime = root.mtime = root.ctime = (UINT32)fs.sb.serial;
    if (sfs_inode_put(&fs, SFS_ROOT_INO, &root) != 0) return -7;

    fs.dirty = 1;
    return sb_store(&fs);
}

 

int sfs_mount(AtaDevice *dev, UINT32 lba) {
    if (!dev) return -1;
    Sfs fs;
    mem_zero(&fs, sizeof(fs));
    fs.dev = dev;
    fs.lba = lba;

    int rc = sb_load(&fs);
    if (rc != 0) return rc;

    if (fs.sb.state == 1) {
         
        fbcon_dbg("sfs: WARNING volume was not unmounted cleanly\n");
    }
    fs.sb.mount_count++;
    now_secs((UINT32 *)&fs.sb.last_mounted);
    fs.sb.state = 1;
    if (sb_store(&fs) != 0) return -8;

    fs.next_ino = SFS_FIRST_INO;
    fs.dirty = 0;
    g_sfs = fs;
    g_sfs_mounted = 1;
    return 0;
}

int sfs_umount(void) {
    if (!g_sfs_mounted) return -1;
    g_sfs.sb.state = 0;
    sb_store(&g_sfs);
    g_sfs_mounted = 0;
    return 0;
}
