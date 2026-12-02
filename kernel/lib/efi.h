#ifndef EFI_H
#define EFI_H

#include <stdint.h>

typedef uint8_t  UINT8;
typedef uint16_t UINT16;
typedef uint32_t UINT32;
typedef uint64_t UINT64;
typedef int8_t   INT8;
typedef int16_t  INT16;
typedef int32_t  INT32;
typedef int64_t  INT64;
typedef uint8_t  BOOLEAN;
typedef uint16_t CHAR16;
typedef uint64_t UINTN;
typedef int64_t  INTN;
typedef uint64_t EFI_STATUS;
typedef void    *EFI_HANDLE;
typedef void    *EFI_EVENT;

#define EFI_SUCCESS 0

typedef struct {
    UINT32 Data1;
    UINT16 Data2;
    UINT16 Data3;
    UINT8  Data4[8];
} EFI_GUID;

typedef struct {
    UINT64 Signature;
    UINT32 Revision;
    UINT32 HeaderSize;
    UINT32 CRC32;
    UINT32 Reserved;
} EFI_TABLE_HEADER;

 
#ifndef EFI_INPUT_KEY_DEFINED
#define EFI_INPUT_KEY_DEFINED 1
typedef struct {
    UINT16 ScanCode;
    CHAR16 UnicodeChar;
} EFI_INPUT_KEY;
#endif

typedef struct {
    UINT16 Year;
    UINT8  Month;
    UINT8  Day;
    UINT8  Hour;
    UINT8  Minute;
    UINT8  Second;
    UINT8  Pad1;
    UINT32 Nanosecond;
    INT16  TimeZone;
    UINT8  Daylight;
    UINT8  Pad2;
} EFI_TIME;

typedef struct {
    EFI_STATUS (*Reset)(void *This, BOOLEAN ExtendedVerification);
    EFI_STATUS (*OutputString)(void *This, const CHAR16 *String);
    EFI_STATUS (*TestString)(void *This, const CHAR16 *String);
    EFI_STATUS (*QueryMode)(void *This, UINTN ModeNumber, UINTN *Columns, UINTN *Rows);
    EFI_STATUS (*SetMode)(void *This, UINTN ModeNumber);
    EFI_STATUS (*SetAttribute)(void *This, UINTN Attribute);
    EFI_STATUS (*ClearScreen)(void *This);
    EFI_STATUS (*SetCursorPosition)(void *This, UINTN Column, UINTN Row);
    EFI_STATUS (*EnableCursor)(void *This, BOOLEAN Visible);
    void *Mode;
} EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL;

typedef struct {
    EFI_STATUS (*Reset)(void *This, BOOLEAN ExtendedVerification);
    EFI_STATUS (*ReadKeyStroke)(void *This, EFI_INPUT_KEY *Key);
    EFI_EVENT   WaitForKey;
} EFI_SIMPLE_TEXT_INPUT_PROTOCOL;

/* Simple Pointer (mouse) */
typedef struct {
    UINT64  ResolutionX;
    UINT64  ResolutionY;
    UINT64  ResolutionZ;
    BOOLEAN LeftButton;
    BOOLEAN RightButton;
} EFI_SIMPLE_POINTER_MODE;

typedef struct {
    INT32   RelativeMovementX;
    INT32   RelativeMovementY;
    INT32   RelativeMovementZ;
    BOOLEAN LeftButton;
    BOOLEAN RightButton;
} EFI_SIMPLE_POINTER_STATE;

typedef struct EFI_SIMPLE_POINTER_PROTOCOL {
    EFI_STATUS (*Reset)(struct EFI_SIMPLE_POINTER_PROTOCOL *This, BOOLEAN ExtendedVerification);
    EFI_STATUS (*GetState)(struct EFI_SIMPLE_POINTER_PROTOCOL *This, EFI_SIMPLE_POINTER_STATE *State);
    EFI_EVENT WaitForInput;
    EFI_SIMPLE_POINTER_MODE *Mode;
} EFI_SIMPLE_POINTER_PROTOCOL;

/* Absolute Pointer (tablet) */
typedef struct {
    UINT64 AbsoluteMinX;
    UINT64 AbsoluteMinY;
    UINT64 AbsoluteMinZ;
    UINT64 AbsoluteMaxX;
    UINT64 AbsoluteMaxY;
    UINT64 AbsoluteMaxZ;
    UINT32 Attributes;
} EFI_ABSOLUTE_POINTER_MODE;

