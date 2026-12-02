#include "dhcp.h"
#include "net.h"

typedef struct __attribute__((packed)) {
    UINT8  op, htype, hlen, hops;
    UINT32 xid;
    UINT16 secs, flags;
    UINT8  ciaddr[4], yiaddr[4], siaddr[4], giaddr[4];
    UINT8  chaddr[16];
    UINT8  sname[64];
    UINT8  file[128];
    UINT32 magic;
    UINT8  options[312];
} DhcpPacket;

#define DHCP_MAGIC      0x63825363u
#define DHCP_DISCOVER   1
#define DHCP_OFFER      2
#define DHCP_REQUEST    3
#define DHCP_ACK        5

#define OPT_SUBNET      1
#define OPT_ROUTER      3
#define OPT_DNS         6
#define OPT_REQIP       50
#define OPT_MSGTYPE     53
#define OPT_SERVERID    54
#define OPT_PARAMLIST   55
#define OPT_END         255

static UINT32 HTONL_VALUE(UINT32 x) {
    return ((x >> 24) & 0xFF) | ((x >> 8) & 0xFF00)
         | ((x << 8) & 0xFF0000) | ((x << 24) & 0xFF000000u);
}
static UINT16 HTONS_VALUE(UINT16 x) { return (UINT16)((x >> 8) | (x << 8)); }

static int build_discover(UINT8 *pkt, int *len, UINT32 xid) {
    DhcpPacket *d = (DhcpPacket *)pkt;
    for (int i = 0; i < (int)sizeof(DhcpPacket); i++) pkt[i] = 0;

    d->op = 1; d->htype = 1; d->hlen = 6; d->hops = 0;
    d->xid = HTONL_VALUE(xid);
    d->flags = HTONS_VALUE(0x8000);

    UINT8 mac[6];
    net_get_mac(mac);
    for (int i = 0; i < 6; i++) d->chaddr[i] = mac[i];

    d->magic = HTONL_VALUE(DHCP_MAGIC);

    int o = 0;
    d->options[o++] = OPT_MSGTYPE;   d->options[o++] = 1; d->options[o++] = DHCP_DISCOVER;
    d->options[o++] = OPT_PARAMLIST; d->options[o++] = 3;
    d->options[o++] = OPT_SUBNET;
    d->options[o++] = OPT_ROUTER;
    d->options[o++] = OPT_DNS;
    d->options[o++] = OPT_END;

    *len = 240 + o;
    return 0;
}

static int build_request(UINT8 *pkt, int *len, UINT32 xid,
                         UINT32 req_ip, UINT32 server_id) {
    DhcpPacket *d = (DhcpPacket *)pkt;
    for (int i = 0; i < (int)sizeof(DhcpPacket); i++) pkt[i] = 0;

    d->op = 1; d->htype = 1; d->hlen = 6; d->hops = 0;
    d->xid = HTONL_VALUE(xid);
    d->flags = HTONS_VALUE(0x8000);

    UINT8 mac[6];
    net_get_mac(mac);
    for (int i = 0; i < 6; i++) d->chaddr[i] = mac[i];

    d->magic = HTONL_VALUE(DHCP_MAGIC);

    int o = 0;
    d->options[o++] = OPT_MSGTYPE; d->options[o++] = 1; d->options[o++] = DHCP_REQUEST;

    d->options[o++] = OPT_REQIP; d->options[o++] = 4;
    UINT32 rip = HTONL_VALUE(req_ip);
    d->options[o++] = (UINT8)(rip);
    d->options[o++] = (UINT8)(rip >> 8);
    d->options[o++] = (UINT8)(rip >> 16);
    d->options[o++] = (UINT8)(rip >> 24);

    d->options[o++] = OPT_SERVERID; d->options[o++] = 4;
    UINT32 sid = HTONL_VALUE(server_id);
    d->options[o++] = (UINT8)(sid);
    d->options[o++] = (UINT8)(sid >> 8);
    d->options[o++] = (UINT8)(sid >> 16);
    d->options[o++] = (UINT8)(sid >> 24);

    d->options[o++] = OPT_PARAMLIST; d->options[o++] = 3;
    d->options[o++] = OPT_SUBNET;
    d->options[o++] = OPT_ROUTER;
    d->options[o++] = OPT_DNS;
    d->options[o++] = OPT_END;

    *len = 240 + o;
    return 0;
}

