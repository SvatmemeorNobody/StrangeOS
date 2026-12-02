#ifndef ATA_H
#define ATA_H

#include "../lib/efi.h"

#define ATA_SECTOR_SIZE 512

#define ATA_TYPE_PIO  0
#define ATA_TYPE_AHCI 1

typedef struct {
    int      present;
    int      type;          /* ATA_TYPE_* */
    int      is_primary;
    int      is_master;
    UINT16   io_base;       /* 0x1F0 or 0x170 */
    UINT16   ctrl_base;     /* 0x3F6 or 0x376 */
    UINT64   sectors;       /* total LBA28 sectors */
    char     model[41];
    char     serial[21];
    int      lba48;
    void    *ahci_port;     /* HBA_PORT* for AHCI */
    int      ahci_slot;     /* command slot */
} AtaDevice;

int        ata_init(void);
int        ata_count(void);
AtaDevice *ata_get(int idx);

 
int ata_read (AtaDevice *d, UINT32 lba, UINT8 count, void *buf);
int ata_write(AtaDevice *d, UINT32 lba, UINT8 count, const void *buf);

#endif
