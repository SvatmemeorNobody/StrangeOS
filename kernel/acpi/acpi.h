#ifndef ACPI_H
#define ACPI_H

#include "../lib/efi.h"

typedef struct {
    char     Signature[8];
    UINT8    Checksum;
    char     OEMID[6];
    UINT8    Revision;
    UINT32   RsdtAddress;
    UINT32   Length;
    UINT64   XsdtAddress;
    UINT8    ExtendedChecksum;
    UINT8    Reserved[3];
} __attribute__((packed)) RSDP;

typedef struct {
    char     Signature[4];
    UINT32   Length;
    UINT8    Revision;
    UINT8    Checksum;
    char     OEMID[6];
    char     OEMTableID[8];
    UINT32   OEMRevision;
    UINT32   CreatorID;
    UINT32   CreatorRevision;
} __attribute__((packed)) SDTHeader;

typedef struct {
    UINT8  IOAPICID;
    UINT8  Reserved;
    UINT32 IOAPICAddress;
    UINT32 GlobalSystemInterruptBase;
} __attribute__((packed)) MadtIOApic;

typedef struct {
    UINT8  Bus;
    UINT8  Source;
    UINT32 GlobalSystemInterrupt;
    UINT16 Flags;
} __attribute__((packed)) MadtIntOverride;

/* Parsed ACPI info we care about */
typedef struct {
    UINT64 lapic_base;        /* physical MMIO address */
    UINT64 ioapic_base;       /* physical MMIO address */
    UINT32 gsi_base;          /* usually 0 */
    int    have_madt;

    /* FADT/power */
    int    have_fadt;
    UINT32 pm1a_cnt_blk;
    UINT32 pm1b_cnt_blk;
    UINT16 slp_typa;
    UINT16 slp_typb;
    int    have_s5;
     
    UINT8  reset_reg_space;   /* 1=system I/O */
    UINT8  reset_reg_bit_width;
    UINT8  reset_reg_bit_offset;
    UINT8  reset_reg_access_size;
    UINT64 reset_reg_addr;
    UINT8  reset_value;
    int    have_reset_reg;
} AcpiInfo;

int  acpi_init(void);
const AcpiInfo *acpi_info(void);

 
UINT32 acpi_irq_to_gsi(int irq);
 
UINT16 acpi_gsi_flags(UINT32 gsi);

 
int acpi_poweroff(void);
int acpi_reboot(void);

#endif
