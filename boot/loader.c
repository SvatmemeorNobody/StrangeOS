#include "../kernel/lib/efi.h"

#ifndef FALSE
#define FALSE 0
#endif

 

static void puts16(EFI_SYSTEM_TABLE *st, const CHAR16 *s) {
    if (st && st->ConOut && st->ConOut->OutputString)
        st->ConOut->OutputString(st->ConOut, s);
}

 
#define COM1 0x3F8
static void outb(UINT16 port, UINT8 v) {
    __asm__ volatile ("outb %0, %1" : : "a"(v), "Nd"(port));
}
static UINT8 inb(UINT16 port) {
    UINT8 v;
    __asm__ volatile ("inb %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}
static void com1_init(void) {
    outb(COM1 + 1, 0x00);   /* disable interrupts */
    outb(COM1 + 3, 0x80);   /* DLAB on */
    outb(COM1 + 0, 0x01);   /* divisor low  = 1 (115200) */
    outb(COM1 + 1, 0x00);   /* divisor high */
    outb(COM1 + 3, 0x03);   /* 8N1, DLAB off */
    outb(COM1 + 2, 0xC7);    
    outb(COM1 + 4, 0x0B);   /* DTR, RTS, OUT2 */
}
static void com1_putc(char c) {
    for (int i = 0; i < 100000; i++)
        if (inb(COM1 + 5) & 0x20) break;   /* THR empty */
    outb(COM1, (UINT8)c);
}
static void dprint(const char *s) {
    while (*s) {
        if (*s == '\n') com1_putc('\r');
        com1_putc(*s++);
    }
}

 
static void reloc_anchor(void) { }
static void (*const g_reloc_anchor)(void) = reloc_anchor;

 
static void to16(CHAR16 *dst, const char *src, int max) {
    int i = 0;
    while (src[i] && i < max - 1) { dst[i] = (CHAR16)src[i]; i++; }
    dst[i] = 0;
}

 
static void *read_whole_file(EFI_SYSTEM_TABLE *st, EFI_FILE_PROTOCOL *f,
                             UINTN *out_size) {
     
    UINT8 scratch[256];
    EFI_GUID info_id = { 0x09576e92, 0x6d3f, 0x11d2,
                         { 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b } };
    UINTN sz = sizeof(scratch);
    EFI_STATUS g = f->GetInfo(f, &info_id, &sz, scratch);
    if (g != EFI_SUCCESS) { dprint("loader: GetInfo FAILED\n"); return 0; }
    dprint("loader: GetInfo ok\n");
    UINT64 fsize = *(UINT64 *)(scratch + 0x38);
    dprint("loader: fsize="); { char tb[16]; int tn = 0; UINT64 tv = fsize; do { tb[tn++] = (char)('0' + tv % 10); tv /= 10; } while (tv); while (tn--) com1_putc(tb[tn]); }
    com1_putc('\n');
    if (fsize == 0 || fsize > (64ULL << 20)) { dprint("loader: fsize out of range\n"); return 0; }
    void *buf = 0;
    EFI_STATUS a = st->BootServices->AllocatePool(EfiBootServicesData, (UINTN)fsize, &buf);
    if (a != EFI_SUCCESS || !buf) { dprint("loader: AllocatePool FAILED\n"); return 0; }
    dprint("loader: AllocatePool ok\n");
    EFI_STATUS sp = f->SetPosition(f, 0);
    if (sp != EFI_SUCCESS) { dprint("loader: SetPosition FAILED\n"); return 0; }
    dprint("loader: SetPosition ok\n");
    UINTN got = (UINTN)fsize;
    EFI_STATUS rd = f->Read(f, &got, buf);
    if (rd != EFI_SUCCESS) { dprint("loader: Read FAILED\n"); return 0; }
    dprint("loader: Read ok\n");
    *out_size = got;
    return buf;
}

 
static int try_volume(EFI_SYSTEM_TABLE *st, EFI_HANDLE parent,
                      EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *fs) {
    EFI_FILE_PROTOCOL *root = 0;
    if (fs->OpenVolume(fs, &root) != EFI_SUCCESS || !root) {
        dprint("loader: volume open FAILED\n");
        return 0;
    }
    dprint("loader: volume open ok\n");

    CHAR16 name[16];
    to16(name, "KERNEL.SYS", 16);

    EFI_FILE_PROTOCOL *file = 0;
    if (root->Open(root, &file, name, EFI_FILE_MODE_READ, 0) != EFI_SUCCESS) {
        dprint("loader: KERNEL.SYS open FAILED\n");
        root->Close(root);
        return 0;
    }
    dprint("loader: KERNEL.SYS open ok\n");

    UINTN size = 0;
    void *buf = read_whole_file(st, file, &size);
    file->Close(file);
    root->Close(root);
    if (!buf || size == 0) return 0;

    puts16(st, L"loader: found KERNEL.SYS, loading\r\n");
    dprint("loader: found KERNEL.SYS, loading\n");

     
    EFI_HANDLE img = 0;
    EFI_BOOT_SERVICES_EXT *bs = (EFI_BOOT_SERVICES_EXT *)st->BootServices;
    EFI_STATUS s = bs->LoadImage(FALSE, parent, 0, buf, size, &img);
    if (s != EFI_SUCCESS || !img) {
        puts16(st, L"loader: LoadImage failed -- not a valid kernel image\r\n");
        dprint("loader: LoadImage failed\n");
        return 0;
    }
    puts16(st, L"loader: starting kernel\r\n");
    dprint("loader: starting kernel\n");
     
    UINTN exit_sz = 0;
    UINT16 *exit_data = 0;
    bs->StartImage(img, &exit_sz, &exit_data);
     
    puts16(st, L"loader: kernel returned unexpectedly\r\n");
    return 1;
}

EFI_STATUS efi_start(EFI_HANDLE image_handle, EFI_SYSTEM_TABLE *st) {
     
    { for (int i = 0; i < 100000; i++) if (inb(0x3FD) & 0x20) break;
      outb(0x3F8, 'B'); }

    if (!st || !st->BootServices) return 0x8000000000000007ULL; /* INVALID_PARAMETER */

    com1_init();
    dprint("StrangeOS loader\n");
    if (g_reloc_anchor) dprint("");   /* keep the .reloc anchor live */
    puts16(st, L"StrangeOS loader\r\n");

     
    EFI_GUID fs_guid = { EFI_SIMPLE_FS_GUID_DATA1, EFI_SIMPLE_FS_GUID_DATA2,
                         EFI_SIMPLE_FS_GUID_DATA3,
                         { 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b } };

    UINTN n = 0;
    EFI_HANDLE *handles = 0;
    EFI_BOOT_SERVICES_EXT *bs = (EFI_BOOT_SERVICES_EXT *)st->BootServices;
    if (bs->LocateHandleBuffer(2 /* AllHandles */, &fs_guid, 0,
                               &n, &handles) != EFI_SUCCESS ||
        n == 0 || !handles) {
        puts16(st, L"loader: no filesystem volumes found\r\n");
        dprint("loader: no filesystem volumes found\n");
        return 0x800000000000000eULL; /* NOT_FOUND */
    }

    for (UINTN i = 0; i < n; i++) {
        dprint("loader: probing volume\n");
        void *fs = 0;
        EFI_BOOT_SERVICES_HP *hp = (EFI_BOOT_SERVICES_HP *)st->BootServices;
        if (!hp->HandleProtocol) break;
        EFI_STATUS hs = hp->HandleProtocol(handles[i], &fs_guid, &fs);
        if (hs != EFI_SUCCESS || !fs) continue;
        if (try_volume(st, image_handle,
                       (EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *)fs)) {
             
            break;
        }
    }
    dprint("loader: probe loop done\n");

    puts16(st, L"loader: KERNEL.SYS not found on any volume\r\n");
    dprint("loader: KERNEL.SYS not found on any volume\n");
    return 0x800000000000000eULL; /* NOT_FOUND */
}
