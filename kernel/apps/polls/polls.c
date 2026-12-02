#include "polls.h"
#include "../../kernel.h"
#include "../../lib/gfx/gfx.h"
#include "../../lib/theme/theme.h"
#include "../../lib/rtc/rtc.h"
#include "../../fs/fat32.h"
#include "../../net/net.h"
#include "../../net/tls/tls.h"
#include "../../gui/icons.h"

/* provided by net.c and tls.c */
extern int    net_dns(const char *host, UINT32 *out_ip);
extern int    tls_connect(UINT32 ip, UINT16 port, const char *hostname);
extern int    tls_write(int h, const void *data, int len);
extern int    tls_read(int h, void *buf, int max);
extern void   tls_close(int h);
extern int    tls_last_error(void);
extern UINT64 net_tsc(void);
extern UINT64 net_tsc_hz(void);
extern void   kernel_stall(UINTN us);

#define POLLS_HOST   "strangeos-polls.pcs514142.workers.dev"
#define ID_FILE      "polls.id"
#define ID_LEN       32
#define REFRESH_SEC  300

typedef struct { int id; char author[24]; char question[96]; } PollEntry;
typedef struct { int id; char label[48]; int votes; } PollOption;

typedef struct {
    char id[ID_LEN + 1];
    int  have_id;

    int  view;
    int  tab;
    int  sel;
    int  n_polls;
    PollEntry polls[12];

    int  detail_id;
    char detail_question[128];
    char detail_author[24];
    int  n_options;
    PollOption options[8];
    int  opt_focus;
    int  voted_for;
    char note[128];
    int  note_len;
    int  note_active;

    UINT64 last_refresh;
    char   status[64];
} PollsState;

 

static int polls_http(const char *method,
                      const char *path,
                      const char *body,
                      char *resp, int resp_max, int *resp_len) {
    if (resp_len) *resp_len = 0;

    UINT32 ip = 0;
    int rc = net_dns(POLLS_HOST, &ip);
    if (rc != 0) return -1;              /* dns failed */

     
    kernel_stall(100000);                 /* 100 ms */

    int h = tls_connect(ip, 443, POLLS_HOST);
    if (h < 0) return h;                  /* -1..-8 from net_tcp_connect */

    char req[768];
    int n = 0;
    while (*method) req[n++] = *method++;
    req[n++] = ' ';
    while (*path) req[n++] = *path++;
    const char *a = " HTTP/1.1\r\nHost: ";
    while (*a) req[n++] = *a++;
    const char *host = POLLS_HOST;
    while (*host) req[n++] = *host++;

    if (body) {
        const char *b = "\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: ";
        while (*b) req[n++] = *b++;
        int blen = 0; while (body[blen]) blen++;
        char nb[12]; int ni = 0;
        if (blen == 0) nb[ni++] = '0';
        while (blen) { nb[ni++] = '0' + (blen % 10); blen /= 10; }
        while (ni) req[n++] = nb[--ni];
        const char *c = "\r\n\r\n";
        while (*c) req[n++] = *c++;
        while (*body) req[n++] = *body++;
    } else {
        const char *b = "\r\nUser-Agent: " NET_UA "\r\nConnection: close\r\n\r\n";
        while (*b) req[n++] = *b++;
    }

    if (tls_write(h, req, n) < 0) {
        tls_close(h);
        return -100;                     /* tls_write failed */
    }

    int total = 0;
    for (;;) {
        int r = tls_read(h, resp + total, resp_max - total - 1);
        if (r <= 0) break;
        total += r;
        if (total >= resp_max - 1) break;
    }
    resp[total] = 0;
    tls_close(h);
    if (resp_len) *resp_len = total;
    return 0;
}

static char *http_body(char *resp, int len) {
    for (int i = 0; i + 3 < len; i++)
        if (resp[i]=='\r' && resp[i+1]=='\n' && resp[i+2]=='\r' && resp[i+3]=='\n')
            return resp + i + 4;
    return resp;
}

 

static const char *json_value(const char *s, const char *key) {
    if (!s) return 0;
    int klen = 0; while (key[klen]) klen++;
    for (const char *p = s; *p; p++) {
        if (*p != '"') continue;
        int ok = 1;
        for (int i = 0; i < klen; i++) if (p[1+i] != key[i]) { ok = 0; break; }
        if (!ok) continue;
        if (p[1+klen] != '"') continue;
        const char *q = p + klen + 2;
        while (*q == ' ' || *q == ':') q++;
        return q;
    }
    return 0;
}

