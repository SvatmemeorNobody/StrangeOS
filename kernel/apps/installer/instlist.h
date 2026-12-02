 

#ifndef INSTLIST_H
#define INSTLIST_H

 
#define IL_ROW_H        34
#define IL_EXPANDED_ROW_H 78
#define IL_PAD           4

 
typedef struct {
    int pn;          /* number of rows                                  */
    int expanded;     
    int scroll;       
    int content_h;    
    int view_h;       
} InstList;

static int il_row_h(const InstList *l, int i) {
    return (l->expanded & (1 << i)) ? IL_EXPANDED_ROW_H : IL_ROW_H;
}

 
static int il_content_h(const InstList *l) {
    int t = 0;
    for (int i = 0; i < l->pn; i++) t += il_row_h(l, i);
    return t;
}

 
static int il_clamp(const InstList *l, int want) {
    int max = l->content_h - l->view_h;
    if (max < 0) max = 0;
    if (want < 0) want = 0;
    if (want > max) want = max;
    return want;
}

 
static int il_row_top(const InstList *l, int i) {
    int y = 0;
    for (int k = 0; k < i; k++) y += il_row_h(l, k);
    return y - l->scroll;
}

 
static int il_scroll_to_row(const InstList *l, int i) {
    int top = 0;
    for (int k = 0; k < i; k++) top += il_row_h(l, k);
    int bot = top + il_row_h(l, i);
    int s = l->scroll;
    if (top < s) s = top;
    else if (bot > s + l->view_h) s = bot - l->view_h;
    return il_clamp(l, s);
}

 
static int il_hit(const InstList *l, int my) {
    if (my < 0 || my >= l->view_h) return -1;
    int acc = 0;
    for (int i = 0; i < l->pn; i++) {
        int top = acc - l->scroll;
        if (my >= top && my < top + il_row_h(l, i)) return i;
        acc += il_row_h(l, i);
    }
    return -1;
}

 
static int il_scroll_from_track(const InstList *l, int vy, int track_h) {
    if (track_h <= 0 || l->view_h <= 0) return l->scroll;
    int over = l->content_h - l->view_h;
    if (over <= 0) return 0;
    long t = (long)vy * over / l->view_h;
    return il_clamp(l, (int)t);
}

#endif /* INSTLIST_H */
