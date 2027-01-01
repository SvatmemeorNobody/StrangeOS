#include "installer.h"
#include "../../lib/fsbrowse/fsbrowse.h"
#include "../../lib/rtc/rtc.h"
#include "../../mem/heap.h"
#include "../../lib/console/fbcon.h"
#include "installer_gui.h"
#include "../../hw/kbd.h"

 

int installer_mount_esp(Fat32 *fs, AtaDevice *dev) {
    if (ata_count() == 0) return -1;

    static PartInfo pi[PART_MAX];
    int pn = part_scan(dev, pi, PART_MAX);
    for (int i = 0; i < pn; i++) {
        if (pi[i].is_esp) {
            if (fat32_mount_at(fs, dev, pi[i].first_lba) == 0) return 0;
        }
    }
     
    return -2;
}

static int read_record_text(char *buf, int bufsz) {
    static Fat32 esp;
    int me = installer_mount_esp(&esp, ata_get(0));
    if (me != 0) return -1;

     
    static Fat32Entry e;
    if (fsb_find(&esp, esp.root_cluster, INSTALL_REC_NAME, &e) != 0) return -1;
    if (e.size == 0 || e.size > 200) return -1;      /* sanity, not trust */

    UINTN got = 0;
    int rrc = fat32_read_file(&esp, e.first_cluster, e.size, buf,
                              (UINTN)(bufsz - 1), &got);
    if (rrc != 0) return -1;
    buf[got] = 0;
    return 0;
}

int installer_record_exists(void) {
    if (ata_count() == 0) return 0;
    static Fat32 esp;
    if (installer_mount_esp(&esp, ata_get(0)) != 0) return 0;
    static Fat32Entry e;
    return fsb_find(&esp, esp.root_cluster, INSTALL_REC_NAME, &e) == 0;
}

 
static UINT32 dec_u32(const char *s) {
    UINT32 v = 0;
    for (; *s >= '0' && *s <= '9'; s++) {
        if (v > 0xFFFFFFFFULL / 10) return 0;
        v = v * 10 + (UINT32)(*s - '0');
    }
    return v;
}

int installer_read_record(UINT32 *out_lba, char *scheme, int *out_cleared) {
    *out_lba = 0; scheme[0] = 0; scheme[1] = 0; *out_cleared = 0;

    char buf[256];
    if (read_record_text(buf, sizeof(buf)) != 0) return -1;

     
    for (char *line = buf; *line; ) {
        char *nl = line;
        while (*nl && *nl != '\n') nl++;

        char k[32], v[64];
        int ki = 0, vi = 0;
        for (char *p = line; p < nl && *p != '='; p++)
            if (ki < (int)sizeof(k) - 1) k[ki++] = *p;
        k[ki] = 0;
        for (char *p = line + ki + 1; p < nl; p++)
            if (vi < (int)sizeof(v) - 1) v[vi++] = *p;
        v[vi] = 0;

        if      (!__builtin_strcmp(k, "root_lba")) *out_lba = dec_u32(v);
        else if (!__builtin_strcmp(k, "root_scheme")) {
            int j = 0;
            for (; v[j] && j < 6; j++) scheme[j] = (char)(v[j] | 0x20);
            scheme[j] = 0;
        }
        else if (!__builtin_strcmp(k, "cleared")) *out_cleared = (v[0] == 'y');

        line = *nl ? nl + 1 : nl;
    }
    return 0;
}

 
static int rec_put(char *buf, int n, int bufsz, const char *k, const char *v) {
    for (const char *p = k; *p; p++) if (n < bufsz - 1) buf[n++] = *p;
    if (n < bufsz - 1) buf[n++] = '=';
    for (const char *p = v; *p; p++) if (n < bufsz - 1) buf[n++] = *p;
    if (n < bufsz - 1) buf[n++] = '\n';
    return n;
}

static int rec_put_u32(char *buf, int n, int bufsz, const char *k, UINT32 v) {
    char d[16]; int dn = 0;
    do { d[dn++] = (char)('0' + v % 10); v /= 10; } while (v);
    char vbuf[16]; int vn = 0;
    while (dn--) vbuf[vn++] = d[dn];
    vbuf[vn] = 0;
    return rec_put(buf, n, bufsz, k, vbuf);
}

