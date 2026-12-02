#include "acpi.h"
#include "../kernel.h"
#include "../hw/port.h"

/* EFI Configuration Table GUIDs */
static EFI_GUID g_acpi2_guid = {
    0x8868e871, 0xe4f1, 0x11d3,
    { 0xbc, 0x22, 0x00, 0x80, 0xc7, 0x3c, 0x88, 0x81 }
};
static EFI_GUID g_acpi1_guid = {
    0xeb9d2d30, 0x2d88, 0x11d3,
    { 0x9a, 0x16, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0x4d }
};

static AcpiInfo g_info;

 
static UINT32 g_irq_to_gsi[16];
static UINT16 g_gsi_flags[24];      /* overrides by GSI number */

static int memeq4(const char *a, const char *b) {
    return a[0]==b[0] && a[1]==b[1] && a[2]==b[2] && a[3]==b[3];
}

static int guid_eq(const EFI_GUID *a, const EFI_GUID *b) {
    if (a->Data1 != b->Data1) return 0;
    if (a->Data2 != b->Data2) return 0;
    if (a->Data3 != b->Data3) return 0;
    for (int i = 0; i < 8; i++) if (a->Data4[i] != b->Data4[i]) return 0;
    return 1;
}

typedef struct {
    EFI_GUID VendorGuid;
    void    *VendorTable;
} EFI_CONFIG_TABLE;

 
typedef struct __attribute__((packed)) {
    SDTHeader hdr;
    UINT32 FirmwareCtrl;
    UINT32 Dsdt;
    UINT8  Reserved;
    UINT8  PreferredPmProfile;
    UINT16 SciInt;
    UINT32 SmiCmd;
    UINT8  AcpiEnable;
    UINT8  AcpiDisable;
    UINT8  S4BiosReq;
    UINT8  PstateCnt;
    UINT32 Pm1aEvtBlk;
    UINT32 Pm1bEvtBlk;
    UINT32 Pm1aCntBlk;
    UINT32 Pm1bCntBlk;
    UINT32 Pm2CntBlk;
    UINT32 PmTmrBlk;
    UINT32 Gpe0Blk;
    UINT32 Gpe1Blk;
    UINT8  Pm1EvtLen;
    UINT8  Pm1CntLen;
    UINT8  Pm2CntLen;
    UINT8  PmTmrLen;
    UINT8  Gpe0BlkLen;
    UINT8  Gpe1BlkLen;
    UINT8  Gpe1Base;
    UINT8  CstCnt;
    UINT16 PLvl2Lat;
    UINT16 PLvl3Lat;
    UINT16 FlushSize;
    UINT16 FlushStride;
    UINT8  DutyOffset;
    UINT8  DutyWidth;
    UINT8  DayAlrm;
    UINT8  MonAlrm;
    UINT8  Century;
    UINT16 IaPcBootArch;
    UINT8  Reserved1;
    UINT32 Flags;
     
    UINT8  ResetRegSpace;
    UINT8  ResetRegBitWidth;
    UINT8  ResetRegBitOffset;
    UINT8  ResetRegAccessSize;
    UINT64 ResetRegAddr;
    UINT8  ResetValue;
    UINT8  Reserved2[3];
    UINT64 X_FirmwareCtrl;
    UINT64 X_Dsdt;
} AcpiFadt;

static UINT16 parse_s5_slp(const UINT8 *dsdt, UINT32 len, int is_a) {
     
    for (UINT32 i = 0; i + 6 < len; i++) {
        if (dsdt[i]=='_' && dsdt[i+1]=='S' && dsdt[i+2]=='5' && dsdt[i+3]=='_') {
             
            UINT8 *p = (UINT8 *)(UINTN)(dsdt + i);
            /* common: 5F 53 35 5F 12 ... */
            p += 4; /* skip _S5_ */
            if (*p == 0x12) { /* PkgOp */
                p++;
                UINT8 pkglen = *p++;
                if ((pkglen >> 6) != 0) { /* skip extra pkglen bytes */
                    UINT8 bytes = (pkglen >> 6);
                    p += bytes;
                }
                p++; /* num elements */
                UINT16 vals[2] = {0,0};
                int vi = 0;
                UINT8 *end = (UINT8 *)(UINTN)(dsdt + i + 16);
                while (p < end && vi < 2) {
                    if (*p == 0x0A) { p++; vals[vi++] = *p++; } /* BytePrefix */
                    else if (*p == 0x0B) { p++; vals[vi++] = *(UINT16 *)(UINTN)p; p += 2; }
                    else if (*p == 0x00) { vals[vi++] = 0; p++; } /* ZeroOp */
                    else if (*p == 0x01) { vals[vi++] = 1; p++; } /* OneOp */
                    else p++;
                }
                return is_a ? vals[0] : (vi > 1 ? vals[1] : vals[0]);
            }
        }
    }
    return 0;
}

