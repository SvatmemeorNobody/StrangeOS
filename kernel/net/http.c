#include "net.h"
#include "tls/tls.h"
#include "../lib/console/fbcon.h"
extern UINT64 net_tsc(void);

static int parse_url(const char *url, char *host, int host_max,
                     UINT16 *port, char *path, int path_max) {
    if (!url) return -1;
    const char *p = url;
    if (p[0]=='h'&&p[1]=='t'&&p[2]=='t'&&p[3]=='p'&&p[4]==':'&&p[5]=='/'&&p[6]=='/')
        p += 7;
    else if (p[0]=='h'&&p[1]=='t'&&p[2]=='t'&&p[3]=='p'&&p[4]=='s'&&
             p[5]==':'&&p[6]=='/'&&p[7]=='/')
        p += 8;
    else
        return -2;

    const char *h = p;
    while (*p && *p != '/' && *p != ':') p++;
    int hl = (int)(p - h);
    if (hl >= host_max) return -3;
    for (int i = 0; i < hl; i++) host[i] = h[i];
    host[hl] = 0;

    *port = 80;
    if (*p == ':') {
        p++;
        UINT16 pnum = 0;
        while (*p >= '0' && *p <= '9') { pnum = pnum*10 + (*p - '0'); p++; }
        *port = pnum;
    }

    if (*p == 0) { path[0] = '/'; path[1] = 0; return 0; }
    int i = 0;
    while (*p && i < path_max - 1) path[i++] = *p++;
    path[i] = 0;
    return 0;
}

static int url_to_ip(const char *host, UINT32 *out) {
    int parts[4]; int n = 0; int v = 0; int digits = 0;
    for (const char *p = host; ; p++) {
        if (*p >= '0' && *p <= '9') { v = v*10 + (*p - '0'); digits++; }
        else if (*p == '.' || *p == 0) {
            if (!digits) break;
            if (n < 4) parts[n++] = v;
            v = 0; digits = 0;
            if (*p == 0) break;
        } else break;
    }
    if (n == 4) {
         
        *out = ((UINT32)parts[0])
             | ((UINT32)parts[1] <<  8)
             | ((UINT32)parts[2] << 16)
             | ((UINT32)parts[3] << 24);
        return 0;
    }
    return net_dns(host, out);
}

 

static char g_hdr[2048];       
static int  g_status;          

const char *http_last_headers(void) { return g_hdr; }
int         http_last_status(void)  { return g_status; }

/* Where the header block ends, or -1 if it has not arrived in full. CRLF is
 * what the spec says; LF-only is what some servers and every proxy rewrite
 * emits, and refusing to find the body because of a line ending is a browser
 * that works on none of them. */