static int json_int_at(const char *p) {
    while (*p == '"' || *p == ' ') p++;
    int v = 0;
    while (*p >= '0' && *p <= '9') { v = v*10 + (*p - '0'); p++; }
    return v;
}

static int json_str_at(const char *p, char *out, int max) {
    if (*p != '"') { out[0] = 0; return 0; }
    p++;
    int i = 0;
    while (*p && *p != '"' && i < max - 1) {
        if (*p == '\\' && p[1]) p++;
        out[i++] = *p++;
    }
    out[i] = 0;
    return i;
}

 

static void gen_id(char *out) {
    static const char hex[] = "0123456789abcdef";
    RtcTime rt; rtc_read(&rt);
    UINT64 seed = rtc_to_unix(&rt) ^ net_tsc() ^ ((UINT64)(UINTN)out);
    for (int i = 0; i < ID_LEN; i++) {
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        out[i] = hex[seed & 0xF];
    }
    out[ID_LEN] = 0;
}

static int id_load(char *out) {
    extern Fat32 *g_root_fs;
    if (!g_root_fs) return -1;
    static Fat32Entry entries[FAT32_MAX_FILES];
    int n = fat32_list(g_root_fs, g_root_fs->root_cluster, entries, FAT32_MAX_FILES);
    for (int i = 0; i < n; i++) {
        if (entries[i].attr & 0x10) continue;
        const char *a = entries[i].name;
        const char *b = ID_FILE;
        int ok = 1;
        while (*a && *b) {
            char ca = *a, cb = *b;
            if (ca >= 'a' && ca <= 'z') ca -= 32;
            if (cb >= 'a' && cb <= 'z') cb -= 32;
            if (ca != cb) { ok = 0; break; }
            a++; b++;
        }
        if (!ok || *a || *b) continue;
        static UINT8 buf[64];
        UINTN got = 0;
        if (fat32_read_file(g_root_fs, entries[i].first_cluster,
                            entries[i].size, buf, sizeof(buf) - 1, &got) != 0) return -1;
        if (got < ID_LEN) return -1;
        for (int k = 0; k < ID_LEN; k++) out[k] = (char)buf[k];
        out[ID_LEN] = 0;
        return 0;
    }
    return -1;
}

static int id_save(const char *id) {
    extern Fat32 *g_root_fs;
    if (!g_root_fs) return -1;
    return fat32_write_file(g_root_fs, g_root_fs->root_cluster,
                            ID_FILE, id, ID_LEN) == 0 ? 0 : -1;
}

 

static void set_status(PollsState *st, const char *msg) {
    int k = 0;
    while (msg[k] && k < 60) { st->status[k] = msg[k]; k++; }
    st->status[k] = 0;
}

static void polls_fetch(PollsState *st) {
    char path[64];
    int n = 0;
    const char *pfx = "/v1/polls?kind=";
    while (*pfx) path[n++] = *pfx++;
    path[n++] = '0' + (st->tab == 0 ? 0 : 1);
    path[n] = 0;

    static char buf[8192];
    int len = 0;
    int rc = polls_http("GET", path, 0, buf, sizeof(buf), &len);
    if (rc != 0) {
        char m[32]; int k = 0;
        const char *p = "net err ";
        while (*p) m[k++] = *p++;
        if (rc < 0) { m[k++] = '-'; rc = -rc; }
        char d[8]; int di = 0;
        if (rc == 0) d[di++] = '0';
        while (rc) { d[di++] = '0' + (rc % 10); rc /= 10; }
        while (di) m[k++] = d[--di];
        m[k] = 0;
        set_status(st, m);
        st->n_polls = 0;
        return;
    }

    char *body = http_body(buf, len);
    st->n_polls = 0;

    const char *arr = json_value(body, "polls");
    if (!arr || *arr != '[') { set_status(st, "no polls"); return; }
    arr++;

    while (*arr && *arr != ']' && st->n_polls < 12) {
        while (*arr && *arr != '{' && *arr != ']') arr++;
        if (*arr != '{') break;
        arr++;
        PollEntry *e = &st->polls[st->n_polls];
        const char *v;
        v = json_value(arr, "id");       if (v) e->id = json_int_at(v);
        v = json_value(arr, "author");   if (v) json_str_at(v, e->author, sizeof(e->author));
        v = json_value(arr, "question"); if (v) json_str_at(v, e->question, sizeof(e->question));
        st->n_polls++;

        int depth = 1;
        while (*arr && depth > 0) {
            if (*arr == '{') depth++;
            else if (*arr == '}') depth--;
            else if (*arr == '"') { arr++; while (*arr && *arr != '"') { if (*arr=='\\' && arr[1]) arr++; arr++; } }
            arr++;
        }
        while (*arr == ',' || *arr == ' ') arr++;
    }

    char m[24]; int k = 0;
    const char *p = "loaded ";
    while (*p) m[k++] = *p++;
    m[k++] = '0' + (st->n_polls / 10) % 10;
    m[k++] = '0' + st->n_polls % 10;
    m[k] = 0;
    set_status(st, m);
}

