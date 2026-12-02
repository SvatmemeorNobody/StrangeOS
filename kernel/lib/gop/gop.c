#include "gop.h"
#include "../../kernel.h"

static EFI_GRAPHICS_OUTPUT_PROTOCOL *g_gop = 0;

static EFI_GUID gop_guid = {
    0x9042a9de, 0x23dc, 0x4a38,
    { 0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a }
};

int gop_init(void) {
    void *iface = 0;
    EFI_STATUS status = gST->BootServices->LocateProtocol(&gop_guid, 0, &iface);
    if (status != EFI_SUCCESS) return -1;
    g_gop = (EFI_GRAPHICS_OUTPUT_PROTOCOL *)iface;
    return 0;
}

int gop_set_best_mode(void) {
    if (!g_gop || !g_gop->Mode) return -1;

    UINT32 max = g_gop->Mode->MaxMode;
    UINT32 best = g_gop->Mode->Mode;
    UINT64 best_px = 0;

    for (UINT32 i = 0; i < max; i++) {
        UINTN sz = 0;
        EFI_GOP_MODE_INFO *info = 0;
        if (g_gop->QueryMode(g_gop, i, &sz, &info) != EFI_SUCCESS) continue;
        if (!info) continue;
        if (info->PixelFormat != 0) continue;   /* BGRx only */
        UINT64 px = (UINT64)info->HorizontalResolution * (UINT64)info->VerticalResolution;
        if (px > 2560ULL * 1600ULL) continue;
        if (px > best_px) { best_px = px; best = i; }
    }

    if (best == g_gop->Mode->Mode) return 0;
    return g_gop->SetMode(g_gop, best) == EFI_SUCCESS ? 0 : -1;
}

int gop_force_mode(UINT32 w, UINT32 h) {
    if (!g_gop || !g_gop->Mode) return -1;
    UINT32 max = g_gop->Mode->MaxMode;
    for (UINT32 i = 0; i < max; i++) {
        UINTN sz = 0;
        EFI_GOP_MODE_INFO *info = 0;
        if (g_gop->QueryMode(g_gop, i, &sz, &info) != EFI_SUCCESS) continue;
        if (!info) continue;
        if (info->HorizontalResolution == w && info->VerticalResolution == h) {
            return g_gop->SetMode(g_gop, i) == EFI_SUCCESS ? 0 : -1;
        }
    }
    return -1;
}

int gop_ready(void) {
    return g_gop && g_gop->Mode && g_gop->Mode->Info;
}

UINT32 gop_width(void)  { return gop_ready() ? g_gop->Mode->Info->HorizontalResolution : 0; }
UINT32 gop_height(void) { return gop_ready() ? g_gop->Mode->Info->VerticalResolution   : 0; }
UINT32 gop_stride(void) { return gop_ready() ? g_gop->Mode->Info->PixelsPerScanLine     : 0; }

UINT32 *gop_framebuffer(void) {
    return gop_ready() ? (UINT32 *)(UINTN)g_gop->Mode->FrameBufferBase : 0;
}

UINTN gop_framebuffer_size(void) {
    return gop_ready() ? g_gop->Mode->FrameBufferSize : 0;
}

void gop_clear(UINT32 color) {
    if (!gop_ready()) return;
    UINT32 w = gop_width(), h = gop_height(), s = gop_stride();
    UINT32 *fb = gop_framebuffer();
    for (UINT32 y = 0; y < h; y++) {
        UINT32 *row = fb + (UINTN)y * s;
        for (UINT32 x = 0; x < w; x++) row[x] = color;
    }
}
