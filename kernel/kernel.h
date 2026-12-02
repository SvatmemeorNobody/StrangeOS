#ifndef KERNEL_H
#define KERNEL_H

#include "lib/efi.h"

extern EFI_SYSTEM_TABLE *gST;
extern EFI_HANDLE        gImageHandle;
extern int               g_post_ebs;

void kernel_print(const CHAR16 *str);
void kernel_clear_screen(void);
void kernel_stall(UINTN us);

#endif
