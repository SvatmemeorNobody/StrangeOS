#ifndef LEMU_H
#define LEMU_H

int lemu_run(const char *path);
int lemu_run_args(const char *path, int argc, const char **argv);
int lemu_is_running(void);
void lemu_init(void);

/* Parse PT_INTERP + DT_NEEDED from an ELF on disk. Returns needed count (>=0). */
int lemu_scan_needed(const char *path, char (*out)[64], int max, char *interp, int interp_sz);

#endif
