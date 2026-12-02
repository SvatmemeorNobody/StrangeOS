#ifndef CC_GLOB_H
#define CC_GLOB_H
#define GLOB_NOMATCH 1
typedef struct { int dummy; } glob_t;
int glob(const char *pattern, int flags, int (*errfunc)(const char *, int),
         glob_t *pglob);
void globfree(glob_t *pglob);
#endif
