 

#include "disasmview.h"
#include "../app.h"
#include "../../lib/gfx/gfx.h"
#include "../../lib/disasm/disasm.h"
#include "../../fs/fat32.h"
#include "../../lib/fsbrowse/fsbrowse.h"

extern Fat32 *g_root_fs;

int dv_load(DvView *v, const char *path, int *out_of_range) {
    if (!g_root_fs || !path || !path[0]) return -1;
    int i = 0, k = 0;
    while (path[i] && k < DV_PATH_MAX - 1) { v->path[k++] = path[i++]; }
    v->path[k] = 0;

     
    if (out_of_range) *out_of_range = 0;

     
    static UINT8 buf[65536];

     
    UINT32 dc = FSB_ROOT;
    char leaf[FAT32_NAME_MAX], dircase[DV_PATH_MAX];
    if (fsb_resolve(g_root_fs, path, &dc, leaf, sizeof(leaf),
                    dircase, sizeof(dircase)) != 0 || !leaf[0]) {
        v->loaded = 0;
        return -1;
    }
    Fat32Entry e;
    if (fsb_find(g_root_fs, dc, leaf, &e) != 0) { v->loaded = 0; return -1; }
    if (fsb_is_dir(&e)) { v->loaded = 0; return -1; }
    if (e.size > (UINT32)sizeof(buf)) {
         
        if (out_of_range) *out_of_range = 1;
    }

    UINTN got = 0;
    UINTN want = (e.size > (UINT32)sizeof(buf)) ? (UINTN)sizeof(buf) : e.size;
    if (fat32_read_file(g_root_fs, e.first_cluster, (UINT32)want,
                        buf, sizeof buf, &got) != 0) {
        v->loaded = 0;
        return -1;
    }

    v->n = 0;
    v->cur = 0;
    v->top = 0;
    int off = 0;

    while (off < (int)got && v->n < DV_ROWS_MAX) {
        char text[DV_TEXT_MAX];
        unsigned long a = 0;                
        int len = disasm_one(buf + off, (int)got - off, a, text, sizeof text);
        int adv = len;
        if (len <= 0) {
             
            DvRow *r = &v->rows[v->n++];
            r->addr = (unsigned long)off;
            r->len = 1;
            r->bytes[0] = buf[off];
            int t = 0;
            r->text[t++] = 'd'; r->text[t++] = 'b'; r->text[t++] = ' ';
            r->text[t++] = (char)('0' + (buf[off] >> 4));
            r->text[t++] = (char)('0' + (buf[off] & 0xF));
            r->text[t] = 0;
            off++;
            continue;
        }
        DvRow *r = &v->rows[v->n++];
        r->addr = (unsigned long)off;
        r->len = len;
        if (len > 16) len = 16;
        for (int b = 0; b < len; b++) r->bytes[b] = buf[off + b];
        int t = 0;
        for (int c = 0; text[c] && t < DV_TEXT_MAX - 1; c++) r->text[t++] = text[c];
        r->text[t] = 0;
         
        off += adv;
    }
    if (out_of_range && (off < (int)got || (UINTN)got < e.size)) *out_of_range = 1;
    v->loaded = 1;
    return v->n;
}

int dv_reload(DvView *v) {
    int oor = 0;
    return dv_load(v, v->path, &oor);
}

int dv_scroll_to(DvView *v, int i) {
    if (i < v->top) v->top = i;
    if (v->view > 0 && i >= v->top + v->view) v->top = i - v->view + 1;
    if (v->top < 0) v->top = 0;
    int max = v->n - v->view;
    if (max < 0) max = 0;
    if (v->top > max) v->top = max;
    return v->top;
}

int dv_move(DvView *v, int delta) {
    if (v->n <= 0) return 0;
    int i = v->cur + delta;
    if (i < 0) i = 0;
    if (i > v->n - 1) i = v->n - 1;
    v->cur = i;
    dv_scroll_to(v, i);
    return v->cur;
}

int dv_hit(const DvView *v, int my) {
    if (v->view <= 0 || my < 0) return -1;
    int i = v->top + my;
    if (i < 0 || i >= v->n) return -1;
    return i;
}
