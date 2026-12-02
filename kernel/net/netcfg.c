#include "net.h"
#include "../fs/fat32.h"

extern Fat32 *g_root_fs;

static int parse_ip(const char *s, UINT32 *out) {
    int parts[4], n = 0, v = 0, d = 0;
    for (const char *p = s; ; p++) {
        if (*p >= '0' && *p <= '9') { v = v*10 + (*p - '0'); d++; }
        else if (*p == '.' || *p == '\n' || *p == '\r' ||
                 *p == 0   || *p == ' '  || *p == '\t') {
            if (d) { if (n < 4) parts[n++] = v; }
            v = 0; d = 0;
            if (*p == 0 || *p == '\n' || *p == '\r') break;
        } else break;
    }
    if (n != 4) return -1;
    *out = ((UINT32)parts[0])
         | ((UINT32)parts[1] <<  8)
         | ((UINT32)parts[2] << 16)
         | ((UINT32)parts[3] << 24);
    return 0;
}

static int get_key(const char *text, const char *key, char *out, int out_max) {
    const char *p = text;
    int klen = 0; while (key[klen]) klen++;
    while (*p) {
        while (*p == ' ' || *p == '\t') p++;
        int ok = 1;
        for (int i = 0; i < klen; i++) if (p[i] != key[i]) { ok = 0; break; }
        if (ok) {
            p += klen;
            while (*p == ' ' || *p == '\t') p++;
            if (*p != '=') goto next_line;
            p++;
            while (*p == ' ' || *p == '\t') p++;
            int i = 0;
            while (*p && *p != '\n' && *p != '\r' && i < out_max - 1)
                out[i++] = *p++;
            while (i > 0 && (out[i-1] == ' ' || out[i-1] == '\t')) i--;
            out[i] = 0;
            return 0;
        }
next_line:
        while (*p && *p != '\n') p++;
        if (*p == '\n') p++;
    }
    return -1;
}

int netcfg_load(const char *path) {
    if (!g_root_fs) return -1;

    const char *base = path;
    for (const char *p = path; *p; p++) if (*p == '/') base = p + 1;

    static Fat32Entry entries[FAT32_MAX_FILES];
    int n = fat32_list(g_root_fs, g_root_fs->root_cluster, entries, FAT32_MAX_FILES);

    for (int i = 0; i < n; i++) {
        if (entries[i].attr & 0x10) continue;

        /* Case-insensitive name match */
        int match = 1;
        for (int k = 0; ; k++) {
            char a = entries[i].name[k];
            char b = base[k];
            if (a >= 'a' && a <= 'z') a -= 32;
            if (b >= 'a' && b <= 'z') b -= 32;
            if (a != b) { match = 0; break; }
            if (b == 0) break;
        }
        if (!match) continue;

        static UINT8 buf[1024];
        UINTN got = 0;
        if (fat32_read_file(g_root_fs, entries[i].first_cluster,
                            entries[i].size, buf, sizeof(buf) - 1, &got) != 0)
            return -1;
        buf[got] = 0;

        char tmp[64];
        UINT32 ip = 0, mask = 0x00FFFFFF, gw = 0, dns = 0;

        if (get_key((char *)buf, "ip", tmp, sizeof(tmp)) != 0) return -1;
        if (parse_ip(tmp, &ip) != 0) return -1;

        if (get_key((char *)buf, "mask", tmp, sizeof(tmp)) == 0)
            parse_ip(tmp, &mask);

        if (get_key((char *)buf, "gateway", tmp, sizeof(tmp)) != 0) return -1;
        if (parse_ip(tmp, &gw) != 0) return -1;

        if (get_key((char *)buf, "dns", tmp, sizeof(tmp)) == 0) {
            if (parse_ip(tmp, &dns) != 0) dns = gw;
        } else {
            dns = gw;
        }

        net_set_address(ip, mask, gw, dns);
        return 0;
    }
    return -1;
}
