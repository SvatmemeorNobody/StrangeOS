#ifndef EBS_H
#define EBS_H

#include "lib/efi.h"

int ebs_commit(void);
int ebs_capture_mmap(void);

UINT8 *ebs_mmap_buffer(void);
UINTN  ebs_mmap_size(void);

#define EBS_MMAP_BUF_SIZE (64 * 1024)

#endif