static void parse_fadt(const SDTHeader *hdr) {
    if (hdr->Length < sizeof(SDTHeader) + 64) return;
    const AcpiFadt *f = (const AcpiFadt *)hdr;
    g_info.have_fadt = 1;
    g_info.pm1a_cnt_blk = f->Pm1aCntBlk;
    g_info.pm1b_cnt_blk = f->Pm1bCntBlk;

     
    if (hdr->Length >= 116) { /* up to ResetValue */
        g_info.reset_reg_space = f->ResetRegSpace;
        g_info.reset_reg_bit_width = f->ResetRegBitWidth;
        g_info.reset_reg_bit_offset = f->ResetRegBitOffset;
        g_info.reset_reg_access_size = f->ResetRegAccessSize;
        g_info.reset_reg_addr = f->ResetRegAddr;
        g_info.reset_value = f->ResetValue;
        if ((f->Flags & (1u << 10)) && f->ResetRegSpace == 1 && f->ResetRegAddr) {
            g_info.have_reset_reg = 1;
        }
    }

    /* Find DSDT and parse _S5 */
    UINT64 dsdt_addr = f->Dsdt;
    if (hdr->Length >= sizeof(AcpiFadt) && f->X_Dsdt) dsdt_addr = f->X_Dsdt;
    if (dsdt_addr) {
        SDTHeader *dsdt = (SDTHeader *)(UINTN)dsdt_addr;
        if (dsdt && dsdt->Length > sizeof(SDTHeader)) {
            g_info.slp_typa = parse_s5_slp((UINT8 *)dsdt, dsdt->Length, 1);
            g_info.slp_typb = parse_s5_slp((UINT8 *)dsdt, dsdt->Length, 0);
            g_info.have_s5 = 1;
        }
    }
}

static void parse_madt(const SDTHeader *hdr) {
    const UINT8 *p = (const UINT8 *)hdr + sizeof(SDTHeader);
    const UINT8 *end = (const UINT8 *)hdr + hdr->Length;

     
    g_info.lapic_base = *(const UINT32 *)p;
    p += 8;

    while (p + 2 <= end) {
        UINT8 type = p[0];
        UINT8 len  = p[1];
        if (len < 2) break;

        if (type == 1) {                                    /* I/O APIC */
            const MadtIOApic *io = (const MadtIOApic *)(p + 2);
            g_info.ioapic_base = io->IOAPICAddress;
            g_info.gsi_base    = io->GlobalSystemInterruptBase;
        } else if (type == 2) {                             /* Int Source Override */
            const MadtIntOverride *ov = (const MadtIntOverride *)(p + 2);
            if (ov->Source < 16) {
                g_irq_to_gsi[ov->Source] = ov->GlobalSystemInterrupt;
                if (ov->GlobalSystemInterrupt < 24) {
                    g_gsi_flags[ov->GlobalSystemInterrupt] = ov->Flags;
                }
            }
        } else if (type == 5) {                             /* LAPIC Address Override */
            /* 2 reserved bytes then u64 base */
            g_info.lapic_base = *(const UINT64 *)(p + 4);
        }
        p += len;
    }
    g_info.have_madt = 1;
}