static void polls_fetch_detail(PollsState *st, int id) {
    char path[32];
    int n = 0;
    const char *pfx = "/v1/polls/";
    while (*pfx) path[n++] = *pfx++;
    char nb[8]; int ni = 0;
    if (id == 0) nb[ni++] = '0';
    while (id) { nb[ni++] = '0' + (id % 10); id /= 10; }
    while (ni) path[n++] = nb[--ni];
    path[n] = 0;

    static char buf[8192];
    int len = 0;
    int rc = polls_http("GET", path, 0, buf, sizeof(buf), &len);
    if (rc != 0) { set_status(st, "detail fetch failed"); return; }

    char *body = http_body(buf, len);
    const char *v;
    v = json_value(body, "question");  if (v) json_str_at(v, st->detail_question, sizeof(st->detail_question));
    v = json_value(body, "author");    if (v) json_str_at(v, st->detail_author, sizeof(st->detail_author));
    v = json_value(body, "id");        if (v) st->detail_id = json_int_at(v);

    st->n_options = 0;
    const char *arr = json_value(body, "options");
    if (arr && *arr == '[') {
        arr++;
        while (*arr && *arr != ']' && st->n_options < 8) {
            while (*arr && *arr != '{' && *arr != ']') arr++;
            if (*arr != '{') break;
            arr++;
            PollOption *o = &st->options[st->n_options];
            const char *ov;
            ov = json_value(arr, "id");         if (ov) o->id    = json_int_at(ov);
            ov = json_value(arr, "label");      if (ov) json_str_at(ov, o->label, sizeof(o->label));
            ov = json_value(arr, "vote_count"); if (ov) o->votes = json_int_at(ov);
            st->n_options++;
            int depth = 1;
            while (*arr && depth > 0) {
                if (*arr == '{') depth++;
                else if (*arr == '}') depth--;
                else if (*arr == '"') { arr++; while (*arr && *arr != '"') { if (*arr=='\\' && arr[1]) arr++; arr++; } }
                arr++;
            }
            while (*arr == ',' || *arr == ' ') arr++;
        }
    }
}

