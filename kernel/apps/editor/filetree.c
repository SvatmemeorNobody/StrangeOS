/* filetree.c -- see filetree.h. */

#include "filetree.h"
#include "../app.h"
#include "../../lib/gfx/gfx.h"
#include "../../lib/libc/string.h"   /* strcmp, strncmp */

extern Fat32 *g_root_fs;

 
static void ft_join(char *out, int max, const char *dir, const char *leaf) {
    int i = 0;
    if (!dir || !dir[0]) {
        out[0] = '/'; out[1] = 0; i = 1;
    } else {
        while (dir[i] && i < max - 2) { out[i] = dir[i]; i++; }
        if (i && out[i-1] != '/') { out[i++] = '/'; }
        out[i] = 0;
    }
    int k = 0;
    while (leaf[k] && i < max - 1) { out[i++] = leaf[k++]; }
    out[i] = 0;
}

static void ft_cpy(char *dst, int max, const char *src) {
    int i = 0;
    if (max <= 0) return;
    for (; src[i] && i < max - 1; i++) dst[i] = src[i];
    dst[i] = 0;
}

 
static void ft_project(FileTree *ft) {
    ft->n = 0;
    int hide_depth = -1;           
    for (int i = 0; i < ft->n_nodes && ft->n < FT_MAX_ROWS; i++) {
        FtNode *nd = &ft->nodes[i];
        if (hide_depth >= 0) {
            if (nd->depth > hide_depth) continue;    /* inside a closed dir */
            hide_depth = -1;
        }
        FtRow *r = &ft->rows[ft->n++];
        r->node   = i;
        r->depth  = nd->depth;
        r->is_dir = nd->is_dir;
        r->name   = nd->name;
        if (nd->is_dir && !nd->expanded) hide_depth = nd->depth;
    }
    if (ft->cur >= ft->n) ft->cur = ft->n - 1;
    if (ft->cur < 0) ft->cur = 0;
}

 
static int ft_add_node(FileTree *ft, const Fat32Entry *e, int parent,
                       int depth, const char *dir_path) {
    if (ft->n_nodes >= FT_MAX_NODES) return -1;
    int idx = ft->n_nodes++;
    FtNode *nd = &ft->nodes[idx];
    ft_cpy(nd->name, FT_NAME_MAX, e->name);
    ft_join(nd->path, FT_PATH_MAX, dir_path, e->name);
    nd->parent   = parent;
    nd->depth    = depth;
    nd->is_dir   = fsb_is_dir(e) ? 1 : 0;
    nd->expanded = 0;
    nd->size     = e->size;
    nd->cluster  = e->first_cluster;
    return idx;
}

 
static int ft_list_into(FileTree *ft, UINT32 cluster, int parent, int depth,
                         const char *dir_path) {
    if (!g_root_fs) return 0;
    if (depth > FT_MAX_DEPTH) return 0;

     
    static Fat32Entry e[FAT32_MAX_FILES];
    static Fat32Entry sorted[FAT32_MAX_FILES];

    int n = fat32_list(g_root_fs, cluster, e, FAT32_MAX_FILES);
    if (n < 0) n = 0;
    if (n > FAT32_MAX_FILES) n = FAT32_MAX_FILES;

     
    int m = 0;
    for (int i = 0; i < n; i++) {
        if (e[i].attr & 0x08) continue;
        if (e[i].name[0] == '.') continue;
        sorted[m++] = e[i];
    }
    n = m;

     
    for (int i = 1; i < n; i++) {
        Fat32Entry key = sorted[i];
        int isdir = (key.attr & 0x10) ? 1 : 0;
        int j = i - 1;
        while (j >= 0) {
            int other_dir = (sorted[j].attr & 0x10) ? 1 : 0;
            if (other_dir != isdir) {
                 
                if (other_dir == 1) break;
            } else {
                int a = 0, b = 0, cmp = 0;
                while (sorted[j].name[a] && key.name[b]) {
                    char x = sorted[j].name[a], y = key.name[b];
                    if (x >= 'A' && x <= 'Z') x = (char)(x - 'A' + 'a');
                    if (y >= 'A' && y <= 'Z') y = (char)(y - 'A' + 'a');
                    if (x != y) { cmp = (x > y) ? 1 : -1; break; }
                    a++; b++;
                }
                if (!cmp) {
                     
                    if (!sorted[j].name[a] && key.name[b]) cmp = -1;
                    else if (sorted[j].name[a] && !key.name[b]) cmp = 1;
                }
                if (cmp > 0) { }
                else break;
            }
            sorted[j + 1] = sorted[j];
            j--;
        }
        sorted[j + 1] = key;
    }

    int added = 0;
    for (int i = 0; i < n; i++) {
        if (ft_add_node(ft, &sorted[i], parent, depth, dir_path) >= 0) added++;
    }
    return added;
}