int acpi_init(void) {
    /* Defaults */
    for (int i = 0; i < 16; i++) g_irq_to_gsi[i] = (UINT32)i;
    g_info.have_madt = 0;
    g_info.have_fadt = 0;
    g_info.have_s5 = 0;
    g_info.have_reset_reg = 0;
    g_info.pm1a_cnt_blk = 0;
    g_info.pm1b_cnt_blk = 0;
    g_info.slp_typa = 0;
    g_info.slp_typb = 0;

    if (!gST || !gST->ConfigurationTable) return -1;

    EFI_CONFIG_TABLE *ct = (EFI_CONFIG_TABLE *)gST->ConfigurationTable;
    UINTN n = gST->NumberOfTableEntries;

    RSDP *rsdp = 0;
    for (UINTN i = 0; i < n; i++) {
        if (guid_eq(&ct[i].VendorGuid, &g_acpi2_guid) ||
            guid_eq(&ct[i].VendorGuid, &g_acpi1_guid)) {
            rsdp = (RSDP *)ct[i].VendorTable;
            break;
        }
    }
    if (!rsdp) return -1;
    if (rsdp->Signature[0] != 'R' || rsdp->Signature[1] != 'S' ||
        rsdp->Signature[2] != 'D' || rsdp->Signature[3] != ' ') return -1;

    /* Walk XSDT (rev >= 2) or RSDT */
    if (rsdp->Revision >= 2 && rsdp->XsdtAddress) {
        SDTHeader *xsdt = (SDTHeader *)(UINTN)rsdp->XsdtAddress;
        UINT32 n_entries = (xsdt->Length - sizeof(SDTHeader)) / 8;
        UINT64 *entries = (UINT64 *)((UINT8 *)xsdt + sizeof(SDTHeader));
        for (UINT32 i = 0; i < n_entries; i++) {
            SDTHeader *h = (SDTHeader *)(UINTN)entries[i];
            if (!h) continue;
            if (memeq4(h->Signature, "APIC")) parse_madt(h);
            else if (memeq4(h->Signature, "FACP")) parse_fadt(h);
        }
    } else {
        SDTHeader *rsdt = (SDTHeader *)(UINTN)rsdp->RsdtAddress;
        UINT32 n_entries = (rsdt->Length - sizeof(SDTHeader)) / 4;
        UINT32 *entries = (UINT32 *)((UINT8 *)rsdt + sizeof(SDTHeader));
        for (UINT32 i = 0; i < n_entries; i++) {
            SDTHeader *h = (SDTHeader *)(UINTN)entries[i];
            if (!h) continue;
            if (memeq4(h->Signature, "APIC")) parse_madt(h);
            else if (memeq4(h->Signature, "FACP")) parse_fadt(h);
        }
    }
    return (g_info.have_madt || g_info.have_fadt) ? 0 : -1;
}

const AcpiInfo *acpi_info(void) { return &g_info; }

UINT32 acpi_irq_to_gsi(int irq) {
    if (irq < 0 || irq >= 16) return (UINT32)irq;
    return g_irq_to_gsi[irq];
}

UINT16 acpi_gsi_flags(UINT32 gsi) {
    if (gsi >= 24) return 0;
    return g_gsi_flags[gsi];
}

int acpi_poweroff(void) {
    if (!g_info.have_fadt) return 0;
    if (g_info.pm1a_cnt_blk) {
        UINT16 v = (UINT16)((g_info.slp_typa & 7) << 10) | (1u << 13);
        outw((UINT16)g_info.pm1a_cnt_blk, v);
        if (g_info.pm1b_cnt_blk) {
            UINT16 v2 = (UINT16)((g_info.slp_typb & 7) << 10) | (1u << 13);
            outw((UINT16)g_info.pm1b_cnt_blk, v2);
        }
        return 1;
    }
    return 0;
}

int acpi_reboot(void) {
    if (g_info.have_reset_reg && g_info.reset_reg_space == 1 && g_info.reset_reg_addr <= 0xFFFF) {
        UINT16 port = (UINT16)g_info.reset_reg_addr;
        UINT8 val = g_info.reset_value;
         
        if (g_info.reset_reg_access_size == 2) outw(port, (UINT16)val);
        else if (g_info.reset_reg_access_size == 3) outl(port, (UINT32)val);
        else outb(port, val);
        return 1;
    }
    return 0;
}