static void polls_cast_vote(PollsState *st) {
    if (st->voted_for >= 0) return;
    if (st->opt_focus < 0 || st->opt_focus >= st->n_options) return;

    /* Build POST body */
    char body[512];
    int n = 0;
    const char *a = "{\"poll_id\":";
    while (*a) body[n++] = *a++;
    char nb[8]; int ni = 0; int v = st->detail_id;
    if (v == 0) nb[ni++] = '0';
    while (v) { nb[ni++] = '0' + (v % 10); v /= 10; }
    while (ni) body[n++] = nb[--ni];

    const char *b = ",\"option_id\":";
    while (*b) body[n++] = *b++;
    ni = 0; v = st->options[st->opt_focus].id;
    if (v == 0) nb[ni++] = '0';
    while (v) { nb[ni++] = '0' + (v % 10); v /= 10; }
    while (ni) body[n++] = nb[--ni];

    const char *c = ",\"voter_hash\":\"";
    while (*c) body[n++] = *c++;
    for (int i = 0; i < ID_LEN; i++) body[n++] = st->id[i];
    body[n++] = '"';

    if (st->note_len > 0) {
        const char *e = ",\"note\":\"";
        while (*e) body[n++] = *e++;
        for (int i = 0; i < st->note_len; i++) {
            char ch = st->note[i];
            if (ch == '"' || ch == '\\') body[n++] = '\\';
            body[n++] = ch;
        }
        body[n++] = '"';
    }
    body[n++] = '}';
    body[n] = 0;

    static char resp[2048];
    int rlen = 0;
    int rc = polls_http("POST", "/v1/vote", body, resp, sizeof(resp), &rlen);
    if (rc != 0) {
        char m[32]; int k = 0;
        const char *p = "vote err ";
        while (*p) m[k++] = *p++;
        if (rc < 0) { m[k++] = '-'; rc = -rc; }
        char d[8]; int di = 0;
        if (rc == 0) d[di++] = '0';
        while (rc) { d[di++] = '0' + (rc % 10); rc /= 10; }
        while (di) m[k++] = d[--di];
        m[k] = 0;
        set_status(st, m);
        return;
    }

    char *rb = http_body(resp, rlen);
    if (rb && rb[0] == '{' &&
        json_value(rb, "status") &&
        !json_value(rb, "error")) {
        st->voted_for = st->opt_focus;
        polls_fetch_detail(st, st->detail_id);
        set_status(st, "vote cast");
    } else if (rb && json_value(rb, "error")) {
        const char *e = json_value(rb, "error");
        char m[40]; int k = 0;
        const char *p = "server: ";
        while (*p) m[k++] = *p++;
        json_str_at(e, m + k, 36);
        set_status(st, m);
    } else {
        set_status(st, "unknown response");
    }
}

 

static void polls_open(Window *w) {
    PollsState *st = (PollsState *)w->state;
    if (!st) return;

    st->view = 0;
    st->tab = 0;
    st->sel = 0;
    st->n_polls = 0;
    st->voted_for = -1;
    st->note_len = 0;
    st->note_active = 0;
    st->last_refresh = 0;

    if (id_load(st->id) == 0) {
        st->have_id = 1;
        st->view = 1;
        polls_fetch(st);
        st->last_refresh = net_tsc();
    } else {
        gen_id(st->id);
        st->have_id = 0;
        set_status(st, "first run - press enter to save id");
    }
}

static void polls_close(Window *w) { (void)w; }

static void polls_tick(Window *w) {
    PollsState *st = (PollsState *)w->state;
    if (!st || st->view != 1) return;
    if (st->note_active) return;

    UINT64 now = net_tsc();
    UINT64 interval = net_tsc_hz() * REFRESH_SEC;
    if (st->last_refresh == 0) { st->last_refresh = now; return; }
    if (now - st->last_refresh < interval) return;
    st->last_refresh = now;
    polls_fetch(st);
}

 

static int draw_tabs(PollsState *st, int cx, int cy, int cw, int pad) {
    const Theme *T = theme_current();
    int y = cy + pad;
    int tab_w = 110, tab_h = 26;
    int gap = 4;
    const char *labels[2] = { "Official", "Community" };

    for (int i = 0; i < 2; i++) {
        int tx = cx + pad + i * (tab_w + gap);
        int active = (st->tab == i);
        UINT32 bg = active ? T->win_bg : T->tile_bg;
        UINT32 fg = active ? T->win_text : T->win_text_dim;
        gfx_fill_rounded_rect(tx, y, tab_w, tab_h, 6, bg);
        gfx_draw_rect(tx, y, tab_w, tab_h, T->win_border);
        int lw = gfx_string_width(labels[i], 1);
        gfx_draw_string(labels[i], tx + (tab_w - lw)/2, y + (tab_h - 8)/2, fg);
        if (active) gfx_fill_rect(tx + 8, y + tab_h - 3, tab_w - 16, 2, T->accent);
    }
    return y + tab_h + 10;
}