static int ft_expand_node(FileTree *ft, int node) {
    if (node < 0 || node >= ft->n_nodes) return 0;
    FtNode *nd = &ft->nodes[node];
    if (!nd->is_dir) return 0;
    /* already expanded/loaded? */
    for (int i = node + 1; i < ft->n_nodes; i++) {
        if (ft->nodes[i].parent == node) return 0;
        if (ft->nodes[i].depth <= nd->depth) break; /* moved past this subtree */
    }
    if (nd->depth >= FT_MAX_DEPTH) return 0;

    /* build children into temp, then splice right after node */
    static FtNode tmp[FT_MAX_NODES];
    int old_n = ft->n_nodes;
    ft_list_into(ft, nd->cluster, node, nd->depth + 1, nd->path);
    int added = ft->n_nodes - old_n;
    if (added <= 0) return 0;
    if (added > FT_MAX_NODES) added = FT_MAX_NODES;
    for (int i = 0; i < added; i++) tmp[i] = ft->nodes[old_n + i];
    /* remove appended tail */
    ft->n_nodes = old_n;
    if (ft->n_nodes + added > FT_MAX_NODES) { added = FT_MAX_NODES - ft->n_nodes; if (added <= 0) return 0; }

    /* shift nodes after insertion point to make room */
    for (int i = ft->n_nodes - 1; i >= node + 1; i--)
        ft->nodes[i + added] = ft->nodes[i];
    /* insert children right after folder */
    for (int i = 0; i < added; i++)
        ft->nodes[node + 1 + i] = tmp[i];
    /* fix parent indices of moved nodes */
    for (int i = node + 1 + added; i < ft->n_nodes + added; i++) {
        int par = ft->nodes[i].parent;
        if (par > node) ft->nodes[i].parent = par + added;
    }
    ft->n_nodes += added;
    return 1;
}

int ft_build(FileTree *ft, const char *dir) {
    if (!ft) return -1;
    ft->n_nodes = 0;
    ft->n = 0;
    ft->cur = 0;
    ft->top = 0;
    ft_cpy(ft->dir, FT_PATH_MAX, dir ? dir : "");
    if (!g_root_fs) return -1;

     
    UINT32 cluster = FSB_ROOT;
    char root[FT_PATH_MAX];
    ft_cpy(root, FT_PATH_MAX, "");

    if (dir && dir[0] && strcmp(dir, "/") != 0) {
        UINT32 d = FSB_ROOT;
        char leaf[FAT32_NAME_MAX], dircase[FT_PATH_MAX];
        if (fsb_resolve(g_root_fs, dir, &d, leaf, sizeof(leaf),
                        dircase, sizeof(dircase)) != 0) return -1;
        if (!leaf[0]) return -1;
        Fat32Entry e;
        if (fsb_find(g_root_fs, d, leaf, &e) != 0) return -1;
        if (!fsb_is_dir(&e)) return -1;
        cluster = e.first_cluster;
        ft_cpy(root, FT_PATH_MAX, dir);
    }

    ft_list_into(ft, cluster, -1, 0, root);
    ft_project(ft);
    return ft->n;
}

int ft_scroll_to(FileTree *ft, int i) {
    if (i < ft->top) ft->top = i;
    if (ft->view > 0 && i >= ft->top + ft->view) ft->top = i - ft->view + 1;
    if (ft->top < 0) ft->top = 0;
    int max = ft->n - ft->view;
    if (max < 0) max = 0;
    if (ft->top > max) ft->top = max;
    return ft->top;
}

int ft_move(FileTree *ft, int delta) {
    if (ft->n <= 0) return 0;
    int i = ft->cur + delta;
    if (i < 0) i = 0;
    if (i > ft->n - 1) i = ft->n - 1;
    ft->cur = i;
    ft_scroll_to(ft, i);
    return ft->cur;
}

int ft_hit(const FileTree *ft, int my) {
    if (ft->view <= 0) return -1;
    if (my < 0) return -1;
    int i = ft->top + my;
    if (i < 0 || i >= ft->n) return -1;
    return i;
}

int ft_toggle(FileTree *ft, int i) {
    if (i < 0 || i >= ft->n) return 0;
    int node = ft->rows[i].node;
    if (node < 0 || node >= ft->n_nodes) return 0;
    if (!ft->nodes[node].is_dir) return 0;

    int changed = 0;
    if (ft->nodes[node].expanded) {
        ft->nodes[node].expanded = 0;
        changed = 1;
    } else {
        ft_expand_node(ft, node);
        ft->nodes[node].expanded = 1;
        changed = 1;
    }
    ft_project(ft);

     
    for (int r = 0; r < ft->n; r++) {
        if (ft->rows[r].node == node) { ft->cur = r; break; }
    }
    ft_scroll_to(ft, ft->cur);
    return changed;
}

const char *ft_path(const FileTree *ft, int i) {
    if (i < 0 || i >= ft->n) return "";
    int node = ft->rows[i].node;
    if (node < 0 || node >= ft->n_nodes) return "";
    return ft->nodes[node].path;
}

int ft_select_path(FileTree *ft, const char *path) {
    if (!ft || !path || !path[0]) return -1;

     
    for (int i = 0; i < ft->n_nodes; i++) {
        FtNode *nd = &ft->nodes[i];
        if (!nd->is_dir) continue;
        int k = 0;
        while (path[k] == '/') k++;
        if (!path[k]) continue;
         
        int len = 0;
        while (nd->path[len]) len++;
        if (strncmp(path + 0, nd->path, len) != 0) continue;
        if (path[len] != '/' && path[len] != 0) continue;
        ft_expand_node(ft, i);
        nd->expanded = 1;
    }
    ft_project(ft);

    for (int r = 0; r < ft->n; r++) {
        const char *p = ft_path(ft, r);
        if (p && fsb_ieq(p, path)) {
            ft->cur = r;
            ft_scroll_to(ft, r);
            return r;
        }
    }
    return -1;
}
