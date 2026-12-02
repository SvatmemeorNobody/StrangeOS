#include "ebs.h"
#include "kernel.h"

typedef struct {
    UINT32 Type;
    UINT32 Pad;
    UINT64 PhysicalStart;
    UINT64 VirtualStart;
    UINT64 NumberOfPages;
    UINT64 Attribute;
} EFI_MEMORY_DESCRIPTOR;

#define BS_GET_MEMORY_MAP     0x38
#define BS_EXIT_BOOT_SERVICES 0xE8

typedef EFI_STATUS (*GetMemoryMapFn)(UINTN*, EFI_MEMORY_DESCRIPTOR*, UINTN*, UINTN*, UINT32*);
typedef EFI_STATUS (*ExitBootServicesFn)(EFI_HANDLE, UINTN);

static UINT8 g_mmap_buf[EBS_MMAP_BUF_SIZE] __attribute__((aligned(16)));
static UINTN g_mmap_size_used = 0;

UINT8 *ebs_mmap_buffer(void) { return g_mmap_buf; }
UINTN  ebs_mmap_size(void)   { return g_mmap_size_used; }

 
int ebs_capture_mmap(void) {
    UINT8 *bs = (UINT8 *)gST->BootServices;
    GetMemoryMapFn GetMemoryMap = (GetMemoryMapFn)(*(void **)(bs + BS_GET_MEMORY_MAP));

    UINTN size  = sizeof(g_mmap_buf);
    UINTN key   = 0;
    UINTN dsize = 0;
    UINT32 dver = 0;
    EFI_STATUS s = GetMemoryMap(&size, (EFI_MEMORY_DESCRIPTOR *)g_mmap_buf,
                                 &key, &dsize, &dver);
    if (s != EFI_SUCCESS) return -1;
    g_mmap_size_used = size;
    return 0;
}

int ebs_commit(void) {
    UINT8 *bs = (UINT8 *)gST->BootServices;
    GetMemoryMapFn     GetMemoryMap     = (GetMemoryMapFn)     (*(void **)(bs + BS_GET_MEMORY_MAP));
    ExitBootServicesFn ExitBootServices = (ExitBootServicesFn)(*(void **)(bs + BS_EXIT_BOOT_SERVICES));

    for (int attempt = 0; attempt < 5; attempt++) {
        UINTN size  = sizeof(g_mmap_buf);
        UINTN key   = 0;
        UINTN dsize = 0;
        UINT32 dver = 0;

        EFI_STATUS s = GetMemoryMap(&size, (EFI_MEMORY_DESCRIPTOR *)g_mmap_buf,
                                     &key, &dsize, &dver);
        if (s != EFI_SUCCESS) return -1;
        g_mmap_size_used = size;

        s = ExitBootServices(gImageHandle, key);
        if (s == EFI_SUCCESS) {
            g_post_ebs = 1;
            return 0;
        }
    }
    return -2;
}
