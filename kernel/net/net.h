#ifndef NET_H
#define NET_H

#include "../lib/efi.h"

 
#define NET_FALLBACK_IP       0x0F02000A
#define NET_FALLBACK_GATEWAY  0x0202000A
#define NET_FALLBACK_DNS      0x0302000A
#define NET_FALLBACK_MASK     0x00FFFFFF

 
extern UINT32 g_ip;
extern UINT32 g_gateway_ip;
extern UINT32 g_dns_ip;
extern UINT32 g_netmask;

int http_get (const char *url, char *out, int out_max, int *out_len);
int https_get(const char *url, char *out, int out_max, int *out_len);

 
const char *http_last_headers(void);
int         http_last_status(void);

int     net_init(void);
int     net_ready(void);
void    net_get_mac(UINT8 out[6]);
UINT32  net_get_ip(void);
UINT32  net_get_gateway(void);
UINT32  net_get_dns(void);
UINT32  net_get_mask(void);
int     net_set_address(UINT32 ip, UINT32 mask, UINT32 gateway, UINT32 dns);

/* Counters */
UINT32  net_rx_count(void);
UINT32  net_tx_count(void);
UINT32  net_rx_any_count(void);
UINT64  net_rx_desc_addr(void);
UINT64  net_tx_desc_addr(void);

 
void    net_trace_pkt(const void *frame, int len);

/* TSC */
UINT64  net_tsc_hz(void);
UINT64  net_tsc(void);

/* Ping */
int     net_ping(UINT32 ip, int timeout_ms, int *rtt_ms);

/* DNS */
int     net_dns(const char *host, UINT32 *out_ip);

 
int     net_tcp_connect(UINT32 ip, UINT16 port);
int     net_tcp_send(int s, const void *data, int len);
int     net_tcp_recv(int s, void *buf, int max, int timeout_ms);
void    net_tcp_close(int s);

/* HTTP */
int     http_get(const char *url, char *out, int out_max, int *out_len);

 
/* A browser UA: sites like Google serve their full modern page only to a
 * recognized browser. With a custom UA they serve a basic text-only version. */
#define NET_UA "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36"

/* Raw UDP helpers used by DHCP */
int     net_udp_send_raw(const UINT8 *dst_mac,
                         UINT32 src_ip, UINT32 dst_ip,
                         UINT16 src_port, UINT16 dst_port,
                         const void *payload, int len);
int     net_udp_recv(UINT16 port, UINT8 *out, int out_max, int timeout_ms);

#endif
