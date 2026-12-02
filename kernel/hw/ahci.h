#ifndef AHCI_H
#define AHCI_H

#include "ata.h"

int ahci_init(void);
int ahci_read(AtaDevice *d, UINT32 lba, UINT8 count, void *buf);
int ahci_write(AtaDevice *d, UINT32 lba, UINT8 count, const void *buf);

#endif
