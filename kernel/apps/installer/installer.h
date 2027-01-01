#ifndef INSTALLER_H
#define INSTALLER_H

#include "../../lib/efi.h"
#include "../../hw/ata.h"
#include "../../fs/fat32.h"
#include "../../fs/part.h"

 

#define INSTALL_REC_NAME "INSTALL.REC"

 
int  installer_record_exists(void);
int  installer_read_record(UINT32 *out_lba, char *scheme, int *out_cleared);

 
int  installer_mount_esp(Fat32 *fs, AtaDevice *dev);

 
int  installer_write_record(UINT32 lba, const char *scheme, int cleared);
int  installer_install_files(UINT32 target_lba);

 
int  installer_run(void);

 
int  installer_create_target(AtaDevice *dev, int which, int use_gpt,
                            int clear_existing);

#endif