static void polls_draw(Window *w, int cx, int cy, int cw, int ch) {
    PollsState *st = (PollsState *)w->state;
    if (!st) return;
    const Theme *T = theme_current();
    gfx_fill_rect(cx, cy, cw, ch, T->win_bg);

    int pad = 16;
    int y = cy + pad;
    gfx_draw_string_scaled("Polls", cx + pad, y, 2, T->win_text);
    y += 28;

    if (st->view == 0) {
        gfx_draw_string("Welcome to Polls.", cx + pad, y, T->win_text); y += 18;
        y += 8;
        gfx_draw_string("Your identity is generated locally.", cx + pad, y, T->win_text_dim); y += 14;
        gfx_draw_string("It is your account - no password, no signup.", cx + pad, y, T->win_text_dim); y += 14;
        gfx_draw_string("Store it. If you lose it, you lose your votes.", cx + pad, y, T->win_text_dim); y += 28;
        gfx_draw_string("Identity:", cx + pad, y, T->win_text_dim); y += 16;
        int id_w = ID_LEN * 8 + 16;
        gfx_fill_rounded_rect(cx + pad, y, id_w, 24, 4, T->tile_bg);
        gfx_draw_rect(cx + pad, y, id_w, 24, T->win_border);
        gfx_draw_string(st->id, cx + pad + 8, y + 8, T->win_text);
        y += 32; y += 8;
        gfx_draw_string("Press ENTER to continue.", cx + pad, y, T->accent);
        y += 24;
        if (st->status[0]) gfx_draw_string(st->status, cx + pad, y, T->win_text_dim);
        return;
    }

    if (st->view == 1) {
        y = draw_tabs(st, cx, cy + 28, cw, pad);
        y += 6;
        if (st->n_polls == 0) {
            gfx_draw_string("No polls yet.", cx + pad, y, T->win_text_dim); y += 20;
            if (st->status[0]) gfx_draw_string(st->status, cx + pad, y, T->win_text_dim);
        } else {
            for (int i = 0; i < st->n_polls; i++) {
                PollEntry *e = &st->polls[i];
                int row_h = 40;
                if (i == st->sel)
                    gfx_fill_rounded_rect(cx + pad - 4, y - 2, cw - pad * 2 + 8, row_h, 4, T->tile_focus);
                gfx_draw_string(e->question, cx + pad, y + 4, T->win_text);
                char sub[64]; int sl = 0;
                const char *b = "by "; while (*b) sub[sl++] = *b++;
                for (int k = 0; e->author[k] && sl < 60; k++) sub[sl++] = e->author[k];
                sub[sl] = 0;
                gfx_draw_string(sub, cx + pad, y + 20, T->win_text_dim);
                y += row_h;
            }
        }
        int fy = cy + ch - 24;
        char buf[64]; int bl = 0;
        const char *b = "id ";
        while (*b) buf[bl++] = *b++;
        for (int k = 0; k < 12; k++) buf[bl++] = st->id[k];
        buf[bl++] = '.'; buf[bl++] = '.'; buf[bl++] = '.';
        buf[bl] = 0;
        gfx_draw_string(buf, cx + pad, fy, T->win_text_dim);
        const char *hint = "left/right = tab   R = refresh";
        int hw = gfx_string_width(hint, 1);
        gfx_draw_string(hint, cx + cw - pad - hw, fy, T->win_text_dim);
        return;
    }

    if (st->view == 2) {
        gfx_draw_string(st->detail_question, cx + pad, y, T->win_text); y += 20;
        char sub[64]; int sl = 0;
        const char *b = "by "; while (*b) sub[sl++] = *b++;
        for (int k = 0; st->detail_author[k] && sl < 60; k++) sub[sl++] = st->detail_author[k];
        sub[sl] = 0;
        gfx_draw_string(sub, cx + pad, y, T->win_text_dim);
        y += 24;

        int bar_x = cx + pad + 200;
        int bar_w = cw - pad * 2 - 200 - 40;
        int total = 0;
        for (int i = 0; i < st->n_options; i++) total += st->options[i].votes;
        if (total == 0) total = 1;

        for (int i = 0; i < st->n_options; i++) {
            PollOption *o = &st->options[i];
            if (i == st->opt_focus && st->voted_for < 0)
                gfx_fill_rounded_rect(cx + pad - 4, y - 2, cw - pad * 2 + 8, 24, 4, T->tile_focus);
            gfx_draw_string(o->label, cx + pad, y + 4, T->win_text);
            int bw = (o->votes * bar_w) / total;
            gfx_fill_rect(bar_x, y + 4, bar_w, 12, T->tile_bg);
            if (bw > 0) gfx_fill_rect(bar_x, y + 4, bw, 12, T->accent);
            char nb[8]; int ni = 0; int v = o->votes;
            if (v == 0) nb[ni++] = '0';
            while (v) { nb[ni++] = '0' + (v % 10); v /= 10; }
            nb[ni] = 0;
            gfx_draw_string(nb, bar_x + bar_w + 8, y + 4, T->win_text_dim);
            y += 26;
        }
        y += 8;

        gfx_draw_string("Note:", cx + pad, y, T->win_text_dim); y += 14;
        UINT32 nbg = st->note_active ? T->accent : T->tile_bg;
        gfx_fill_rounded_rect(cx + pad, y, cw - pad * 2, 40, 4, nbg);
        if (st->note_len > 0) {
            char nb[42]; int n = 0;
            for (int k = 0; k < st->note_len && k < 40; k++) nb[n++] = st->note[k];
            nb[n] = 0;
            gfx_draw_string(nb, cx + pad + 8, y + 8, T->win_text);
        } else {
            gfx_draw_string(st->note_active ? "type..." : "press N to add a note",
                            cx + pad + 8, y + 8, T->win_text_dim);
        }
        y += 48;

        if (st->voted_for >= 0) gfx_draw_string("Vote cast.", cx + pad, y, T->accent);
        else gfx_draw_string("ENTER = vote   N = note   ESC = back",
                             cx + pad, y, T->win_text_dim);
        y += 20;
        if (st->status[0]) gfx_draw_string(st->status, cx + pad, y, T->win_text_dim);
    }
}

