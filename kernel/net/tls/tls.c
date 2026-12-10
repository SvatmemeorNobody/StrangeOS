#include "tls.h"
#include "../../kernel.h"
#include "../../lib/rtc/rtc.h"
#include "bearssl/inc/bearssl.h"

extern const br_x509_trust_anchor TAs[];
extern const size_t TAs_NUM;

extern int    net_tcp_connect(UINT32 ip, UINT16 port);
extern int    net_tcp_send(int s, const void *data, int len);
extern int    net_tcp_recv(int s, void *buf, int max, int timeout_ms);
extern void   net_tcp_close(int s);
extern UINT64 net_tsc(void);

static int g_tcp_handle = -1;
static int g_tls_last_error = 0;

static br_ssl_client_context     sc;
static br_x509_minimal_context   xc;
static br_sslio_context          ioc;
static unsigned char             iobuf[BR_SSL_BUFSIZE_BIDI];

static int bs_read(void *ctx, unsigned char *buf, size_t len) {
    int s = *(int *)ctx;
    int r = net_tcp_recv(s, buf, (int)len, 1500);
    if (r <= 0) return -1;
    return r;
}

static int bs_write(void *ctx, const unsigned char *buf, size_t len) {
    int s = *(int *)ctx;
    return net_tcp_send(s, buf, (int)len);
}

int tls_last_error(void) { return g_tls_last_error; }

int tls_connect(UINT32 ip, UINT16 port, const char *hostname) {
    g_tls_last_error = 0;

    g_tcp_handle = net_tcp_connect(ip, port);
    if (g_tcp_handle < 0) {
        g_tls_last_error = g_tcp_handle;
        return g_tcp_handle;
    }

    br_ssl_client_init_full(&sc, &xc, TAs, TAs_NUM);
    br_ssl_engine_set_buffer(&sc.eng, iobuf, sizeof(iobuf), 1);

     
    {
        uint8_t seed[32];
        for (int i = 0; i < 32; i++) {
            seed[i] = (uint8_t)(net_tsc() >> ((i & 7) * 8));
        }
        br_ssl_engine_inject_entropy(&sc.eng, seed, sizeof(seed));
    }

     
    {
        RtcTime t;
        rtc_read(&t);
        UINT64 unix_time = rtc_to_unix(&t);
        /* If RTC is unset/wrong, use a sane fallback so cert validation works. */
        if (unix_time < 1704067200ULL) /* 2024-01-01 */ unix_time = 1769904000ULL; /* 2026-02-01 */
        uint32_t days    = (uint32_t)(unix_time / 86400ULL) + 719528;
        uint32_t secs    = (uint32_t)(unix_time % 86400ULL);
        br_x509_minimal_set_time(&xc, days, secs);
    }

    br_ssl_client_reset(&sc, hostname, 0);

    br_sslio_init(&ioc, &sc.eng,
                  bs_read,  &g_tcp_handle,
                  bs_write, &g_tcp_handle);

    return g_tcp_handle;
}

int tls_write(int h, const void *data, int len) {
    (void)h;
    int r = br_sslio_write_all(&ioc, data, (size_t)len);
    if (r < 0) {
        g_tls_last_error = (int)br_ssl_engine_last_error(&sc.eng);
        return -1;
    }
    r = br_sslio_flush(&ioc);
    if (r < 0) {
        g_tls_last_error = (int)br_ssl_engine_last_error(&sc.eng);
        return -1;
    }
    return len;
}

int tls_read(int h, void *buf, int max) {
    (void)h;
    int r = br_sslio_read(&ioc, buf, (size_t)max);
    if (r < 0) {
        g_tls_last_error = (int)br_ssl_engine_last_error(&sc.eng);
        return 0;
    }
    return r;
}

void tls_close(int h) {
    (void)h;
    if (g_tcp_handle < 0) return;
    br_sslio_close(&ioc);
    net_tcp_close(g_tcp_handle);
    g_tcp_handle = -1;
}
