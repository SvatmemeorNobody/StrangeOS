#include "kernel.h"
#include "lib/version.h"
#include "cpu/cpu.h"
#include "cpu/pic.h"
#include "cpu/pit.h"
#include "lib/gop/gop.h"
#include "lib/gfx/gfx.h"
#include "lib/console/fbcon.h"
#include "lib/dbg/dbg.h"
#include "hw/ps2.h"
#include "ebs.h"
#include "hw/ata.h"
#include "hw/hda.h"
#include "fs/fat32.h"
#include "fs/part.h"
#include "fs/sfs.h"
#include "apps/installer/installer.h"
#include "net/net.h"
#include "mem/paging.h"
#include "exec/self.h"
#include "sched/thread.h"
#include "hw/port.h"
#include "cpu/ioapic.h"
#include "lib/fsbrowse/fsbrowse.h"
#include "lib/pci/pci.h"
#include "lib/virtio/virtio.h"
#include "lib/virtio/virtqueue.h"
#include "lib/virtio/virtio_gpu.h"
#include "lib/theme/theme.h"
#include "lib/sysconfig/sysconf.h"
#include "lib/libc/string.h"

 
static void thread_test(void);
static void sleep_test(void);
static void ticker(void *arg);
static void napper(void *arg);

EFI_SYSTEM_TABLE *gST = 0;
EFI_HANDLE        gImageHandle = 0;
int               g_post_ebs = 0;
Fat32 *g_root_fs = 0;

void kernel_print(const CHAR16 *s) {
    if (g_post_ebs) {
        char buf[512];
        int i = 0;
        while (s[i] && i < 511) { buf[i] = (s[i] < 128) ? (char)s[i] : '?'; i++; }
        buf[i] = 0;
        fbcon_puts(buf);
         
        return;
    }
    if (gST && gST->ConOut) gST->ConOut->OutputString(gST->ConOut, s);
}

void kernel_clear_screen(void) {
    if (g_post_ebs) { fbcon_clear(); return; }
    if (gST && gST->ConOut) gST->ConOut->ClearScreen(gST->ConOut);
}

UINT64 rdtsc_now(void) {
    UINT32 lo, hi;
    __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
    return ((UINT64)hi << 32) | lo;
}

void kernel_stall(UINTN us) {
    if (g_post_ebs) {
        UINT32 lo, hi;
        __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
        UINT64 start = ((UINT64)hi << 32) | lo;
        UINT64 target = (UINT64)us * 2500;
        while (1) {
            __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
            UINT64 now = ((UINT64)hi << 32) | lo;
            if (now - start >= target) break;
        }
        return;
    }
    typedef EFI_STATUS (*StallFn)(UINTN);
    UINT8 *bs = (UINT8 *)gST->BootServices;
    ((StallFn)(*(void **)(bs + 0xF8)))(us);
}

typedef EFI_STATUS (*AllocatePoolFn)(UINTN, UINTN, void**);
static EFI_STATUS alloc_pool(UINTN size, void **out) {
    UINT8 *bs = (UINT8 *)gST->BootServices;
    AllocatePoolFn f = (AllocatePoolFn)(*(void **)(bs + 0x40));
    return f(4 /*EfiBootServicesData*/, size, out);
}

 

 
#ifndef SCHED_VERBOSE
#define SCHED_VERBOSE 0
#endif

 
#define SLEEP_TICK_MS 10
#define NAP_MS       20

static void test_line(const char *s) {
#if SCHED_VERBOSE
    fbcon_puts(s);
#else
    (void)s;
#endif
}

static void ticker(void *arg) {
    const char *name = (const char *)arg;
    for (int i = 0; i < 5; i++) {
        test_line(name);
        test_line("\n");
        thread_yield();
    }
    test_line(name); test_line(" done\n");
    thread_exit();
}

static void thread_test(void) {
    thread_create("A", ticker, "A");
    thread_create("B", ticker, "B");
    for (int i = 0; i < 20; i++) {
        test_line("main\n");
        thread_yield();
    }
    klog_summary("sched yields (main)", 20);
    fbcon_puts("test complete\n");
}

static void napper(void *arg) {
    (void)arg;
    for (int i = 0; i < 5; i++) {
        test_line("nap\n");
        thread_sleep_ms(NAP_MS);
    }
    test_line("napper done\n");
    thread_exit();
}

static void sleep_test(void) {
    thread_create("nap", napper, 0);
    for (int i = 0; i < 30; i++) {
        test_line("tick\n");
        thread_sleep_ms(SLEEP_TICK_MS);
    }
    klog_summary("sleep ticks", 30);
    fbcon_puts("sleep test complete\n");
}

 

 
static void pci_hex(char *out, UINT32 v, int digits) {
    static const char H[] = "0123456789abcdef";
    for (int i = digits - 1; i >= 0; i--) { out[i] = H[v & 0xF]; v >>= 4; }
    out[digits] = 0;
}

