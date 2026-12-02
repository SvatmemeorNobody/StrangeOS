#ifndef SS_CMDS_H
#define SS_CMDS_H

#include "../../lib/efi.h"

typedef void (*SsOutFn)(const char *line);

void ss_init(SsOutFn out);
void ss_run_command(const char *line);

 
const char *ss_cwd(void);

#endif