static int hdr_end(const char *b, int n) {
    for (int i = 0; i + 3 < n; i++)
        if (b[i]=='\r' && b[i+1]=='\n' && b[i+2]=='\r' && b[i+3]=='\n') return i + 4;
    for (int i = 0; i + 1 < n; i++)
        if (b[i]=='\n' && b[i+1]=='\n') return i + 2;
    return -1;
}

 
static int hdr_val(const char *h, const char *name, char *out, int max) {
    out[0] = 0;
    for (const char *p = h; *p; p++) {
        if (p != h && p[-1] != '\n') continue;
        const char *q = p, *k = name;
        while (*q && *k) {
            char a = *q, b = *k;
            if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
            if (a != b) break;
            q++; k++;
        }
        if (*k) continue;                       /* not this header           */
        if (*q != ':') continue;                /* matched a prefix of a name*/
        q++;
        while (*q == ' ' || *q == '\t') q++;
        int i = 0;
        while (*q && *q != '\r' && *q != '\n' && i < max - 1) out[i++] = *q++;
        out[i] = 0;
        while (i > 0 && (out[i-1] == ' ' || out[i-1] == '\t')) out[--i] = 0;
        return i;
    }
    return 0;
}

 
static int dechunk(char *b, int n) {
    int r = 0, i = 0;
    while (i < n) {
        int sz = 0, any = 0;
        while (i < n && b[i] != ';' && b[i] != '\r' && b[i] != '\n') {
            char c = b[i]; int d;
            if      (c >= '0' && c <= '9') d = c - '0';
            else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
            else break;
            sz = sz * 16 + d; any = 1; i++;
        }
        while (i < n && b[i] != '\n') i++;      /* rest of the size line     */
        if (i < n) i++;
        if (!any || sz <= 0) break;             /* size 0 terminates         */
        for (int k = 0; k < sz && i < n; k++) b[r++] = b[i++];
        while (i < n && (b[i] == '\r' || b[i] == '\n')) i++;
    }
    b[r] = 0;
    return r;
}

 
static int http_split(char *out, int total) {
    int he = hdr_end(out, total);
    if (he < 0) { g_hdr[0] = 0; g_status = 0; return -1; }

    int hn = he - 4; if (hn > (int)sizeof(g_hdr) - 1) hn = (int)sizeof(g_hdr) - 1;
    for (int i = 0; i < hn; i++) g_hdr[i] = out[i];
    g_hdr[hn] = 0;

    /* HTTP/1.1 200 OK */
    g_status = 0;
    {  const char *p = out;
       while (*p && *p != ' ') p++;
       while (*p == ' ') p++;
       while (*p >= '0' && *p <= '9') { g_status = g_status * 10 + (*p - '0'); p++; } }

    int body = total - he;
    for (int i = 0; i < body; i++) out[i] = out[he + i];
    out[body] = 0;

    char te[48];
    hdr_val(g_hdr, "transfer-encoding", te, sizeof te);
    if (te[0]) {
        int is_chunked = 0;
        for (const char *p = te; *p; p++) {
            if ((p[0]=='c'||p[0]=='C') && (p[1]=='h'||p[1]=='H') &&
                (p[2]=='u'||p[2]=='U') && (p[3]=='n'||p[3]=='N') &&
                (p[4]=='k'||p[4]=='K')) { is_chunked = 1; break; }
        }
        if (is_chunked) body = dechunk(out, body);
    }

     
    char cl[24];
    if (hdr_val(g_hdr, "content-length", cl, sizeof cl) > 0) {
        int want = 0;
        for (int i = 0; cl[i] >= '0' && cl[i] <= '9'; i++) want = want * 10 + (cl[i] - '0');
        if (want >= 0 && want < body) { body = want; out[body] = 0; }
    }
    return body;
}

 
static void resolve_loc(const char *base, const char *loc, char *dst, int max) {
    int sc = 0;
    while (base[sc] && !(base[sc]==':' && base[sc+1]=='/' && base[sc+2]=='/')) sc++;
    if (!base[sc]) { dst[0] = 0; return; }
    int host = sc + 3;
    int end = host;
    while (base[end] && base[end] != '/') end++;

    int i = 0;
     
    if ((loc[0]=='h'||loc[0]=='H') && loc[1]=='t' && loc[2]=='t' && loc[3]=='p') {
        for (int k = 0; loc[k] && i < max - 1; k++, i++) dst[i] = loc[k];
     
    } else if (loc[0] == '/' && loc[1] == '/') {
         
        for (int k = 0; k <= sc && i < max - 1; k++, i++) dst[i] = base[k];
        for (int k = 0; loc[k] && i < max - 1; k++, i++) dst[i] = loc[k];
     
    } else if (loc[0] == '/') {
        for (int k = 0; k < end && i < max - 1; k++, i++) dst[i] = base[k];
        for (int k = 0; loc[k] && i < max - 1; k++, i++) dst[i] = loc[k];
     
    } else {
        int last = -1;
        for (int k = end; base[k]; k++) if (base[k] == '/') last = k;
        int d = (last >= 0) ? last + 1 : end;
        for (int k = 0; k < d && i < max - 1; k++, i++) dst[i] = base[k];
        if (last < 0 && i < max - 1) dst[i++] = '/';   /* no path yet at all */
        for (int k = 0; loc[k] && i < max - 1; k++, i++) dst[i] = loc[k];
    }
    dst[i] = 0;
}

