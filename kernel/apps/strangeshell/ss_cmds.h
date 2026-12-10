#ifndef SS_CMDS_H
#define SS_CMDS_H

#include "../../lib/efi.h"

typedef void (*SsOutFn)(const char *line);

void ss_init(SsOutFn out);
void ss_run_command(const char *line);

 
const char *ss_cwd(void);
int ss_complete(const char *prefix, char *out, int outmax);
int ss_match_count(const char *prefix);
const char *ss_cmd_name(int idx);
int ss_cmd_count(void);

#endif
