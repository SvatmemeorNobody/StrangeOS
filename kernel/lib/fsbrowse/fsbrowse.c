#include "fsbrowse.h"

int fsb_ieq(const char *a, const char *b) {
    for (;;) {
        unsigned char ca = (unsigned char)*a++, cb = (unsigned char)*b++;
        if (ca >= 'a' && ca <= 'z') ca = (UINT8)(ca - 'a' + 'A');
        if (cb >= 'a' && cb <= 'z') cb = (UINT8)(cb - 'a' + 'A');
        if (ca != cb) return 0;
        if (!ca) return 1;
    }
}

void fsb_upper(char *s) {
    for (; *s; s++) if (*s >= 'a' && *s <= 'z') *s = (char)(*s - 'a' + 'A');
}

int fsb_is_dir(const Fat32Entry *e) { return (e->attr & 0x10) != 0; }

int fsb_hidden(const Fat32Entry *e) {
    if (e->attr & 0x08) return 1;          /* volume label */
    if (e->name[0] == '.') return 1;       /* our own .TRASH and dotfiles */
    return 0;
}

static void fsb_cpy(char *dst, int max, const char *src) {
    int i = 0;
    if (max <= 0) return;
    for (; src[i] && i < max - 1; i++) dst[i] = src[i];
    dst[i] = 0;
}

static int fsb_less(Fat32Entry *a, Fat32Entry *b){
    int da = (a->attr & 0x10) ? 1 : 0;
    int db = (b->attr & 0x10) ? 1 : 0;
    if(da!=db) return da>db; /* dirs first */
    const char *sa=a->name, *sb=b->name;
    while(*sa && *sb){
        char ca=*sa, cb=*sb;
        if(ca>='A'&&ca<='Z') ca=(char)(ca-'A'+'a');
        if(cb>='A'&&cb<='Z') cb=(char)(cb-'A'+'a');
        if(ca!=cb) return (unsigned char)ca < (unsigned char)cb;
        sa++; sb++;
    }
    return *sa==0 && *sb!=0;
}

int fsb_list(Fat32 *fs, UINT32 dir, Fat32Entry *out, int max) {
    if (!fs || !out || max <= 0) return 0;
    int raw = fat32_list(fs, dir, out, max);
    if (raw < 0) return 0;
     
    int n = 0;
    for (int i = 0; i < raw && n < max; i++)
        if (!fsb_hidden(&out[i])) out[n++] = out[i];
    /* stable-ish insertion sort: dirs first, then name */
    for(int i=1;i<n;i++){
        Fat32Entry key = out[i]; int j=i-1;
        while(j>=0 && fsb_less(&key, &out[j])){ out[j+1]=out[j]; j--; }
        out[j+1]=key;
    }
    return n;
}

 
static Fat32Entry g_find_scratch[64];

int fsb_find(Fat32 *fs, UINT32 dir, const char *name, Fat32Entry *out) {
    Fat32Entry *tmp = g_find_scratch;
    int n = fat32_list(fs, dir, tmp, 64);
    if (n < 0) return -1;
    for (int i = 0; i < n; i++) {
        if (tmp[i].attr & 0x08) continue;
        if (fsb_ieq(tmp[i].name, name)) { if (out) *out = tmp[i]; return 0; }
    }
    return -1;
}

int fsb_resolve(Fat32 *fs, const char *path,
                UINT32 *dir, char *leaf, int leaf_max,
                char *dircase, int dircase_max) {
    *dir = FSB_ROOT;
    fsb_cpy(leaf, leaf_max, "");
    if (dircase && dircase_max > 0) fsb_cpy(dircase, dircase_max, "");

    if (!path) return 0;

    for (const char *s = path; ; ) {
        while (*s == '/') s++;
        if (!*s) return 0;

        const char *e = s;
        while (*e && *e != '/') e++;
        int seg = (int)(e - s);
        if (seg == 0) return 0;
        if (seg >= FAT32_NAME_MAX) return -1;

        char name[FAT32_NAME_MAX];
        for (int i = 0; i < seg; i++) name[i] = s[i];
        name[seg] = 0;

        if (*e == 0) {                       /* last segment: the leaf */
            fsb_cpy(leaf, leaf_max, name);
            return 0;
        }

         
        static Fat32Entry ent[64];       /* see g_find_scratch for why */
        int n = fsb_list(fs, *dir, ent, 64);
        if (n <= 0) return -1;
        int found = 0;
        for (int i = 0; i < n; i++) {
            if (!fsb_is_dir(&ent[i])) continue;
            if (!fsb_ieq(ent[i].name, name)) continue;
            *dir = ent[i].first_cluster;
            found = 1;
            break;
        }
        if (!found) return -1;

         
        if (dircase && dircase_max > 0) {
            int len = 0;
            for (; dircase[len]; len++) ;
            if (len < dircase_max - 2) {
                if (len) dircase[len++] = '/';
                for (const char *t = name; *t && len < dircase_max - 1; t++)
                    dircase[len++] = *t;
                dircase[len] = 0;
            }
        }
        s = e;
    }
}

