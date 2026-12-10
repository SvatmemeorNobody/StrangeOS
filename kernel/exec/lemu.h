#ifndef LEMU_H
#define LEMU_H

int lemu_run(const char *path);
int lemu_run_args(const char *path, int argc, const char **argv);
int lemu_is_running(void);
void lemu_init(void);

#endif