int http_get(const char *url, char *out, int out_max, int *out_len) {
    if (out_len) *out_len = 0;
    if (!net_ready()) return -1;

    char cur[512];
    { int i = 0; while (url[i] && i < 511) { cur[i] = url[i]; i++; } cur[i] = 0; }

    for (int hop = 0; hop < 10; hop++) {
        char host[128];
        static char path[1536];
        UINT16 port;
        int rc = parse_url(cur, host, sizeof(host), &port, path, sizeof(path));
        if (rc != 0) return rc;

         
        if (cur[4] == 's' || cur[4] == 'S') {
             
            return https_get(cur, out, out_max, out_len);
        }

        UINT32 ip;
        if (url_to_ip(host, &ip) != 0) return -10;

        int sock = net_tcp_connect(ip, port);
        if (sock < 0) return -11;

 
    static char req[2048];
    int n = 0;
    const char *pfx = "GET ";
    for (int i = 0; pfx[i]; i++) req[n++] = pfx[i];
    for (int i = 0; path[i] && n < 1600; i++) req[n++] = path[i];
    const char *mid = " HTTP/1.1\r\nHost: ";
    for (int i = 0; mid[i]; i++) req[n++] = mid[i];
    for (int i = 0; host[i] && n < 1700; i++) req[n++] = host[i];
     
    const char *end = "\r\nUser-Agent: " NET_UA
                      "\r\nAccept: text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8"
                      "\r\nAccept-Language: en-US,en;q=0.9"
                      "\r\nAccept-Encoding: identity"
                      "\r\nConnection: close\r\n\r\n";
    for (int i = 0; end[i] && n < 2040; i++) req[n++] = end[i];

        if (net_tcp_send(sock, req, n) < 0) { net_tcp_close(sock); return -12; }

        int total = 0;
        for (;;) {
            int r = net_tcp_recv(sock, out + total, out_max - total - 1, 2000);
            if (r <= 0) break;
            total += r;
            if (total >= out_max - 1) break;
        }
        out[total] = 0;
        net_tcp_close(sock);

        int body = http_split(out, total);
        if (body < 0) return -13;              /* no complete header block    */

        if (g_status >= 300 && g_status < 400) {
            char loc[256];
            hdr_val(g_hdr, "location", loc, sizeof loc);
            if (loc[0]) {
                fbcon_dbg("HTTP: redirect -> ");
                fbcon_dbg(loc);
                fbcon_dbg("\n");
                resolve_loc(cur, loc, cur, (int)sizeof cur);
                fbcon_dbg("HTTP: resolved -> ");
                fbcon_dbg(cur);
                fbcon_dbg("\n");
                continue;
            }
        }
        if (out_len) *out_len = body;
        return 0;
    }
    return -14;                                /* too many hops              */
}

int https_get(const char *url, char *out, int out_max, int *out_len) {
    if (out_len) *out_len = 0;
    if (!net_ready()) return -1;

    char cur[512];
    { int i = 0; while (url[i] && i < 511) { cur[i] = url[i]; i++; } cur[i] = 0; }

    for (int hop = 0; hop < 10; hop++) {
        char host[128];
        static char path[1536];
        UINT16 port;
        int rc = parse_url(cur, host, sizeof(host), &port, path, sizeof(path));
        if (rc != 0) return rc;
         
        if (!(cur[4] == 's' || cur[4] == 'S')) {
            return http_get(cur, out, out_max, out_len);
        }
        if (port == 80) port = 443;

        UINT32 ip;
        if (url_to_ip(host, &ip) != 0) return -10;

        int sock = tls_connect(ip, port, host);
        if (sock < 0) return -11;

 
    static char req[2048];
    int n = 0;
    const char *pfx = "GET ";
    for (int i = 0; pfx[i]; i++) req[n++] = pfx[i];
    for (int i = 0; path[i] && n < 1600; i++) req[n++] = path[i];
    const char *mid = " HTTP/1.1\r\nHost: ";
    for (int i = 0; mid[i]; i++) req[n++] = mid[i];
    for (int i = 0; host[i] && n < 1700; i++) req[n++] = host[i];
     
    const char *end = "\r\nUser-Agent: " NET_UA
                      "\r\nAccept: text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8"
                      "\r\nAccept-Language: en-US,en;q=0.9"
                      "\r\nAccept-Encoding: identity"
                      "\r\nConnection: close\r\n\r\n";
    for (int i = 0; end[i] && n < 2040; i++) req[n++] = end[i];

        if (tls_write(sock, req, n) < 0) { int e = tls_last_error(); tls_close(sock); return -12000 - e; }

        int total = 0;
        for (;;) {
            int r = tls_read(sock, out + total, out_max - total - 1);
            if (r <= 0) break;
            total += r;
            if (total >= out_max - 1) break;
        }
        out[total] = 0;
        tls_close(sock);

        int body = http_split(out, total);
        if (body < 0) return -13;              /* no complete header block    */

        if (g_status >= 300 && g_status < 400) {
            char loc[256];
            hdr_val(g_hdr, "location", loc, sizeof loc);
            if (loc[0]) {
                fbcon_dbg("HTTPS: redirect -> ");
                fbcon_dbg(loc);
                fbcon_dbg("\n");
                resolve_loc(cur, loc, cur, (int)sizeof cur);
                fbcon_dbg("HTTPS: resolved -> ");
                fbcon_dbg(cur);
                fbcon_dbg("\n");
                continue;
            }
        }
        if (out_len) *out_len = body;
        return 0;
    }
    return -14;                                /* too many hops              */
}