void fsb_join(char *dst, int max, const char *dircase, const char *leaf) {
    if (!dst || max <= 0) return;
    dst[0] = 0;
    if (dircase && dircase[0]) {
        fsb_cpy(dst, max, dircase);
        int len = 0;
        for (; dst[len]; len++) ;
        if (len < max - 2) dst[len++] = '/';
        dst[len] = 0;
    }
    if (leaf && leaf[0]) {
        int len = 0;
        for (; dst[len]; len++) ;
        for (const char *t = leaf; *t && len < max - 1; t++) dst[len++] = *t;
        dst[len] = 0;
    }
}

void fsb_parent(const char *path, char *dst, int max) {
    if (!dst || max <= 0) return;
    dst[0] = 0;
    if (!path || !path[0]) return;

     
    int len = 0;
    for (; path[len]; len++) ;
    while (len > 0 && path[len - 1] == '/') len--;

    while (len > 0 && path[len - 1] != '/') len--;   /* now at a separator */
    while (len > 1 && path[len - 1] == '/') len--;  /* drop the separator too */
    if (len > max - 1) len = max - 1;
    for (int i = 0; i < len; i++) dst[i] = path[i];
    dst[len] = 0;
}

 

 
#define FSB_TRASH "TRASHBIN"

 
static int fsb_slurp(Fat32 *fs, const Fat32Entry *e, void *buf, UINTN cap) {
    if (e->size > cap) return -1;
    UINTN got = 0;
    if (fat32_read_file(fs, e->first_cluster, e->size, buf, cap, &got) != 0)
        return -1;
    if (got != e->size) return -1;
    return (int)got;
}

 
static void fsb_unique_trash_name(Fat32 *fs, UINT32 trash_dir, char *dst, int max,
                                 const char *leaf) {
    char base[FAT32_NAME_MAX];
    int i = 0;
    for (; leaf[i] && i < FAT32_NAME_MAX - 1; i++) base[i] = leaf[i];
    base[i] = 0;

    char dir[FAT32_NAME_MAX];
    int n = 0;
    for (; base[n] && base[n] != '.' && n < FAT32_NAME_MAX - 1; n++) dir[n] = base[n];
    dir[n] = 0;

    for (int attempt = 0; attempt < 100; attempt++) {
        char cand[FAT32_NAME_MAX];
        if (attempt == 0) {
            int k = 0;
            for (const char *t = base; *t && k < FAT32_NAME_MAX - 1; t++) cand[k++] = *t;
            cand[k] = 0;
        } else {
            /* dir-N.EXT */
            int k = 0;
            for (const char *t = dir; *t && k < FAT32_NAME_MAX - 1; t++) cand[k++] = *t;
            int m = 0, v = attempt;
            char rev[12];
            do { rev[m++] = (char)('0' + v % 10); v /= 10; } while (v);
            while (m > 0 && k < FAT32_NAME_MAX - 6) cand[k++] = rev[--m];
            if (k < FAT32_NAME_MAX - 1) cand[k++] = '.';
            const char *dot = 0;
            for (const char *t = base; *t; t++) if (*t == '.') dot = t;
            if (dot) for (const char *t = dot + 1; *t && k < FAT32_NAME_MAX - 1; t++) cand[k++] = *t;
            cand[k] = 0;
        }
        Fat32Entry probe;
         
        if (fsb_find(fs, trash_dir, cand, &probe) != 0) {
            fsb_cpy(dst, max, cand);
            return;
        }
    }
    fsb_cpy(dst, max, "TRASHED.TXT");
}

int fsb_trash(Fat32 *fs, const char *path, char *trashname, int trashname_max) {
    if (!fs || !path) return -1;

    UINT32 dir = FSB_ROOT;
    char leaf[FAT32_NAME_MAX], dircase[FSB_PATH_MAX];
    if (fsb_resolve(fs, path, &dir, leaf, sizeof(leaf),
                    dircase, sizeof(dircase)) != 0)
        return -1;
    if (!leaf[0]) return -1;

    Fat32Entry e;
    if (fsb_find(fs, dir, leaf, &e) != 0) return -1;
    if (fsb_is_dir(&e)) return -1;          /* not trashing directories yet */

     
    Fat32Entry probe;
    if (fsb_find(fs, dir, FSB_TRASH, &probe) != 0) {
        if (fat32_mkdir(fs, dir, FSB_TRASH) != 0) return -1;
        if (fsb_find(fs, dir, FSB_TRASH, &probe) != 0) return -1;
    }
    if (!fsb_is_dir(&probe)) return -1;

     
    static UINT8 buf[192 * 1024];
    int n = fsb_slurp(fs, &e, buf, sizeof(buf));
    if (n < 0) return -1;

    char tname[FAT32_NAME_MAX];
    fsb_unique_trash_name(fs, probe.first_cluster, tname, sizeof(tname), e.name);

    if (fat32_write_file(fs, probe.first_cluster, tname, buf, (UINT32)n) != 0)
        return -1;

     
    if (fat32_delete(fs, dir, leaf) != 0) return -1;

    if (trashname && trashname_max > 0) fsb_cpy(trashname, trashname_max, tname);
    return 0;
}