typedef struct {
    UINT64 CurrentX;
    UINT64 CurrentY;
    UINT64 CurrentZ;
    UINT32 ActiveButtons;
} EFI_ABSOLUTE_POINTER_STATE;

typedef struct EFI_ABSOLUTE_POINTER_PROTOCOL {
    EFI_STATUS (*Reset)(struct EFI_ABSOLUTE_POINTER_PROTOCOL *This, BOOLEAN ExtendedVerification);
    EFI_STATUS (*GetState)(struct EFI_ABSOLUTE_POINTER_PROTOCOL *This,
                           EFI_ABSOLUTE_POINTER_STATE *State);
    EFI_EVENT WaitForInput;
    EFI_ABSOLUTE_POINTER_MODE *Mode;
} EFI_ABSOLUTE_POINTER_PROTOCOL;

 
typedef struct EFI_RUNTIME_SERVICES {
    EFI_TABLE_HEADER Hdr;
    EFI_STATUS (*GetTime)(EFI_TIME *Time, void *Capabilities);
    EFI_STATUS (*SetTime)(EFI_TIME *Time);
    void *GetWakeupTime;
    void *SetWakeupTime;
    void *SetVirtualAddressMap;
    void *ConvertPointer;
    void *GetVariable;
    void *GetNextVariableName;
    void *SetVariable;
    void *GetNextHighMonotonicCount;
    void *ResetSystem;
} EFI_RUNTIME_SERVICES;

 
typedef struct EFI_BOOT_SERVICES {
    EFI_TABLE_HEADER Hdr;                                        /* 0x00..0x17 */
    void *RaiseTPL;                                              /* 0x18 */
    void *RestoreTPL;                                            /* 0x20 */
    void *AllocatePages;                                         /* 0x28 */
    void *FreePages;                                             /* 0x30 */
    void *GetMemoryMap;                                          /* 0x38 */
    EFI_STATUS (*AllocatePool)(UINTN PoolType, UINTN Size, void **Buffer); /* 0x40 */
    void *FreePool;                                              /* 0x48 */
    UINT8 _pad1[0x140 - 0x50];                                   /* 0x50..0x13F */
    EFI_STATUS (*LocateProtocol)(const EFI_GUID *Protocol,
                                 void *Registration,
                                 void **Interface);              /* 0x140 */
} EFI_BOOT_SERVICES;

typedef struct EFI_SYSTEM_TABLE {
    EFI_TABLE_HEADER Hdr;
    CHAR16 *FirmwareVendor;
    UINT32 FirmwareRevision;
    UINT32 _pad;
    EFI_HANDLE ConsoleInHandle;
    EFI_SIMPLE_TEXT_INPUT_PROTOCOL  *ConIn;
    EFI_HANDLE ConsoleOutHandle;
    EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *ConOut;
    EFI_HANDLE StandardErrorHandle;
    EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *StdErr;
    EFI_RUNTIME_SERVICES *RuntimeServices;
    EFI_BOOT_SERVICES    *BootServices;
    UINTN NumberOfTableEntries;
    void *ConfigurationTable;
} EFI_SYSTEM_TABLE;