static int copy_file_fat(Fat32 *src, const char *name, Fat32 *dst){
    /* find file by name */
    static Fat32Entry ents[64];
    int nent = fat32_list(src, src->root_cluster, ents, 64);
    Fat32Entry *e = 0;
    for(int i=0;i<nent;i++){
        const char *a=ents[i].name, *b=name;
        int ok=1; while(*a || *b){ char ca=*a, cb=*b; if(ca>='a'&&ca<='z') ca-=32; if(cb>='a'&&cb<='z') cb-=32; if(ca!=cb){ok=0;break;} if(*a)a++; if(*b)b++; }
        if(ok){ e=&ents[i]; break; }
    }
    if(!e) return -1;
    if (e->size == 0 || e->size > 8*1024*1024) return -2;
    UINT8 *tmp = (UINT8*)kmalloc(e->size);
    if(!tmp) return -3;
    UINTN got=0;
    int r = fat32_read_file(src, e->first_cluster, e->size, tmp, e->size, &got);
    if(r != 0){ kfree(tmp); return -4; }
    r = fat32_write_file(dst, dst->root_cluster, name, tmp, e->size);
    kfree(tmp);
    return (r==0)?0:-5;
}

int installer_install_files(UINT32 target_lba){
    static Fat32 esp, dst;
    AtaDevice *dev = ata_get(0);
    if(!dev) return -1;
    if(installer_mount_esp(&esp, dev) != 0) return -2;
    if(fat32_mount_at(&dst, dev, target_lba) != 0) return -3;
    /* best effort: copy kernel files from ESP root */
    copy_file_fat(&esp, "STRANGEOS.EFI", &dst);
    copy_file_fat(&esp, "KERNEL.SYS", &dst);
    return 0;
}

int installer_write_record(UINT32 lba, const char *scheme, int cleared) {
    static Fat32 esp;
    if (installer_mount_esp(&esp, ata_get(0)) != 0) return -1;

    RtcTime t;
    rtc_read(&t);
    UINT64 when = rtc_to_unix(&t);

    char buf[256];
    int n = 0;
    n = rec_put_u32(buf, n, sizeof(buf), "root_lba", lba);
    n = rec_put(buf, n, sizeof(buf), "root_scheme", scheme);
    n = rec_put(buf, n, sizeof(buf), "root_fat32", "yes");
    n = rec_put(buf, n, sizeof(buf), "cleared", cleared ? "yes" : "no");
     
    n = rec_put_u32(buf, n, sizeof(buf), "installed", (UINT32)when);

    int w = fat32_write_file(&esp, esp.root_cluster, INSTALL_REC_NAME,
                            buf, (UINT32)n) == 0 ? 0 : -2;
    if(w==0){
        installer_install_files(lba);
    }
    return w;
}

 

int installer_create_target(AtaDevice *dev, int which, int use_gpt,
                            int clear_existing) {
    (void)dev; (void)which; (void)use_gpt; (void)clear_existing;

    fbcon_puts("\n*** INSTALLER: partition creation is NOT implemented ***\n");
    fbcon_puts("*** The target was NOT written. Nothing was erased.     ***\n");
    fbcon_puts("*** APPEND (INSTALL.REC in the ESP) is the working     ***\n");
    fbcon_puts("*** path and does not need this.                        ***\n\n");
    return -1;
}

 

extern Fat32 *g_root_fs;

int installer_run(void) {
     
    if (installer_record_exists()) return 0;

     
    if (g_root_fs) {
        static Fat32Entry e;
        if (fsb_find(g_root_fs, g_root_fs->root_cluster, "AUTORUN.SELF", &e) == 0) {
            fbcon_puts("installer: AUTORUN.SELF present, stepping aside\n");
            return 0;
        }
    }

     
     
    installer_gui_arm();
    fbcon_puts("installer: first boot, GUI will open on the desktop\n");
    return 0;
}
