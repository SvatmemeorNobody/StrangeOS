#ifndef FSBROWSE_H
#define FSBROWSE_H

 

#include "../../fs/fat32.h"

 
#define FSB_ROOT 2

 
#define FSB_PATH_MAX 128

int  fsb_ieq(const char *a, const char *b);
void fsb_upper(char *s);
int  fsb_is_dir(const Fat32Entry *e);
 
int  fsb_hidden(const Fat32Entry *e);

 
int  fsb_list(Fat32 *fs, UINT32 dir, Fat32Entry *out, int max);

 
int  fsb_find(Fat32 *fs, UINT32 dir, const char *name, Fat32Entry *out);

 
int  fsb_resolve(Fat32 *fs, const char *path,
                 UINT32 *dir, char *leaf, int leaf_max,
                 char *dircase, int dircase_max);

 
void fsb_join(char *dst, int max, const char *dircase, const char *leaf);

 
void fsb_parent(const char *path, char *dst, int max);

 
int  fsb_trash(Fat32 *fs, const char *path, char *trashname, int trashname_max);

#endif