#include "clip.h"
#include "../../mem/heap.h"

static char  *g_clip;
static int    g_len;

int clip_set(const char *p, int n) {
    if (!p || n < 0) return -1;
    if (n > CLIP_MAX) return -1;          /* refused, not truncated */
    if (n == 0) { clip_clear(); return 0; }
    if (!g_clip) {
        g_clip = (char *)kzalloc((UINTN)CLIP_MAX);
         
        if (!g_clip) { g_len = 0; return -1; }
    }
    for (int i = 0; i < n; i++) g_clip[i] = p[i];
    g_clip[n] = 0;                        /* always terminated */
    g_len = n;
    return 0;
}

const char *clip_get(int *n) {
    if (n) *n = g_len;
    return g_clip ? g_clip : "";
}

int clip_len(void) { return g_len; }

void clip_clear(void) {
    if (g_clip) { for (int i = 0; i < g_len; i++) g_clip[i] = 0; }
    g_len = 0;
}