static int polls_key(Window *w, EFI_INPUT_KEY *key) {
    PollsState *st = (PollsState *)w->state;
    if (!st) return 1;

    if (st->view == 0) {
        if (key->UnicodeChar == 13) {
            id_save(st->id);
            st->have_id = 1;
            st->view = 1;
            polls_fetch(st);
            st->last_refresh = net_tsc();
        }
        return 1;
    }

    if (st->note_active) {
        if (key->UnicodeChar == 13) { st->note_active = 0; return 1; }
        if (key->UnicodeChar == 8)  { if (st->note_len > 0) { st->note_len--; st->note[st->note_len] = 0; } return 1; }
        if (key->UnicodeChar >= 32 && key->UnicodeChar < 127 && st->note_len < 120) {
            st->note[st->note_len++] = (char)key->UnicodeChar;
            st->note[st->note_len] = 0;
        }
        return 1;
    }

    if (st->view == 1) {
        if (key->UnicodeChar == 0) {
            switch (key->ScanCode) {
                case 0x01: if (st->sel > 0) st->sel--; break;
                case 0x02: if (st->sel < st->n_polls - 1) st->sel++; break;
                case 0x03:
                    if (st->tab == 0) { st->tab = 1; st->sel = 0; polls_fetch(st); st->last_refresh = net_tsc(); }
                    break;
                case 0x04:
                    if (st->tab == 1) { st->tab = 0; st->sel = 0; polls_fetch(st); st->last_refresh = net_tsc(); }
                    break;
                default: break;
            }
        } else if (key->UnicodeChar == 13) {
            if (st->n_polls > 0 && st->sel < st->n_polls) {
                st->detail_id = st->polls[st->sel].id;
                polls_fetch_detail(st, st->detail_id);
                st->view = 2;
                st->opt_focus = 0;
                st->voted_for = -1;
                st->note_len = 0;
                st->note_active = 0;
                st->note[0] = 0;
            }
        } else if (key->UnicodeChar == 'r' || key->UnicodeChar == 'R') {
            polls_fetch(st);
            st->last_refresh = net_tsc();
        }
        return 1;
    }

    if (st->view == 2) {
        if (key->UnicodeChar == 0) {
            switch (key->ScanCode) {
                case 0x01: if (st->opt_focus > 0) st->opt_focus--; break;
                case 0x02: if (st->opt_focus < st->n_options - 1) st->opt_focus++; break;
                case 0x17: st->view = 1; polls_fetch(st); st->last_refresh = net_tsc(); break;
                default: break;
            }
        } else if (key->UnicodeChar == 13) {
            polls_cast_vote(st);
        } else if (key->UnicodeChar == 'n' || key->UnicodeChar == 'N') {
            st->note_active = 1;
        } else if (key->UnicodeChar == 'r' || key->UnicodeChar == 'R') {
            polls_fetch_detail(st, st->detail_id);
        }
        return 1;
    }
}

const App app_polls = {
    .name = "Polls",
    .icon_kind = ICON_CIRCLE,
    .accent_kind = 0,
    .open = polls_open,
    .draw = polls_draw,
    .key = polls_key,
    .tick = polls_tick,
    .close = polls_close,
};