#define EfiBootServicesData 4

 

 
#define EFI_SIMPLE_FS_GUID_DATA1 0x964e5b22
#define EFI_SIMPLE_FS_GUID_DATA2 0x6459
#define EFI_SIMPLE_FS_GUID_DATA3 0x11d2

 
#define EFI_FILE_MODE_READ  0x0000000000000001ULL
#define EFI_FILE_DIRECTORY  0x0000000000000010ULL

 
typedef struct EFI_FILE_PROTOCOL {
    UINT64 Revision;
    EFI_STATUS (*Open)(struct EFI_FILE_PROTOCOL *This,
                       struct EFI_FILE_PROTOCOL **NewHandle,
                       UINT16 *FileName, UINT64 OpenMode, UINT64 Attributes);
    EFI_STATUS (*Close)(struct EFI_FILE_PROTOCOL *This);
    EFI_STATUS (*Read)(struct EFI_FILE_PROTOCOL *This, UINTN *BufferSize,
                       void *Buffer);
    EFI_STATUS (*GetPosition)(struct EFI_FILE_PROTOCOL *This, UINT64 *Position);
    EFI_STATUS (*SetPosition)(struct EFI_FILE_PROTOCOL *This, UINT64 Position);
    EFI_STATUS (*GetInfo)(struct EFI_FILE_PROTOCOL *This, EFI_GUID *InformationType,
                          UINTN *BufferSize, void *Buffer);
    EFI_STATUS (*SetInfo)(struct EFI_FILE_PROTOCOL *This, EFI_GUID *InformationType,
                          UINTN *BufferSize, void *Buffer);
    EFI_STATUS (*ReadAt)(struct EFI_FILE_PROTOCOL *This, void *Data, UINTN *BufferSize,
                         void *Offset);
    EFI_STATUS (*WriteAt)(struct EFI_FILE_PROTOCOL *This, void *Data, UINTN *BufferSize,
                          void *Offset);
    EFI_STATUS (*Flush)(struct EFI_FILE_PROTOCOL *This);
} EFI_FILE_PROTOCOL;

 
typedef struct EFI_SIMPLE_FILE_SYSTEM_PROTOCOL {
    UINT64 Revision;
    EFI_STATUS (*OpenVolume)(struct EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *This,
                             EFI_FILE_PROTOCOL **Root);
} EFI_SIMPLE_FILE_SYSTEM_PROTOCOL;

 
typedef struct EFI_BOOT_SERVICES_EXT {
    EFI_TABLE_HEADER Hdr;
    void *RaiseTPL;                 /* 0x18 */
    void *RestoreTPL;               /* 0x20 */
    void *AllocatePages;            /* 0x28 */
    void *FreePages;                /* 0x30 */
    void *GetMemoryMap;             /* 0x38 */
    void *AllocatePool;             /* 0x40 */
    void *FreePool;                 /* 0x48 */
    void *CreateEvent;              /* 0x50 */
    void *SetTimer;                 /* 0x58 */
    void *WaitForEvent;             /* 0x60 */
    void *SignalEvent;              /* 0x68 */
    void *CloseEvent;               /* 0x70 */
    void *CheckEvent;               /* 0x78 */
    void *InstallProtocolInterface; /* 0x80 */
    void *ReinstallProtocolInterface;/* 0x88 */
    void *UninstallProtocolInterface;/* 0x90 */
    void *HandleProtocol;           /* 0x98 */
    void *Reserved;                 /* 0xA0 */
    void *RegisterProtocolNotify;   /* 0xA8 */
    void *LocateHandle;             /* 0xB0 */
    void *LocateDevicePath;         /* 0xB8 */
    void *InstallConfigurationTable;/* 0xC0 */
     
    EFI_STATUS (*LoadImage)(BOOLEAN BootPolicy, EFI_HANDLE ParentImageHandle,
                            void *DevicePath, void *SourceBuffer, UINTN SourceSize,
                            EFI_HANDLE *ImageHandle);            /* 0xC8 */
    EFI_STATUS (*StartImage)(EFI_HANDLE ImageHandle, UINTN *ExitDataSize,
                             UINT16 **ExitData);                 /* 0xD0 */
    void *Exit;                  /* 0xD8 */
    void *UnloadImage;           /* 0xE0 */
    void *ExitBootServices;      /* 0xE8 */
    void *GetNextMonotonicCount; /* 0xF0 */
    void *Stall;                 /* 0xF8 */
    void *SetWatchdogTimer;      /* 0x100 */
    void *ConnectController;     /* 0x108 */
    void *DisconnectController;  /* 0x110 */
    void *OpenProtocol;          /* 0x118 */
    void *CloseProtocol;         /* 0x120 */
    void *OpenProtocolInformation;/* 0x128 */
    void *ProtocolsPerHandle;    /* 0x130 */
    EFI_STATUS (*LocateHandleBuffer)(UINTN SearchType, EFI_GUID *Protocol,
                                     void *Registration, UINTN *NoHandles,
                                     EFI_HANDLE **Buffer);        /* 0x138 */
    EFI_STATUS (*LocateProtocol)(const EFI_GUID *Protocol, void *Registration,
                                 void **Interface);               /* 0x140 */
} EFI_BOOT_SERVICES_EXT;

 
typedef struct EFI_BOOT_SERVICES_HP {
    EFI_TABLE_HEADER Hdr;
    void *pad_18[8];            /* 0x18..0x57 */
    void *pad_58[8];            /* 0x58..0x97 */
    EFI_STATUS (*HandleProtocol)(EFI_HANDLE Handle, EFI_GUID *Protocol,
                                 void **Interface);               /* 0x98 */
} EFI_BOOT_SERVICES_HP;

#endif