static UINT32 opt_ip(const UINT8 *p) {
    return ((UINT32)p[0])
         | ((UINT32)p[1] << 8)
         | ((UINT32)p[2] << 16)
         | ((UINT32)p[3] << 24);
}

static int parse_reply(const UINT8 *pkt, int len, int want_msgtype,
                       UINT32 *out_ip, UINT32 *out_mask,
                       UINT32 *out_gw, UINT32 *out_dns,
                       UINT32 *out_server_id) {
    if (len < 240) return -1;
    const DhcpPacket *d = (const DhcpPacket *)pkt;
    if (d->op != 2) return -1;

    UINT32 my_ip = opt_ip(d->yiaddr);

    int o = 240;
    int found_type = 0;
    UINT32 server_id = 0;
    while (o < len) {
        UINT8 t = pkt[o++];
        if (t == OPT_END) break;
        if (t == 0) continue;
        if (o >= len) break;
        UINT8 l = pkt[o++];
        if (o + l > len) break;

        switch (t) {
            case OPT_MSGTYPE:
                if (l >= 1 && pkt[o] == want_msgtype) found_type = 1;
                break;
            case OPT_SUBNET:
                if (l >= 4 && out_mask) *out_mask = opt_ip(&pkt[o]);
                break;
            case OPT_ROUTER:
                if (l >= 4 && out_gw) *out_gw = opt_ip(&pkt[o]);
                break;
            case OPT_DNS:
                if (l >= 4 && out_dns) *out_dns = opt_ip(&pkt[o]);
                break;
            case OPT_SERVERID:
                if (l >= 4) server_id = opt_ip(&pkt[o]);
                break;
            default: break;
        }
        o += l;
    }

    if (!found_type) return -1;
    if (out_ip) *out_ip = my_ip;
    if (out_server_id) *out_server_id = server_id;
    return 0;
}

static UINT32 next_xid(void) {
    UINT64 t = net_tsc();
    return (UINT32)(t ^ (t >> 32));
}

int dhcp_discover(void) {
    UINT8 bcast[6] = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};
    UINT8 pkt[600];
    int len = 0;
    UINT32 xid = next_xid();

    build_discover(pkt, &len, xid);
    net_udp_send_raw(bcast, 0, 0xFFFFFFFF, 68, 67, pkt, len);

    UINT8 reply[1024];
    int got = net_udp_recv(68, reply, sizeof(reply), 3000);
    if (got < 0) return -1;

    UINT32 offered_ip = 0, server_id = 0;
    UINT32 mask = 0, gw = 0, dns = 0;
    if (parse_reply(reply, got, DHCP_OFFER,
                    &offered_ip, &mask, &gw, &dns, &server_id) != 0)
        return -2;
    if (offered_ip == 0) return -2;

    build_request(pkt, &len, xid, offered_ip, server_id);
    net_udp_send_raw(bcast, 0, 0xFFFFFFFF, 68, 67, pkt, len);

    got = net_udp_recv(68, reply, sizeof(reply), 3000);
    if (got < 0) return -3;

    UINT32 acked_ip = 0;
    UINT32 final_mask = 0x00FFFFFF, final_gw = 0, final_dns = 0;
    if (parse_reply(reply, got, DHCP_ACK,
                    &acked_ip, &final_mask, &final_gw, &final_dns, 0) != 0)
        return -4;
    if (acked_ip == 0) return -4;

    if (final_gw  == 0) final_gw  = server_id;
    if (final_dns == 0) final_dns = final_gw;

    net_set_address(acked_ip, final_mask, final_gw, final_dns);
    return 0;
}
