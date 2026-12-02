#ifndef GOP_H
#define GOP_H

#include "../efi.h"

typedef struct {
    UINT32 Version;
    UINT32 HorizontalResolution;
    UINT32 VerticalResolution;
    UINT32 PixelFormat;
    UINT8  PixelInformation[16];
    UINT32 PixelsPerScanLine;
} EFI_GOP_MODE_INFO;

typedef struct {
    UINT32 MaxMode;
    UINT32 Mode;
    EFI_GOP_MODE_INFO *Info;
    UINTN  SizeOfInfo;
    UINT64 FrameBufferBase;
    UINTN  FrameBufferSize;
} EFI_GOP_MODE;

typedef struct {
    EFI_STATUS (*QueryMode)(void *This, UINT32 ModeNumber, UINTN *SizeOfInfo, EFI_GOP_MODE_INFO **Info);
    EFI_STATUS (*SetMode)(void *This, UINT32 ModeNumber);
    void *Blt;
    EFI_GOP_MODE *Mode;
} EFI_GRAPHICS_OUTPUT_PROTOCOL;

#define GOP_RGB(r, g, b) ((UINT32)((b) | ((g) << 8) | ((r) << 16)))

int     gop_init(void);
int     gop_set_best_mode(void);
int     gop_force_mode(UINT32 w, UINT32 h);   /* 0 = success */
int     gop_ready(void);
UINT32  gop_width(void);
UINT32  gop_height(void);
UINT32  gop_stride(void);
UINT32 *gop_framebuffer(void);
UINTN   gop_framebuffer_size(void);
void    gop_clear(UINT32 color);

#endif
