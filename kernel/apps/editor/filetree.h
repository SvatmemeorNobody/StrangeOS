 

#ifndef FILETREE_H
#define FILETREE_H

 
#include "../../lib/efi.h"
#include "../../fs/fat32.h"
#include "../../lib/fsbrowse/fsbrowse.h"   /* FSB_ROOT */

#define FT_MAX_ROWS   512     /* visible rows at once            */
#define FT_MAX_NODES  768      
#define FT_NAME_MAX   64
#define FT_PATH_MAX   128      
#define FT_MAX_DEPTH  8        

 
typedef struct {
    char  name[FT_NAME_MAX];
    char  path[FT_PATH_MAX];
    int   parent;
    int   depth;
    int   is_dir;
    int   expanded;
    UINT32 size;
    UINT32 cluster;
} FtNode;

 
typedef struct {
    int   node;
    int   depth;
    int   is_dir;
    const char *name;
} FtRow;

 
typedef struct {
    FtNode nodes[FT_MAX_NODES];
    int    n_nodes;
    FtRow  rows[FT_MAX_ROWS];
    int    n;            /* visible rows                         */
    int    cur;          /* highlighted row                      */
    int    top;          /* first visible row                    */
    int    view;          
    char   dir[FT_PATH_MAX];   
} FileTree;

 
int ft_build(FileTree *ft, const char *dir);

 
int ft_move(FileTree *ft, int delta);

 
int ft_hit(const FileTree *ft, int my);

 
int ft_scroll_to(FileTree *ft, int i);

 
int ft_toggle(FileTree *ft, int i);

 
const char *ft_path(const FileTree *ft, int i);

 
int ft_select_path(FileTree *ft, const char *path);

#endif /* FILETREE_H */