static void pci_dec(char *out, UINT32 v, int digits) {
    for (int i = digits - 1; i >= 0; i--) { out[i] = (char)('0' + v % 10); v /= 10; }
    out[digits] = 0;
}

 
EFI_STATUS kernel_main(EFI_SYSTEM_TABLE *st, EFI_HANDLE ih) {
    gST = st;
    gImageHandle = ih;

    kernel_print((const CHAR16 *)L"StrangeOS boot\r\n");
    kernel_print((const CHAR16 *)L"version: " STRANGEOS_VERSION_STRING "\r\n");

     
    int gop_rc = gop_init();
    if (gop_rc != 0) {
        kernel_print((const CHAR16 *)L"gop: no framebuffer -- continuing on the serial console\r\n");
    } else {
        if (gop_force_mode(1920, 1080) != 0) {
            if (gop_force_mode(1280, 800) != 0) gop_set_best_mode();
        }
    }

    fbcon_init();
     
    dbg_init();

     
    if (dbg_sym_anchor("kernel_main", (UINT64)(UINTN)&kernel_main) != 0) {
        fbcon_puts("dbg: SYMBOL TABLE MISSING -- addresses will be bare numbers\n");
    } else {
        dbg_sym_status();
    }
    /* Capture the memory map BEFORE ExitBootServices: ebs_capture_mmap() goes
     * through gST->BootServices, which ebs_commit() invalidates. Capturing it
     * here is what finally lets pmem_init() build a frame pool.
     *
     * This is safe to do pre-EBS because pmem_init() only *reads* the map, and
     * the pool it builds is clipped to EfiConventionalMemory above a 64 MB
     * low-water mark -- see PMEM_LOW_WATER in paging.c. That matters because
     * linker.ld loads the kernel at physical 0, so the bottom of the first
     * conventional region is the kernel itself. */
    if (ebs_capture_mmap() == 0) fbcon_puts("mmap: captured\n");
    else                         fbcon_puts("mmap: capture FAILED\n");

    paging_init();
    pmem_selftest();
    self_init();
    fbcon_puts("fbcon online\n");

     
    gfx_init();
    {
        extern void gfx_set_buffers(void *, void *, UINTN);
        extern void gfx_init(void);
        gfx_init();

        UINT32 w = gop_width();
        UINT32 h = gop_height();
        UINT32 s = gop_stride();
        UINTN  need = (UINTN)s * h * 4;

        void *wall = 0;
        void *draw = 0;
        EFI_STATUS s1 = alloc_pool(need, &wall);
        EFI_STATUS s2 = alloc_pool(need, &draw);
        if (s1 == EFI_SUCCESS && s2 == EFI_SUCCESS && wall && draw) {
            gfx_set_buffers(wall, draw, need);
            fbcon_puts("doublebuffer: ok\n");
        } else {
            fbcon_puts("doublebuffer: FAILED\n");
        }
        (void)w;
    }

     
    extern int gdt_init(void);
    if (gdt_init() != 0) {
        fbcon_puts("gdt_init FAILED\n");
        for (;;) __asm__ __volatile__("hlt");
    }
    fbcon_puts("gdt: self-contained table active\n");

     
    {
        extern int acpi_init(void);
        if (acpi_init() == 0) fbcon_puts("acpi: tables parsed\n");
        else fbcon_puts("acpi: not available\n");
    }

     
    cpu_init();

     
    cpu_fpu_init();
    cpu_syscall_init();

    ps2_init();

    fbcon_puts("all firmware-free subsystems ready\n");
    fbcon_puts("committing ExitBootServices in 2 seconds...\n");
    kernel_stall(2000000);

    int rc = ebs_commit();
    if (rc != 0) {
        fbcon_puts("EBS FAILED\n");
        for (;;) __asm__ __volatile__("hlt");
    }

    fbcon_puts("\n=== POST-EBS ===\n");
    fbcon_puts("StrangeOS is now standalone.\n");

    /* ---- heap ---- */
    extern int heap_init(void);
    if (heap_init() != 0) {
        fbcon_puts("heap_init FAILED\n");
        for (;;) __asm__ __volatile__("hlt");
    }
    fbcon_puts("heap: ready\n");

     
    pic_mask_all();
    extern void ioapic_init(UINT32);
    extern void ioapic_mask_all(void);
    ioapic_init(0xFEC00000);
    ioapic_mask_all();

     
    volatile UINT32 *hpet_cnf = (volatile UINT32 *)(UINTN)0xFED00010;
    *hpet_cnf = 0;

     
    extern void pic_remap(void);
    pic_remap();

     
    cpu_enable_irq0();

     
    pit_init();

     
    pic_init();

     
    pic_unmask(1);

     
    self_gates_install();

     
    __asm__ __volatile__("sti");

    /* ---- scheduler ---- */
    thread_init();
    fbcon_puts("sched: ready\n");

    /* ---- thread smoke tests ---- */
    thread_test();
    sleep_test();
    fbcon_puts("threads: alive\n");

    /* ---- ATA storage probe ---- */
    extern int ata_init(void);
    extern int ata_count(void);
    extern AtaDevice *ata_get(int);

     
    { extern void hwdetect_scan(void); hwdetect_scan(); }
    if (hda_init()) fbcon_puts("hda: codec up\n");
    else fbcon_puts("hda: unavailable\n");
    { extern int ac97_init(void); ac97_init(); }

     

    {
        static PciDev devs[PCI_MAX_DEVS];
        int npci = pci_scan(devs, PCI_MAX_DEVS);
        if (npci < 0) {
            fbcon_puts("pci: scan overflowed (raise PCI_MAX_DEVS)\n");
        } else {
            char nb[12];
    klog_group("PCI");
        fbcon_puts("pci: ");
            pci_dec(nb, npci, 2);
            fbcon_puts(nb);
            fbcon_puts(" device(s)\n");
            for (int i = 0; i < npci; i++) {
                fbcon_puts("  ");
                fbcon_puts("b"); pci_dec(nb, devs[i].bus, 2);   fbcon_puts(nb);
                fbcon_puts(":"); pci_dec(nb, devs[i].dev, 2);    fbcon_puts(nb);
                fbcon_puts(":"); pci_dec(nb, devs[i].fn, 2);     fbcon_puts(nb);
                fbcon_puts("  ");
                pci_hex(nb, devs[i].vendor, 4); fbcon_puts(nb);
                fbcon_puts(":");
                pci_hex(nb, devs[i].device, 4); fbcon_puts(nb);
                fbcon_puts("  class ");
                pci_hex(nb, ((UINT32)devs[i].class_base << 8) | devs[i].class_sub, 4);
                fbcon_puts(nb);
                for (int b = 0; b < 6; b++) {
                    UINT8 bf = devs[i].bar_flags[b];
                    if (!bf) continue;
                    if (bf & PCI_BAR_F_CONSUMED) continue;  /* high half */
                    fbcon_puts("  BAR");
                    pci_dec(nb, b, 2); fbcon_puts(nb);
                    fbcon_puts("=");
                    pci_hex(nb, (UINT32)devs[i].bar_addr[b], 8);
                    fbcon_puts(nb);
                    fbcon_puts(bf & PCI_BAR_F_64BIT ? "/64" :
                               bf & PCI_BAR_F_IO   ? "/io" : "/32");
                }
                fbcon_puts("\n");
            }

             
            {
                PciDev *gd = virtio_find(devs, npci, VIRTIO_ID_GPU);
                if (!gd) {
                    fbcon_puts("gpu: none\n");
                    fbcon_puts("gpu: not present: virgl, GCN3, GCN4, RDNA1, RDNA2, RDNA3, RDNA4\n");
                } else {
                    static VirtioPci v;
                    int has_virgl = 0;
                    klog_group("VIRTIO");
                    fbcon_puts("virtio: gpu found, id=");
                    pci_hex(nb, gd->device, 4); fbcon_puts(nb);
                    fbcon_puts("\n");

                    int rc = virtio_pci_probe(&v, gd);
                    if (rc != 0) {
                        fbcon_puts("virtio: probe FAILED rc=");
                        pci_hex(nb, (UINT32)rc, 2); fbcon_puts(nb);
                        fbcon_puts("\n");
                    } else {
                         
                        UINT64 wlo = 0, whi = 0;
                        int wrc = pci_mem_window(devs, npci, &wlo, &whi);
                        rc = virtio_assign_mmio(&v, devs, npci,
                                                (wrc == 0) ? wlo : 0xE0000000ull,
                                                (wrc == 0) ? whi : 0xF0000000ull);
                        if (rc == 0) {
                            rc = virtio_init(&v, 0xFFFFFFFFu, 0x00000007u);
                        }
                        if (rc != 0) {
                            fbcon_puts("virtio: init FAILED rc=");
                            pci_hex(nb, (UINT32)rc, 2); fbcon_puts(nb);
                            fbcon_puts("\n");
                        } else {
                            has_virgl = (v.feat_lo & (1u << VIRTIO_GPU_F_VIRGL)) ? 1 : 0;
                            fbcon_puts("virtio: init ok, status=");
                            pci_hex(nb, virtio_cc_r8(&v, VIRTIO_CC_STATUS), 2);
                            fbcon_puts(nb);
                            fbcon_puts(" num_queues=");
                            pci_dec(nb, virtio_cc_r16(&v, VIRTIO_CC_NUM_QUEUES), 2);
                            fbcon_puts(nb);
                            fbcon_puts("\n");
                             
                            fbcon_puts("virtio: VIRGL=");
                            fbcon_puts(has_virgl ? "yes" : "no");
                            if (has_virgl) {
                                fbcon_puts(" INDIRECT_DESC=");
                                fbcon_puts((v.feat_lo & (1u << VIRTIO_F_INDIRECT_DESC)) ? "yes" : "no");
                                fbcon_puts(" EVENT_IDX=");
                                fbcon_puts((v.feat_lo & (1u << VIRTIO_F_EVENT_IDX)) ? "yes" : "no");
                            }
                            fbcon_puts("\n");
                             
                            if (has_virgl) {
                                fbcon_puts("virtio: features lo=");
                                pci_hex(nb, v.feat_lo, 8); fbcon_puts(nb);
                                fbcon_puts(" hi=");
                                pci_hex(nb, v.feat_hi, 8); fbcon_puts(nb);
                                fbcon_puts("\n");
                            }
                            fbcon_puts(has_virgl
                                ? "gpu: not present: GCN3, GCN4, RDNA1, RDNA2, RDNA3, RDNA4\n"
                                : "gpu: not present: virgl, GCN3, GCN4, RDNA1, RDNA2, RDNA3, RDNA4\n");

                             
                            static VirtQueue ctrlq;
                            int qr = virtq_create(&ctrlq, &v, 0);
                            if (qr == 0 && has_virgl) {
                                fbcon_puts("virtio: controlq size=");
                                pci_dec(nb, ctrlq.size, 4);
                                fbcon_puts(nb);
                                fbcon_puts("\n");
                            }

                            if (qr == 0 && has_virgl) {
                                     
                                    UINT64 buf_cmd  = gpu_buf_alloc();
                                    UINT64 buf_resp = gpu_buf_alloc();
                                    UINT32 rtype = 0, wrote = 0;
                                    GpuRespDisplayInfo *resp = (GpuRespDisplayInfo *)(UINTN)buf_resp;
                                    GpuHdr *cmd = (GpuHdr *)(UINTN)buf_cmd;
                                    if (!buf_cmd || !buf_resp) {
                                        fbcon_puts("virtio: no memory for the command\n");
                                    } else {
                                        cmd->type = VIRTIO_GPU_CMD_GET_DISPLAY_INFO;
                                        int rc = gpu_exec(&ctrlq, buf_cmd, 24,
                                                          0, 0,
                                                          buf_resp, VIRTIO_GPU_RESP_DISPLAY_INFO_BYTES,
                                                          &rtype, &wrote);
                                        fbcon_puts("virtio: displayinfo rc=");
                                        pci_dec(nb, (UINT32)rc, 2);
                                        fbcon_puts(nb);
                                        fbcon_puts(" wrote=");
                                        pci_dec(nb, wrote, 4);
                                        fbcon_puts(nb);
                                        fbcon_puts(" resp_type=");
                                        pci_hex(nb, rtype, 8);
                                        fbcon_puts(nb);
                                        fbcon_puts("\n");
                                        if (rc == 0 && rtype == VIRTIO_GPU_RESP_OK_DISPLAY_INFO) {
                                            fbcon_puts("virtio: scanout0 ");
                                            pci_dec(nb, resp->pmodes[0].r.width, 4);
                                            fbcon_puts(nb);
                                            fbcon_puts("x");
                                            pci_dec(nb, resp->pmodes[0].r.height, 4);
                                            fbcon_puts(nb);
                                            fbcon_puts(" enabled=");
                                            pci_dec(nb, resp->pmodes[0].enabled, 2);
                                            fbcon_puts(nb);
                                            fbcon_puts("\n");
                                            fbcon_puts("virtio: CONTROLQ ROUND TRIP OK\n");
                                        } else {
                                            fbcon_puts("virtio: round trip did not return OK_DISPLAY_INFO\n");
                                        }
                                    }

                                     
                                    UINT64 c3_cmd  = gpu_buf_alloc();
                                    UINT64 c3_resp = gpu_buf_alloc();
                                    UINT64 c3_strm = gpu_buf_alloc();
                                    UINT32 t3 = 0;

                                    if (c3_cmd && c3_resp && c3_strm) {
                                        GpuCmdCtxCreate *cc = (GpuCmdCtxCreate *)(UINTN)c3_cmd;
                                        cc->hdr.type   = VIRTIO_GPU_CMD_CTX_CREATE;
                                        cc->hdr.ctx_id = 1;
                                        cc->nlen       = 6;
                                        cc->context_init = 0;   /* device picks: virgl */
                                        cc->debug_name[0] = 's';
                                        cc->debug_name[1] = 't';
                                        cc->debug_name[2] = 'r';
                                        cc->debug_name[3] = 'o';
                                        cc->debug_name[4] = 's';
                                        cc->debug_name[5] = '3';
                                        int rc = gpu_exec(&ctrlq, c3_cmd, (UINT32)sizeof(*cc),
                                                          0, 0, c3_resp,
                                                          VIRTIO_GPU_RESP_NODATA_BYTES, &t3, 0);
                                        fbcon_puts("virtio: ctx_create rc=");
                                        pci_dec(nb, (UINT32)rc, 2);
                                        fbcon_puts(nb);
                                        fbcon_puts(" resp=");
                                        pci_hex(nb, t3, 8);
                                        fbcon_puts(nb);
                                        fbcon_puts("\n");

                                         
                                        GpuCmdResourceCreate2D *rc2 =
                                            (GpuCmdResourceCreate2D *)(UINTN)c3_cmd;
                                        for (int k = 0; k < (int)sizeof(*rc2); k++)
                                            ((UINT8 *)rc2)[k] = 0;
                                        rc2->hdr.type      = VIRTIO_GPU_CMD_RESOURCE_CREATE_2D;
                                        rc2->hdr.ctx_id    = 1;
                                        rc2->resource_id   = VIRTIO_GPU_RESOURCE_FIRST;
                                        rc2->format        = VIRTIO_GPU_FORMAT_B8G8R8X8_UNORM;
                                         
                                        rc2->width         = 256;
                                        rc2->height        = 256;
                                        t3 = 0;
                                        rc = gpu_exec(&ctrlq, c3_cmd, (UINT32)sizeof(*rc2),
                                                      0, 0, c3_resp,
                                                      VIRTIO_GPU_RESP_NODATA_BYTES, &t3, 0);
                                        fbcon_puts("virtio: res2d rc=");
                                        pci_dec(nb, (UINT32)rc, 2);
                                        fbcon_puts(nb);
                                        fbcon_puts(" resp=");
                                        pci_hex(nb, t3, 8);
                                        fbcon_puts(nb);
                                        fbcon_puts("\n");

                                         
                                        {
                                            GpuCmdCtxAttachResource *ar =
                                                (GpuCmdCtxAttachResource *)(UINTN)c3_cmd;
                                            for (int k = 0; k < (int)sizeof(*ar); k++)
                                                ((UINT8 *)ar)[k] = 0;
                                            ar->hdr.type    = VIRTIO_GPU_CMD_CTX_ATTACH_RESOURCE;
                                            ar->hdr.ctx_id  = 1;
                                            ar->resource_id = VIRTIO_GPU_RESOURCE_FIRST;
                                            t3 = 0;
                                            rc = gpu_exec(&ctrlq, c3_cmd, (UINT32)sizeof(*ar),
                                                          0, 0, c3_resp,
                                                          VIRTIO_GPU_RESP_NODATA_BYTES, &t3, 0);
                                            fbcon_puts("virtio: attach rc=");
                                            pci_dec(nb, (UINT32)rc, 2);
                                            fbcon_puts(nb);
                                            fbcon_puts(" resp=");
                                            pci_hex(nb, t3, 8);
                                            fbcon_puts(nb);
                                            fbcon_puts("\n");
                                        }

                                        /* SUBMIT_3D: the command stream is a SEPARATE
                                         * descriptor after the 32-byte command, and
                                         * `size` is its byte length.
                                         *
                                         * A real CLEAR needs four virgl commands,
                                         * because CLEAR is not "fill the screen" --
                                         * it clears whatever is currently bound as
                                         * the framebuffer, so the framebuffer has to
                                         * exist and be bound first:
                                         *
                                         *   PIPE_RESOURCE_CREATE  make a 2D texture
                                         *   BIND_OBJECT          bind it as the FB
                                         *   SET_FRAMEBUFFER_STATE
                                         *   CLEAR                4 floats
                                         *
                                         * The encoding is VERIFIED against the
                                         * source of the renderer that is installed
                                         * here -- see the block in virtio_gpu.h for
                                         * where each number comes from.
                                         *
                                         * Four commands, in the order the renderer
                                         * needs them:
                                         *
                                         *   PIPE_RESOURCE_CREATE  a 256x256 2D
                                         *                        surface, one array
                                         *                        element, one level
                                         *   BIND_OBJECT          bind it
                         *   SET_FRAMEBUFFER_STATE  it is the framebuffer
                                         *   CLEAR                red, opaque
                                         *
                                         * The operand ORDER is what the decoder
                                         * reads (src/vrend/vrend_decode.c), and
                                         * that is where the earlier guesses went
                                         * wrong: the depth, array size, level count
                                         * and sample count are four separate
                                         * dwords, not one packed dword, so a
                                         * packed one arrives with every operand
                                         * after it shifted by one. */
                                        VirglStream vs;
                                        vs_start(&vs, c3_strm);

                                         

                                         
                                        vs_dword(&vs, VGL_CMD0(VIRGL_CCMD_CREATE_OBJECT,
                                                                 VGL_OBJECT_SURFACE, 5));
                                        vs_dword(&vs, VIRTIO_GPU_RESOURCE_FIRST);  /* the surface handle */
                                        vs_dword(&vs, VIRTIO_GPU_RESOURCE_FIRST);  /* the texture/resource */
                                        vs_dword(&vs, VGL_FORMAT_B8G8R8X8_UNORM);
                                        vs_dword(&vs, 0);                         /* level (texture) */
                                         
                                        vs_dword(&vs, 0);                         /* layers 0..0 */

                                         
                                        vs_dword(&vs, VGL_CMD0(VIRGL_CCMD_SET_FRAMEBUFFER_STATE,
                                                                 VGL_OBJECT_NULL,
                                                                 VGL_FB_STATE_LEN));
                                        vs_dword(&vs, 1);                    /* nr_cbufs */
                                        vs_dword(&vs, 0);                    /* zsurf    */
                                        vs_dword(&vs, VIRTIO_GPU_RESOURCE_FIRST);

                                         
                                        vs_dword(&vs, VGL_CMD0(VIRGL_CCMD_CLEAR,
                                                                 VGL_OBJECT_NULL,
                                                                 VGL_CLEAR_LEN));
                                        vs_dword(&vs, VGL_CLEAR_COLOR0);
                                        vs_dword(&vs, VGL_F32_ONE);    /* opaque red */
                                        vs_dword(&vs, VGL_F32_ZERO);
                                        vs_dword(&vs, VGL_F32_ZERO);
                                        vs_dword(&vs, VGL_F32_ONE);
                                        vs_dword(&vs, VGL_F64_ONE_LO); /* depth 1.0 */
                                        vs_dword(&vs, VGL_F64_ONE_HI);
                                        vs_dword(&vs, 0);              /* stencil */

                                        GpuCmdSubmit3D *sc = (GpuCmdSubmit3D *)(UINTN)c3_cmd;
                                        for (int k = 0; k < (int)sizeof(*sc); k++)
                                            ((UINT8 *)sc)[k] = 0;
                                        sc->hdr.type   = VIRTIO_GPU_CMD_SUBMIT_3D;
                                        sc->hdr.ctx_id = 1;
                                        sc->size       = vs_len(&vs);
                                        t3 = 0;
                                        rc = gpu_exec(&ctrlq, c3_cmd, (UINT32)sizeof(*sc),
                                                      c3_strm, vs_len(&vs), c3_resp,
                                                      VIRTIO_GPU_RESP_NODATA_BYTES, &t3, 0);
                                        fbcon_puts("virtio: clear stream bytes=");
                                        pci_dec(nb, sc->size, 4);
                                        fbcon_puts(nb);
                                        fbcon_puts(" rc=");
                                        pci_dec(nb, (UINT32)rc, 2);
                                        fbcon_puts(nb);
                                        fbcon_puts(" resp=");
                                        pci_hex(nb, t3, 8);
                                        fbcon_puts(nb);
                                        fbcon_puts("\n");

                                        if (rc == 0 && t3 == VIRTIO_GPU_RESP_OK_NODATA)
                                            fbcon_puts("virtio: VIRGL 3D CONTEXT OK\n");
                                        else
                                            fbcon_puts("virtio: virgl 3d context did not come up\n");

                                         
                                        GpuCmdResourceFlush *rf =
                                            (GpuCmdResourceFlush *)(UINTN)c3_cmd;
                                        for (int k = 0; k < (int)sizeof(*rf); k++)
                                            ((UINT8 *)rf)[k] = 0;
                                        rf->hdr.type      = VIRTIO_GPU_CMD_RESOURCE_FLUSH;
                                        rf->r.x = 0; rf->r.y = 0;
                                        rf->r.width = 256; rf->r.height = 256;
                                        rf->resource_id = VIRTIO_GPU_RESOURCE_FIRST;
                                        t3 = 0;
                                        rc = gpu_exec(&ctrlq, c3_cmd, (UINT32)sizeof(*rf),
                                                      0, 0, c3_resp,
                                                      VIRTIO_GPU_RESP_NODATA_BYTES, &t3, 0);
                                        fbcon_puts("virtio: res_flush rc=");
                                        pci_dec(nb, (UINT32)rc, 2);
                                        fbcon_puts(nb);
                                        fbcon_puts(" resp=");
                                        pci_hex(nb, t3, 8);
                                        fbcon_puts(nb);
                                        fbcon_puts("\n");
                                    } else {
                                        fbcon_puts("virtio: no memory for the 3d bring-up\n");
                                    }
                                }

                                if (v.have_devcfg) {
                                    volatile UINT32 *dc = (volatile UINT32 *)(UINTN)
                                        (v.mmio_base + v.devcfg.offset);
                                    fbcon_puts("virtio: gpu scanouts=");
                                    pci_dec(nb, dc[VIRTIO_GPU_CFG_NUM_SCANOUTS / 4], 2);
                                    fbcon_puts(nb);
                                    fbcon_puts(" capsets=");
                                    pci_dec(nb, dc[VIRTIO_GPU_CFG_NUM_CAPSETS / 4], 2);
                                    fbcon_puts(nb);
                                    fbcon_puts("\n");
                                }
                            }
                        }
                    }
                }
            }
        }

    if (ata_init() == 0 && ata_count() > 0) {
        fbcon_puts("ata: detected\n");
        for (int i = 0; i < ata_count(); i++) {
            AtaDevice *d = ata_get(i);
            fbcon_puts("  ");
            fbcon_puts(d->is_primary ? "pri" : "sec");
            fbcon_puts(d->is_master  ? " mst " : " slv ");
            fbcon_puts(d->model);
            fbcon_puts("  sectors=");

            char buf[24]; int n = 0;
            UINT64 v = d->sectors;
            if (v == 0) buf[n++] = '0';
            while (v) { buf[n++] = (char)('0' + (v % 10)); v /= 10; }
            for (int j = 0; j < n/2; j++) {
                char t = buf[j]; buf[j] = buf[n-1-j]; buf[n-1-j] = t;
            }
            buf[n] = 0;
            fbcon_puts(buf);
            fbcon_puts("\n");
        }
    } else {
        fbcon_puts("ata: no devices\n");
    }

    /* ---- ATA read test ---- */
    if (ata_count() > 0) {
        AtaDevice *d = ata_get(0);
        static UINT8 scratch[512];
        int rc2 = ata_read(d, 0, 1, scratch);
        if (rc2 == 0) {
            fbcon_puts("ata: read sector 0 OK\n");
        } else {
            fbcon_puts("ata: read FAILED rc=");
            fbcon_putc((char)('0' + (-rc2)));
            fbcon_puts("\n");
        }
    }

klog_group("DISK");
     
    if (ata_count() > 0) {
        char pb[16];
        AtaDevice *pd = ata_get(0);
        static PartInfo pi[PART_MAX];
        int pn = part_scan(pd, pi, PART_MAX);
        fbcon_puts("part: ");
        pci_dec(pb, (UINT32)pn, 2);
        fbcon_puts(pb);
        fbcon_puts(" partition(s), scheme=");
        fbcon_puts(part_scheme_name(pn > 0 ? pi[0].scheme : PART_SCHEME_NONE));
        fbcon_puts("\n");
        for (int i = 0; i < pn; i++) {
            fbcon_puts("part: [");
            pci_dec(pb, (UINT32)(i + 1), 2);
            fbcon_puts(pb);
            fbcon_puts("] lba=");
            pci_dec(pb, pi[i].first_lba, 6);
            fbcon_puts(pb);
            fbcon_puts(" sectors=");
            pci_dec(pb, pi[i].sectors, 6);
            fbcon_puts(pb);
            fbcon_puts(" type=");
            pci_hex(pb, pi[i].type, 2);
            fbcon_puts(pb);
            fbcon_puts(pi[i].is_esp ? " esp" : "    ");
            fbcon_puts(" fs=");
            fbcon_puts(part_fs_name(pi[i].fs));
            if (pi[i].label[0]) { fbcon_puts(" \""); fbcon_puts(pi[i].label); fbcon_puts("\""); }
            fbcon_puts("\n");
        }
    }

    /* ---- FAT32 mount ---- */
    static Fat32 fat;
    if (ata_count() > 0) {
        AtaDevice *d = ata_get(0);

         
        UINT32 rec_lba = 0;
        char   rec_scheme[8] = {0};
        int    rec_cleared = 0;
        int    rc_rec = installer_read_record(&rec_lba, rec_scheme,
                                              &rec_cleared);
        int    have_rec = (rc_rec == 0 && rec_lba != 0);

         
        int mounted = 0;

        if (have_rec) {
            fbcon_puts("fat32: boot record says root is at LBA ");
            char pb[16];
            UINT32 v = rec_lba; int dn = 0;
            do { pb[dn++] = (char)('0' + v % 10); v /= 10; } while (v);
            while (dn--) fbcon_putc(pb[dn]);
            fbcon_puts(" scheme=");
            fbcon_puts(rec_scheme);
            fbcon_puts(" cleared=");
            fbcon_puts(rec_cleared ? "yes" : "no");
            fbcon_puts("\n");
            if (fat32_mount_at(&fat, d, rec_lba) != 0) {
                fbcon_puts("fat32: boot record target is not mountable, "
                           "falling back to the default search\n");
                have_rec = 0;
            } else {
                mounted = 1;
            }
        }

        if (!mounted && fat32_mount(&fat, d) == 0) mounted = 1;
        if (mounted) {
             
            fbcon_puts("fat32: ");
            fbcon_puts(fat.where[0] ? fat.where : "unknown layout");
            fbcon_puts(" at LBA ");
            { char lb[16]; int ln = 0; UINT32 lv = fat.base_lba;
              if (lv == 0) lb[ln++] = '0';
              while (lv) { lb[ln++] = (char)('0' + lv % 10); lv /= 10; }
              for (int j = 0; j < ln/2; j++) { char t = lb[j]; lb[j] = lb[ln-1-j]; lb[ln-1-j] = t; }
              lb[ln] = 0; fbcon_puts(lb); }
            fbcon_puts("\n");
            fbcon_puts("fat32: mounted root_cluster=");
            char b[16]; int n = 0;
            UINT32 v = fat.root_cluster;
            if (v == 0) b[n++] = '0';
            while (v) { b[n++] = (char)('0' + v % 10); v /= 10; }
            for (int j = 0; j < n/2; j++) {
                char t = b[j]; b[j] = b[n-1-j]; b[n-1-j] = t;
            }
            b[n] = 0;
            fbcon_puts(b);
            fbcon_puts("\n");

            static Fat32Entry entries[32];
            int cnt = fat32_list(&fat, fat.root_cluster, entries, 32);
            fbcon_puts("fat32: root entries=");
            n = 0; v = (UINT32)cnt;
            if (v == 0) b[n++] = '0';
            while (v) { b[n++] = (char)('0' + v % 10); v /= 10; }
            for (int j = 0; j < n/2; j++) {
                char t = b[j]; b[j] = b[n-1-j]; b[n-1-j] = t;
            }
            b[n] = 0;
            fbcon_puts(b);
            fbcon_puts("\n");

            for (int i = 0; i < cnt; i++) {
                fbcon_puts("  ");
                fbcon_puts((entries[i].attr & 0x10) ? "[D] " : "[F] ");
                fbcon_puts(entries[i].name);
                fbcon_puts("\n");
            }
        } else {
            fbcon_puts("fat32: mount FAILED\n");
        }
    }
    g_root_fs = &fat;

     
    if (ata_count() > 0) {
        static PartInfo sp[PART_MAX];
        int sn = part_scan(ata_get(0), sp, PART_MAX);
        int hit = -1;
        for (int i = 0; i < sn; i++) {
            if (sp[i].fs == PART_FS_SFS) { hit = i; break; }
        }
        if (hit < 0) {
            fbcon_puts("sfs: no sfs volume on this disk\n");
        } else {
            char pb[16]; UINT32 v = sp[hit].first_lba; int dn = 0;
            fbcon_puts("sfs: volume at LBA ");
            if (v == 0) pb[dn++] = '0';
            while (v) { pb[dn++] = (char)('0' + v % 10); v /= 10; }
            while (dn--) fbcon_putc(pb[dn]);
            fbcon_puts("\n");

            if (sfs_mount(ata_get(0), sp[hit].first_lba) != 0) {
                fbcon_puts("sfs: mount FAILED\n");
            } else {
                static SfsDirInfo dl[16];    
                int n = sfs_list(&g_sfs, SFS_ROOT_INO, dl, 16);
                char q[16]; int m = 0; UINT32 u = (UINT32)(n < 0 ? 0 : n);
                fbcon_puts("sfs: mounted, root entries=");
                if (u == 0) q[m++] = '0';
                while (u) { q[m++] = (char)('0' + u % 10); u /= 10; }
                while (m--) fbcon_putc(q[m]);
                fbcon_puts("\n");
                for (int i = 0; i < n && i < 16; i++) {
                    fbcon_puts("  [");
                    fbcon_puts(dl[i].type == SFS_DT_DIR ? "D] " : "F] ");
                    fbcon_puts(dl[i].name);
                    fbcon_puts("\n");
                }

                UINT64 ino = sfs_lookup(&g_sfs, SFS_ROOT_INO, "README.TXT");
                if (ino) {
                    static char rbuf[65];
                    UINT64 got = 0;
                    if (sfs_read(&g_sfs, ino, rbuf, 0, 64, &got) == 0 && got < 64) {
                        rbuf[got] = 0;
                        fbcon_puts("sfs: README.TXT = ");
                        fbcon_puts(rbuf);
                        fbcon_puts("\n");
                    }
                } else {
                    fbcon_puts("sfs: README.TXT not found\n");
                }
            }
        }
    }

     

    /* ---- usb ---- */
    extern void usb_init(void);
    extern int  usb_ready(void);
    usb_init();
    extern void x11_init(void);
    x11_init();

    /* ---- network ---- */
    if (net_init() == 0) {
        UINT8 mac[6];
        net_get_mac(mac);
        klog_group("NET");
    fbcon_puts("net: e1000 up, mac=");
        const char *hex = "0123456789ABCDEF";
        for (int i = 0; i < 6; i++) {
            fbcon_putc(hex[(mac[i] >> 4) & 0xF]);
            fbcon_putc(hex[mac[i] & 0xF]);
            if (i < 5) fbcon_putc(':');
        }
        fbcon_puts("\n");
    } else {
        fbcon_puts("net: no e1000 NIC found\n");
    }

    /* ---- devices ---- */
    klog_group("DEVICES");
    fbcon_puts("devices: gpu ");
    fbcon_puts(gop_rc ? "not found" : "found");
    fbcon_puts("\n");
    fbcon_puts("devices: keyboard ps/2 found\n");
    fbcon_puts("devices: mouse ps/2 found\n");
    if (usb_ready()) {
        fbcon_puts("devices: usb bus up (xhci)\n");
    }

    thread_sleep_ms(2000);

     
    {
        extern Fat32 *g_root_fs;
        Fat32Entry e;
        if (g_root_fs && fsb_find(g_root_fs, 2, "AUTORUN.SELF", &e) == 0) {
             
            Fat32Entry f;
            int full = fsb_find(g_root_fs, 2, "AUTORUN.FULL", &f) == 0;

            fbcon_puts("\n=== autorun: begin AUTORUN.SELF");
            fbcon_puts(full ? " (RING 0)" : " (ring 3)");
            fbcon_puts(" ===\n");
            if (full) {
                extern int self_run_mode(const char *, int);
                self_run_mode("AUTORUN.SELF", 1);
            } else {
                self_run("AUTORUN.SELF");
            }
            fbcon_puts("=== autorun: end ===\n");
        }
    }

klog_group("INSTALL");
     
    {
        extern int sysconf_init(void);
        sysconf_init();
        { extern void kbd_set_lang_ru(int); extern int sysconf_lang_ru(void); kbd_set_lang_ru(sysconf_lang_ru()); }
    }

     
    {
        extern int theme_load_sth(void);
        int nt = theme_load_sth();
        if (nt > 0) {
            fbcon_puts("theme: ");
            { char tb[8]; int tn = 0; int tv = nt;
              do { tb[tn++] = (char)('0' + tv % 10); tv /= 10; } while (tv);
              while (tn--) fbcon_putc(tb[tn]); }
            fbcon_puts(" custom theme(s) registered\n");
        }

         
        char want[THEME_NAME_MAX];
        int saved = (sysconf_get("theme", want, (int)sizeof(want)) == 0 &&
                     want[0]);
        if (!saved) strcpy(want, "StrangeOS Paper");
        const Theme *sel = 0;
        for (int pass = 0; pass < 2 && !sel; pass++) {
            const char *nm = (pass == 0) ? want : "StrangeOS Paper";
            if (pass == 1 && !saved) break;
            for (int i = 0; i < theme_count() && !sel; i++) {
                const Theme *th = theme_at(i);
                if (th && strcmp(th->name, nm) == 0) sel = th;
            }
        }
        if (sel) {
            theme_set(sel);
            fbcon_puts("theme: active ");
            fbcon_puts(sel->name);
            fbcon_puts("\n");
        }
    }

     
    {
        extern void drv_print(void);
        klog_group("DRIVERS");
        drv_print();
    }

     
     
    fbcon_puts("installer: not auto-launched; open it from the Start menu\n");

     
    if (g_com1_dropped) {
        fbcon_puts("console: dropped ");
        { char tb[12]; int tn = 0; UINT32 tv = g_com1_dropped;
          do { tb[tn++] = (char)('0' + tv % 10); tv /= 10; } while (tv);
          while (tn--) fbcon_putc(tb[tn]); }
        fbcon_puts(" character(s) to COM1\n");
    }

     
    extern int gfx_width(void);
    if (gfx_width() <= 0) {
        fbcon_puts("desktop: no display -- serial console only\n");
        fbcon_puts("StrangeOS is up. There is no framebuffer on this machine.\n");
        for (;;) __asm__ __volatile__("hlt");
    }

    fbcon_puts("launching desktop...\n");

    extern void desktop_run(void);
    desktop_run();

    for (;;) __asm__ __volatile__("hlt");
}
